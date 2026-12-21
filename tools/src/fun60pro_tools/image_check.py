"""AT32F405 App Slot 二進位韌體映像檔安全檢查工具。"""

from __future__ import annotations

import struct
from dataclasses import dataclass
from pathlib import Path

APP_ORIGIN = 0x08005200
APP_MAX_SIZE = 0x20600
SRAM_START = 0x20000000
SRAM_END = 0x20019800  # 102 KB SRAM


@dataclass(frozen=True)
class ImageCheckResult:
    """映像檔檢查結果摘要。"""

    ok: bool
    size_bytes: int
    initial_sp: int
    reset_handler: int
    errors: tuple[str, ...]


def verify_firmware_image(
    image_path: Path,
    *,
    app_origin: int = APP_ORIGIN,
    app_max_size: int = APP_MAX_SIZE,
) -> ImageCheckResult:
    """檢查 .bin 映像檔是否符合 AT32F405 App Slot 的向量表與大小限制。"""
    data = image_path.read_bytes()
    size = len(data)
    errors: list[str] = []

    if size < 16:
        return ImageCheckResult(
            ok=False,
            size_bytes=size,
            initial_sp=0,
            reset_handler=0,
            errors=(f"映像檔過小（{size} bytes），無法包含 Cortex-M 向量表。",),
        )

    if size > app_max_size:
        errors.append(
            f"映像檔大小（{size} bytes）超過 App Slot 上限（{app_max_size} bytes），"
            "可能會覆寫 Patch 區或設定儲存區！"
        )

    initial_sp, reset_handler = struct.unpack_from("<II", data, 0)

    if not (SRAM_START < initial_sp <= SRAM_END) or (initial_sp % 4 != 0):
        errors.append(
            f"Initial SP（0x{initial_sp:08X}）未落在合法 SRAM 範圍 "
            f"(0x{SRAM_START:08X}..0x{SRAM_END:08X}) 或未 4-byte 對齊。"
        )

    if (reset_handler & 1) == 0:
        errors.append(f"Reset_Handler（0x{reset_handler:08X}）缺少 Thumb 模式位元（LSB 應為 1）。")

    reset_addr = reset_handler & ~1
    app_end = app_origin + app_max_size
    if not (app_origin <= reset_addr < app_end):
        errors.append(
            f"Reset_Handler 位址（0x{reset_addr:08X}）未落在 App Slot "
            f"(0x{app_origin:08X}..0x{app_end:08X}) 內。"
        )

    return ImageCheckResult(
        ok=len(errors) == 0,
        size_bytes=size,
        initial_sp=initial_sp,
        reset_handler=reset_handler,
        errors=tuple(errors),
    )
