"""RY5088 / MonsGeek FUN60 Pro 純唯讀板載配置備份工具。

本模組全程僅發送 bit7=1 之唯讀 GET_* 指令，絕不發送 SET_PROFILE、SET_* 或
ENTER_BOOTLOADER 指令，確保不會改變鍵盤任何現有狀態或 Flash 內容。
"""

from __future__ import annotations

import json
import struct
from collections.abc import Callable
from datetime import UTC, datetime
from pathlib import Path
from typing import Any

from .probe import DetectedDevice, parse_get_infor, read_only_query

QueryFn = Callable[[int, bytes, bool], bytes]

POLLING_RATE_MAP: dict[int, str] = {
    0: "8000 Hz",
    1: "4000 Hz",
    2: "2000 Hz",
    3: "1000 Hz",
    4: "500 Hz",
    5: "250 Hz",
    6: "125 Hz",
}

LED_MODE_MAP: dict[int, str] = {
    0: "Off",
    1: "Constant",
    2: "Breathing",
    3: "Neon",
    4: "Wave",
    5: "Ripple",
    6: "Raindrop",
    7: "Snake",
    8: "Reactive",
    9: "Converge",
    10: "Sine Wave",
    11: "Kaleidoscope",
    12: "Line Wave",
    13: "User Picture",
    14: "Laser",
    15: "Circle Wave",
    16: "Rainbow",
    17: "Rain Down",
    18: "Meteor",
    19: "Reactive Off",
}

KEY_BASE_MODE_MAP: dict[int, str] = {
    0: "Normal",
    1: "RapidTrigger(legacy)",
    2: "DKS",
    3: "ModTap",
    4: "ToggleHold",
    5: "ToggleDots",
    7: "SnapTap",
}

HID_KEY_NAMES: dict[int, str] = {
    0x04: "A",
    0x05: "B",
    0x06: "C",
    0x07: "D",
    0x08: "E",
    0x09: "F",
    0x0A: "G",
    0x0B: "H",
    0x0C: "I",
    0x0D: "J",
    0x0E: "K",
    0x0F: "L",
    0x10: "M",
    0x11: "N",
    0x12: "O",
    0x13: "P",
    0x14: "Q",
    0x15: "R",
    0x16: "S",
    0x17: "T",
    0x18: "U",
    0x19: "V",
    0x1A: "W",
    0x1B: "X",
    0x1C: "Y",
    0x1D: "Z",
    0x1E: "1",
    0x1F: "2",
    0x20: "3",
    0x21: "4",
    0x22: "5",
    0x23: "6",
    0x24: "7",
    0x25: "8",
    0x26: "9",
    0x27: "0",
    0x28: "Enter",
    0x29: "Esc",
    0x2A: "Backspace",
    0x2B: "Tab",
    0x2C: "Space",
    0x39: "CapsLock",
    0xE0: "LCtrl",
    0xE1: "LShift",
    0xE2: "LAlt",
    0xE3: "LWin",
    0xE4: "RCtrl",
    0xE5: "RShift",
    0xE6: "RAlt",
    0xE7: "RWin",
}

# GET_MULTI_MAGNETISM (0xE5) 子指令清單：(subcmd, 名稱, 頁數, 項目位元組寬度)
MAGNETISM_SUBCMDS: tuple[tuple[int, str, int, int], ...] = (
    (0x00, "press_travel", 3, 2),
    (0x01, "lift_travel", 3, 2),
    (0x02, "rt_press", 3, 2),
    (0x03, "rt_lift", 3, 2),
    (0x04, "dks_travel", 6, 4),
    (0x05, "modtap_time", 2, 1),
    (0x06, "bottom_deadzone", 3, 2),
    (0x07, "key_mode", 2, 1),
    (0x09, "snaptap_partner", 2, 1),
    (0x0A, "dks_modes", 8, 1),
    (0xFB, "top_deadzone", 3, 2),
    (0xFE, "calibration_ref", 3, 2),
)


def decode_u16_pages(pages_hex: list[str], count: int = 84) -> list[int]:
    """將多個 64-byte hex 頁解碼為 u16 little-endian 數值陣列。"""
    raw = b"".join(bytes.fromhex(p) for p in pages_hex)
    limit = min(count, len(raw) // 2)
    return list(struct.unpack_from(f"<{limit}H", raw, 0))


def decode_u8_pages(pages_hex: list[str], count: int = 84) -> list[int]:
    """將多個 64-byte hex 頁解碼為 u8 數值陣列。"""
    raw = b"".join(bytes.fromhex(p) for p in pages_hex)
    return list(raw[:count])


def decode_led_param(payload: bytes) -> dict[str, Any]:
    """解碼 GET_LEDPARAM (0x87) 回應。"""
    mode = payload[1]
    speed = payload[2]
    brightness = payload[3]
    options = payload[4]
    return {
        "mode_id": mode,
        "mode_name": LED_MODE_MAP.get(mode, f"Mode_{mode}"),
        "speed_raw": speed,
        "brightness": brightness,
        "options_hex": f"0x{options:02X}",
        "dazzle": (options & 0x0F) == 8,
        "rgb": [payload[5], payload[6], payload[7]],
    }


def decode_kb_options(payload: bytes) -> dict[str, Any]:
    """解碼 GET_KBOPTION (0x89) 回應。"""
    return {
        "os_mode_raw": payload[1],
        "fn_layer": payload[2],
        "anti_mistouch": bool(payload[3]),
        "rt_stability_level": payload[4],
        "wasd_arrow_swap": bool(payload[5]),
    }


def collect_readonly_backup(device: DetectedDevice, query: QueryFn) -> dict[str, Any]:
    """以純唯讀 GET_* 指令收集裝置目前所有可讀取的板載設定。"""
    raw_cmds: dict[str, str] = {}

    single_queries: tuple[tuple[str, int, bytes, bool], ...] = (
        ("get_infor", 0x8F, b"", False),
        ("get_rev", 0x80, b"", False),
        ("get_report", 0x83, b"", False),
        ("get_profile", 0x84, b"", False),
        ("get_led_on", 0x85, b"", False),
        ("get_debounce", 0x86, b"", False),
        # 實測 v309：GET_LEDPARAM / GET_SLEDPARAM 查詢封包採用 Bit7 校驗和
        ("get_led_param", 0x87, b"", False),
        ("get_sled_param", 0x88, b"", False),
        ("get_kb_option", 0x89, b"", False),
        ("get_sleep_time", 0x91, b"", False),
        ("get_auto_os", 0x97, b"", False),
        ("get_sku", 0xD0, b"", False),
        ("get_feature_list", 0xE6, b"", False),
    )

    single_bytes: dict[str, bytes] = {}
    for name, opcode, args, bit8 in single_queries:
        resp = query(opcode, args, bit8)
        single_bytes[name] = resp
        raw_cmds[name] = resp.hex()

    parsed_infor = parse_get_infor(single_bytes["get_infor"])
    dev_id = parsed_infor[0] if parsed_infor else None
    fw_version = parsed_infor[1] if parsed_infor else None

    # 目前作用中 Profile 的磁軸設定（0xE5）
    magnetism_raw: dict[str, list[str]] = {}
    for subcmd, name, pages, _width in MAGNETISM_SUBCMDS:
        page_list: list[str] = []
        for page in range(pages):
            resp = query(0xE5, bytes([subcmd, 0x01, page]), False)
            page_list.append(resp.hex())
        magnetism_raw[name] = page_list

    # 4 組 Profile × 4 層 Keymatrix（0x8A，純唯讀指定 profile，不切換目前 profile）
    keymatrix_raw: dict[str, dict[str, list[str]]] = {}
    for profile in range(4):
        layers: dict[str, list[str]] = {}
        for layer in range(4):
            pages_list: list[str] = []
            for page in range(6):
                resp = query(0x8A, bytes([profile, 0xFF, page, layer]), False)
                pages_list.append(resp.hex())
            layers[f"layer_{layer}"] = pages_list
        keymatrix_raw[f"profile_{profile}"] = layers

    # Win / Mac Fn 層（0x90）
    fn_raw: dict[str, dict[str, list[str]]] = {}
    for sys_id, sys_name in ((0, "win"), (1, "mac")):
        profs: dict[str, list[str]] = {}
        for profile in range(4):
            pages_list = []
            for page in range(6):
                resp = query(0x90, bytes([sys_id, profile, 0xFF, page]), False)
                pages_list.append(resp.hex())
            profs[f"profile_{profile}"] = pages_list
        fn_raw[sys_name] = profs

    # UserPic 逐鍵顏色頁（0x8C）
    userpic_raw: list[str] = []
    for page in range(7):
        resp = query(0x8C, bytes([page]), False)
        userpic_raw.append(resp.hex())

    # 解碼人類可讀摘要
    report_resp = single_bytes["get_report"]
    # 某些韌體將回報率代碼放在 byte 1 或 byte 2，同時保留兩者以便判讀
    rate_b1, rate_b2 = report_resp[1], report_resp[2]

    press_vals = decode_u16_pages(magnetism_raw["press_travel"], 84)
    lift_vals = decode_u16_pages(magnetism_raw["lift_travel"], 84)
    rt_press_vals = decode_u16_pages(magnetism_raw["rt_press"], 84)
    rt_lift_vals = decode_u16_pages(magnetism_raw["rt_lift"], 84)
    bottom_dz_vals = decode_u16_pages(magnetism_raw["bottom_deadzone"], 84)
    top_dz_page0 = bytes.fromhex(magnetism_raw["top_deadzone"][0])
    top_dz_supported = top_dz_page0[:2] != bytes([0xE5, 0xFB])
    top_dz_vals = decode_u16_pages(magnetism_raw["top_deadzone"], 84) if top_dz_supported else []
    key_modes = decode_u8_pages(magnetism_raw["key_mode"], 84)
    snaptap_vals = decode_u8_pages(magnetism_raw["snaptap_partner"], 84)

    active_profile = single_bytes["get_profile"][1]
    km_key = f"profile_{active_profile}"
    km_pages = keymatrix_raw.get(km_key, keymatrix_raw["profile_0"])["layer_0"]
    km_raw = b"".join(bytes.fromhex(p) for p in km_pages)

    customized_keys: list[dict[str, Any]] = []
    for idx in range(84):
        mode = key_modes[idx]
        pr = press_vals[idx]
        lf = lift_vals[idx]
        rtp = rt_press_vals[idx]
        rtl = rt_lift_vals[idx]
        bdz = bottom_dz_vals[idx]
        if (mode & 0x80) or (mode & 0x07) or pr not in (0, 200) or rtp not in (0, 50):
            entry = km_raw[idx * 4 : idx * 4 + 4]
            if len(entry) == 4 and entry[0] == 0:
                key_label = HID_KEY_NAMES.get(entry[2], f"HID_0x{entry[2]:02X}")
            else:
                key_label = f"special({entry.hex()})"
            customized_keys.append(
                {
                    "site": idx,
                    "key": key_label,
                    "mode_hex": f"0x{mode:02X}",
                    "rt_enabled": bool(mode & 0x80),
                    "base_mode": KEY_BASE_MODE_MAP.get(mode & 0x07, f"0x{mode & 0x07:02X}"),
                    "press_cmm": pr,
                    "lift_cmm": lf,
                    "rt_press_cmm": rtp,
                    "rt_lift_cmm": rtl,
                    "bottom_deadzone_cmm": bdz,
                }
            )

    summary = {
        "active_profile": active_profile,
        "polling_rate_raw": [rate_b1, rate_b2],
        "polling_rate_guess": POLLING_RATE_MAP.get(rate_b2, f"code({rate_b1},{rate_b2})"),
        "led_on_raw": single_bytes["get_led_on"][1],
        "debounce_raw": single_bytes["get_debounce"][1],
        "led_param": decode_led_param(single_bytes["get_led_param"]),
        "kb_option": decode_kb_options(single_bytes["get_kb_option"]),
        "sleep_time_raw": list(single_bytes["get_sleep_time"][1:10]),
        "top_deadzone_supported": top_dz_supported,
        "customized_magnetism_keys": customized_keys,
        "magnetism_active_profile_decoded": {
            "press_travel": press_vals,
            "lift_travel": lift_vals,
            "rt_press": rt_press_vals,
            "rt_lift": rt_lift_vals,
            "bottom_deadzone": bottom_dz_vals,
            "top_deadzone": top_dz_vals,
            "key_mode": key_modes,
            "snaptap_partner": snaptap_vals,
        },
    }

    return {
        "schema_version": 1,
        "readonly_capture": True,
        "captured_at_utc": datetime.now(UTC).isoformat(),
        "device": {
            "hidraw": str(device.hidraw_path),
            "vid": f"0x{device.vid:04X}",
            "pid": f"0x{device.pid:04X}",
            "hid_name": device.hid_name,
            "dev_id": dev_id,
            "fw_version": fw_version,
        },
        "note": (
            "本備份為純唯讀擷取（未切換 Profile）。"
            "magnetism 欄位對應擷取當下作用中的 active_profile；"
            "若其他 Profile 亦有獨立磁軸設定，建議切換後另存一份備份。"
        ),
        "summary": summary,
        "raw": {
            "single_commands": raw_cmds,
            "magnetism": magnetism_raw,
            "keymatrix": keymatrix_raw,
            "fn": fn_raw,
            "userpic": userpic_raw,
        },
    }


def backup_device_to_file(device: DetectedDevice, output_path: Path) -> dict[str, Any]:
    """對實機執行純唯讀備份並寫入 JSON 檔案。"""

    def _query(opcode: int, args: bytes, bit8: bool) -> bytes:
        return read_only_query(device.hidraw_path, opcode, args, checksum_bit8=bit8)

    data = collect_readonly_backup(device, _query)
    output_path.parent.mkdir(parents=True, exist_ok=True)
    output_path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    return data


def format_backup_summary(data: dict[str, Any]) -> str:
    """將備份內容整理為易於人工檢視的繁體中文摘要。"""
    dev = data["device"]
    s = data["summary"]
    led = s["led_param"]
    opt = s["kb_option"]
    mag = s["magnetism_active_profile_decoded"]

    press_unique = sorted({v for v in mag["press_travel"] if v != 0})
    lift_unique = sorted({v for v in mag["lift_travel"] if v != 0})
    rt_p_unique = sorted({v for v in mag["rt_press"] if v != 0})
    rt_l_unique = sorted({v for v in mag["rt_lift"] if v != 0})
    bdz_unique = sorted({v for v in mag["bottom_deadzone"] if v != 0})
    tdz_supported = bool(s.get("top_deadzone_supported", False))
    tdz_unique = sorted({v for v in mag["top_deadzone"] if v != 0}) if tdz_supported else []

    rt_keys = [i for i, m in enumerate(mag["key_mode"]) if (m & 0x80) != 0]
    special_mode_keys = [
        (i, KEY_BASE_MODE_MAP.get(m & 0x07, f"0x{m:02X}"), bool(m & 0x80))
        for i, m in enumerate(mag["key_mode"])
        if (m & 0x07) != 0
    ]
    snaptap_keys = [(i, p) for i, p in enumerate(mag["snaptap_partner"]) if p not in (0, 0xFF)]
    customized = s.get("customized_magnetism_keys", [])

    lines = [
        "=== 板載配置純唯讀備份摘要 ===",
        f"裝置：{dev['hid_name']} ({dev['vid']}:{dev['pid']})"
        f" | dev_id={dev['dev_id']} | 版本={dev['fw_version']}",
        f"目前作用中 Profile：{s['active_profile']}",
        f"回報率（raw={s['polling_rate_raw']}）：{s['polling_rate_guess']}",
        f"LED 狀態（raw={s['led_on_raw']}）：模式={led['mode_name']} (id={led['mode_id']}), "
        f"亮度={led['brightness']}, 速度raw={led['speed_raw']}, "
        f"RGB={led['rgb']}, 炫彩={led['dazzle']}",
        f"鍵盤選項：Fn層={opt['fn_layer']}, 防誤觸={opt['anti_mistouch']}, "
        f"RT穩定度={opt['rt_stability_level']}, WASD/方向鍵互換={opt['wasd_arrow_swap']}",
        f"Debounce raw：{s['debounce_raw']} | Sleep raw：{s['sleep_time_raw']}",
        "--- 當前 Profile 磁軸設定統計（0xE5，84 掃描點）---",
        f"  觸發深度（press_travel 非零值集合）：{press_unique}",
        f"  釋放深度（lift_travel 非零值集合） ：{lift_unique}",
        f"  RT 下壓靈敏度（rt_press 非零值集合）：{rt_p_unique}",
        f"  RT 抬起靈敏度（rt_lift 非零值集合） ：{rt_l_unique}",
        f"  底部死區（bottom_deadzone 非零集合）：{bdz_unique}",
        "  頂部死區（top_deadzone）            ："
        + (str(tdz_unique) if tdz_supported else "本韌體版本不支援 (0xFB)"),
        f"  啟用 Rapid Trigger (0x80) 鍵位數    ：{len(rt_keys)} 鍵",
        f"  進階模式（DKS/ModTap/Toggle/SnapTap）：{len(special_mode_keys)} 鍵"
        + (f" -> {special_mode_keys[:10]}" if special_mode_keys else ""),
        f"  SnapTap 有效配對數                  ：{len(snaptap_keys)} 鍵"
        + (f" -> {snaptap_keys[:10]}" if snaptap_keys else ""),
    ]
    if customized:
        lines.append("--- 客製化磁軸鍵位明細 ---")
        for item in customized:
            lines.append(
                f"  site {item['site']:2d} ({item['key']:<9}): "
                f"RT={item['rt_enabled']} press={item['press_cmm'] / 100:.2f}mm "
                f"lift={item['lift_cmm'] / 100:.2f}mm "
                f"rt_p={item['rt_press_cmm'] / 100:.2f}mm "
                f"rt_l={item['rt_lift_cmm'] / 100:.2f}mm "
                f"bdz={item['bottom_deadzone_cmm'] / 100:.2f}mm"
            )
    return "\n".join(lines)
