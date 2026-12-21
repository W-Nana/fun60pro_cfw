"""RY5088 / MonsGeek FUN60 Pro 板載配置還原與前後比對驗證工具。"""

from __future__ import annotations

import fcntl
import json
import os
import struct
import time
from collections.abc import Callable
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

SendFrameFn = Callable[[bytes], None]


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


def build_restore_frames(backup_data: dict[str, Any]) -> list[tuple[str, bytes]]:
    """根據備份 JSON 產生還原 0x08028000 與 0x08033800..0x080377FF 所需之全部 SET_* 封包。"""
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

    # 睡眠時間（若備份內有非零值，依原位元組還原於 byte 8..15）
    sleep_raw = bytes.fromhex(raw_single["get_sleep_time"])
    if any(b != 0 for b in sleep_raw[8:16]):
        sleep_buf = bytearray(build_vendor_cmd_bit7(0x11))
        sleep_buf[8:16] = sleep_raw[8:16]
        frames.append(("SET_SLEEPTIME", bytes(sleep_buf)))

    # 2. 還原當前 Profile 84 掃描點之磁軸參數（依序寫入 press/lift/rt_press/rt_lift/bdz/key_mode）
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

    return frames


def restore_backup_to_device(
    device: DetectedDevice,
    backup_data: dict[str, Any],
    *,
    delay_s: float = 0.012,
    commit_delay_s: float = 0.06,
) -> int:
    """將備份 JSON 內的主設定與磁軸設定寫回處於正常模式之原廠鍵盤，回傳寫入封包總數。"""
    frames = build_restore_frames(backup_data)
    fd = os.open(str(device.hidraw_path), os.O_RDWR)
    try:
        for _name, frame in frames:
            tx = bytearray(65)
            tx[0] = 0x00
            tx[1:] = frame
            fcntl.ioctl(fd, _hidiocsfeature(len(tx)), tx)
            # 若為 commit 封包或全域設定封包，給予較充裕的 EFC 寫入時間
            is_commit = (frame[0] == 0x65 and frame[4] == 1) or frame[0] != 0x65
            time.sleep(commit_delay_s if is_commit else delay_s)
    finally:
        os.close(fd)
    return len(frames)


def compare_backups(before: dict[str, Any], after: dict[str, Any]) -> list[str]:
    """比對刷機前後兩份備份的核心設定、磁軸參數與 Keymatrix，回傳差異項目清單。"""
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
    if before["raw"]["fn"] != after["raw"]["fn"]:
        diffs.append("raw.fn: Fn 層映射表存在差異")

    return diffs


def restore_and_verify(
    device: DetectedDevice,
    backup_path: Path,
) -> tuple[int, list[str], dict[str, Any]]:
    """執行設定還原後立刻重新以純唯讀方式擷取現況並逐項比對。"""
    before = json.loads(backup_path.read_text(encoding="utf-8"))
    sent_count = restore_backup_to_device(device, before)
    time.sleep(0.25)

    def _query(opcode: int, args: bytes, bit8: bool) -> bytes:
        return read_only_query(device.hidraw_path, opcode, args, checksum_bit8=bit8)

    after = collect_readonly_backup(device, _query)
    diffs = compare_backups(before, after)
    return sent_count, diffs, after
