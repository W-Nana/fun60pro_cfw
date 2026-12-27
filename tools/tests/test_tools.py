"""fun60pro_tools 單元測試。"""

from __future__ import annotations

import struct
from pathlib import Path

import pytest

from fun60pro_tools.backup import collect_readonly_backup, format_backup_summary
from fun60pro_tools.bench import (
    analyze_crosstalk,
    compute_noise_summary,
    parse_all_u16_snapshot,
    parse_bench_stats,
    parse_scan_timing,
    parse_thermal_info,
)
from fun60pro_tools.flash import (
    CHIP_ID_MAGIC,
    build_app_slice,
    build_complete_frame,
    build_start_frame,
    chunkify_64,
    compute_transfer_checksum,
    parse_ack_frame,
)
from fun60pro_tools.gen_board import generate_board_files, load_board_config
from fun60pro_tools.image_check import APP_MAX_SIZE, APP_ORIGIN, SRAM_END, verify_firmware_image
from fun60pro_tools.probe import (
    DetectedDevice,
    build_vendor_cmd_bit7,
    build_vendor_cmd_bit8,
    parse_get_infor,
    read_only_query,
)
from fun60pro_tools.restore import (
    build_restore_frames,
    build_set_fn_frame,
    build_set_keymatrix_frame,
    build_set_led_param_frame,
    compare_backups,
)
from fun60pro_tools.woot_test import parse_perf_stats, parse_woot_reply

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
    assert "#define CFW_USB_PID 0x1321U" in text
    assert "#define CFW_USB_POLLING_RATE_HZ 8000U" in text
    assert "#define CFW_USB_FORCE_8K 0U" in text
    assert "#define CFW_MATRIX_SITES 84U" in text
    assert "#define CFW_BOARD_USB_HIGH_SPEED 1U" in text

    m1v5_header = generate_board_files(REPO_ROOT / "boards" / "m1v5_tmr_2679.toml", tmp_path / "m1v5")
    m1v5_text = m1v5_header.read_text(encoding="utf-8")
    assert "#define CFW_USB_PID 0x1401U" in m1v5_text
    assert "#define CFW_USB_POLLING_RATE_HZ 8000U" in m1v5_text
    assert "#define CFW_USB_FORCE_8K 0U" in m1v5_text
    assert "#define CFW_HALL_FULL_TRAVEL_CMM 340U" in m1v5_text
    assert "#define CFW_HALL_DEFAULT_SWITCH_TYPE 28U" in m1v5_text
    assert "#define CFW_WOOT_MATRIX_COLS 17U" in m1v5_text

    tables_text = (tmp_path / "cfw" / "board_tables.h").read_text(encoding="utf-8")
    assert "CFW_BOARD_COL_ROW_MASK[14]" in tables_text
    assert "CFW_BOARD_KEY_TO_SITE[61]" in tables_text
    assert "CFW_BOARD_SITE_TO_KEY[84]" in tables_text
    assert "CFW_BOARD_DEFAULT_KEYCODES[61]" in tables_text
    assert "CFW_BOARD_LED_CHAIN_TO_KEY[61]" in tables_text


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

    cmd8 = build_vendor_cmd_bit8(0x87)
    assert len(cmd8) == 64
    assert (sum(cmd8[:9]) & 0xFF) == 0xFF


def test_collect_readonly_backup_uses_only_get_opcodes() -> None:
    """確認備份流程全程只發送 GET_* 唯讀指令並正確解碼摘要。"""
    seen_opcodes: list[int] = []

    def fake_query(opcode: int, args: bytes, _bit8: bool) -> bytes:
        assert (opcode & 0x80) != 0, f"不允許發送非 GET 指令: 0x{opcode:02X}"
        seen_opcodes.append(opcode)
        buf = bytearray(64)
        buf[0] = opcode
        if opcode == 0x8F:
            buf[1:3] = (2304).to_bytes(2, "little")
            buf[7], buf[8] = 0x09, 0x03
        elif opcode == 0x87:
            buf[1], buf[3], buf[5], buf[6], buf[7] = 1, 4, 255, 128, 0
        elif opcode == 0xE5:
            buf[0] = 0  # 0xE5 回應不含 opcode echo
            if args[0] == 0x00 and args[2] == 0:
                struct.pack_into("<H", buf, 0, 120)
            elif args[0] == 0x07 and args[2] == 0:
                buf[0] = 0x80  # Rapid Trigger
        return bytes(buf)

    dev = DetectedDevice(Path("/dev/hidraw4"), 0x3151, 0x502D, "normal", "MonsGeek Keyboard")
    data = collect_readonly_backup(dev, fake_query)
    assert data["readonly_capture"] is True
    assert data["device"]["dev_id"] == 2304
    assert data["device"]["fw_version"] == "v309"
    assert 0xE5 in seen_opcodes
    assert 0x8A in seen_opcodes

    summary_text = format_backup_summary(data)
    assert "dev_id=2304" in summary_text
    assert "啟用 Rapid Trigger (0x80) 鍵位數" in summary_text

    # 驗證由備份產生的還原封包與零差異比對
    frames = build_restore_frames(data)
    opcodes = {f[0] for _, f in frames}
    assert {0x03, 0x04, 0x05, 0x06, 0x07, 0x09, 0x65}.issubset(opcodes)
    assert compare_backups(data, data) == []

    led_frame = build_set_led_param_frame(data["raw"]["single_commands"]["get_led_param"])
    assert led_frame[0] == 0x07
    assert (sum(led_frame[:9]) & 0xFF) == 0xFF

    km_frame = build_set_keymatrix_frame(0, 3, 0, bytes.fromhex("0a010000"))
    assert km_frame[0] == 0x0A
    assert (sum(km_frame[:8]) & 0xFF) == 0xFF
    assert km_frame[8:12] == bytes.fromhex("0a010000")

    fn_frame = build_set_fn_frame(0, 0, 2, bytes.fromhex("00390000"))
    assert fn_frame[0] == 0x10
    assert (sum(fn_frame[:8]) & 0xFF) == 0xFF
    assert fn_frame[8:12] == bytes.fromhex("00390000")


def test_flash_slice_checksum_and_ack() -> None:
    """確認 RY5088 Bootloader 切片組裝、24-bit 校驗和與 ACK 解析皆符合規格。"""
    hdr = CHIP_ID_MAGIC + b"  " + b"\x00" * (0x200 - len(CHIP_ID_MAGIC) - 2)
    app = struct.pack("<IIII", SRAM_END, APP_ORIGIN | 1, APP_ORIGIN | 1, APP_ORIGIN | 1)
    sliced = build_app_slice(hdr, app)
    assert len(sliced) == 0x210

    chunks = chunkify_64(sliced)
    assert len(chunks) == 9
    assert all(len(c) == 64 for c in chunks)
    # 最後一塊末尾須補滿 0xFF
    assert chunks[-1][16:] == b"\xff" * 48

    cks = compute_transfer_checksum(sliced)
    assert cks == (sum(b for c in chunks for b in c) & 0xFFFFFF)

    start = build_start_frame(len(chunks), len(sliced))
    assert start[:4] == bytes([0xBA, 0xC0, 9, 0])
    complete = build_complete_frame(len(chunks), cks)
    assert complete[:2] == bytes([0xBA, 0xC2])

    ok_ack = parse_ack_frame(bytes([0xAB, 0xC2, 0, 0, 0x55, 0x34, 0x12, 0x00]))
    assert ok_ack.ok is True
    assert ok_ack.device_checksum == 0x001234

    fail_ack = parse_ack_frame(bytes([0xAB, 0xC2, 0, 0, 0xAA, 0, 0, 0]))
    assert fail_ack.ok is False


def test_woot_reply_and_perf_stats_parser() -> None:
    """確認 Wootility 60HE (v2) 回應封包與 DWT 掃描效能遙測解析正確。"""
    perf_payload = struct.pack("<IIIIIHB", 76, 92, 80, 12500, 42, 8000, 1)
    frame = bytes([1, 0xD1, 0xDA, 0xAF, 0x88, len(perf_payload), 0]) + perf_payload
    parsed = parse_woot_reply(frame)
    assert parsed is not None
    cmd, status, payload = parsed
    assert cmd == 0xAF
    assert status == 0x88

    stats = parse_perf_stats(payload)
    assert stats is not None
    assert stats.last_scan_us == 76
    assert stats.peak_scan_us == 92
    assert stats.avg_scan_us == 80
    assert stats.polling_hz == 8000
    assert stats.tachyon_mode is True
    assert stats.approx_scan_hz == pytest.approx(12500.0)


def test_bench_stats_noise_and_crosstalk_analysis() -> None:
    """確認 Phase 0 基準直方圖解析、RMS 雜訊換算與單鍵串擾偵測皆正確。"""
    bench_payload = struct.pack(
        "<6I8I",
        98,
        240,
        118,
        102,
        16,
        1000,
        100,
        800,
        60,
        30,
        5,
        5,
        0,
        0,
    )
    bs = parse_bench_stats(bench_payload)
    assert bs is not None
    assert bs.min_scan_us == 98
    assert bs.hw_scan_avg_us == 102
    assert bs.sw_post_avg_us == 16
    assert bs.percentile_upper_us(0.50) == 124
    assert bs.percentile_upper_us(0.95) == 149
    assert bs.percentile_upper_us(0.99) == 174

    snap_raw = struct.pack("<61H", *[2200 + i for i in range(61)])
    snap = parse_all_u16_snapshot(snap_raw)
    assert snap is not None
    assert len(snap) == 61
    assert snap[0] == 2200 and snap[60] == 2260

    frames = [
        (2200, 2100, 2000),
        (2202, 2100, 2004),
        (2198, 2100, 1996),
        (2200, 2100, 2000),
    ]
    noise = compute_noise_summary(frames, baselines=(2200, 2100, 2000), bottoms=(1200, 1100, 1000))
    assert noise.key_count == 3
    assert noise.worst_keys[0].key_index == 2
    assert noise.max_p2p_lsb == 8
    assert noise.per_key[1].rms_lsb == 0.0

    # 模擬按壓 key 1 下降 400 LSB，同時 key 2 出現 6 LSB 串擾
    ct_frames = [(2200, 2100, 2000), (2201, 1700, 2006), (2200, 2099, 2000)]
    pressed_key, peak_delta, shifts = analyze_crosstalk(ct_frames, (2200.0, 2100.0, 2000.0))
    assert pressed_key == 1
    assert peak_delta == pytest.approx(400.0)
    assert shifts[0] == (2, 6.0)

    # 驗證 SCAN_TIMING (0xB6) 24-byte 拆解解析
    st_payload = struct.pack("<HHBBH4I", 1080, 216, 1, 8, 0, 72, 24, 48, 46)
    st = parse_scan_timing(st_payload)
    assert st is not None
    assert st.col_us == pytest.approx(5.0)
    assert st.mux_us == pytest.approx(1.0)
    assert st.sampletime_label == "7.5 cyc"
    assert st.adc_conv_us == 46

    # 驗證 GET_THERMAL_INFO (0xB7) 16-byte 解析
    th_payload = struct.pack("<hhHHhHI", 385, 310, 3288, 3300, -3, 988, 42)
    th = parse_thermal_info(th_payload)
    assert th is not None
    assert th.cur_temp_c == pytest.approx(38.5)
    assert th.delta_temp_c == pytest.approx(7.5)
    assert th.common_shift_lsb == -3
    assert th.span_scale_permille == 988

    # 驗證 compute_noise_summary 對空幀與長度不一致幀防禦
    with pytest.raises(ValueError):
        compute_noise_summary([])
    with pytest.raises(ValueError):
        compute_noise_summary([()])
    with pytest.raises(ValueError):
        compute_noise_summary([(2200, 2100), (2200,)])




