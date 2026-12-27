"""由 boards/<name>.toml 產生 C 語言板級設定標頭檔（cfw/board_config.h 與 cfw/board_tables.h）。"""

from __future__ import annotations

import argparse
import tomllib
from pathlib import Path
from typing import Any


def _escape_c_string(value: str) -> str:
    """跳脫字串中的反斜線與雙引號，確保可安全輸出為 C 字串常值。"""
    return value.replace("\\", "\\\\").replace('"', '\\"')


def load_board_config(board_path: Path) -> dict[str, Any]:
    """讀取並驗證板級 TOML 設定檔的基本欄位與查表長度一致性。"""
    with board_path.open("rb") as fp:
        data = tomllib.load(fp)

    required_sections = ("board", "memory", "usb", "matrix", "hall", "rgb")
    missing = [sec for sec in required_sections if sec not in data]
    if missing:
        raise ValueError(f"板級設定檔缺少必要區段：{', '.join(missing)}")

    matrix = data["matrix"]
    cols = int(matrix["cols"])
    rows = int(matrix["rows"])
    key_count = int(matrix["key_count"])
    sites = cols * rows
    if cols <= 0 or rows <= 0:
        raise ValueError("matrix.cols 與 matrix.rows 必須為正整數")
    if key_count <= 0 or key_count > sites:
        raise ValueError(f"matrix.key_count ({key_count}) 超出矩陣掃描點上限 ({sites})")

    # 若提供實機查表陣列，檢查長度與數值範圍一致性
    for arr_name in ("active_sites", "default_keycodes", "wooting_row", "wooting_col"):
        if arr_name in matrix and len(matrix[arr_name]) != key_count:
            raise ValueError(
                f"matrix.{arr_name} 長度 ({len(matrix[arr_name])}) 必須等於 key_count ({key_count})"
            )

    if "active_sites" in matrix:
        active_sites = [int(x) for x in matrix["active_sites"]]
        if len(set(active_sites)) != len(active_sites):
            raise ValueError("matrix.active_sites 包含重複的掃描點索引")
        if any(s < 0 or s >= sites for s in active_sites):
            raise ValueError(f"matrix.active_sites 含有超出 0..{sites - 1} 的非法索引")

    rgb = data["rgb"]
    led_count = int(rgb["led_count"])
    if "chain_to_key" in rgb:
        chain = [int(x) for x in rgb["chain_to_key"]]
        if len(chain) != led_count:
            raise ValueError(
                f"rgb.chain_to_key 長度 ({len(chain)}) 必須等於 rgb.led_count ({led_count})"
            )
        if any(k < 0 or k >= key_count for k in chain):
            raise ValueError(f"rgb.chain_to_key 含有超出 0..{key_count - 1} 的按鍵索引")

    return data


def render_board_header(config: dict[str, Any], source_name: str) -> str:
    """將驗證後的板級設定渲染為 cfw/board_config.h。"""
    board = config["board"]
    memory = config["memory"]
    usb = config["usb"]
    matrix = config["matrix"]
    hall = config["hall"]
    rgb = config["rgb"]

    cols = int(matrix["cols"])
    rows = int(matrix["rows"])
    sites = cols * rows
    has_wireless = 1 if bool(board.get("has_wireless_coprocessor", False)) else 0
    usb_hs = 1 if bool(board.get("usb_high_speed", True)) else 0
    pc45_active_low = 1 if bool(board.get("pc45_active_low", False)) else 0
    has_encoder = 1 if bool(board.get("has_encoder", False)) else 0
    press_decreases = 1 if bool(hall.get("press_decreases", True)) else 0
    boot_mailbox = int(memory.get("boot_mailbox_addr", 0x08004800))
    fallback_site = int(matrix.get("fallback_key_site", 1))
    woot_matrix_cols = int(matrix.get("woot_matrix_cols", 14))
    woot_row_offset = int(matrix.get("woot_row_offset", 1))
    serial_default = str(usb.get("serial_default", "A02B2401W001H00001"))
    force_8k = 1 if bool(usb.get("force_8k", False)) else 0
    default_switch_type = int(hall.get("default_switch_type", 0))
    top_dz = int(hall.get("default_top_deadzone_cmm", 10))
    bottom_dz = int(hall.get("default_bottom_deadzone_cmm", 20))

    lines = [
        "/* 本檔案由 fun60pro gen-board 自動產生，請勿手動修改。 */",
        f"/* 來源設定檔：{source_name} */",
        "",
        "#ifndef CFW_BOARD_CONFIG_H",
        "#define CFW_BOARD_CONFIG_H",
        "",
        f'#define CFW_BOARD_ID "{_escape_c_string(str(board["id"]))}"',
        f'#define CFW_BOARD_NAME "{_escape_c_string(str(board["name"]))}"',
        f'#define CFW_BOARD_MCU "{_escape_c_string(str(board["mcu"]))}"',
        f"#define CFW_BOARD_HAS_WIRELESS {has_wireless}U",
        f"#define CFW_BOARD_USB_HIGH_SPEED {usb_hs}U",
        f"#define CFW_BOARD_PC45_ACTIVE_LOW {pc45_active_low}U",
        f"#define CFW_BOARD_HAS_ENCODER {has_encoder}U",
        "",
        "/* Flash 記憶體區段配置（保留原廠 RY Bootloader） */",
        f"#define CFW_MEM_BOOT_MAILBOX_ADDR 0x{boot_mailbox:08X}UL",
        f"#define CFW_MEM_APP_ORIGIN 0x{int(memory['app_origin']):08X}UL",
        f"#define CFW_MEM_APP_MAX_SIZE 0x{int(memory['app_max_size']):08X}UL",
        f"#define CFW_MEM_CONFIG_SECTOR_ADDR 0x{int(memory['config_sector_addr']):08X}UL",
        f"#define CFW_MEM_CAL_SECTOR_ADDR 0x{int(memory['calibration_sector_addr']):08X}UL",
        "",
        "/* USB 裝置識別資訊 */",
        f"#define CFW_USB_VID 0x{int(usb['vid']):04X}U",
        f"#define CFW_USB_PID 0x{int(usb['pid']):04X}U",
        f"#define CFW_USB_BCD_DEVICE 0x{int(usb['bcd_device']):04X}U",
        f'#define CFW_USB_MANUFACTURER "{_escape_c_string(str(usb["manufacturer"]))}"',
        f'#define CFW_USB_PRODUCT "{_escape_c_string(str(usb["product"]))}"',
        f'#define CFW_USB_SERIAL_DEFAULT "{_escape_c_string(serial_default)}"',
        f"#define CFW_USB_POLLING_RATE_HZ {int(usb['polling_rate_hz'])}U",
        f"#define CFW_USB_FORCE_8K {force_8k}U",
        "",
        "/* 類比鍵盤矩陣參數 */",
        f"#define CFW_MATRIX_COLS {cols}U",
        f"#define CFW_MATRIX_ROWS {rows}U",
        f"#define CFW_MATRIX_SITES {sites}U",
        f"#define CFW_MATRIX_KEY_COUNT {int(matrix['key_count'])}U",
        f"#define CFW_MATRIX_ADC_CHANNEL {int(matrix['adc_channel'])}U",
        f"#define CFW_MATRIX_SETTLE_COL_CYCLES {int(matrix['settle_col_cycles'])}U",
        f"#define CFW_MATRIX_SETTLE_MUX_CYCLES {int(matrix['settle_mux_cycles'])}U",
        f"#define CFW_MATRIX_ADC_SAMPLETIME {int(matrix.get('adc_sampletime', 1))}U",
        f"#define CFW_MATRIX_FALLBACK_KEY_SITE {fallback_site}U",
        f"#define CFW_WOOT_MATRIX_COLS {woot_matrix_cols}U",
        f"#define CFW_WOOT_ROW_OFFSET {woot_row_offset}U",
        "",
        "/* 磁軸行程與觸發預設參數（單位：0.01 mm） */",
        f"#define CFW_HALL_PRESS_DECREASES {press_decreases}U",
        f"#define CFW_HALL_FULL_TRAVEL_CMM {int(hall['full_travel_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_SWITCH_TYPE {default_switch_type}U",
        f"#define CFW_HALL_ASSUMED_SPAN {int(hall['assumed_span'])}U",
        f"#define CFW_HALL_NOISE_BAND {int(hall['noise_band'])}U",
        f"#define CFW_HALL_DEFAULT_ACTUATION_CMM {int(hall['default_actuation_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_RELEASE_CMM {int(hall['default_release_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_RT_PRESS_CMM {int(hall['default_rt_press_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_RT_RELEASE_CMM {int(hall['default_rt_release_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_TOP_DEADZONE_CMM {top_dz}U",
        f"#define CFW_HALL_DEFAULT_BOTTOM_DEADZONE_CMM {bottom_dz}U",
        "",
        "/* RGB 燈珠設定 */",
        f"#define CFW_RGB_LED_COUNT {int(rgb['led_count'])}U",
        f"#define CFW_RGB_MAX_BRIGHTNESS {int(rgb['max_brightness'])}U",
        f"#define CFW_RGB_TARGET_FPS {int(rgb['target_fps'])}U",
        "",
        "#endif /* CFW_BOARD_CONFIG_H */",
        "",
    ]
    return "\n".join(lines)


def _format_u8_array(values: list[int], per_line: int = 14) -> str:
    rows: list[str] = []
    for i in range(0, len(values), per_line):
        chunk = ", ".join(f"0x{v & 0xFF:02X}U" for v in values[i : i + per_line])
        rows.append(f"    {chunk},")
    return "\n".join(rows)


def render_board_tables_header(config: dict[str, Any], source_name: str) -> str:
    """渲染 cfw/board_tables.h（鍵位預設、站點對應、Wooting 矩陣座標與蛇形 RGB 映射表）。"""
    matrix = config["matrix"]
    rgb = config["rgb"]
    key_count = int(matrix["key_count"])
    sites = int(matrix["cols"]) * int(matrix["rows"])
    led_count = int(rgb["led_count"])

    active_sites = [int(x) for x in matrix.get("active_sites", list(range(key_count)))]
    default_keycodes = [int(x) for x in matrix.get("default_keycodes", [0x04] * key_count)]
    wooting_row = [int(x) for x in matrix.get("wooting_row", [0] * key_count)]
    wooting_col = [int(x) for x in matrix.get("wooting_col", [0] * key_count)]
    chain_to_key = [int(x) for x in rgb.get("chain_to_key", list(range(led_count)))]

    # 反向索引：site (0..sites-1) -> key_index (0..key_count-1)，無鍵處填 0xFF
    site_to_key = [0xFF] * sites
    cols = int(matrix["cols"])
    rows = int(matrix["rows"])
    col_row_mask = [0] * cols
    for key_idx, site in enumerate(active_sites):
        site_to_key[site] = key_idx
        col_row_mask[site // rows] |= 1 << (site % rows)

    # 反向索引：key_index (0..key_count-1) -> chain_index (0..led_count-1)
    key_to_chain = [0xFF] * key_count
    for chain_idx, key_idx in enumerate(chain_to_key):
        if key_idx < key_count:
            key_to_chain[key_idx] = chain_idx

    lines = [
        "/* 本檔案由 fun60pro gen-board 自動產生，請勿手動修改。 */",
        f"/* 來源設定檔：{source_name} */",
        "",
        "#ifndef CFW_BOARD_TABLES_H",
        "#define CFW_BOARD_TABLES_H",
        "",
        "#include <stdint.h>",
        "",
        "#define CFW_INVALID_INDEX 0xFFU",
        "",
        "/* 每欄有效列位元遮罩（bit r = 1 表示該欄第 r 列存在實體按鍵，供極速跳空掃描） */",
        f"static const uint8_t CFW_BOARD_COL_ROW_MASK[{cols}] = {{",
        _format_u8_array(col_row_mask),
        "};",
        "",
        "/* 邏輯鍵索引 (0..CFW_MATRIX_KEY_COUNT-1) -> ADC 掃描點索引 (0..CFW_MATRIX_SITES-1) */",
        f"static const uint8_t CFW_BOARD_KEY_TO_SITE[{key_count}] = {{",
        _format_u8_array(active_sites),
        "};",
        "",
        "/* ADC 掃描點索引 -> 邏輯鍵索引（CFW_INVALID_INDEX 表示空位） */",
        f"static const uint8_t CFW_BOARD_SITE_TO_KEY[{sites}] = {{",
        _format_u8_array(site_to_key),
        "};",
        "",
        "/* 預設 USB HID 鍵碼表（0x00 代表 Fn 層切換鍵） */",
        f"static const uint8_t CFW_BOARD_DEFAULT_KEYCODES[{key_count}] = {{",
        _format_u8_array(default_keycodes),
        "};",
        "",
        "/* 邏輯鍵對應 Wooting 60HE+ 實體矩陣列與欄（供 Wootility / Analog SDK 使用） */",
        f"static const uint8_t CFW_BOARD_WOOTING_ROW[{key_count}] = {{",
        _format_u8_array(wooting_row),
        "};",
        "",
        f"static const uint8_t CFW_BOARD_WOOTING_COL[{key_count}] = {{",
        _format_u8_array(wooting_col),
        "};",
        "",
        "/* WS2812 蛇形燈鏈索引 -> 邏輯鍵索引 */",
        f"static const uint8_t CFW_BOARD_LED_CHAIN_TO_KEY[{led_count}] = {{",
        _format_u8_array(chain_to_key),
        "};",
        "",
        "/* 邏輯鍵索引 -> WS2812 蛇形燈鏈索引 */",
        f"static const uint8_t CFW_BOARD_KEY_TO_LED_CHAIN[{key_count}] = {{",
        _format_u8_array(key_to_chain),
        "};",
        "",
        "#endif /* CFW_BOARD_TABLES_H */",
        "",
    ]
    return "\n".join(lines)


def _write_if_changed(path: Path, content: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    if path.exists() and path.read_text(encoding="utf-8") == content:
        return path
    path.write_text(content, encoding="utf-8")
    return path


def generate_board_files(board_path: Path, output_dir: Path) -> Path:
    """產生板級標頭檔並僅在內容變更時寫入磁碟，避免觸發不必要的重新編譯。"""
    config = load_board_config(board_path)
    cfg_header = _write_if_changed(
        output_dir / "cfw" / "board_config.h",
        render_board_header(config, board_path.name),
    )
    _write_if_changed(
        output_dir / "cfw" / "board_tables.h",
        render_board_tables_header(config, board_path.name),
    )
    return cfg_header


def _main() -> int:
    parser = argparse.ArgumentParser(description="由板級 TOML 設定產生板級標頭檔")
    parser.add_argument("--board", type=Path, required=True, help="板級 TOML 檔案路徑")
    parser.add_argument("--output-dir", type=Path, required=True, help="輸出根目錄")
    args = parser.parse_args()

    out = generate_board_files(args.board, args.output_dir)
    print(f"已產生板級標頭檔：{out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(_main())
