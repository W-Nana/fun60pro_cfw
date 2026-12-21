"""fun60pro_cfw 統一開發命令列介面。"""

from __future__ import annotations

import argparse
import shutil
import subprocess
import sys
from datetime import UTC, datetime
from pathlib import Path

from .backup import backup_device_to_file, format_backup_summary
from .gen_board import generate_board_files
from .image_check import verify_firmware_image
from .probe import find_ry5088_devices, parse_get_infor, read_only_query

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
        ("arm-none-eabi-gcc", "ARM Cortex-M4F 交叉編譯器（韌體建置必備）", False),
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

    return parser


def main(argv: list[str] | None = None) -> int:
    """CLI 主進入點。"""
    parser = build_parser()
    args = parser.parse_args(argv)
    return int(args.func(args))


if __name__ == "__main__":
    raise SystemExit(main())
