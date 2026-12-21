"""RY5088 / AT32F405 HID-DFU 安全刷寫工具。

本模組嚴格遵守 AGENTS.md 硬體安全約束：
  - 僅允許寫入帶合法 `AT32F405 8KMKB` Chip-ID 標頭與合法 App 向量表之 0x5000 切片
  - 嚴禁覆寫原廠 Bootloader (0x08000000..0x08004FFF)
  - 支援 3151:502D / 3151:5030 正常模式與 3151:502A Bootloader 模式
"""

from __future__ import annotations

import fcntl
import os
import struct
import time
from dataclasses import dataclass

from .image_check import APP_MAX_SIZE, APP_ORIGIN, SRAM_END, SRAM_START
from .probe import (
    DetectedDevice,
    _hidiocgfeature,
    _hidiocsfeature,
    build_vendor_cmd_bit7,
    find_ry5088_devices,
)

REPORT_LEN = 64
CHIP_ID_MAGIC = b"AT32F405 8KMKB"
CHIP_ID_HEADER_SIZE = 0x200
SLICE_OFFSET = 0x5000
APP_REGION_MAX = 0x00028000 - 0x00005000  # 140 KB (70 * 2 KB pages)


def validate_slice_bytes(slice_data: bytes) -> None:
    """驗證欲傳送至 0x08005000 的切片是否具備合法 Chip-ID、大小與 App 向量表。"""
    if len(slice_data) < CHIP_ID_HEADER_SIZE + 16:
        raise ValueError(f"切片過小（{len(slice_data)} bytes），無法包含 Chip-ID 與向量表。")
    if len(slice_data) > APP_REGION_MAX:
        raise ValueError(
            f"切片大小（{len(slice_data)} bytes）超過 Bootloader 上限（{APP_REGION_MAX} B）。"
        )
    if not slice_data.startswith(CHIP_ID_MAGIC):
        raise ValueError(
            f"Chip-ID 標頭驗證失敗：預期開頭為 {CHIP_ID_MAGIC!r}，實際為 {slice_data[:16]!r}。"
        )

    sp, reset = struct.unpack_from("<II", slice_data, CHIP_ID_HEADER_SIZE)
    if not (SRAM_START < sp <= SRAM_END) or (sp % 4 != 0):
        raise ValueError(f"App Initial SP (0x{sp:08X}) 未落在合法 SRAM 範圍內。")
    if (reset & 1) == 0:
        raise ValueError(f"App Reset_Handler (0x{reset:08X}) 缺少 Thumb 位元。")
    reset_addr = reset & ~1
    if not (APP_ORIGIN <= reset_addr < APP_ORIGIN + APP_MAX_SIZE):
        raise ValueError(f"App Reset_Handler (0x{reset_addr:08X}) 未落在 App Slot 內。")


def extract_stock_slice(stock_image: bytes) -> bytes:
    """由完整原廠映像檔（Chip-ID @ 0x5000）或已切片映像檔取出並驗證 0x5000 切片。"""
    if (
        len(stock_image) >= SLICE_OFFSET + CHIP_ID_HEADER_SIZE + 16
        and stock_image[SLICE_OFFSET : SLICE_OFFSET + len(CHIP_ID_MAGIC)] == CHIP_ID_MAGIC
    ):
        sliced = stock_image[SLICE_OFFSET:]
    elif stock_image.startswith(CHIP_ID_MAGIC):
        sliced = stock_image
    else:
        raise ValueError("無法在映像檔 0x0000 或 0x5000 找到合法的 AT32F405 8KMKB Chip-ID 標頭。")

    validate_slice_bytes(sliced)
    return sliced


def build_app_slice(stock_header_512b: bytes, app_bin: bytes) -> bytes:
    """組合 512-byte 原廠 Chip-ID 標頭與自定義 App 二進位檔為可刷寫之 0x5000 切片。"""
    if len(stock_header_512b) != CHIP_ID_HEADER_SIZE:
        raise ValueError(
            f"Chip-ID 標頭必須剛好為 {CHIP_ID_HEADER_SIZE} bytes，實際 {len(stock_header_512b)}。"
        )
    if len(app_bin) > APP_MAX_SIZE:
        raise ValueError(
            f"App 映像檔（{len(app_bin)} bytes）超過 App Slot 上限（{APP_MAX_SIZE}）。"
        )

    sliced = stock_header_512b + app_bin
    validate_slice_bytes(sliced)
    return sliced


def chunkify_64(data: bytes) -> list[bytes]:
    """切分為 64-byte 資料塊，最後一塊不足處以 0xFF 填滿。"""
    chunks: list[bytes] = []
    for offset in range(0, len(data), REPORT_LEN):
        part = data[offset : offset + REPORT_LEN]
        if len(part) < REPORT_LEN:
            part = part + b"\xff" * (REPORT_LEN - len(part))
        chunks.append(part)
    return chunks


def compute_transfer_checksum(data: bytes) -> int:
    """計算 RY5088 Bootloader 24-bit 傳輸校驗和（包含結尾 0xFF 填充位元組）。"""
    pad = (REPORT_LEN - (len(data) % REPORT_LEN)) % REPORT_LEN
    total = sum(data) + pad * 0xFF
    return total & 0xFFFFFF


def build_start_frame(chunk_count: int, size_bytes: int) -> bytes:
    """組裝 Bootloader FW_TRANSFER_START (0xBA 0xC0) 64-byte 封包。"""
    buf = bytearray(REPORT_LEN)
    buf[0] = 0xBA
    buf[1] = 0xC0
    buf[2] = chunk_count & 0xFF
    buf[3] = (chunk_count >> 8) & 0xFF
    buf[4] = size_bytes & 0xFF
    buf[5] = (size_bytes >> 8) & 0xFF
    buf[6] = (size_bytes >> 16) & 0xFF
    return bytes(buf)


def build_complete_frame(chunk_count: int, checksum_u24: int) -> bytes:
    """組裝 Bootloader FW_TRANSFER_COMPLETE (0xBA 0xC2) 64-byte 封包。"""
    buf = bytearray(REPORT_LEN)
    buf[0] = 0xBA
    buf[1] = 0xC2
    buf[2] = chunk_count & 0xFF
    buf[3] = (chunk_count >> 8) & 0xFF
    buf[4] = checksum_u24 & 0xFF
    buf[5] = (checksum_u24 >> 8) & 0xFF
    buf[6] = (checksum_u24 >> 16) & 0xFF
    return bytes(buf)


@dataclass(frozen=True)
class BootloaderAck:
    """Bootloader FW_TRANSFER_COMPLETE 回應解析結果。"""

    ok: bool | None  # True=0x55 OK, False=0xAA FAIL, None=未取得或已復位
    device_checksum: int | None
    raw_hex: str


def parse_ack_frame(raw: bytes | None) -> BootloaderAck:
    """解析 Bootloader GET_REPORT 回應（相容含或不含 report ID 0 前綴）。"""
    if not raw:
        return BootloaderAck(ok=None, device_checksum=None, raw_hex="")

    view = raw
    if len(view) >= 9 and view[0] == 0x00 and view[1] == 0xAB:
        view = view[1:]

    if len(view) >= 8 and view[0] == 0xAB:
        status = view[4]
        cks = view[5] | (view[6] << 8) | (view[7] << 16)
        if status == 0x55:
            return BootloaderAck(ok=True, device_checksum=cks, raw_hex=view[:12].hex(" "))
        if status == 0xAA:
            return BootloaderAck(ok=False, device_checksum=cks, raw_hex=view[:12].hex(" "))

    return BootloaderAck(ok=None, device_checksum=None, raw_hex=view[:12].hex(" "))


def _send_feature_64(fd: int, frame_64: bytes) -> None:
    if len(frame_64) != REPORT_LEN:
        raise ValueError(f"Feature report 必須為 {REPORT_LEN} bytes，實際 {len(frame_64)}。")
    tx = bytearray(65)
    tx[0] = 0x00
    tx[1:] = frame_64
    fcntl.ioctl(fd, _hidiocsfeature(len(tx)), tx)


def _recv_feature_64(fd: int) -> bytes | None:
    rx = bytearray(65)
    rx[0] = 0x00
    try:
        fcntl.ioctl(fd, _hidiocgfeature(len(rx)), rx)
    except OSError:
        return None
    return bytes(rx[1:])


def wait_for_mode(
    target_mode: str,
    *,
    timeout_s: float = 20.0,
    poll_interval_s: float = 0.25,
) -> DetectedDevice | None:
    """輪詢等候裝置以指定模式（normal / bootloader）出現在 hidraw。"""
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        for dev in find_ry5088_devices():
            if dev.mode == target_mode:
                return dev
        time.sleep(poll_interval_s)
    return None


def wait_for_mode_absent(
    target_mode: str,
    *,
    timeout_s: float = 10.0,
    poll_interval_s: float = 0.1,
) -> bool:
    """輪詢確認指定模式的裝置已確實自 USB 離線。"""
    deadline = time.monotonic() + timeout_s
    while time.monotonic() < deadline:
        present = any(d.mode == target_mode for d in find_ry5088_devices())
        if not present:
            return True
        time.sleep(poll_interval_s)
    return False


def enter_bootloader_from_normal(
    normal_dev: DetectedDevice,
    *,
    timeout_s: float = 20.0,
) -> DetectedDevice:
    """向正常模式原廠韌體發送 ISP_PREPARE + ENTER_BOOTLOADER 並等候 3151:502A 列舉。"""
    isp_frame = build_vendor_cmd_bit7(0xC5, bytes([0x3A]))
    enter_frame = build_vendor_cmd_bit7(0x7F, bytes([0x55, 0xAA, 0x55, 0xAA]))

    fd = os.open(str(normal_dev.hidraw_path), os.O_RDWR)
    try:
        _send_feature_64(fd, isp_frame)
        time.sleep(0.10)
        try:
            _send_feature_64(fd, enter_frame)
        except OSError:
            # 裝置收到 ENTER_BOOTLOADER 後可能立刻復位斷線，屬預期行為
            pass
    finally:
        os.close(fd)

    boot_dev = wait_for_mode("bootloader", timeout_s=timeout_s)
    if boot_dev is None:
        raise TimeoutError(f"超過 {timeout_s:.0f} 秒仍未偵測到 Bootloader (3151:502A)。")
    # 稍待 Bootloader 完成 70 頁自動擦除與 USB 初始化穩定
    time.sleep(0.30)
    return boot_dev


def flash_slice_over_bootloader(
    boot_dev: DetectedDevice,
    slice_data: bytes,
    *,
    chunk_delay_s: float = 0.005,
) -> BootloaderAck:
    """透過 3151:502A Bootloader 串流寫入已驗證的 0x5000 切片並讀取完成 ACK。"""
    validate_slice_bytes(slice_data)
    chunks = chunkify_64(slice_data)
    if len(chunks) > 0xFFFF:
        raise ValueError(f"資料塊數過多（{len(chunks)}），超過 16-bit 協定上限。")

    chunk_count = len(chunks)
    checksum = compute_transfer_checksum(slice_data)

    fd = os.open(str(boot_dev.hidraw_path), os.O_RDWR)
    try:
        _send_feature_64(fd, build_start_frame(chunk_count, len(slice_data)))
        time.sleep(0.05)
        start_ack = _recv_feature_64(fd)
        if start_ack and not (start_ack[0] == 0xAB and start_ack[1] == 0xC0):
            raise RuntimeError(f"Bootloader START ACK 異常：{start_ack[:8].hex(' ')}")
        time.sleep(0.02)
        for chunk in chunks:
            _send_feature_64(fd, chunk)
            time.sleep(chunk_delay_s)
        time.sleep(0.05)
        _send_feature_64(fd, build_complete_frame(chunk_count, checksum))
        time.sleep(0.10)
        ack_raw = _recv_feature_64(fd)
    finally:
        os.close(fd)

    return parse_ack_frame(ack_raw)
