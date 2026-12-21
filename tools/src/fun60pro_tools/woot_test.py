"""Wooting 60HE (v2) (31E3:1340..1342) / Wootility 實機列舉偵測、協定握手與效能遙測工具。"""

from __future__ import annotations

import fcntl
import os
import select
import struct
import time
from dataclasses import dataclass
from pathlib import Path

from .probe import _hidiocsfeature

WOOT_VID = 0x31E3
WOOT_PID = 0x1321  # 預設目標：Wooting 60HE+ (Classic HID Gamepad，官方 requiresVerification=false)
WOOT_SUPPORTED_PIDS = (0x1321, 0x1322, 0x1320, 0x1342, 0x1340, 0x1341)
WOOT_MAGIC = bytes([0xD1, 0xDA])
WOOT_CHANNEL_PREFIX = bytes.fromhex("0655ff0901")


@dataclass(frozen=True)
class WootDeviceInfo:
    """已偵測到的 Wooting 60HE (v2) 實機列舉資訊。"""

    usb_path: Path | None
    vid: int
    pid: int
    speed_mbps: str
    product: str
    num_interfaces: str
    channel_hidraw: Path | None
    all_hidraws: tuple[Path, ...]


@dataclass(frozen=True)
class WootPerfStats:
    """實機 DWT 掃描微秒耗時與 8 kHz 效能遙測資料。"""

    last_scan_us: int
    peak_scan_us: int
    avg_scan_us: int
    scan_frames: int
    usb_kb_tx_cnt: int
    polling_hz: int
    tachyon_mode: bool

    @property
    def approx_scan_hz(self) -> float:
        """依平均單幀掃描微秒數估算等效掃描率（Hz）。"""
        return (1_000_000.0 / self.avg_scan_us) if self.avg_scan_us > 0 else 0.0


def find_woot_device(
    sysfs_usb: Path = Path("/sys/bus/usb/devices"),
    sysfs_hidraw: Path = Path("/sys/class/hidraw"),
) -> WootDeviceInfo | None:
    """掃描 sysfs 找出 Wooting 60HE (v2) 裝置及其 Usage Page 0xFF55 設定通道 hidraw 節點。"""
    usb_path: Path | None = None
    matched_pid = WOOT_PID
    speed_mbps = "?"
    product = ""
    num_if = "?"

    supported_hex = {f"{p:04x}" for p in WOOT_SUPPORTED_PIDS}

    if sysfs_usb.exists():
        for dev in sorted(sysfs_usb.iterdir()):
            vid_f = dev / "idVendor"
            pid_f = dev / "idProduct"
            if not (vid_f.exists() and pid_f.exists()):
                continue
            vid = vid_f.read_text(encoding="utf-8", errors="ignore").strip().lower()
            pid = pid_f.read_text(encoding="utf-8", errors="ignore").strip().lower()
            if vid == f"{WOOT_VID:04x}" and pid in supported_hex:
                usb_path = dev
                matched_pid = int(pid, 16)
                if (dev / "speed").exists():
                    speed_mbps = (
                        (dev / "speed").read_text(encoding="utf-8", errors="ignore").strip()
                    )
                if (dev / "product").exists():
                    product = (dev / "product").read_text(encoding="utf-8", errors="ignore").strip()
                if (dev / "bNumInterfaces").exists():
                    num_if = (
                        (dev / "bNumInterfaces")
                        .read_text(encoding="utf-8", errors="ignore")
                        .strip()
                    )
                break

    all_hidraws: list[Path] = []
    channel_hidraw: Path | None = None
    if sysfs_hidraw.exists():
        for entry in sorted(sysfs_hidraw.glob("hidraw*")):
            uevent_p = entry / "device" / "uevent"
            desc_p = entry / "device" / "report_descriptor"
            if not uevent_p.exists():
                continue
            text = uevent_p.read_text(encoding="utf-8", errors="ignore").upper()
            if not any(f"0000{WOOT_VID:04X}:0000{p:04X}" in text for p in WOOT_SUPPORTED_PIDS):
                continue
            node = Path("/dev") / entry.name
            all_hidraws.append(node)
            if desc_p.exists():
                desc = desc_p.read_bytes()
                if desc.startswith(WOOT_CHANNEL_PREFIX):
                    channel_hidraw = node

    if usb_path is None and not all_hidraws:
        return None

    return WootDeviceInfo(
        usb_path=usb_path,
        vid=WOOT_VID,
        pid=matched_pid,
        speed_mbps=speed_mbps,
        product=product,
        num_interfaces=num_if,
        channel_hidraw=channel_hidraw,
        all_hidraws=tuple(all_hidraws),
    )


def wait_for_woot_device(timeout_s: float = 12.0) -> WootDeviceInfo | None:
    """等候 Wooting 60HE (v2) 裝置與其 0xFF55 通道列舉完成。"""
    deadline = time.monotonic() + timeout_s
    last_partial: WootDeviceInfo | None = None
    while time.monotonic() < deadline:
        info = find_woot_device()
        if info is not None:
            last_partial = info
            if info.channel_hidraw is not None:
                return info
        time.sleep(0.20)
    return last_partial


def woot_send_feature_and_read(
    channel_hidraw: Path,
    cmd: int,
    args: bytes = b"",
    *,
    read_timeout_s: float = 1.5,
) -> bytes | None:
    """透過 Feature Report ID 1 發送 0xD1 0xDA 指令，並自 EP IN 讀取回應報表。"""
    tx = bytearray(8)
    tx[0] = 0x01  # Feature Report ID 1
    tx[1] = 0xD1
    tx[2] = 0xDA
    tx[3] = cmd & 0xFF
    for i, b in enumerate(args[:4]):
        tx[4 + i] = b

    fd = os.open(str(channel_hidraw), os.O_RDWR | os.O_NONBLOCK)
    try:
        fcntl.ioctl(fd, _hidiocsfeature(len(tx)), tx)
        deadline = time.monotonic() + read_timeout_s
        while True:
            rem = deadline - time.monotonic()
            if rem <= 0.0:
                return None
            rlist, _, _ = select.select([fd], [], [], rem)
            if not rlist:
                return None
            raw = os.read(fd, 2048)
            # 略過鍵盤主動推送的非同步 Event 封包 (0xEE)，續讀真正的指令回應 (0xD1 0xDA)
            if len(raw) >= 2 and raw[1] == 0xEE:
                continue
            return raw
    finally:
        os.close(fd)


def woot_send_output_and_read(
    channel_hidraw: Path,
    report_id: int,
    out_cmd: int,
    body: bytes,
    *,
    read_timeout_s: float = 0.0,
) -> bytes | None:
    """透過 Output Report ID 1..6 發送 0xD1 0xDA 單向寫入指令（不回傳 Input 封包）。"""
    sizes = {1: 32, 2: 62, 3: 254, 4: 510, 5: 1022, 6: 2046}
    payload_sz = sizes[report_id]
    if len(body) > payload_sz - 3:
        raise ValueError(
            f"Output Report ID {report_id} payload 上限為 {payload_sz - 3} B，收到 {len(body)} B"
        )
    tx = bytearray(1 + payload_sz)
    tx[0] = report_id
    tx[1] = 0xD1
    tx[2] = 0xDA
    tx[3] = out_cmd & 0xFF
    tx[4 : 4 + len(body)] = body

    fd = os.open(str(channel_hidraw), os.O_RDWR | os.O_NONBLOCK)
    try:
        os.write(fd, bytes(tx))
        if read_timeout_s <= 0.0:
            return None
        rlist, _, _ = select.select([fd], [], [], read_timeout_s)
        if not rlist:
            return None
        return os.read(fd, 2048)
    finally:
        os.close(fd)


def parse_woot_reply(raw: bytes | None) -> tuple[int, int, bytes] | None:
    """解析 Wootility 回應 [report_id, 0xD1, 0xDA, cmd, status, len_lo, len_hi, payload...]。"""
    if raw is None or len(raw) < 7:
        return None
    if raw[1] != 0xD1 or raw[2] != 0xDA:
        return None
    cmd = raw[3]
    status = raw[4]
    length = raw[5] | (raw[6] << 8)
    payload = raw[7 : 7 + length]
    return cmd, status, payload


def parse_perf_stats(payload: bytes) -> WootPerfStats | None:
    """解析 GetPerfStats (0xAF) 23-byte 實機掃描延遲遙測封包。"""
    if len(payload) < 23:
        return None
    last_us, peak_us, avg_us, frames, kb_tx, poll_hz, tachyon = struct.unpack_from(
        "<IIIIIHB", payload, 0
    )
    return WootPerfStats(
        last_scan_us=last_us,
        peak_scan_us=peak_us,
        avg_scan_us=avg_us,
        scan_frames=frames,
        usb_kb_tx_cnt=kb_tx,
        polling_hz=poll_hz,
        tachyon_mode=bool(tachyon),
    )


def run_woot_protocol_verify(channel_hidraw: Path) -> tuple[int, list[str]]:
    """對實機執行完整 Wootility 60HE+ V5 ARM 初始化與無損讀寫回歸測試，回傳 (失敗數, 報告行)。"""
    cases: list[tuple[str, int, bytes, int | None]] = [
        ("ping", 0, b"\x5a", 1),
        ("getVersion", 1, b"", 3),
        ("getSerial(0 legacy)", 3, b"\x00", 11),
        ("getSerial(1 mcu)", 3, b"\x01", 12),
        ("getSerial(2 pb)", 3, b"\x02", 20),
        ("getSerial(3 flash)", 3, b"\x03", 10),
        ("getCurrentProfile", 11, b"", 2),
        ("getDeviceConfig", 19, b"", 7),
        ("getAnalogValues", 20, b"", 108),
        ("getRgbColorsP1(p0)", 35, b"\x00", None),
        ("getRgbColorsP2(p0)", 36, b"\x00", None),
        ("getKeyboardProfile(p0)", 39, b"\x00", None),
        ("getGamepadMapping(p0)", 40, b"\x00", None),
        ("getGamepadMapping(p1)", 40, b"\x01", None),
        ("getGamepadProfile(p0)", 41, b"\x00", None),
        ("getKeymapLayer(p0,L0)", 48, b"\x00\x00\x00", 108),
        ("getKeymapLayer(p0,L1)", 48, b"\x00\x00\x01", 108),
        ("getKeymapLayer(p0,L4)", 48, b"\x00\x00\x04", 0),
        ("getActuationProfile(p0)", 49, b"\x00", None),
        ("getRgbProfileCore(p0)", 50, b"\x00", None),
        ("getGlobalSettings", 51, b"", None),
        ("getAKCProfile(p0)", 52, b"\x00", None),
        ("getRapidTriggerProfile(p0)", 54, b"\x00", 0),
        ("getProfileMetadata(p0)", 55, b"\x00", None),
        ("getIsFlashChipConnected", 56, b"", 1),
        ("getRgbLayer(p0)", 57, b"\x00", None),
        ("getRGBBins", 59, b"", 0),
        ("getFullRapidTriggerProfile", 61, b"\x00", None),
        ("getProfileCount(Default)", 62, b"\x00", 1),
        ("getProfileCount(Linked)", 62, b"\x01", 1),
        ("getProfileSaveTracker(p0)", 72, b"\x00", 4),
        ("heartbeat", 73, b"", 8),
        ("getKeyboardColors(168B)", 74, b"", 168),
        ("eventSubscription(on)", 76, b"\x02\x01", 0),
        ("eventSubscription(off)", 76, b"\x02\x00", 0),
        ("getHs", 81, b"", 1),
        ("getSensorConfigProfile(cur)", 82, b"\x00", None),
        ("getDefaultSensorConfig", 82, b"\x01", 6),
        ("getSupportedSwitches(p0)", 83, b"\x00", 218),
        ("getSupportedSwitches(p2)", 83, b"\x24", 158),
        ("getLinkedProfileId", 85, b"", None),
        ("getLinkedAppCount(0,1)", 86, b"\x00\x01", 1),
        ("getLinkedAppProfiles(0,1,0)", 87, b"\x00\x01\x00", None),
    ]

    lines: list[str] = []
    failures = 0
    saved_kb_profile_p0: bytes | None = None
    saved_linked_id: bytes = b""
    for name, cmd, args, expected_len in cases:
        raw = woot_send_feature_and_read(channel_hidraw, cmd, args)
        parsed = parse_woot_reply(raw)
        if parsed is None:
            failures += 1
            lines.append(f"  [FAIL] {name:28s} (cmd={cmd:2d}): 無回應或標頭錯誤")
            continue
        rcmd, st, payload = parsed
        len_ok = expected_len is None or len(payload) == expected_len
        ok = rcmd == cmd and st == 0x88 and len_ok
        if name == "getProfileCount(Default)" and payload != b"\x04":
            ok = False
        if name == "getProfileCount(Linked)" and (len(payload) != 1 or payload[0] > 5):
            ok = False
        if name == "getIsFlashChipConnected" and payload != b"\x01":
            ok = False
        if name == "getProfileSaveTracker(p0)" and payload == b"\x00\x00\x00\x00":
            ok = False
        if name == "getGlobalSettings" and not (1 <= len(payload) <= 96):
            ok = False
        if name == "getSensorConfigProfile(cur)" and not (1 <= len(payload) <= 256):
            ok = False
        if name == "getLinkedProfileId":
            saved_linked_id = payload
            if len(payload) not in (0, 2):
                ok = False
        if name == "getKeyboardProfile(p0)":
            saved_kb_profile_p0 = payload
            if len(payload) < 4 or payload[0] != 0x0A or payload[1] != len(payload) - 2:
                # 外層必須是 profiles.KeyboardProfile { KBase base = 1; }
                ok = False
        if not ok:
            failures += 1
        tag = "PASS" if ok else "FAIL"
        lines.append(
            f"  [{tag}] {name:28s} (cmd={cmd:2d}): st=0x{st:02X} len={len(payload):3d} "
            f"hex={payload[:10].hex()}"
        )

    # 測試 setLinkedProfile (cmd=84) 無損往返（切至 Default 0 後清除並還原原狀態）
    rb_set_lp = parse_woot_reply(woot_send_feature_and_read(channel_hidraw, 84, b"\x00\x00"))
    rb_get_lp = parse_woot_reply(woot_send_feature_and_read(channel_hidraw, 85, b""))
    rb_clr_lp = parse_woot_reply(woot_send_feature_and_read(channel_hidraw, 84, b"\xff\xff"))
    rb_get_lp2 = parse_woot_reply(woot_send_feature_and_read(channel_hidraw, 85, b""))
    if len(saved_linked_id) == 2:
        woot_send_feature_and_read(channel_hidraw, 84, saved_linked_id)
    lp_ok = (
        rb_set_lp is not None
        and rb_set_lp[1] == 0x88
        and rb_get_lp is not None
        and rb_get_lp[2] == b"\x00\x00"
        and rb_clr_lp is not None
        and rb_clr_lp[1] == 0x88
        and rb_get_lp2 is not None
        and rb_get_lp2[2] == b""
    )
    if not lp_ok:
        failures += 1
    lines.append(f"  [{'PASS' if lp_ok else 'FAIL'}] {'setLinkedProfile roundtrip':28s} (cmd=84)")

    # 測試 Output Report 0x11 單向寫入（save_bit=0，不觸發落盤）並無損還原實機原本 Profile 0 設定
    # 0.40 mm = 16384 + 1638 = 18022 (varint: E6 8C 01)
    body_set = bytes([0x00, 0x06, 0x00, 0x0A, 0x04, 0x08, 0xE6, 0x8C, 0x01])
    woot_send_output_and_read(channel_hidraw, 1, 0x11, body_set)
    time.sleep(0.05)
    rb_set = parse_woot_reply(woot_send_feature_and_read(channel_hidraw, 39, b"\x00"))
    ok_set = (
        rb_set is not None
        and rb_set[0] == 39
        and rb_set[1] == 0x88
        and b"\xe6\x8c\x01" in rb_set[2]
    )
    if not ok_set:
        failures += 1
    lines.append(
        f"  [{'PASS' if ok_set else 'FAIL'}] {'OUT 0x11 set 0.40mm':28s}: "
        f"readback={rb_set[2][:8].hex() if rb_set else None}"
    )

    if saved_kb_profile_p0:
        rst_body = (
            bytes([0x00, len(saved_kb_profile_p0) & 0xFF, (len(saved_kb_profile_p0) >> 8) & 0xFF])
            + saved_kb_profile_p0
        )
        woot_send_output_and_read(channel_hidraw, 2 if len(rst_body) > 28 else 1, 0x11, rst_body)
        time.sleep(0.05)
        rb_rst = parse_woot_reply(woot_send_feature_and_read(channel_hidraw, 39, b"\x00"))
        ok_rst = rb_rst is not None and rb_rst[1] == 0x88 and rb_rst[2] == saved_kb_profile_p0
        if not ok_rst:
            failures += 1
        lines.append(
            f"  [{'PASS' if ok_rst else 'FAIL'}] {'OUT 0x11 restore original':28s}: "
            f"readback={rb_rst[2][:8].hex() if rb_rst else None}"
        )

    # 清空指令紀錄以便後續真實 Wootility 連線除錯
    woot_send_feature_and_read(channel_hidraw, 0xB3, b"\x01\x00")
    return failures, lines
