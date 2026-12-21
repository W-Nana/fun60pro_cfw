"""fun60pro_tools 單元測試。"""

from __future__ import annotations

import struct
from pathlib import Path

import pytest

from fun60pro_tools.gen_board import generate_board_files, load_board_config
from fun60pro_tools.image_check import APP_MAX_SIZE, APP_ORIGIN, SRAM_END, verify_firmware_image
from fun60pro_tools.probe import build_vendor_cmd_bit7, parse_get_infor, read_only_query

REPO_ROOT = Path(__file__).resolve().parents[2]


def test_load_and_generate_fun60pro_board(tmp_path: Path) -> None:
    """確認預設 boards/fun60pro.toml 可正確解析並產生預期巨集。"""
    board_toml = REPO_ROOT / "boards" / "fun60pro.toml"
    cfg = load_board_config(board_toml)
    assert cfg["board"]["id"] == "fun60pro"
    assert cfg["matrix"]["key_count"] == 61

    header = generate_board_files(board_toml, tmp_path)
    text = header.read_text(encoding="utf-8")
    assert "#define CFW_MEM_APP_ORIGIN 0x08005200UL" in text
    assert "#define CFW_USB_VID 0x31E3U" in text
    assert "#define CFW_MATRIX_SITES 84U" in text


def test_generate_board_rejects_invalid_key_count(tmp_path: Path) -> None:
    """確認按鍵數超出矩陣上限時會拋出例外。"""
    bad_toml = tmp_path / "bad.toml"
    bad_toml.write_text(
        """
[board]
id = "bad"
name = "Bad Board"
mcu = "AT32F405RCT7"

[memory]
app_origin = 0x08005200
app_max_size = 0x20600
config_sector_addr = 0x08028000
calibration_sector_addr = 0x08032000

[usb]
vid = 0x31E3
pid = 0x1322
bcd_device = 0x0250
manufacturer = "Test"
product = "Test"
polling_rate_hz = 1000

[matrix]
cols = 2
rows = 2
key_count = 10
adc_channel = 2
settle_col_cycles = 10
settle_mux_cycles = 10

[hall]
full_travel_cmm = 400
assumed_span = 1600
noise_band = 16
default_actuation_cmm = 200
default_release_cmm = 150
default_rt_press_cmm = 50
default_rt_release_cmm = 50

[rgb]
led_count = 4
max_brightness = 255
target_fps = 60
""",
        encoding="utf-8",
    )

    with pytest.raises(ValueError, match="超出矩陣掃描點上限"):
        load_board_config(bad_toml)


def test_verify_firmware_image_valid_and_invalid(tmp_path: Path) -> None:
    """確認映像檔檢查能正確辨識合法與異常的向量表和大小。"""
    valid_bin = tmp_path / "valid.bin"
    valid_bin.write_bytes(struct.pack("<IIII", SRAM_END, APP_ORIGIN | 1, 0, 0))
    res_ok = verify_firmware_image(valid_bin)
    assert res_ok.ok is True
    assert res_ok.errors == ()

    bad_bin = tmp_path / "bad.bin"
    # SP 錯誤、Reset Vector 非 Thumb 且未落在 App Slot，並且超出大小上限
    bad_payload = struct.pack("<IIII", 0x10000000, 0x08000100, 0, 0) + b"\x00" * APP_MAX_SIZE
    bad_bin.write_bytes(bad_payload)
    res_bad = verify_firmware_image(bad_bin)
    assert res_bad.ok is False
    assert len(res_bad.errors) >= 3


def test_probe_protocol_helpers(tmp_path: Path) -> None:
    """確認 Bit7 校驗和、GET_INFOR 解析與唯讀指令防護正常運作。"""
    cmd = build_vendor_cmd_bit7(0x8F)
    assert len(cmd) == 64
    assert (sum(cmd[:8]) & 0xFF) == 0xFF

    sample_infor = bytes.fromhex("8f0009000000000903" + "00" * 55)
    assert parse_get_infor(sample_infor) == (2304, "v309")

    # 寫入類指令（bit7=0，例如 0x7F ENTER_BOOTLOADER）必須被唯讀介面直接拒絕
    with pytest.raises(ValueError, match="僅允許 GET 唯讀指令"):
        read_only_query(tmp_path / "fake_hidraw", 0x7F, b"\x55\xaa\x55\xaa")

