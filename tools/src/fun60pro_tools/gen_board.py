"""由 boards/<name>.toml 產生 C 語言板級設定標頭檔（cfw/board_config.h）。"""

from __future__ import annotations

import argparse
import tomllib
from pathlib import Path
from typing import Any


def _escape_c_string(value: str) -> str:
    """跳脫字串中的反斜線與雙引號，確保可安全輸出為 C 字串常值。"""
    return value.replace("\\", "\\\\").replace('"', '\\"')


def load_board_config(board_path: Path) -> dict[str, Any]:
    """讀取並驗證板級 TOML 設定檔的基本欄位。"""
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
    if cols <= 0 or rows <= 0:
        raise ValueError("matrix.cols 與 matrix.rows 必須為正整數")
    if key_count <= 0 or key_count > cols * rows:
        raise ValueError(f"matrix.key_count ({key_count}) 超出矩陣掃描點上限 ({cols * rows})")

    return data


def render_board_header(config: dict[str, Any], source_name: str) -> str:
    """將驗證後的板級設定渲染為 C11 標頭檔內容。"""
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
    press_decreases = 1 if bool(hall.get("press_decreases", True)) else 0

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
        "",
        "/* Flash 記憶體區段配置（保留原廠 RY Bootloader） */",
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
        f"#define CFW_USB_POLLING_RATE_HZ {int(usb['polling_rate_hz'])}U",
        "",
        "/* 類比鍵盤矩陣參數 */",
        f"#define CFW_MATRIX_COLS {cols}U",
        f"#define CFW_MATRIX_ROWS {rows}U",
        f"#define CFW_MATRIX_SITES {sites}U",
        f"#define CFW_MATRIX_KEY_COUNT {int(matrix['key_count'])}U",
        f"#define CFW_MATRIX_ADC_CHANNEL {int(matrix['adc_channel'])}U",
        f"#define CFW_MATRIX_SETTLE_COL_CYCLES {int(matrix['settle_col_cycles'])}U",
        f"#define CFW_MATRIX_SETTLE_MUX_CYCLES {int(matrix['settle_mux_cycles'])}U",
        "",
        "/* 磁軸行程與觸發預設參數（單位：0.01 mm） */",
        f"#define CFW_HALL_PRESS_DECREASES {press_decreases}U",
        f"#define CFW_HALL_FULL_TRAVEL_CMM {int(hall['full_travel_cmm'])}U",
        f"#define CFW_HALL_ASSUMED_SPAN {int(hall['assumed_span'])}U",
        f"#define CFW_HALL_NOISE_BAND {int(hall['noise_band'])}U",
        f"#define CFW_HALL_DEFAULT_ACTUATION_CMM {int(hall['default_actuation_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_RELEASE_CMM {int(hall['default_release_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_RT_PRESS_CMM {int(hall['default_rt_press_cmm'])}U",
        f"#define CFW_HALL_DEFAULT_RT_RELEASE_CMM {int(hall['default_rt_release_cmm'])}U",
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


def generate_board_files(board_path: Path, output_dir: Path) -> Path:
    """產生板級標頭檔並僅在內容變更時寫入磁碟，避免觸發不必要的重新編譯。"""
    config = load_board_config(board_path)
    content = render_board_header(config, board_path.name)

    header_path = output_dir / "cfw" / "board_config.h"
    header_path.parent.mkdir(parents=True, exist_ok=True)

    if header_path.exists() and header_path.read_text(encoding="utf-8") == content:
        return header_path

    header_path.write_text(content, encoding="utf-8")
    return header_path


def _main() -> int:
    parser = argparse.ArgumentParser(description="由板級 TOML 設定產生 board_config.h")
    parser.add_argument("--board", type=Path, required=True, help="板級 TOML 檔案路徑")
    parser.add_argument("--output-dir", type=Path, required=True, help="輸出根目錄")
    args = parser.parse_args()

    out = generate_board_files(args.board, args.output_dir)
    print(f"已產生板級標頭檔：{out}")
    return 0


if __name__ == "__main__":
    raise SystemExit(_main())
