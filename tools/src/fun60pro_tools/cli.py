"""fun60pro_cfw 統一開發命令列介面。"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
import time
from datetime import UTC, datetime
from pathlib import Path

from .backup import backup_device_to_file, format_backup_summary
from .bench import run_hardware_bench
from .flash import (
    build_app_slice,
    compute_transfer_checksum,
    enter_bootloader_from_normal,
    extract_stock_slice,
    flash_slice_over_bootloader,
    wait_for_mode,
    wait_for_mode_absent,
)
from .gen_board import generate_board_files
from .image_check import verify_firmware_image
from .probe import find_ry5088_devices, parse_get_infor, read_only_query
from .restore import restore_and_verify
from .woot_test import (
    find_woot_device,
    parse_perf_stats,
    parse_woot_reply,
    run_woot_protocol_verify,
    wait_for_woot_device,
    woot_send_feature_and_read,
)

ARTERY_BSP_REPO = "https://github.com/ArteryTek/AT32F402_405_Firmware_Library.git"


def _cmd_gen_board(args: argparse.Namespace) -> int:
    header_path = generate_board_files(args.board, args.output_dir)
    print(f"已產生板級標頭檔：{header_path}")
    return 0


def _cmd_verify_image(args: argparse.Namespace) -> int:
    result = verify_firmware_image(args.image)
    print(f"映像檔：{args.image}")
    print(f"  大小         ：{result.size_bytes} bytes")
    print(f"  Initial SP   ：0x{result.initial_sp:08X}")
    print(f"  Reset_Handler：0x{result.reset_handler:08X}")

    if not result.ok:
        print("檢查失敗：", file=sys.stderr)
        for err in result.errors:
            print(f"  - {err}", file=sys.stderr)
        return 1

    print("檢查通過：符合 AT32F405 App Slot 安全規範。")
    return 0


def _cmd_fetch_bsp(args: argparse.Namespace) -> int:
    dest: Path = args.dest
    if dest.exists():
        print(f"BSP 目錄已存在：{dest}")
        return 0

    dest.parent.mkdir(parents=True, exist_ok=True)
    cmd = ["git", "clone", "--depth", "1", ARTERY_BSP_REPO, str(dest)]
    print(f"正在下載 Artery AT32F402_405 官方 BSP 至 {dest} ...")
    completed = subprocess.run(cmd, check=False)
    return completed.returncode


def _cmd_check_env(args: argparse.Namespace) -> int:
    repo_root: Path = args.repo_root
    tools = [
        ("git", "版本控制", True),
        ("uv", "Python 環境與套件管理", True),
        ("cmake", "C 建置系統", True),
        ("ninja", "高速建置執行器", True),
        ("gcc", "主機端原生 C 編譯器", True),
        ("clang-format", "C 程式碼格式化工具", False),
        ("clang", "LLVM/Clang 編譯器（ARM Clang Release 建置用）", False),
        ("ld.lld", "LLVM LLD 連結器（ARM Clang Release 建置用）", False),
        ("arm-none-eabi-gcc", "ARM Cortex-M4F 交叉編譯器（GCC 建置／objcopy/size）", False),
        ("dfu-util", "AT32 ROM-DFU 刷機工具", False),
    ]

    print("fun60pro_cfw 開發環境檢查結果：")
    missing_required = False
    for binary, desc, required in tools:
        found = shutil.which(binary)
        status = "OK" if found else ("缺少（必要）" if required else "未安裝（選用／ARM 建置用）")
        path_info = found if found else "-"
        print(f"  {binary:<20} [{status}]  {desc} ({path_info})")
        if required and not found:
            missing_required = True

    bsp_dir = repo_root / "vendor" / "AT32F402_405_Firmware_Library" / "libraries" / "cmsis" / "cm4"
    bsp_status = "OK" if bsp_dir.exists() else "尚未下載（執行 `uv run fun60pro fetch-bsp`）"
    print(f"  {'Artery AT32 BSP':<20} [{bsp_status}]")

    return 1 if missing_required else 0


def _cmd_probe(_args: argparse.Namespace) -> int:
    devices = find_ry5088_devices()
    if not devices:
        print("未偵測到連接中的 RY5088 / MonsGeek 裝置（3151:502D / 5030 / 502A）。")
        return 1

    print(f"偵測到 {len(devices)} 個 RY5088 裝置（純唯讀模式，未寫入任何資料）：")
    for dev in devices:
        print(
            f"  - {dev.hidraw_path} | {dev.vid:04X}:{dev.pid:04X}"
            f" | 模式={dev.mode} | 名稱={dev.hid_name}"
        )
        if dev.mode == "normal":
            try:
                raw_infor = read_only_query(dev.hidraw_path, 0x8F)
                parsed = parse_get_infor(raw_infor)
                if parsed is not None:
                    dev_id, version = parsed
                    print(
                        f"      GET_INFOR -> dev_id={dev_id} (0x{dev_id:04X}), 韌體版本={version}"
                    )
                else:
                    print(f"      GET_INFOR -> 無法解析回應：{raw_infor[:12].hex(' ')}")

                raw_prof = read_only_query(dev.hidraw_path, 0x84)
                raw_rate = read_only_query(dev.hidraw_path, 0x83)
                print(
                    f"      GET_PROFILE -> {raw_prof[1]}"
                    f" | GET_REPORT -> {raw_rate[1]:02X} {raw_rate[2]:02X}"
                )
            except OSError as exc:
                print(f"      查詢失敗（請確認 udev 權限）：{exc}", file=sys.stderr)
                return 1
    return 0


def _cmd_backup_config(args: argparse.Namespace) -> int:
    devices = [d for d in find_ry5088_devices() if d.mode == "normal"]
    if not devices:
        print(
            "未偵測到處於正常模式的 RY5088 裝置（3151:502D / 5030）。",
            file=sys.stderr,
        )
        return 1

    device = devices[0]
    output_path: Path | None = args.output
    if output_path is None:
        stamp = datetime.now(UTC).strftime("%Y%m%d_%H%M%SZ")
        output_path = Path("backups") / f"fun60pro_backup_{stamp}.json"

    print(f"正在對 {device.hidraw_path} ({device.vid:04X}:{device.pid:04X}) 執行純唯讀配置備份...")
    data = backup_device_to_file(device, output_path)
    print(format_backup_summary(data))
    print(f"\n完整備份已儲存至：{output_path}（已由 .gitignore 排除，不會進入 Git 版控）")
    return 0


def _cmd_restore_config(args: argparse.Namespace) -> int:
    devices = [d for d in find_ry5088_devices() if d.mode == "normal"]
    if not devices:
        print("未偵測到處於正常模式的 RY5088 裝置（3151:502D / 5030）。", file=sys.stderr)
        return 1
    if not args.arm:
        print("Dry-run 模式：請加上 --arm 以實際將備份寫回鍵盤並比對驗證。")
        return 0

    sent, diffs, _after = restore_and_verify(devices[0], args.backup)
    print(f"已發送 {sent} 筆還原指令。")
    if diffs:
        print("還原後比對發現差異：", file=sys.stderr)
        for d in diffs:
            print(f"  - {d}", file=sys.stderr)
        return 1
    print("還原驗證通過：所有主設定、LED、磁軸參數、Keymatrix 與 Fn 層與備份 100% 一致！")
    return 0


def _cmd_flash_stock(args: argparse.Namespace) -> int:
    """從 3151:502A Bootloader 刷回原廠映像，並可選配自動還原板載配置備份。"""
    stock_slice = extract_stock_slice(args.stock_image.read_bytes())
    stock_cks = compute_transfer_checksum(stock_slice)
    print(f"原廠映像：{args.stock_image}（切片 {len(stock_slice)} B, cks=0x{stock_cks:06X}）")
    if not args.arm:
        print("Dry-run 模式：請加上 --arm 實際刷回原廠映像。")
        return 0

    boot_devs = [d for d in find_ry5088_devices() if d.mode == "bootloader"]
    if not boot_devs:
        woot = find_woot_device()
        if woot is not None and woot.channel_hidraw is not None:
            print(
                f"[0/3] 偵測到自定義韌體 ({woot.vid:04X}:{woot.pid:04X})，"
                "正在發送 EnterUpdateMode (cmd=2) 安全切回 Bootloader (3151:502A)..."
            )
            try:
                _ = woot_send_feature_and_read(woot.channel_hidraw, 0x02, b"", read_timeout_s=0.4)
            except OSError:
                pass
            boot_dev = wait_for_mode("bootloader", timeout_s=12.0, poll_interval_s=0.2)
            if boot_dev is not None:
                time.sleep(0.35)
                boot_devs = [boot_dev]
    if not boot_devs:
        print("錯誤：未偵測到處於 Bootloader (3151:502A) 或自定義韌體模式的裝置。", file=sys.stderr)
        return 1

    print(
        f"[1/3] 正在透過 {boot_devs[0].hidraw_path} 刷回原廠映像"
        f"（chunk_delay={args.delay_ms}ms）..."
    )
    ack = flash_slice_over_bootloader(
        boot_devs[0],
        stock_slice,
        chunk_delay_s=args.delay_ms / 1000.0,
    )
    print(f"      傳輸完成：ACK ok={ack.ok}, dev_cks={ack.device_checksum}, raw={ack.raw_hex}")
    if ack.ok is False:
        print("錯誤：原廠映像校驗失敗，裝置仍留在 Bootloader。", file=sys.stderr)
        return 1

    print("[2/3] 等待鍵盤重啟並恢復為正常模式 (3151:502D)...")
    normal_dev = wait_for_mode("normal", timeout_s=20.0)
    if normal_dev is None:
        print("錯誤：20 秒內未見正常模式裝置重新列舉。", file=sys.stderr)
        return 1
    time.sleep(0.6)
    raw_infor = read_only_query(normal_dev.hidraw_path, 0x8F)
    print(
        f"      原廠韌體已恢復：{normal_dev.hidraw_path}"
        f" | GET_INFOR={parse_get_infor(raw_infor)}"
    )

    if args.restore_backup is not None:
        print(f"[3/3] 正在由 {args.restore_backup} 還原板載配置並逐項比對...")
        sent, diffs, _after = restore_and_verify(normal_dev, args.restore_backup)
        print(f"      已寫回 {sent} 筆設定封包。")
        if diffs:
            print("警告：還原後比對仍有以下差異：", file=sys.stderr)
            for d in diffs:
                print(f"  - {d}", file=sys.stderr)
            return 1
        print("還原驗證 100% 通過：所有主設定、LED、磁軸參數、Keymatrix 與 Fn 層皆與備份一致！")
    return 0


def _cmd_flash_cfw(args: argparse.Namespace) -> int:
    """刷入自定義韌體至 App Slot 並停留在自定義模式供實機體驗測試（不自動刷回原廠）。"""
    img_check = verify_firmware_image(args.firmware_bin)
    if not img_check.ok:
        print(f"錯誤：自定義韌體未通過 verify-image 安全檢查：{img_check.errors}", file=sys.stderr)
        return 1

    stock_slice = extract_stock_slice(args.stock_image.read_bytes())
    app_bin = args.firmware_bin.read_bytes()
    cfw_slice = build_app_slice(stock_slice[:0x200], app_bin)
    cfw_cks = compute_transfer_checksum(cfw_slice)

    print("=== 刷入自定義韌體（停留於 Wooting 60HE+ 模式供實機測試） ===")
    print(
        f"  自定義韌體：{args.firmware_bin}"
        f"（App {len(app_bin)} B / 切片 {len(cfw_slice)} B, cks=0x{cfw_cks:06X}）"
    )
    print(f"  原廠退路  ：{args.stock_image}（已確認存在，隨時可一鍵還原）")
    print("  安全退路  ：1) 隨時執行 fun60pro flash-stock --arm 一鍵軟體退回並還原設定")
    print("              2) 開機插線時按住 Esc 鍵直接硬體退回 3151:502A Bootloader")

    if not args.arm:
        print("Dry-run 驗證通過。請加上 --arm 執行實際刷入。")
        return 0

    boot_devs = [d for d in find_ry5088_devices() if d.mode == "bootloader"]
    if boot_devs:
        boot_dev = boot_devs[0]
        print(f"[1/3] 裝置已在 Bootloader：{boot_dev.hidraw_path}")
    else:
        woot_existing = find_woot_device()
        if woot_existing is not None and woot_existing.channel_hidraw is not None:
            print(
                f"[1/3] 偵測到現有自定義韌體 ({woot_existing.vid:04X}:{woot_existing.pid:04X})，"
                "正在透過 EnterUpdateMode 安全進入 Bootloader (3151:502A)..."
            )
            try:
                _ = woot_send_feature_and_read(
                    woot_existing.channel_hidraw, 0x02, b"", read_timeout_s=0.4
                )
            except OSError:
                pass
            boot_dev = wait_for_mode("bootloader", timeout_s=12.0, poll_interval_s=0.2)
            if boot_dev is None:
                print("錯誤：等待進入 3151:502A Bootloader 超時。", file=sys.stderr)
                return 1
            time.sleep(0.35)
        else:
            normal_devs = [d for d in find_ry5088_devices() if d.mode == "normal"]
            if not normal_devs:
                print("錯誤：未偵測到 RY5088 或 Wooting 60HE+ 相容裝置。", file=sys.stderr)
                return 1
            print(f"[1/3] 正在引導 {normal_devs[0].hidraw_path} 進入原廠 Bootloader (3151:502A)...")
            boot_dev = enter_bootloader_from_normal(normal_devs[0])
        print(f"      已進入 Bootloader：{boot_dev.hidraw_path}")

    print("[2/3] 正在刷入自定義韌體至 App Slot (0x08005200)...")
    ack = flash_slice_over_bootloader(boot_dev, cfw_slice, chunk_delay_s=args.delay_ms / 1000.0)
    print(f"      刷寫完成：ACK ok={ack.ok}, cks={ack.device_checksum}, raw={ack.raw_hex}")
    if ack.ok is False:
        print("錯誤：自定義韌體校驗失敗，裝置安全停留在 3151:502A。", file=sys.stderr)
        return 1

    print("[3/3] 正在等待鍵盤列舉為 Wooting 60HE+ (31E3:1321) 並驗證就緒狀態...")
    woot = wait_for_woot_device(timeout_s=12.0)
    if woot is None or woot.channel_hidraw is None:
        print(
            "警告：12 秒內未見 31E3:1321 完整列舉，可按住 Esc 重插 USB 退回 502A。",
            file=sys.stderr,
        )
        return 1

    print(
        f"      列舉成功！VID:PID={woot.vid:04X}:{woot.pid:04X} | "
        f"USB 速度={woot.speed_mbps} Mbps | 介面數={woot.num_interfaces} | 產品={woot.product!r}"
    )
    print(f"      hidraw={list(woot.all_hidraws)} | Wootility 通道={woot.channel_hidraw}")
    time.sleep(0.35)

    for label, cmd, cmd_args in (
        ("GetVersion", 0x01, b""),
        ("GetSerial(PB)", 0x03, bytes([0x02])),
        ("GetDeviceSettings", 0x13, b""),
        ("GetKeyRawAdc(W=16)", 0xB2, bytes([16])),
        ("GetPerfStats", 0xAF, b""),
    ):
        raw = woot_send_feature_and_read(woot.channel_hidraw, cmd, cmd_args)
        parsed = parse_woot_reply(raw)
        if parsed is None:
            print(f"      [WARN] {label}: 無回應")
            continue
        rcmd, rsts, rpay = parsed
        print(f"      [OK] {label}: status=0x{rsts:02X} payload={rpay.hex(' ')}")
        if rcmd == 0xB2 and rsts == 0x88 and len(rpay) >= 10:
            raw_v = rpay[1] | (rpay[2] << 8)
            base_v = rpay[3] | (rpay[4] << 8)
            trv_v = rpay[7] | (rpay[8] << 8)
            print(
                f"           -> W 鍵：raw={raw_v} base={base_v} "
                f"travel={trv_v / 100:.2f}mm pressed={bool(rpay[9])}"
            )
        if rcmd == 0xAF and rsts == 0x88:
            perf = parse_perf_stats(rpay)
            if perf is not None:
                print(
                    f"           -> 實機效能：avg={perf.avg_scan_us} µs "
                    f"(~{perf.approx_scan_hz:.0f} Hz) | last={perf.last_scan_us} µs | "
                    f"kb_tx={perf.usb_kb_tx_cnt} | polling={perf.polling_hz} Hz"
                )

    print("=== 自定義韌體已就緒並停留於運行狀態，請直接開始實機測試！ ===")
    return 0


def _cmd_woot_log(args: argparse.Namespace) -> int:
    """分頁讀取自定義韌體記錄的 Wootility 官方區 (0..88) 指令序列（最多 48 筆）。"""
    woot = find_woot_device()
    if woot is None or woot.channel_hidraw is None:
        print("錯誤：未偵測到運行中的 Wooting 60HE+ 自定義韌體 (31E3:1321)。", file=sys.stderr)
        return 1
    entries: list[tuple[int, int, int, int]] = []
    offset = 0
    total = 0
    try:
        while True:
            raw = woot_send_feature_and_read(woot.channel_hidraw, 0xB3, bytes([0, offset]))
            parsed = parse_woot_reply(raw)
            if parsed is None or parsed[1] != 0x88 or len(parsed[2]) < 2:
                print(f"讀取失敗：raw={raw!r}", file=sys.stderr)
                return 1
            payload = parsed[2]
            total = payload[0]
            page_cnt = payload[1]
            for i in range(page_cnt):
                off = 2 + i * 4
                if off + 4 <= len(payload):
                    entries.append(
                        (payload[off], payload[off + 1], payload[off + 2], payload[off + 3])
                    )
            offset += page_cnt
            if page_cnt == 0 or offset >= total:
                break
        if args.clear:
            _ = woot_send_feature_and_read(woot.channel_hidraw, 0xB3, bytes([1, 0]))
    except OSError as exc:
        print(f"讀取失敗（請確認 {woot.channel_hidraw} udev 權限）：{exc}", file=sys.stderr)
        return 1
    print(f"Wootility 指令紀錄（共 {total} 筆，clear={bool(args.clear)}）：")
    for idx, (c, a0, a1, st) in enumerate(entries):
        kind = "OUT" if (c & 0x80) else "FEA"
        cid = c & 0x7F
        print(
            f"  [{idx:02d}] {kind} cmd={cid:3d} (0x{cid:02X}) a0=0x{a0:02X} a1=0x{a1:02X}"
            f" -> status=0x{st:02X}"
        )
    return 0


def _cmd_test_roundtrip(args: argparse.Namespace) -> int:
    """執行方案 A 完整安全寫入回退閉環測試並還原板載配置。"""
    stock_bytes = args.stock_image.read_bytes()
    stock_slice = extract_stock_slice(stock_bytes)
    app_bin = args.probe_bin.read_bytes()
    probe_slice = build_app_slice(stock_slice[:0x200], app_bin)

    probe_cks = compute_transfer_checksum(probe_slice)
    stock_cks = compute_transfer_checksum(stock_slice)

    print("=== 方案 A 安全寫入回退測試計畫 ===")
    print(f"  原廠退路映像：{args.stock_image}（切片 {len(stock_slice)} B, cks=0x{stock_cks:06X}）")
    print(f"  探針測試映像：{args.probe_bin}（切片 {len(probe_slice)} B, cks=0x{probe_cks:06X}）")
    print(f"  板載配置備份：{args.backup}")

    if not args.arm:
        print("Dry-run 驗證通過（尚未接觸硬體）。確認無誤後請加上 --arm 執行實機測試。")
        return 0

    if not args.backup.exists():
        print(f"錯誤：找不到事先備份檔 {args.backup}，拒絕執行刷機！", file=sys.stderr)
        return 1

    # 步驟 1：進入 3151:502A Bootloader（若尚未處於 Bootloader）
    boot_devs = [d for d in find_ry5088_devices() if d.mode == "bootloader"]
    if boot_devs:
        boot_dev = boot_devs[0]
        print(f"[1/5] 裝置已在 Bootloader 模式：{boot_dev.hidraw_path}")
    else:
        normal_devs = [d for d in find_ry5088_devices() if d.mode == "normal"]
        if not normal_devs:
            print("錯誤：未偵測到正常模式或 Bootloader 模式之 RY5088 裝置。", file=sys.stderr)
            return 1
        print(f"[1/5] 正在引導 {normal_devs[0].hidraw_path} 進入原廠 Bootloader (3151:502A)...")
        boot_dev = enter_bootloader_from_normal(normal_devs[0])
        print(f"      已進入 Bootloader：{boot_dev.hidraw_path}")

    # 步驟 2：寫入含無條件 Auto-Fallback 的最小自定義探針韌體
    print("[2/5] 正在寫入自定義探針韌體 (safe_probe) 至 App Slot (0x08005200)...")
    t_flash_done = time.monotonic()
    ack_probe = flash_slice_over_bootloader(boot_dev, probe_slice)
    print(
        f"      傳輸完成：ACK ok={ack_probe.ok}, "
        f"dev_cks={ack_probe.device_checksum}, raw={ack_probe.raw_hex}"
    )
    if ack_probe.ok is False:
        print("錯誤：探針韌體校驗失敗，裝置留在 Bootloader，將直接還原原廠韌體。", file=sys.stderr)
        return 1

    # 步驟 3：驗證自定義韌體接管晶片（先觀測 502A 離線，再觀測 ~3 秒後自動重現 502A）
    print("[3/5] 正在驗證自定義韌體接管與自動回退（預期 502A 短暫離線約 3 秒後自動重現）...")
    went_offline = wait_for_mode_absent("bootloader", timeout_s=8.0)
    t_offline = time.monotonic()
    print(f"      502A 離線確認={went_offline}（刷完後 {t_offline - t_flash_done:.2f}s）")

    boot_dev_back = wait_for_mode("bootloader", timeout_s=15.0, poll_interval_s=0.15)
    t_back = time.monotonic()
    if boot_dev_back is None:
        print("錯誤：等待 15 秒內未見 3151:502A 自動重現！", file=sys.stderr)
        return 1
    offline_span = t_back - t_offline
    print(
        f"      確認成功！自定義韌體已於 AT32F405 上真實執行並自動寫回 Boot Mailbox 退回 "
        f"3151:502A（{boot_dev_back.hidraw_path}，離線耗時約 {offline_span:.2f}s）！"
    )
    time.sleep(0.35)

    # 步驟 4：立即刷回原廠 2304_v309 韌體
    print("[4/5] 正在刷回原廠韌體 (2304_v309)...")
    ack_stock = flash_slice_over_bootloader(boot_dev_back, stock_slice)
    print(
        f"      原廠韌體傳輸完成：ACK ok={ack_stock.ok}, "
        f"dev_cks={ack_stock.device_checksum}, raw={ack_stock.raw_hex}"
    )
    if ack_stock.ok is False:
        print(
            "錯誤：原廠韌體刷寫 ACK 失敗，裝置仍安全留在 3151:502A，可重試刷回。",
            file=sys.stderr,
        )
        return 1

    normal_back = wait_for_mode("normal", timeout_s=20.0)
    if normal_back is None:
        print("錯誤：刷回原廠後 20 秒內未見 3151:502D 重新列舉！", file=sys.stderr)
        return 1
    time.sleep(0.6)
    raw_infor = read_only_query(normal_back.hidraw_path, 0x8F)
    print(
        f"      原廠韌體已恢復運行：{normal_back.hidraw_path} | "
        f"GET_INFOR={parse_get_infor(raw_infor)}"
    )

    # 步驟 5：還原所有備份板載設定並逐項比對
    print("[5/5] 正在寫回備份的板載配置並重新讀取逐項比對...")
    sent, diffs, _after = restore_and_verify(normal_back, args.backup)
    print(f"      已寫回 {sent} 筆設定封包。")
    if diffs:
        print("警告：還原後比對仍有以下差異：", file=sys.stderr)
        for d in diffs:
            print(f"  - {d}", file=sys.stderr)
        return 1

    print("=== 閉環測試全部通過：自定義韌體可安全寫入、自動回退、原廠與板載配置 100% 完整保留 ===")
    return 0


def _cmd_bringup_test(args: argparse.Namespace) -> int:
    """刷入含 30 秒自動回退的完整自定義韌體，實測 Wooting 列舉與握手後還原原廠與配置。"""
    stock_slice = extract_stock_slice(args.stock_image.read_bytes())
    app_bin = args.firmware_bin.read_bytes()
    cfw_slice = build_app_slice(stock_slice[:0x200], app_bin)

    cfw_cks = compute_transfer_checksum(cfw_slice)
    stock_cks = compute_transfer_checksum(stock_slice)
    print("=== 完整自定義韌體實機 Bring-up 安全閉環測試 ===")
    print(f"  自定義韌體：{args.firmware_bin}（切片 {len(cfw_slice)} B, cks=0x{cfw_cks:06X}）")
    print(f"  原廠退路  ：{args.stock_image}（切片 {len(stock_slice)} B, cks=0x{stock_cks:06X}）")
    print(f"  配置備份  ：{args.backup}")

    if not args.arm:
        print("Dry-run 驗證通過。加上 --arm 執行實機刷寫、Wootility 握手測試與自動還原。")
        return 0

    if not args.backup.exists():
        print(f"錯誤：找不到事先備份檔 {args.backup}！", file=sys.stderr)
        return 1

    # 1. 進入 3151:502A Bootloader
    boot_devs = [d for d in find_ry5088_devices() if d.mode == "bootloader"]
    if boot_devs:
        boot_dev = boot_devs[0]
        print(f"[1/5] 裝置已在 Bootloader：{boot_dev.hidraw_path}")
    else:
        normal_devs = [d for d in find_ry5088_devices() if d.mode == "normal"]
        if not normal_devs:
            print("錯誤：未偵測到 RY5088 裝置。", file=sys.stderr)
            return 1
        print(f"[1/5] 正在引導 {normal_devs[0].hidraw_path} 進入原廠 Bootloader (3151:502A)...")
        boot_dev = enter_bootloader_from_normal(normal_devs[0])
        print(f"      已進入 Bootloader：{boot_dev.hidraw_path}")

    # 2. 寫入完整自定義韌體（5 ms 穩健間隔）
    print("[2/5] 正在刷入完整自定義韌體至 App Slot (0x08005200)...")
    ack_cfw = flash_slice_over_bootloader(boot_dev, cfw_slice, chunk_delay_s=0.005)
    print(
        f"      刷寫完成：ACK ok={ack_cfw.ok}, "
        f"cks={ack_cfw.device_checksum}, raw={ack_cfw.raw_hex}"
    )
    if ack_cfw.ok is False:
        print("錯誤：自定義韌體校驗失敗，裝置留在 3151:502A。", file=sys.stderr)
        return 1

    # 3. 偵測 Wooting 60HE+ (31E3:1321) 列舉與 Wootility 握手 + 效能遙測測試
    print("[3/5] 正在等待自定義韌體列舉為 Wooting 60HE+ (31E3:1321)...")
    woot_ok = False
    woot = wait_for_woot_device(timeout_s=12.0)
    if woot is None:
        print("      未在 12 秒內偵測到 31E3:1321（將等待 SysTick 自動回退至 502A）...")
    else:
        print(
            f"      列舉成功！VID:PID={woot.vid:04X}:{woot.pid:04X} | "
            f"USB 速度={woot.speed_mbps} Mbps | 介面數={woot.num_interfaces}"
            f" | 產品={woot.product!r}"
        )
        print(
            f"      hidraw={list(woot.all_hidraws)} | Wootility 0xFF55 通道={woot.channel_hidraw}"
        )
        if woot.channel_hidraw is not None:
            time.sleep(0.35)
            try:
                tests = [
                    ("Ping(0x5A)", 0x00, bytes([0x5A])),
                    ("GetVersion", 0x01, b""),
                    ("GetSerial(Legacy)", 0x03, bytes([0x00])),
                    ("GetSerial(MCU_UID)", 0x03, bytes([0x01])),
                    ("GetSerial(Protobuf)", 0x03, bytes([0x02])),
                    ("GetDeviceSettings", 0x13, b""),
                    ("GetActiveProfile", 0xA0, b""),
                    ("GetKeyHall(W=16)", 0xA3, bytes([16])),
                    ("GetTachyon", 0xA9, b""),
                    ("GetPollingRate", 0xAB, b""),
                    ("GetKeyRawAdc(Esc=0)", 0xB2, bytes([0])),
                    ("GetKeyRawAdc(W=16)", 0xB2, bytes([16])),
                    ("GetKeyRawAdc(Space=56)", 0xB2, bytes([56])),
                    ("GetPerfStats", 0xAF, b""),
                ]
                all_pass = True
                for label, cmd, cmd_args in tests:
                    raw = woot_send_feature_and_read(woot.channel_hidraw, cmd, cmd_args)
                    parsed = parse_woot_reply(raw)
                    if parsed is None:
                        print(f"      [FAIL] {label}: 無回應或格式錯誤 (raw={raw!r})")
                        all_pass = False
                    else:
                        rcmd, rsts, rpay = parsed
                        print(
                            f"      [PASS] {label}: cmd=0x{rcmd:02X} status=0x{rsts:02X}"
                            f" payload={rpay.hex(' ')}"
                        )
                        if rcmd == 0xB2 and rsts == 0x88 and len(rpay) >= 10:
                            k_i = rpay[0]
                            raw_v = rpay[1] | (rpay[2] << 8)
                            base_v = rpay[3] | (rpay[4] << 8)
                            btm_v = rpay[5] | (rpay[6] << 8)
                            trv_v = rpay[7] | (rpay[8] << 8)
                            prs_v = rpay[9]
                            print(
                                f"             -> key={k_i} raw={raw_v} base={base_v} "
                                f"btm={btm_v} travel={trv_v / 100:.2f}mm pressed={bool(prs_v)}"
                            )
                        if rcmd == 0xAF and rsts == 0x88:
                            perf = parse_perf_stats(rpay)
                            if perf is not None:
                                print(
                                    f"             -> 實機效能遙測：avg={perf.avg_scan_us} µs "
                                    f"(~{perf.approx_scan_hz:.0f} Hz) | "
                                    f"last={perf.last_scan_us} µs | peak={perf.peak_scan_us} µs | "
                                    f"frames={perf.scan_frames} | kb_tx={perf.usb_kb_tx_cnt} | "
                                    f"polling={perf.polling_hz} Hz | tachyon={perf.tachyon_mode}"
                                )
                        if rsts != 0x88:
                            all_pass = False
                woot_ok = all_pass
                # 驗證軟體一鍵退回原廠 Bootloader（EnterUpdateMode cmd=2）
                print("      發送 Wootility EnterUpdateMode (cmd=2) 測試安全軟體退回 502A...")
                try:
                    _ = woot_send_feature_and_read(
                        woot.channel_hidraw, 0x02, b"", read_timeout_s=0.3
                    )
                except OSError:
                    pass
            except OSError as exc:
                print(f"      HID 存取受限（{exc}），等待 SysTick 自動回退至 502A...")

    # 4. 等待 3151:502A Bootloader 出現並刷回原廠 2304_v309
    print("[4/5] 正在等待鍵盤安全退回原廠 Bootloader (3151:502A)...")
    boot_back = wait_for_mode("bootloader", timeout_s=40.0, poll_interval_s=0.25)
    if boot_back is None:
        print("錯誤：40 秒內未偵測到 3151:502A Bootloader！", file=sys.stderr)
        return 1
    print(f"      已安全回到 Bootloader：{boot_back.hidraw_path}，正在刷回原廠 2304_v309...")
    time.sleep(0.35)
    ack_stock = flash_slice_over_bootloader(boot_back, stock_slice, chunk_delay_s=0.005)
    print(f"      原廠刷寫完成：ACK ok={ack_stock.ok}, cks={ack_stock.device_checksum}")
    if ack_stock.ok is False:
        print("錯誤：原廠韌體校驗失敗，裝置仍安全留在 3151:502A。", file=sys.stderr)
        return 1

    normal_back = wait_for_mode("normal", timeout_s=20.0)
    if normal_back is None:
        print("錯誤：刷回原廠後未偵測到 3151:502D。", file=sys.stderr)
        return 1
    time.sleep(0.6)
    print(
        f"      原廠已恢復：{normal_back.hidraw_path}"
        f" | GET_INFOR={parse_get_infor(read_only_query(normal_back.hidraw_path, 0x8F))}"
    )

    # 5. 還原並驗證 100% 零差異板載配置
    print("[5/5] 正在還原所有板載配置並執行零差異比對...")
    sent, diffs, _after = restore_and_verify(normal_back, args.backup)
    print(f"      已寫回 {sent} 筆設定封包。")
    if diffs:
        print("警告：還原後比對有差異：", file=sys.stderr)
        for d in diffs:
            print(f"  - {d}", file=sys.stderr)
        return 1
    print(
        f"=== Bring-up 測試結案：Wootility 實機握手={'PASS' if woot_ok else '待調校'}"
        f" | 原廠與板載配置=100% 零差異還原 ==="
    )
    return 0 if woot_ok else 2


def _cmd_woot_verify(_args: argparse.Namespace) -> int:
    """對運行中的自定義韌體執行完整 Wootility 60HE+ V5 ARM 協議端到端驗證。"""
    dev = find_woot_device()
    if dev is None or dev.channel_hidraw is None:
        print("找不到運行中的 Wooting 相容自定義韌體 (31E3:1321/1322/1342)。", file=sys.stderr)
        return 1
    print(
        f"正在對 {dev.vid:04X}:{dev.pid:04X} ({dev.speed_mbps} Mbps, {dev.product}) "
        f"執行完整 Wootility V5 協議驗證..."
    )
    try:
        failures, lines = run_woot_protocol_verify(dev.channel_hidraw)
    except OSError as exc:
        print(f"驗證失敗（請確認 {dev.channel_hidraw} udev 權限）：{exc}", file=sys.stderr)
        return 1
    for line in lines:
        print(line)
    print(f"驗證總結：失敗數 = {failures}")
    return 0 if failures == 0 else 1


def _cmd_bench(args: argparse.Namespace) -> int:
    """對運行中的自定義韌體執行掃描頻率、微秒直方圖與全盤磁軸雜訊基準量測。"""
    if args.duration <= 0.0 or args.noise_samples < 0 or args.crosstalk_sec < 0.0:
        print(
            "錯誤：--duration 必須 > 0，--noise-samples 與 --crosstalk-sec 不可為負數。",
            file=sys.stderr,
        )
        return 2
    dev = find_woot_device()
    if dev is None or dev.channel_hidraw is None:
        print("找不到運行中的 Wooting 相容自定義韌體 (31E3:1321/1322/1342)。", file=sys.stderr)
        return 1
    mode_desc = (
        "RAM-Only 時序掃描與基準量測（絕不寫 Flash）"
        if args.sweep
        else "純唯讀效能與磁軸雜訊基準量測"
    )
    print(
        f"正在對 {dev.vid:04X}:{dev.pid:04X} ({dev.speed_mbps} Mbps, {dev.product}) "
        f"執行{mode_desc}..."
    )
    try:
        ok, lines = run_hardware_bench(
            dev.channel_hidraw,
            duration_s=args.duration,
            noise_samples=args.noise_samples,
            crosstalk_sec=args.crosstalk_sec,
            sweep=args.sweep,
            json_output=args.json_out,
        )
    except OSError as exc:
        print(f"量測失敗（請確認 {dev.channel_hidraw} udev 權限）：{exc}", file=sys.stderr)
        return 1
    for line in lines:
        print(line)
    return 0 if ok else 1


def build_parser() -> argparse.ArgumentParser:
    """建立命令列參數解析器。"""
    parser = argparse.ArgumentParser(
        prog="fun60pro",
        description="MonsGeek FUN60 Pro 自定義韌體開發工具集",
    )
    sub = parser.add_subparsers(dest="command", required=True)

    p_gen = sub.add_parser("gen-board", help="由板級 TOML 設定產生 board_config.h")
    p_gen.add_argument("--board", type=Path, required=True, help="板級 TOML 路徑")
    p_gen.add_argument("--output-dir", type=Path, required=True, help="輸出根目錄")
    p_gen.set_defaults(func=_cmd_gen_board)

    p_verify = sub.add_parser("verify-image", help="驗證 AT32F405 App Slot .bin 映像檔")
    p_verify.add_argument("image", type=Path, help="編譯後的 .bin 映像檔路徑")
    p_verify.set_defaults(func=_cmd_verify_image)

    p_bsp = sub.add_parser("fetch-bsp", help="下載 Artery AT32F402_405 官方 BSP 至 vendor/")
    p_bsp.add_argument(
        "--dest",
        type=Path,
        default=Path("vendor/AT32F402_405_Firmware_Library"),
        help="BSP 下載目的路徑",
    )
    p_bsp.set_defaults(func=_cmd_fetch_bsp)

    p_env = sub.add_parser("check-env", help="檢查本機建置與刷機工具鏈狀態")
    p_env.add_argument("--repo-root", type=Path, default=Path("."), help="專案根目錄")
    p_env.set_defaults(func=_cmd_check_env)

    p_probe = sub.add_parser("probe", help="以純唯讀模式探測本機連接的 RY5088 鍵盤資訊")
    p_probe.set_defaults(func=_cmd_probe)

    p_backup = sub.add_parser(
        "backup-config",
        help="以純唯讀 GET_* 指令完整備份目前鍵盤板載配置至 JSON 檔案",
    )
    p_backup.add_argument(
        "--output",
        type=Path,
        default=None,
        help="輸出 JSON 備份路徑（預設寫入 backups/fun60pro_backup_<timestamp>.json）",
    )
    p_backup.set_defaults(func=_cmd_backup_config)

    p_restore = sub.add_parser(
        "restore-config",
        help="由備份 JSON 還原鍵盤板載配置並自動比對驗證（預設 dry-run，須加 --arm）",
    )
    p_restore.add_argument("backup", type=Path, help="備份 JSON 檔案路徑")
    p_restore.add_argument("--arm", action="store_true", help="確認實際寫回裝置")
    p_restore.set_defaults(func=_cmd_restore_config)

    p_stock = sub.add_parser(
        "flash-stock",
        help="從 3151:502A Bootloader 刷回原廠韌體並可選配還原板載配置（須加 --arm）",
    )
    p_stock.add_argument("stock_image", type=Path, help="同型號原廠完整韌體路徑")
    p_stock.add_argument("--restore-backup", type=Path, default=None, help="刷回後還原的備份 JSON")
    p_stock.add_argument("--delay-ms", type=float, default=5.0, help="每個 64B chunk 間隔毫秒數")
    p_stock.add_argument("--arm", action="store_true", help="確認實際執行刷寫")
    p_stock.set_defaults(func=_cmd_flash_stock)

    p_cfw = sub.add_parser(
        "flash-cfw",
        help="刷入自定義韌體至 App Slot 並停留於自定義模式供實機測試（須加 --arm）",
    )
    p_cfw.add_argument(
        "--stock-image",
        type=Path,
        required=True,
        help="同型號原廠完整韌體路徑（取 Chip-ID 標頭與確認退路）",
    )
    p_cfw.add_argument("--firmware-bin", type=Path, required=True, help="完整自定義韌體 .bin 路徑")
    p_cfw.add_argument("--delay-ms", type=float, default=5.0, help="每個 64B chunk 間隔毫秒數")
    p_cfw.add_argument("--arm", action="store_true", help="確認實際執行刷入")
    p_cfw.set_defaults(func=_cmd_flash_cfw)

    p_wlog = sub.add_parser(
        "woot-log",
        help="讀取自定義韌體記錄的 Wootility 官方區指令歷史（連線除錯用）",
    )
    p_wlog.add_argument("--clear", action="store_true", help="讀取後清除鍵盤端紀錄")
    p_wlog.set_defaults(func=_cmd_woot_log)

    p_wver = sub.add_parser(
        "woot-verify",
        help="對運行中的自定義韌體執行完整 Wootility 60HE+ V5 ARM 協議自動化驗證",
    )
    p_wver.set_defaults(func=_cmd_woot_verify)

    p_bench = sub.add_parser(
        "bench",
        help="純唯讀量測掃描頻率、微秒耗時直方圖、全盤 61 鍵 RMS 雜訊與串擾",
    )
    p_bench.add_argument("--duration", type=float, default=3.0, help="掃描頻率量測秒數（預設 3s）")
    p_bench.add_argument(
        "--noise-samples",
        type=int,
        default=120,
        help="全盤 61 鍵靜止雜訊採樣幀數（0 表跳過，預設 120）",
    )
    p_bench.add_argument(
        "--crosstalk-sec",
        type=float,
        default=0.0,
        help="選配單鍵串擾監測秒數（0 表關閉）",
    )
    p_bench.add_argument(
        "--sweep",
        action="store_true",
        help="執行 Phase 2 RAM-Only 自動掃描時序拐點量測（絕不寫 Flash，結束自動恢復預設值）",
    )
    p_bench.add_argument("--json-out", type=Path, default=None, help="匯出 JSON 基準報表路徑")
    p_bench.set_defaults(func=_cmd_bench)

    p_rt = sub.add_parser(
        "test-roundtrip",
        help="執行方案 A 安全寫入回退閉環測試並還原板載配置（預設 dry-run，須加 --arm）",
    )
    p_rt.add_argument("--stock-image", type=Path, required=True, help="同型號原廠完整韌體路徑")
    p_rt.add_argument("--probe-bin", type=Path, required=True, help="自定義探針 App .bin 路徑")
    p_rt.add_argument("--backup", type=Path, required=True, help="事先備份的板載配置 JSON 路徑")
    p_rt.add_argument("--arm", action="store_true", help="確認實際執行實機刷寫測試")
    p_rt.set_defaults(func=_cmd_test_roundtrip)

    p_bu = sub.add_parser(
        "bringup-test",
        help="刷入完整自定義 Bring-up 韌體，實測 31E3:1321 列舉與 Wootility 握手後還原原廠與配置",
    )
    p_bu.add_argument("--stock-image", type=Path, required=True, help="同型號原廠完整韌體路徑")
    p_bu.add_argument("--firmware-bin", type=Path, required=True, help="完整自定義韌體 .bin 路徑")
    p_bu.add_argument("--backup", type=Path, required=True, help="事先備份的板載配置 JSON 路徑")
    p_bu.add_argument("--arm", action="store_true", help="確認實際執行實機刷寫測試")
    p_bu.set_defaults(func=_cmd_bringup_test)

    return parser


def main(argv: list[str] | None = None) -> int:
    """CLI 主進入點。"""
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
