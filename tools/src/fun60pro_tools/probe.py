"""純唯讀 RY5088 / MonsGeek FUN60 Pro HID 裝置探測工具（僅支援 Linux hidraw）。"""

from __future__ import annotations

import fcntl
import os
import struct
import time
from dataclasses import dataclass
from pathlib import Path

RY_VID = 0x3151
RY_NORMAL_PIDS = (0x502D, 0x5030)
RY_BOOTLOADER_PID = 0x502A
VENDOR_DESCRIPTOR_PREFIX = bytes.fromhex("06ffff0902")
BOOT_DESCRIPTOR_PREFIX = bytes.fromhex("0601ff")


def _ioc(direction: int, ioc_type: int, nr: int, size: int) -> int:
    return (direction << 30) | (size << 16) | (ioc_type << 8) | nr


def _hidiocsfeature(length: int) -> int:
    return _ioc(3, ord("H"), 0x06, length)


def _hidiocgfeature(length: int) -> int:
    return _ioc(3, ord("H"), 0x07, length)


def build_vendor_cmd_bit7(opcode: int, args: bytes = b"") -> bytes:
    """組裝 64-byte RY5088 正常模式指令（Bit7 校驗和位於 byte 7）。"""
    payload = bytearray(64)
    payload[0] = opcode & 0xFF
    for idx, val in enumerate(args[:6]):
        payload[1 + idx] = val
    payload[7] = (0xFF - (sum(payload[:7]) & 0xFF)) & 0xFF
    return bytes(payload)


def build_vendor_cmd_bit8(opcode: int, args: bytes = b"") -> bytes:
    """組裝 64-byte RY5088 LED 指令（Bit8 校驗和位於 byte 8）。"""
    payload = bytearray(64)
    payload[0] = opcode & 0xFF
    for idx, val in enumerate(args[:7]):
        payload[1 + idx] = val
    payload[8] = (0xFF - (sum(payload[:8]) & 0xFF)) & 0xFF
    return bytes(payload)


def parse_get_infor(payload: bytes) -> tuple[int, str] | None:
    """解析 GET_INFOR (0x8F) 回應，回傳 (dev_id, version_str)。"""
    if len(payload) < 9 or payload[0] != 0x8F:
        return None
    dev_id = struct.unpack_from("<H", payload, 1)[0]
    ver_lo, ver_hi = payload[7], payload[8]
    version = f"v{ver_hi:x}{ver_lo:02x}"
    return dev_id, version


@dataclass(frozen=True)
class DetectedDevice:
    """已偵測到的 RY5088 HID 介面摘要。"""

    hidraw_path: Path
    vid: int
    pid: int
    mode: str  # "normal" | "bootloader"
    hid_name: str


def find_ry5088_devices(sysfs_root: Path = Path("/sys/class/hidraw")) -> list[DetectedDevice]:
    """掃描 Linux sysfs 找出處於正常模式或 Bootloader 模式的 RY5088 裝置。"""
    results: list[DetectedDevice] = []
    if not sysfs_root.exists():
        return results

    for entry in sorted(sysfs_root.glob("hidraw*")):
        uevent_path = entry / "device" / "uevent"
        desc_path = entry / "device" / "report_descriptor"
        if not uevent_path.exists() or not desc_path.exists():
            continue

        uevent: dict[str, str] = {}
        for line in uevent_path.read_text(encoding="utf-8", errors="ignore").splitlines():
            if "=" in line:
                k, v = line.split("=", 1)
                uevent[k] = v

        hid_id = uevent.get("HID_ID", "")
        parts = hid_id.split(":")
        if len(parts) != 3:
            continue
        try:
            vid = int(parts[1], 16)
            pid = int(parts[2], 16)
        except ValueError:
            continue

        if vid != RY_VID:
            continue

        desc = desc_path.read_bytes()
        hid_name = uevent.get("HID_NAME", "").strip()
        dev_node = Path("/dev") / entry.name

        if pid in RY_NORMAL_PIDS and desc.startswith(VENDOR_DESCRIPTOR_PREFIX):
            results.append(DetectedDevice(dev_node, vid, pid, "normal", hid_name))
        elif pid == RY_BOOTLOADER_PID and desc.startswith(BOOT_DESCRIPTOR_PREFIX):
            results.append(DetectedDevice(dev_node, vid, pid, "bootloader", hid_name))

    return results


def read_only_query(
    hidraw_path: Path,
    opcode: int,
    args: bytes = b"",
    *,
    checksum_bit8: bool = False,
    delay_s: float = 0.025,
) -> bytes:
    """透過 HIDIOCSFEATURE + HIDIOCGFEATURE 執行單次唯讀指令查詢。"""
    if (opcode & 0x80) == 0:
        raise ValueError(
            f"安全防護：read_only_query 僅允許 GET 唯讀指令（bit7=1），收到 0x{opcode:02X}"
        )

    if checksum_bit8:
        frame = build_vendor_cmd_bit8(opcode, args)
    else:
        frame = build_vendor_cmd_bit7(opcode, args)
    tx = bytearray(65)
    tx[0] = 0x00
    tx[1:] = frame

    fd = os.open(str(hidraw_path), os.O_RDWR)
    try:
        fcntl.ioctl(fd, _hidiocsfeature(len(tx)), tx)
        time.sleep(delay_s)
        rx = bytearray(65)
        rx[0] = 0x00
        fcntl.ioctl(fd, _hidiocgfeature(len(rx)), rx)
        return bytes(rx[1:])
    finally:
        os.close(fd)
