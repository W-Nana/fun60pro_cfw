"""RY5088 / MonsGeek FUN60 Pro 板載配置還原與前後比對驗證工具。"""

from __future__ import annotations

import fcntl
import json
import os
import struct
import time
from pathlib import Path
from typing import Any

from .backup import collect_readonly_backup
from .probe import (
    DetectedDevice,
    _hidiocsfeature,
    build_vendor_cmd_bit7,
    build_vendor_cmd_bit8,
    read_only_query,
)


def build_set_led_param_frame(raw_get_led_hex: str) -> bytes:
    """由 GET_LEDPARAM (0x87) 原始回應轉換為 SET_LEDPARAM (0x07, Bit8 校驗和) 封包。"""
    raw = bytes.fromhex(raw_get_led_hex)
    if len(raw) < 8:
        raise ValueError("GET_LEDPARAM 原始回應長度不足。")
    return build_vendor_cmd_bit8(0x07, raw[1:8])


def build_set_multi_magnetism_per_key_frame(
    sub_cmd: int,
    key_index: int,
    payload: bytes,
    *,
    commit: bool,
) -> bytes:
    """組裝 SET_MULTI_MAGNETISM (0x65) 單鍵寫入封包（flag=0，Bit7 校驗和）。"""
    buf = bytearray(64)
    buf[0] = 0x65
    buf[1] = sub_cmd & 0xFF
    buf[2] = 0x00  # flag=0: per-key simple form
    buf[3] = key_index & 0xFF
    buf[4] = 0x01 if commit else 0x00
    buf[5] = 0x00
    buf[6] = 0x00
    buf[7] = (0xFF - (sum(buf[:7]) & 0xFF)) & 0xFF
    buf[8 : 8 + len(payload)] = payload
    return bytes(buf)


def build_set_keymatrix_frame(
    profile: int,
    key_index: int,
    layer: int,
    config_4b: bytes,
    *,
    enabled: bool = True,
) -> bytes:
    """組裝 SET_KEYMATRIX (0x0A) 單鍵寫入封包（Bit7 校驗和）。"""
    if len(config_4b) != 4:
        raise ValueError("Keymatrix 單鍵設定必須為 4 bytes。")
    buf = bytearray(64)
    buf[0] = 0x0A
    buf[1] = profile & 0xFF
    buf[2] = key_index & 0xFF
    buf[3] = 0x00
    buf[4] = 0x00
    buf[5] = 0x01 if enabled else 0x00
    buf[6] = layer & 0xFF
    buf[7] = (0xFF - (sum(buf[:7]) & 0xFF)) & 0xFF
    buf[8:12] = config_4b
    return bytes(buf)


def build_set_fn_frame(
    fn_sys: int,
    profile: int,
    key_index: int,
    config_4b: bytes,
) -> bytes:
    """組裝 SET_FN (0x10) 單鍵寫入封包（Bit7 校驗和）。"""
    if len(config_4b) != 4:
        raise ValueError("Fn 單鍵設定必須為 4 bytes。")
    buf = bytearray(64)
    buf[0] = 0x10
    buf[1] = fn_sys & 0xFF
    buf[2] = profile & 0xFF
    buf[3] = key_index & 0xFF
    buf[4] = 0x00
    buf[5] = 0x00
    buf[6] = 0x00
    buf[7] = (0xFF - (sum(buf[:7]) & 0xFF)) & 0xFF
    buf[8:12] = config_4b
    return bytes(buf)


def build_restore_frames(
    backup_data: dict[str, Any],
    current_data: dict[str, Any] | None = None,
) -> list[tuple[str, bytes]]:
    """根據備份 JSON 產生還原主設定頁、磁軸、Keymatrix 與 Fn 層所需之 SET_* 封包。

    若提供 current_data，針對 Keymatrix 與 Fn 層僅寫入與現況不同的鍵位，避免多餘的 Flash 擦寫。
    """
    frames: list[tuple[str, bytes]] = []
    raw_single = backup_data["raw"]["single_commands"]
    summary = backup_data["summary"]
    mag = summary["magnetism_active_profile_decoded"]

    # 1. Profile、回報率、LED on/off、Debounce、LED 參數、鍵盤選項、睡眠計時
    active_profile = int(summary["active_profile"])
    frames.append(("SET_PROFILE", build_vendor_cmd_bit7(0x04, bytes([active_profile]))))

    rate_raw = summary["polling_rate_raw"]
    frames.append(("SET_REPORT", build_vendor_cmd_bit7(0x03, bytes([rate_raw[0], rate_raw[1]]))))

    led_on = int(summary["led_on_raw"])
    frames.append(("SET_LED_ON", build_vendor_cmd_bit7(0x05, bytes([led_on]))))

    debounce = int(summary["debounce_raw"])
    frames.append(("SET_DEBOUNCE", build_vendor_cmd_bit7(0x06, bytes([debounce]))))

    frames.append(("SET_LED_PARAM", build_set_led_param_frame(raw_single["get_led_param"])))

    kb_opt_raw = bytes.fromhex(raw_single["get_kb_option"])
    frames.append(("SET_KBOPTION", build_vendor_cmd_bit7(0x09, kb_opt_raw[1:7])))

    sleep_raw = bytes.fromhex(raw_single["get_sleep_time"])
    if any(b != 0 for b in sleep_raw[8:16]):
        sleep_buf = bytearray(build_vendor_cmd_bit7(0x11))
        sleep_buf[8:16] = sleep_raw[8:16]
        frames.append(("SET_SLEEPTIME", bytes(sleep_buf)))

    # 2. 還原當前 Profile 84 掃描點之磁軸參數
    u16_tables: tuple[tuple[int, str, list[int]], ...] = (
        (0x00, "press_travel", mag["press_travel"]),
        (0x01, "lift_travel", mag["lift_travel"]),
        (0x02, "rt_press", mag["rt_press"]),
        (0x03, "rt_lift", mag["rt_lift"]),
        (0x06, "bottom_deadzone", mag["bottom_deadzone"]),
    )

    for sub_cmd, label, values in u16_tables:
        for idx, val in enumerate(values):
            payload = struct.pack("<H", int(val))
            is_last = idx == len(values) - 1
            frames.append(
                (
                    f"SET_MAG_{label}[{idx}]",
                    build_set_multi_magnetism_per_key_frame(
                        sub_cmd, idx, payload, commit=is_last
                    ),
                )
            )

    key_modes: list[int] = mag["key_mode"]
    for idx, mode_val in enumerate(key_modes):
        is_last = idx == len(key_modes) - 1
        frames.append(
            (
                f"SET_MAG_key_mode[{idx}]",
                build_set_multi_magnetism_per_key_frame(
                    0x07, idx, bytes([int(mode_val) & 0xFF]), commit=is_last
                ),
            )
        )

    # 3. 還原 Keymatrix（4 Profile × 4 Layer × 84 掃描點）
    b_km = backup_data["raw"]["keymatrix"]
    c_km = current_data["raw"]["keymatrix"] if current_data is not None else None
    for profile in range(4):
        for layer in range(4):
            b_raw = b"".join(bytes.fromhex(p) for p in b_km[f"profile_{profile}"][f"layer_{layer}"])
            c_raw = (
                b"".join(bytes.fromhex(p) for p in c_km[f"profile_{profile}"][f"layer_{layer}"])
                if c_km is not None
                else None
            )
            for idx in range(84):
                entry = b_raw[idx * 4 : idx * 4 + 4]
                if len(entry) < 4:
                    continue
                if c_raw is not None and c_raw[idx * 4 : idx * 4 + 4] == entry:
                    continue
                if c_raw is None and entry == b"\x00\x00\x00\x00":
                    continue
                frames.append(
                    (
                        f"SET_KEYMATRIX[p{profile},l{layer},{idx}]",
                        build_set_keymatrix_frame(profile, idx, layer, entry, enabled=True),
                    )
                )

    # 4. 還原 Win/Mac Fn 層（若備份內為有效非全零表且與現況有差異）
    b_fn = backup_data["raw"]["fn"]
    c_fn = current_data["raw"]["fn"] if current_data is not None else None
    for sys_id, sys_name in ((0, "win"), (1, "mac")):
        for profile in range(4):
            b_raw = b"".join(bytes.fromhex(p) for p in b_fn[sys_name][f"profile_{profile}"])
            # 備份為全零代表原本未自訂此組 Fn 表，保留原廠預設即可
            if not any(b_raw):
                continue
            c_raw = (
                b"".join(bytes.fromhex(p) for p in c_fn[sys_name][f"profile_{profile}"])
                if c_fn is not None
                else None
            )
            for idx in range(84):
                entry = b_raw[idx * 4 : idx * 4 + 4]
                if len(entry) < 4:
                    continue
                if c_raw is not None and c_raw[idx * 4 : idx * 4 + 4] == entry:
                    continue
                frames.append(
                    (
                        f"SET_FN[{sys_name},p{profile},{idx}]",
                        build_set_fn_frame(sys_id, profile, idx, entry),
                    )
                )

    return frames


def restore_backup_to_device(
    device: DetectedDevice,
    backup_data: dict[str, Any],
    *,
    current_data: dict[str, Any] | None = None,
    delay_s: float = 0.015,
    commit_delay_s: float = 0.35,
) -> int:
    """將備份 JSON 內的主設定、磁軸、Keymatrix 與 Fn 寫回正常模式原廠鍵盤。"""
    frames = build_restore_frames(backup_data, current_data=current_data)
    fd = os.open(str(device.hidraw_path), os.O_RDWR)
    try:
        for _name, frame in frames:
            tx = bytearray(65)
            tx[0] = 0x00
            tx[1:] = frame
            fcntl.ioctl(fd, _hidiocsfeature(len(tx)), tx)
            # 磁軸表最後一筆 commit=1、Keymatrix、Fn 與全域設定皆會觸發 Flash 寫頁，需足夠等待時間
            is_flash_commit = (
                (frame[0] == 0x65 and frame[4] == 1)
                or frame[0] in (0x0A, 0x10)
                or frame[0] != 0x65
            )
            time.sleep(commit_delay_s if is_flash_commit else delay_s)
    finally:
        os.close(fd)
    return len(frames)


def compare_backups(before: dict[str, Any], after: dict[str, Any]) -> list[str]:
    """比對刷機前後兩份備份的核心設定、磁軸參數、Keymatrix 與非空 Fn 層。"""
    diffs: list[str] = []

    for field in ("dev_id", "fw_version"):
        if before["device"].get(field) != after["device"].get(field):
            diffs.append(
                f"device.{field}: 刷機前={before['device'].get(field)} != "
                f"還原後={after['device'].get(field)}"
            )

    bs = before["summary"]
    as_ = after["summary"]
    for field in (
        "active_profile",
        "polling_rate_raw",
        "led_on_raw",
        "debounce_raw",
        "led_param",
        "kb_option",
    ):
        if bs.get(field) != as_.get(field):
            diffs.append(f"summary.{field}: 刷機前={bs.get(field)} != 還原後={as_.get(field)}")

    bmag = bs["magnetism_active_profile_decoded"]
    amag = as_["magnetism_active_profile_decoded"]
    for table in (
        "press_travel",
        "lift_travel",
        "rt_press",
        "rt_lift",
        "bottom_deadzone",
        "key_mode",
    ):
        if bmag.get(table) != amag.get(table):
            mismatch_sites = [
                i
                for i, (bv, av) in enumerate(
                    zip(bmag.get(table, []), amag.get(table, []), strict=False)
                )
                if bv != av
            ]
            diffs.append(
                f"magnetism.{table}: 共 {len(mismatch_sites)} 個掃描點不同"
                f"（前 10 個：{mismatch_sites[:10]}）"
            )

    if before["raw"]["keymatrix"] != after["raw"]["keymatrix"]:
        diffs.append("raw.keymatrix: 鍵位映射表存在差異")

    for sys_name in ("win", "mac"):
        for profile in range(4):
            pkey = f"profile_{profile}"
            b_pages = before["raw"]["fn"][sys_name][pkey]
            a_pages = after["raw"]["fn"][sys_name][pkey]
            b_raw = b"".join(bytes.fromhex(p) for p in b_pages)
            if any(b_raw) and b_pages != a_pages:
                diffs.append(f"raw.fn.{sys_name}.{pkey}: Fn 層映射表存在差異")

    return diffs


def restore_and_verify(
    device: DetectedDevice,
    backup_path: Path,
) -> tuple[int, list[str], dict[str, Any]]:
    """先讀現況、精準寫回全部備份設定，再重新唯讀擷取並逐項比對。"""
    before = json.loads(backup_path.read_text(encoding="utf-8"))

    def _query(opcode: int, args: bytes, bit8: bool) -> bytes:
        return read_only_query(device.hidraw_path, opcode, args, checksum_bit8=bit8)

    current = collect_readonly_backup(device, _query)
    sent_count = restore_backup_to_device(device, before, current_data=current)
    time.sleep(0.50)

    after = collect_readonly_backup(device, _query)
    diffs = compare_backups(before, after)
    return sent_count, diffs, after
