"""Wooting 60HE+ (31E3:1322) / Wootility 實機列舉偵測與協定握手驗證工具。"""

from __future__ import annotations

import fcntl
import os
import select
import time
from dataclasses import dataclass
from pathlib import Path

from .probe import _hidiocsfeature

WOOT_VID = 0x31E3
WOOT_PID = 0x1322
WOOT_MAGIC = bytes([0xD1, 0xDA])
WOOT_CHANNEL_PREFIX = bytes.fromhex("0655ff0901")


@dataclass(frozen=True)
class WootDeviceInfo:
    """已偵測到的 Wooting 60HE+ (31E3:1322) 實機列舉資訊。"""

    usb_path: Path | None
    speed_mbps: str
    product: str
    num_interfaces: str
    channel_hidraw: Path | None
    all_hidraws: tuple[Path, ...]


def find_woot_device(
    sysfs_usb: Path = Path("/sys/bus/usb/devices"),
    sysfs_hidraw: Path = Path("/sys/class/hidraw"),
) -> WootDeviceInfo | None:
    """掃描 sysfs 找出 31E3:1322 裝置及其 Usage Page 0xFF55 設定通道 hidraw 節點。"""
    usb_path: Path | None = None
    speed_mbps = "?"
    product = ""
    num_if = "?"

    if sysfs_usb.exists():
        for dev in sorted(sysfs_usb.iterdir()):
            vid_f = dev / "idVendor"
            pid_f = dev / "idProduct"
            if not (vid_f.exists() and pid_f.exists()):
                continue
            vid = vid_f.read_text(encoding="utf-8", errors="ignore").strip().lower()
            pid = pid_f.read_text(encoding="utf-8", errors="ignore").strip().lower()
            if vid == f"{WOOT_VID:04x}" and pid == f"{WOOT_PID:04x}":
                usb_path = dev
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
            text = uevent_p.read_text(encoding="utf-8", errors="ignore")
            if f"0000{WOOT_VID:04X}:0000{WOOT_PID:04X}" not in text.upper():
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
        speed_mbps=speed_mbps,
        product=product,
        num_interfaces=num_if,
        channel_hidraw=channel_hidraw,
        all_hidraws=tuple(all_hidraws),
    )


def wait_for_woot_device(timeout_s: float = 12.0) -> WootDeviceInfo | None:
    """等候 31E3:1322 裝置與其 0xFF55 通道列舉完成。"""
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
        rlist, _, _ = select.select([fd], [], [], read_timeout_s)
        if not rlist:
            return None
        return os.read(fd, 64)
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
