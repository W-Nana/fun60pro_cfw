#!/usr/bin/env python3
"""
MonsGeek M1 V5 TMR — Stage 2 Wootility 8K CFW Control Panel & CLI
Exposes every firmware/hardware setting that Wootility cannot configure:
  - Global ADC Filter Shift (0 = Zero-Filter Raw .. 3 = Heavy EMA) & Polling Rate (0xAB/0xAC)
  - Hardware Matrix Scan Timing Tuner (col/mux settle, ADC sampletime, 4-stage us breakdown: 0xB6)
  - Live Latency Benchmark Stats & 8-Bucket Histogram (0xAF / 0xB4)
  - Thermal & VDDA Power Rail Telemetry (0xB7)
  - Live 82-Key Raw TMR ADC / Baseline / Bottom / Travel Heatmap & Per-Key Editor (0xB5 / 0xB2 / 0xA3 / 0xA4)
  - USB Gamepad Mode (Off / Classic / Xbox -> dynamic PID + soft reconnect) & NKRO/6KRO (19 / Out 0x07 / 25)
  - Profile Quick Switch, Tachyon Mode, 1-Click Optimal Presets (FPS+SOCD / CS2 / Typing),
    SOCD/SnapTap 8-Slot Editor (0xA8), Rappy Snappy Editor (0xAD), RGB Quick Control (0xA7)
  - Wootility Command Audit Log (0xB3), Flash Save (0xA2), Soft Reconnect (25), Bootloader (0x02)

Usage:
  python m1v5_control.py               # Launch local dark Web UI (http://127.0.0.1:8765) and open browser
  python m1v5_control.py status        # Print full hardware/firmware/profile status in terminal
  python m1v5_control.py filter 0      # Set non-Tachyon ADC filter shift (0..3)
  python m1v5_control.py gamepad off   # off | classic | xbox (saves + clean USB soft-reconnect)
  python m1v5_control.py profile 0     # Switch active profile (0..3)
  python m1v5_control.py tachyon on    # Toggle Tachyon mode on active profile (on | off)
  python m1v5_control.py save          # Commit config to Flash (0xA2)
"""
from __future__ import annotations

import argparse
import json
import site
import struct
import sys
import threading
import time
import urllib.parse
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from typing import Any

if hasattr(sys.stdout, "reconfigure"):
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")

sys.path.append(site.getusersitepackages())
import hid  # type: ignore

WOOT_VID = 0x31E3
WOOT_CHANNEL_UP = 0xFF55

# Exact 82-key MonsGeek M1 V5 TMR layout (logical index -> label, visual row, col, width units)
KEYS_82: list[tuple[int, str, int, float, float]] = [
    # Row 0 (14)
    (0, "Esc", 0, 0.0, 1.0), (1, "F1", 0, 1.25, 1.0), (2, "F2", 0, 2.25, 1.0), (3, "F3", 0, 3.25, 1.0),
    (4, "F4", 0, 4.25, 1.0), (5, "F5", 0, 5.5, 1.0), (6, "F6", 0, 6.5, 1.0), (7, "F7", 0, 7.5, 1.0),
    (8, "F8", 0, 8.5, 1.0), (9, "F9", 0, 9.75, 1.0), (10, "F10", 0, 10.75, 1.0), (11, "F11", 0, 11.75, 1.0),
    (12, "F12", 0, 12.75, 1.0), (13, "Del", 0, 14.0, 1.0),
    # Row 1 (15)
    (14, "`", 1, 0.0, 1.0), (15, "1", 1, 1.0, 1.0), (16, "2", 1, 2.0, 1.0), (17, "3", 1, 3.0, 1.0),
    (18, "4", 1, 4.0, 1.0), (19, "5", 1, 5.0, 1.0), (20, "6", 1, 6.0, 1.0), (21, "7", 1, 7.0, 1.0),
    (22, "8", 1, 8.0, 1.0), (23, "9", 1, 9.0, 1.0), (24, "0", 1, 10.0, 1.0), (25, "-", 1, 11.0, 1.0),
    (26, "=", 1, 12.0, 1.0), (27, "Bksp", 1, 13.0, 2.0), (28, "Home", 1, 15.25, 1.0),
    # Row 2 (15)
    (29, "Tab", 2, 0.0, 1.5), (30, "Q", 2, 1.5, 1.0), (31, "W", 2, 2.5, 1.0), (32, "E", 2, 3.5, 1.0),
    (33, "R", 2, 4.5, 1.0), (34, "T", 2, 5.5, 1.0), (35, "Y", 2, 6.5, 1.0), (36, "U", 2, 7.5, 1.0),
    (37, "I", 2, 8.5, 1.0), (38, "O", 2, 9.5, 1.0), (39, "P", 2, 10.5, 1.0), (40, "[", 2, 11.5, 1.0),
    (41, "]", 2, 12.5, 1.0), (42, "\\", 2, 13.5, 1.5), (43, "PgUp", 2, 15.25, 1.0),
    # Row 3 (14)
    (44, "Caps", 3, 0.0, 1.75), (45, "A", 3, 1.75, 1.0), (46, "S", 3, 2.75, 1.0), (47, "D", 3, 3.75, 1.0),
    (48, "F", 3, 4.75, 1.0), (49, "G", 3, 5.75, 1.0), (50, "H", 3, 6.75, 1.0), (51, "J", 3, 7.75, 1.0),
    (52, "K", 3, 8.75, 1.0), (53, "L", 3, 9.75, 1.0), (54, ";", 3, 10.75, 1.0), (55, "'", 3, 11.75, 1.0),
    (56, "Enter", 3, 12.75, 2.25), (57, "PgDn", 3, 15.25, 1.0),
    # Row 4 (14)
    (58, "LShift", 4, 0.0, 2.25), (59, "Z", 4, 2.25, 1.0), (60, "X", 4, 3.25, 1.0), (61, "C", 4, 4.25, 1.0),
    (62, "V", 4, 5.25, 1.0), (63, "B", 4, 6.25, 1.0), (64, "N", 4, 7.25, 1.0), (65, "M", 4, 8.25, 1.0),
    (66, ",", 4, 9.25, 1.0), (67, ".", 4, 10.25, 1.0), (68, "/", 4, 11.25, 1.0), (69, "RShift", 4, 12.25, 1.75),
    (70, "Up", 4, 14.25, 1.0), (71, "End", 4, 15.25, 1.0),
    # Row 5 (10)
    (72, "LCtrl", 5, 0.0, 1.25), (73, "Win", 5, 1.25, 1.25), (74, "LAlt", 5, 2.5, 1.25),
    (75, "Space", 5, 3.75, 6.25), (76, "RAlt", 5, 10.0, 1.0), (77, "Fn", 5, 11.0, 1.0),
    (78, "RCtrl", 5, 12.0, 1.0), (79, "Left", 5, 13.25, 1.0), (80, "Down", 5, 14.25, 1.0),
    (81, "Right", 5, 15.25, 1.0),
]
KEY_NAMES = {k[0]: k[1] for k in KEYS_82}

SOCD_MODES = {
    0: "Off",
    1: "Last Input (Snap Tap)",
    2: "Neutral",
    3: "First Input",
    4: "Priority A",
    5: "Priority B",
}

RGB_EFFECTS = {
    0: "Off",
    1: "Solid",
    2: "Breathing",
    3: "Rainbow Wave",
    4: "Reactive Ripple",
    5: "Travel Gradient",
}

ADC_SAMPLETIME_LABELS = {
    0: "0 (1.5 cyc)",
    1: "1 (7.5 cyc)",
    2: "2 (13.5 cyc)",
    3: "3 (28.5 cyc)",
    4: "4 (41.5 cyc — Safe Default)",
    5: "5 (55.5 cyc)",
    6: "6 (71.5 cyc)",
}

SWITCH_NAMES = {
    0: "Wooting Lekker V1/V2 (4.00 mm)",
    1: "Wooting Lekker Tikken (4.00 mm)",
    2: "Gateron Jade (3.30 mm)",
    3: "Geon Raw HE (3.40 mm)",
    6: "TTC King / Magneto (3.50 mm)",
    10: "Gateron Jade Pro (3.40 mm)",
    28: "Akko Astrolink (3.40 mm — Stock M1 V5 TMR)",
    33: "Gateron Jade Max (3.50 mm)",
}


def _cmm_to_woot(cmm: int) -> int:
    return 16384 + round(cmm * 4096 / 100)


def _varint(v: int) -> bytes:
    out = bytearray()
    while True:
        b = v & 0x7F
        v >>= 7
        if v:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


class KeyboardClient:
    """Thread-safe, on-demand HID client (releases handle between requests so Wootility never contends)."""

    def __init__(self) -> None:
        self._lock = threading.Lock()

    def _find_channel(self) -> dict[str, Any]:
        devs = [d for d in hid.enumerate(WOOT_VID, 0) if d["usage_page"] == WOOT_CHANNEL_UP]
        if not devs:
            raise RuntimeError("M1 V5 TMR CFW keyboard not found (VID 0x31E3, UP 0xFF55)")
        return devs[0]

    def _with_dev(self, fn):
        with self._lock:
            info = self._find_channel()
            h = hid.device()
            h.open_path(info["path"])
            try:
                while h.read(512, 2):
                    pass
                return fn(h, info)
            finally:
                try:
                    h.close()
                except Exception:
                    pass

    @staticmethod
    def _rpc(h: hid.device, cmd: int, a0: int = 0, a1: int = 0, a2: int = 0, a3: int = 0) -> tuple[int, bytes]:
        buf = bytes([1, 0xD1, 0xDA, cmd, a0 & 0xFF, a1 & 0xFF, a2 & 0xFF, a3 & 0xFF])
        h.send_feature_report(list(buf))
        deadline = time.time() + 0.6
        while time.time() < deadline:
            r = bytes(h.read(512, 40))
            if len(r) >= 7 and r[1] == 0xD1 and r[2] == 0xDA and r[3] == cmd:
                plen = r[5] | (r[6] << 8)
                return r[4], r[7 : 7 + plen]
        raise TimeoutError(f"Timeout waiting for RPC cmd 0x{cmd:02X}")

    @staticmethod
    def _send_out_raw(h: hid.device, out_cmd: int, payload: bytes) -> None:
        hdr = bytes([0xD1, 0xDA, out_cmd]) + payload
        rid = 1 if len(hdr) <= 32 else (2 if len(hdr) <= 62 else 3)
        size = {1: 33, 2: 63, 3: 255}[rid]
        pkt = bytes([rid]) + hdr + b"\x00" * (size - 1 - len(hdr))
        h.write(list(pkt))
        time.sleep(0.015)

    @staticmethod
    def _send_out_pb(h: hid.device, out_cmd: int, flags: int, pb: bytes) -> None:
        payload = bytes([flags, len(pb) & 0xFF, (len(pb) >> 8) & 0xFF]) + pb
        KeyboardClient._send_out_raw(h, out_cmd, payload)

    def get_status(self) -> dict[str, Any]:
        all_devs = hid.enumerate(WOOT_VID, 0)
        gp_ifaces = sum(1 for d in all_devs if d["usage_page"] == 0x01 and d["usage"] == 0x05)

        def _work(h: hid.device, info: dict[str, Any]) -> dict[str, Any]:
            _, ver = self._rpc(h, 1)
            _, ds = self._rpc(h, 19)
            _, hs = self._rpc(h, 81)
            _, sc = self._rpc(h, 82, 0)
            _, ap = self._rpc(h, 0xA0)
            _, tach = self._rpc(h, 0xA9)
            _, pr = self._rpc(h, 0xAB)
            _, perf = self._rpc(h, 0xAF)
            _, bench = self._rpc(h, 0xB4, 0)
            _, st = self._rpc(h, 0xB6, 0)
            _, th = self._rpc(h, 0xB7)

            active_prof = ap[0] if ap else 0
            prof_names = []
            for p in range(4):
                _, meta = self._rpc(h, 55, p, 0)
                name = f"Profile {p + 1}"
                if len(meta) >= 2 and meta[0] == 0x0A:
                    nlen = meta[1]
                    if 2 + nlen <= len(meta):
                        try:
                            decoded = meta[2 : 2 + nlen].decode("utf-8", "ignore").strip()
                            if decoded:
                                name = decoded
                        except Exception:
                            pass
                prof_names.append(name)

            poll_hz, filter_shift = struct.unpack_from("<HB", pr, 0)
            last_us, peak_us, avg_us, scan_frames, kb_tx, perf_hz, perf_tach = struct.unpack_from("<IIIIIHB", perf, 0)
            b_min, b_max, b_avg, b_hw, b_sw, b_frames = struct.unpack_from("<6I", bench, 0)
            hist = list(struct.unpack_from("<8I", bench, 24))
            scol, smux, sstime, sdiv, _, ucol, ucb, umux, uadc = struct.unpack_from("<HHBBHIIII", st, 0)
            ct, rt, cv, rv, cshift, sscale, upd = struct.unpack_from("<hhHHhHI", th, 0)

            usb_mode = (ds[6] >> 1) & 0x03 if len(ds) >= 7 else 2
            gp_poll = (ds[6] >> 3) & 0x03 if len(ds) >= 7 else 2
            force_fs = (ds[0] >> 3) & 1 if len(ds) >= 1 else 0
            nkro = 1 - ((ds[0] >> 4) & 1) if len(ds) >= 1 else 1
            gp_mode_str = {0: "xbox", 1: "classic", 2: "off"}.get(usb_mode, "off")
            sw_type = sc[3] if (len(sc) >= 4 and sc[0] == 0x12 and sc[2] == 0x08) else 28
            sw_name = SWITCH_NAMES.get(sw_type, f"Switch #{sw_type}")

            return {
                "connected": True,
                "vid": f"0x{WOOT_VID:04X}",
                "pid": f"0x{info['product_id']:04X}",
                "product": info.get("product_string", ""),
                "fw_version": ".".join(str(x) for x in ver[:3]),
                "gamepad_hid_count": gp_ifaces,
                "active_profile": active_prof,
                "profile_names": prof_names,
                "tachyon": bool(tach[0]) if tach else False,
                "polling_hz": poll_hz,
                "hs_mode": bool(hs[0]) if hs else True,
                "switch_type": sw_type,
                "switch_name": sw_name,
                "adc_filter_shift": filter_shift,
                "effective_filter_shift": 0 if (tach and tach[0]) else filter_shift,
                "device_settings": {
                    "gamepad_mode": gp_mode_str,
                    "usb_mode_raw": usb_mode,
                    "gp_poll_raw": gp_poll,
                    "force_fs": bool(force_fs),
                    "nkro": bool(nkro),
                },
                "perf": {
                    "last_us": last_us,
                    "peak_us": peak_us,
                    "avg_us": avg_us,
                    "scan_frames": scan_frames,
                    "kb_tx_cnt": kb_tx,
                    "scan_hz": round(1_000_000 / max(1, b_avg)),
                },
                "bench": {
                    "min_us": b_min,
                    "max_us": b_max,
                    "avg_us": b_avg,
                    "hw_avg_us": b_hw,
                    "sw_avg_us": b_sw,
                    "frames": b_frames,
                    "hist": hist,
                },
                "scan_timing": {
                    "settle_col_cycles": scol,
                    "settle_col_us_x10": round(scol * 10 / 216),
                    "settle_mux_cycles": smux,
                    "settle_mux_us_x10": round(smux * 10 / 216),
                    "adc_sampletime": sstime,
                    "adc_div": sdiv,
                    "col_us": ucol,
                    "cb_us": ucb,
                    "mux_us": umux,
                    "adc_us": uadc,
                },
                "thermal": {
                    "temp_c": round(ct / 10.0, 1),
                    "ref_temp_c": round(rt / 10.0, 1),
                    "vdda_mv": cv,
                    "ref_vdda_mv": rv,
                    "drift_lsb": cshift,
                    "span_scale_permille": sscale,
                    "updates": upd,
                },
            }

        return self._with_dev(_work)

    def get_matrix_snapshot(self) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            _, raw_b = self._rpc(h, 0xB5, 0)
            _, base_b = self._rpc(h, 0xB5, 1)
            _, trv_b = self._rpc(h, 0xB5, 2)
            _, bot_b = self._rpc(h, 0xB5, 3)
            return {
                "raw": list(struct.unpack_from("<82H", raw_b, 0)),
                "baseline": list(struct.unpack_from("<82H", base_b, 0)),
                "travel_cmm": list(struct.unpack_from("<82H", trv_b, 0)),
                "bottom": list(struct.unpack_from("<82H", bot_b, 0)),
            }

        return self._with_dev(_work)

    def get_key_detail(self, key_idx: int) -> dict[str, Any]:
        if not (0 <= key_idx < 82):
            raise ValueError("key_idx must be 0..81")

        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            _, kh = self._rpc(h, 0xA3, key_idx)
            _, kr = self._rpc(h, 0xB2, key_idx)
            _, kb = self._rpc(h, 0xA5, key_idx)
            act, rel, rtp, rtl, tdz, bdz, flg = struct.unpack_from("<HHHHBBB", kh, 1)
            raw, base, bot, trv, pressed = struct.unpack_from("<HHHHB", kr, 1)
            base_kc, fn_kc, hold_kc, mode, hold_ms, fn2_kc, fn3_kc, dks_slot = struct.unpack_from("<BBBBHBBB", kb, 1)
            return {
                "key_idx": key_idx,
                "name": KEY_NAMES.get(key_idx, f"K{key_idx}"),
                "hall": {
                    "actuation_cmm": act,
                    "release_cmm": rel,
                    "rt_press_cmm": rtp,
                    "rt_release_cmm": rtl,
                    "top_deadzone_cmm": tdz,
                    "bottom_deadzone_cmm": bdz,
                    "rt_enable": bool(flg & 1),
                    "continuous_rt": bool(flg & 2),
                    "curve_id": (flg >> 2) & 3,
                },
                "sensor": {
                    "raw": raw,
                    "baseline": base,
                    "bottom": bot,
                    "span": max(0, base - bot),
                    "travel_cmm": trv,
                    "pressed": bool(pressed),
                },
                "binding": {
                    "base_keycode": base_kc,
                    "fn_keycode": fn_kc,
                    "fn2_keycode": fn2_kc,
                    "fn3_keycode": fn3_kc,
                    "hold_keycode": hold_kc,
                    "mode": mode,
                    "hold_delay_ms": hold_ms,
                    "dks_slot": dks_slot,
                },
            }

        return self._with_dev(_work)

    def set_key_hall(self, key_idx: int, act_cmm: int, rt_enable: bool, continuous_rt: bool, curve_id: int = 0) -> dict[str, Any]:
        flags = (1 if rt_enable else 0) | (2 if continuous_rt else 0) | ((curve_id & 3) << 2)

        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xA4, key_idx, flags, act_cmm & 0xFF, (act_cmm >> 8) & 0xFF)
            if st != 0x88:
                raise RuntimeError(f"SET_KEY_HALL failed: 0x{st:02X}")
            return {"ok": True}

        return self._with_dev(_work)

    def set_polling_and_filter(self, polling_hz: int, filter_shift: int) -> dict[str, Any]:
        if polling_hz not in (1000, 2000, 4000, 8000):
            raise ValueError("polling_hz must be 1000, 2000, 4000, or 8000")
        if not (0 <= filter_shift <= 3):
            raise ValueError("filter_shift must be 0..3")

        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, data = self._rpc(h, 0xAC, polling_hz & 0xFF, (polling_hz >> 8) & 0xFF, filter_shift, 0)
            if st != 0x88:
                raise RuntimeError(f"SET_POLLING_RATE failed: 0x{st:02X}")
            hz, fs = struct.unpack_from("<HB", data, 0)
            return {"ok": True, "polling_hz": hz, "adc_filter_shift": fs}

        return self._with_dev(_work)

    def set_device_settings(self, gamepad_mode: str, nkro: bool = True, force_fs: bool = False) -> dict[str, Any]:
        mode_map = {"xbox": 0, "classic": 1, "off": 2}
        if gamepad_mode not in mode_map:
            raise ValueError("gamepad_mode must be 'off', 'classic', or 'xbox'")
        usb_mode = mode_map[gamepad_mode]
        b0 = (0x08 if force_fs else 0x00) | (0x00 if nkro else 0x10)
        b6 = (usb_mode << 1) | ((1 if force_fs else 2) << 3)

        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            self._send_out_raw(h, 0x07, bytes([b0, 0x00, 0x00, 0x00, 0x11, 0x00, b6]))
            try:
                self._rpc(h, 25)  # SOFT_RESET -> flushes Flash & reconnects with new PID/bInterval
            except Exception:
                pass
            return {
                "ok": True,
                "reconnecting": True,
                "gamepad_mode": gamepad_mode,
                "nkro": nkro,
                "polling_hz": 1000 if force_fs else 8000,
            }

        res = self._with_dev(_work)
        time.sleep(1.3)
        return res

    def set_scan_timing(self, col_us_x10: int, mux_us_x10: int, adc_sampletime: int, reset_defaults: bool = False) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            if reset_defaults:
                st, data = self._rpc(h, 0xB6, 1, 0, 0, 4)
            else:
                st, data = self._rpc(h, 0xB6, 1, col_us_x10, mux_us_x10, adc_sampletime)
            if st != 0x88:
                raise RuntimeError(f"SCAN_TIMING rejected (status 0x{st:02X}) — check bounds col[10..120], mux[2..100], st[0..6]")
            scol, smux, sstime, sdiv, _, ucol, ucb, umux, uadc = struct.unpack_from("<HHBBHIIII", data, 0)
            return {
                "ok": True,
                "settle_col_cycles": scol,
                "settle_mux_cycles": smux,
                "adc_sampletime": sstime,
                "col_us": ucol,
                "cb_us": ucb,
                "mux_us": umux,
                "adc_us": uadc,
            }

        return self._with_dev(_work)

    def reset_bench(self) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xB4, 1)
            return {"ok": st == 0x88}

        return self._with_dev(_work)

    def set_active_profile(self, pidx: int) -> dict[str, Any]:
        if not (0 <= pidx < 4):
            raise ValueError("profile must be 0..3")

        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xA1, pidx)
            return {"ok": st == 0x88, "active_profile": pidx}

        return self._with_dev(_work)

    def set_tachyon(self, enabled: bool) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xAA, 1 if enabled else 0)
            return {"ok": st == 0x88, "tachyon": enabled}

        return self._with_dev(_work)

    def set_socd_pair(self, slot: int, key_a: int, key_b: int, mode: int) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xA8, slot, key_a, key_b, mode)
            if st != 0x88:
                raise RuntimeError(f"SET_SOCD_PAIR failed: 0x{st:02X}")
            return {"ok": True}

        return self._with_dev(_work)

    def set_rappy_pair(self, slot: int, key_a: int, key_b: int, enabled: bool, hyst_cmm: int = 5) -> dict[str, Any]:
        a3 = (0x80 if enabled else 0) | (hyst_cmm & 0x7F)

        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xAD, slot, key_a, key_b, a3)
            if st != 0x88:
                raise RuntimeError(f"SET_RAPPY_PAIR failed: 0x{st:02X}")
            return {"ok": True}

        return self._with_dev(_work)

    def set_rgb_quick(self, effect: int, brightness: int, speed: int) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xA7, effect, brightness, max(1, speed), 0)
            if st != 0x88:
                raise RuntimeError(f"SET_RGB_PROFILE failed: 0x{st:02X}")
            return {"ok": True}

        return self._with_dev(_work)

    def apply_preset(self, preset: str, pidx: int) -> dict[str, Any]:
        presets = {
            "fps_socd": ("FPS + SOCD", 10, True, 10, 10, True, True, True, [(45, 47), (31, 46), (30, 32), (79, 81), (70, 80)]),
            "cs2": ("CS2", 10, True, 10, 10, True, True, True, []),
            "typing": ("Typing", 160, False, 20, 20, False, False, False, []),
        }
        if preset not in presets:
            raise ValueError("preset must be fps_socd, cs2, or typing")
        name, act, rt_en, rtp, rtl, crt, tach, fn_ov, socd = presets[preset]

        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            self._rpc(h, 0xA1, pidx)
            flags = 0x01 | ((pidx & 0x1F) << 1)
            self._send_out_pb(h, 0x15, flags, b"")
            self._send_out_pb(h, 0x1D, flags, b"")
            kb = bytearray()
            kb += bytes([0x08]) + _varint(_cmm_to_woot(act))
            kb += bytes([0x10, 0x01])
            kb += bytes([0x18, 1 if rt_en else 0])
            kb += bytes([0x20]) + _varint(_cmm_to_woot(rtp))
            kb += bytes([0x28, 1 if tach else 0])
            kb += bytes([0x38, 0 if crt else 1])
            kb += bytes([0x40]) + _varint(_cmm_to_woot(rtl))
            self._send_out_pb(h, 0x11, flags, bytes([0x0A]) + _varint(len(kb)) + bytes(kb))
            if fn_ov:
                self._rpc(h, 0xA4, 77, 0, 50, 0)
            for s in range(8):
                self._rpc(h, 0xA8, s, 0, 1, 0)
                self._rpc(h, 0xAD, s, 0, 1, 0)
            for s, (ka, kb_idx) in enumerate(socd):
                self._rpc(h, 0xA8, s, ka, kb_idx, 1)
            nb = name.encode("utf-8")
            self._send_out_pb(h, 0x1A, flags, bytes([0x0A, len(nb)]) + nb)
            self._rpc(h, 0xA2)
            time.sleep(0.2)
            return {"ok": True, "preset": preset, "profile": pidx}

        return self._with_dev(_work)

    def save_flash(self) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            st, _ = self._rpc(h, 0xA2)
            time.sleep(0.25)
            return {"ok": st == 0x88}

        return self._with_dev(_work)

    def soft_reconnect(self) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            try:
                self._rpc(h, 25)
            except Exception:
                pass
            return {"ok": True}

        res = self._with_dev(_work)
        time.sleep(1.1)
        return res

    def get_cmd_log(self, clear: bool = False) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            entries = []
            offset = 0
            do_clear = clear
            while True:
                _, data = self._rpc(h, 0xB3, 1 if do_clear else 0, offset)
                do_clear = False
                if len(data) < 2:
                    break
                total, cnt = data[0], data[1]
                for i in range(cnt):
                    off = 2 + i * 4
                    if off + 4 <= len(data):
                        entries.append({
                            "cmd": f"0x{data[off]:02X}",
                            "a0": data[off + 1],
                            "a1": data[off + 2],
                            "status": f"0x{data[off + 3]:02X}",
                        })
                offset += cnt
                if cnt == 0 or offset >= total:
                    break
            return {"total": len(entries), "entries": entries}

        return self._with_dev(_work)

    def enter_bootloader(self) -> dict[str, Any]:
        def _work(h: hid.device, _info: dict[str, Any]) -> dict[str, Any]:
            try:
                h.send_feature_report([0x01, 0xD1, 0xDA, 0x02, 0x00, 0x00, 0x00, 0x00])
            except Exception:
                pass
            return {"ok": True, "message": "Sent ENTER_UPDATE_MODE (0x02) -> RY5088 bootloader 3151:502A"}

        return self._with_dev(_work)


HTML_UI = r"""<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8"/>
<meta name="viewport" content="width=device-width,initial-scale=1"/>
<title>M1 V5 TMR — Stage 2 CFW Control Panel</title>
<style>
  :root {
    --bg: #0e1015; --card: #161922; --card2: #1d2130; --border: #282e42;
    --accent: #f5b800; --accent2: #38bdf8; --ok: #22c55e; --warn: #f97316; --danger: #ef4444;
    --text: #e6e9f2; --muted: #8b93a7;
  }
  * { box-sizing: border-box; font-family: "Segoe UI", system-ui, -apple-system, sans-serif; }
  body { margin: 0; background: var(--bg); color: var(--text); padding: 18px 22px 48px; }
  header { display: flex; flex-wrap: wrap; align-items: center; justify-content: space-between; gap: 12px; margin-bottom: 18px; border-bottom: 1px solid var(--border); padding-bottom: 14px; }
  h1 { margin: 0; font-size: 20px; display: flex; align-items: center; gap: 10px; }
  .pill { font-size: 12px; font-weight: 600; padding: 3px 9px; border-radius: 999px; background: var(--card2); border: 1px solid var(--border); color: var(--accent); }
  .pill.ok { color: var(--ok); border-color: #1f4b32; }
  .pill.err { color: var(--danger); border-color: #5b1f24; }
  .toolbar { display: flex; gap: 8px; flex-wrap: wrap; }
  button { background: var(--card2); color: var(--text); border: 1px solid var(--border); padding: 7px 13px; border-radius: 7px; cursor: pointer; font-weight: 600; font-size: 13px; transition: .12s; }
  button:hover { border-color: var(--accent); }
  button.primary { background: var(--accent); color: #111; border-color: var(--accent); }
  button.primary:hover { filter: brightness(1.08); }
  button.danger { border-color: #6b2229; color: #fca5a5; }
  button.danger:hover { background: #3c1419; border-color: var(--danger); }
  .grid { display: grid; grid-template-columns: repeat(auto-fit, minmax(340px, 1fr)); gap: 14px; margin-bottom: 16px; }
  .card { background: var(--card); border: 1px solid var(--border); border-radius: 11px; padding: 15px 16px; }
  .card h2 { margin: 0 0 11px; font-size: 14px; text-transform: uppercase; letter-spacing: .06em; color: var(--accent); display: flex; justify-content: space-between; align-items: center; }
  .row { display: flex; justify-content: space-between; align-items: center; gap: 10px; margin: 8px 0; font-size: 13px; }
  .muted { color: var(--muted); font-size: 12px; }
  select, input[type=number], input[type=range] { background: var(--card2); color: var(--text); border: 1px solid var(--border); border-radius: 6px; padding: 5px 8px; font-size: 13px; }
  .stats-grid { display: grid; grid-template-columns: repeat(3, 1fr); gap: 8px; margin-top: 8px; }
  .stat { background: var(--card2); border: 1px solid var(--border); border-radius: 8px; padding: 8px 10px; }
  .stat .v { font-size: 18px; font-weight: 700; color: var(--text); }
  .stat .k { font-size: 11px; color: var(--muted); }
  .hist { display: flex; align-items: flex-end; gap: 5px; height: 54px; margin-top: 10px; }
  .hbar { flex: 1; background: linear-gradient(180deg, var(--accent2), #1d4ed8); border-radius: 3px 3px 0 0; min-height: 3px; position: relative; }
  .hlabels { display: flex; gap: 5px; font-size: 10px; color: var(--muted); text-align: center; margin-top: 3px; }
  .hlabels span { flex: 1; }
  .kbd-wrap { position: relative; width: 100%; overflow-x: auto; padding-bottom: 4px; }
  .kbd { position: relative; width: 920px; height: 342px; margin: 0 auto; background: #0b0d12; border: 1px solid var(--border); border-radius: 10px; }
  .key { position: absolute; border-radius: 6px; border: 1px solid #2e354b; background: #1a1f2e; display: flex; flex-direction: column; justify-content: space-between; padding: 4px 5px; cursor: pointer; transition: border-color .08s; user-select: none; }
  .key:hover, .key.sel { border-color: var(--accent); box-shadow: 0 0 0 1px var(--accent); }
  .key .lbl { font-size: 11px; font-weight: 700; }
  .key .sub { font-size: 10px; color: #cbd5e1; font-family: Consolas, monospace; }
  .toast { position: fixed; bottom: 18px; right: 20px; background: #1e293b; border: 1px solid var(--accent); color: #fff; padding: 10px 15px; border-radius: 8px; font-size: 13px; display: none; z-index: 99; box-shadow: 0 8px 28px rgba(0,0,0,.5); }
  table { width: 100%; border-collapse: collapse; font-size: 12px; }
  th, td { text-align: left; padding: 5px 6px; border-bottom: 1px solid var(--border); }
  th { color: var(--muted); font-weight: 600; }
  .seg { display: inline-flex; border: 1px solid var(--border); border-radius: 7px; overflow: hidden; }
  .seg button { border: 0; border-right: 1px solid var(--border); border-radius: 0; padding: 6px 10px; }
  .seg button:last-child { border-right: 0; }
  .seg button.active { background: var(--accent); color: #111; }
</style>
</head>
<body>
<header>
  <div>
    <h1>MonsGeek M1 V5 TMR — CFW Control Panel
      <span id="connPill" class="pill">Connecting...</span>
      <span id="pollPill" class="pill ok">8000 Hz</span>
      <span id="gpPill" class="pill ok">Gamepad: OFF</span>
    </h1>
    <div class="muted" id="subTitle">Everything Wootility cannot configure — native USB HID companion (zero contention with Wootility)</div>
  </div>
  <div class="toolbar">
    <button onclick="refreshAll()">Refresh</button>
    <button class="primary" onclick="saveFlash()">Save All to Flash</button>
    <button onclick="softReconnect()">USB Soft Reconnect</button>
    <button class="danger" onclick="enterBootloader()">Enter Bootloader</button>
  </div>
</header>

<div class="grid">
  <!-- Card 1: USB / Gamepad / ADC Filter -->
  <div class="card">
    <h2>USB, Gamepad &amp; Raw ADC Filter</h2>
    <div class="row">
      <span>Gamepad Mode (dynamic PID)</span>
      <div class="seg" id="gpSeg">
        <button data-v="off" onclick="setGamepad('off')">OFF (1402)</button>
        <button data-v="classic" onclick="setGamepad('classic')">Classic (1401)</button>
        <button data-v="xbox" onclick="setGamepad('xbox')">Xbox (1400)</button>
      </div>
    </div>
    <div class="row">
      <span>USB Polling Rate (Wootility Synced)</span>
      <div class="seg" id="pollSeg">
        <button data-v="8000" onclick="setPolling(8000)">8000 Hz (125 µs)</button>
        <button data-v="1000" onclick="setPolling(1000)">1000 Hz (1 ms)</button>
      </div>
    </div>
    <div class="row">
      <span>USB Rollover Mode</span>
      <div class="seg" id="nkroSeg">
        <button data-v="1" onclick="setNkro(true)">NKRO</button>
        <button data-v="0" onclick="setNkro(false)">6KRO Boot</button>
      </div>
    </div>
    <div class="row">
      <span>Active Switch Profile</span>
      <strong id="swName">—</strong>
    </div>
    <div class="row">
      <span>Non-Tachyon ADC Filter (0xAC)</span>
      <select id="filterShift" onchange="setFilter()">
        <option value="0">0 — Zero-Filter Raw Everywhere</option>
        <option value="1">1 — Light 2-Sample EMA (Recommended Typing)</option>
        <option value="2">2 — Medium 4-Sample EMA</option>
        <option value="3">3 — Heavy 8-Sample EMA</option>
      </select>
    </div>
    <div class="row">
      <span>Effective Live ADC Filter</span>
      <strong id="effFilter">—</strong>
    </div>
    <div class="muted">Note: USB Polling Rate updates the real USB High-Speed endpoint <code>bInterval</code> (1 = 8000 Hz / 4 = 1000 Hz) and stays synced with Wootility Settings. Tachyon Mode forces <b>0 (Zero-Filter Raw)</b>.</div>
  </div>

  <!-- Card 2: Profiles, Tachyon & Presets -->
  <div class="card">
    <h2>Profiles, Tachyon &amp; 1-Click Presets</h2>
    <div class="row">
      <span>Active Profile</span>
      <div class="seg" id="profSeg"></div>
    </div>
    <div class="row">
      <span>Tachyon Mode (Zero-Filter Raw)</span>
      <div class="seg" id="tachSeg">
        <button data-v="1" onclick="setTachyon(true)">ON</button>
        <button data-v="0" onclick="setTachyon(false)">OFF</button>
      </div>
    </div>
    <div class="row">
      <span>Apply Preset to Active Profile</span>
      <div style="display:flex;gap:6px;">
        <button onclick="applyPreset('fps_socd')">FPS + SOCD</button>
        <button onclick="applyPreset('cs2')">CS2 (No SOCD)</button>
        <button onclick="applyPreset('typing')">Typing 1.6mm</button>
      </div>
    </div>
    <hr style="border:0;border-top:1px solid var(--border);margin:10px 0;"/>
    <div class="row">
      <span>Quick RGB (0xA7)</span>
      <select id="rgbEff">
        <option value="1">Solid</option><option value="2">Breathing</option>
        <option value="3">Rainbow Wave</option><option value="4">Reactive</option>
        <option value="5">Travel Gradient</option><option value="0">Off</option>
      </select>
      <input id="rgbBri" type="number" min="0" max="255" value="255" style="width:66px" title="Brightness 0..255"/>
      <button onclick="applyRgb()">Set</button>
    </div>
  </div>

  <!-- Card 3: Latency & Thermal Telemetry -->
  <div class="card">
    <h2>Live Scan Latency &amp; Thermal <button style="padding:3px 8px;font-size:11px" onclick="resetBench()">Reset Window</button></h2>
    <div class="stats-grid">
      <div class="stat"><div class="v" id="stAvg">—</div><div class="k">Avg Scan (µs)</div></div>
      <div class="stat"><div class="v" id="stHz">—</div><div class="k">Scan Rate (Hz)</div></div>
      <div class="stat"><div class="v" id="stMinMax">—</div><div class="k">Min / Max (µs)</div></div>
      <div class="stat"><div class="v" id="stTemp">—</div><div class="k">MCU Temp</div></div>
      <div class="stat"><div class="v" id="stVdda">—</div><div class="k">VDDA Rail</div></div>
      <div class="stat"><div class="v" id="stDrift">—</div><div class="k">Thermal Drift</div></div>
    </div>
    <div class="hist" id="histBars"></div>
    <div class="hlabels"><span>&lt;100</span><span>125</span><span>150</span><span>175</span><span>200</span><span>250</span><span>300</span><span>&ge;300µs</span></div>
  </div>

  <!-- Card 4: Hardware Scan Timing Tuner (0xB6) -->
  <div class="card">
    <h2>Hardware Scan Timing Tuner (RAM-Only 0xB6)</h2>
    <div class="row">
      <span>Column Settle (0.1 µs units, safe=60)</span>
      <input id="tCol" type="number" min="10" max="120" value="60" style="width:78px"/>
    </div>
    <div class="row">
      <span>MUX Settle (0.1 µs units, safe=30)</span>
      <input id="tMux" type="number" min="2" max="100" value="30" style="width:78px"/>
    </div>
    <div class="row">
      <span>ADC Sample Time</span>
      <select id="tAdc">
        <option value="0">0 (1.5 cyc)</option><option value="1">1 (7.5 cyc)</option>
        <option value="2">2 (13.5 cyc)</option><option value="3">3 (28.5 cyc)</option>
        <option value="4" selected>4 (41.5 cyc — Safe Default)</option>
        <option value="5">5 (55.5 cyc)</option><option value="6">6 (71.5 cyc)</option>
      </select>
    </div>
    <div class="row">
      <span class="muted" id="tBreak">Breakdown: —</span>
      <div style="display:flex;gap:6px;">
        <button onclick="applyScanTiming(false)">Apply (RAM)</button>
        <button onclick="applyScanTiming(true)">Safe Defaults</button>
      </div>
    </div>
    <div class="muted">Safe RAM-only tuning (resets on replug). Defaults (6.0µs col / 3.0µs mux / 41.5cyc ADC) guarantee zero row/column crosstalk.</div>
  </div>
</div>

<!-- Live 82-Key Raw TMR Matrix + Per-Key Inspector -->
<div class="card" style="margin-bottom:16px;">
  <h2>
    <span>Live 82-Key Raw TMR Sensor Matrix (0xB5 / 0xB2)</span>
    <span style="display:flex;gap:8px;align-items:center;">
      <select id="matView" onchange="renderMatrix()">
        <option value="travel">Travel (mm)</option>
        <option value="raw">Raw ADC</option>
        <option value="span">Span (Base-Bot)</option>
      </select>
      <button id="streamBtn" onclick="toggleStream()">Start Live Stream (15 Hz)</button>
      <button onclick="snapMatrix()">Snapshot Once</button>
    </span>
  </h2>
  <div class="kbd-wrap"><div class="kbd" id="kbd"></div></div>
  <div id="keyDetail" style="margin-top:12px;padding-top:10px;border-top:1px solid var(--border);display:flex;flex-wrap:wrap;gap:14px;align-items:center;">
    <span class="muted">Click any key above to inspect raw ADC, baseline, bottom, and edit per-key actuation / Rapid Trigger.</span>
  </div>
</div>

<!-- SOCD / Rappy Snappy Editor + Command Audit Log -->
<div class="grid">
  <div class="card">
    <h2>SOCD / Snap Tap &amp; Rappy Snappy Editor (Active Profile)</h2>
    <div class="row">
      <span>SOCD Slot</span>
      <select id="socdSlot"><option>0</option><option>1</option><option>2</option><option>3</option><option>4</option><option>5</option><option>6</option><option>7</option></select>
      <select id="socdA"></select>
      <select id="socdB"></select>
      <select id="socdMode">
        <option value="1">Last Input (Snap Tap)</option>
        <option value="2">Neutral</option>
        <option value="3">First Input</option>
        <option value="4">Priority A</option>
        <option value="5">Priority B</option>
        <option value="0">Off (Clear)</option>
      </select>
      <button onclick="setSocd()">Apply</button>
    </div>
    <div class="row">
      <span>Rappy Slot</span>
      <select id="rapSlot"><option>0</option><option>1</option><option>2</option><option>3</option><option>4</option><option>5</option><option>6</option><option>7</option></select>
      <select id="rapA"></select>
      <select id="rapB"></select>
      <input id="rapHyst" type="number" min="1" max="50" value="5" style="width:58px" title="Hysteresis (0.01mm)"/>
      <button onclick="setRappy(true)">Enable</button>
      <button onclick="setRappy(false)">Off</button>
    </div>
    <div class="muted">Remember to click <b>Save All to Flash</b> after editing SOCD / Rappy Snappy slots.</div>
  </div>

  <div class="card">
    <h2>Wootility Command Audit Log (0xB3)
      <span>
        <button style="padding:3px 8px;font-size:11px" onclick="loadLog(false)">Load</button>
        <button style="padding:3px 8px;font-size:11px" onclick="loadLog(true)">Clear</button>
      </span>
    </h2>
    <div style="max-height:170px;overflow-y:auto;">
      <table><thead><tr><th>#</th><th>Cmd</th><th>a0</th><th>a1</th><th>Status</th></tr></thead><tbody id="logBody"></tbody></table>
    </div>
  </div>
</div>

<div class="toast" id="toast"></div>

<script>
const KEYS = __KEYS_JSON__;
let curStatus = null;
let curMatrix = null;
let selKey = 45;
let streamTimer = null;

function toast(msg, isErr=false) {
  const el = document.getElementById("toast");
  el.textContent = msg;
  el.style.borderColor = isErr ? "#ef4444" : "#f5b800";
  el.style.display = "block";
  clearTimeout(el._t);
  el._t = setTimeout(() => el.style.display = "none", 3200);
}

async function api(path, body=null) {
  const opts = body ? { method: "POST", headers: {"Content-Type": "application/json"}, body: JSON.stringify(body) } : {};
  const r = await fetch(path, opts);
  const j = await r.json();
  if (!r.ok || j.error) throw new Error(j.error || ("HTTP " + r.status));
  return j;
}

function buildKeyboard() {
  const kbd = document.getElementById("kbd");
  kbd.innerHTML = "";
  const U = 54, GAP = 4, PAD = 10;
  for (const [idx, lbl, row, col, w] of KEYS) {
    const d = document.createElement("div");
    d.className = "key";
    d.id = "k_" + idx;
    d.style.left = (PAD + col * U) + "px";
    d.style.top = (PAD + row * U) + "px";
    d.style.width = (w * U - GAP) + "px";
    d.style.height = (U - GAP) + "px";
    d.innerHTML = `<div class="lbl">${lbl}</div><div class="sub" id="ks_${idx}">—</div>`;
    d.onclick = () => selectKey(idx);
    kbd.appendChild(d);
  }
  const opts = KEYS.map(([i, l]) => `<option value="${i}">${l} (${i})</option>`).join("");
  for (const id of ["socdA", "socdB", "rapA", "rapB"]) document.getElementById(id).innerHTML = opts;
  document.getElementById("socdA").value = 45;
  document.getElementById("socdB").value = 47;
  document.getElementById("rapA").value = 45;
  document.getElementById("rapB").value = 47;
}

function renderMatrix() {
  if (!curMatrix) return;
  const mode = document.getElementById("matView").value;
  for (const [idx] of KEYS) {
    const el = document.getElementById("k_" + idx);
    const sub = document.getElementById("ks_" + idx);
    const trv = curMatrix.travel_cmm[idx];
    const raw = curMatrix.raw[idx];
    const span = Math.max(0, curMatrix.baseline[idx] - curMatrix.bottom[idx]);
    if (mode === "travel") sub.textContent = (trv / 100).toFixed(2);
    else if (mode === "raw") sub.textContent = raw;
    else sub.textContent = span;
    const pct = Math.min(1, trv / 350);
    el.style.background = pct > 0.02
      ? `rgba(245, 184, 0, ${(0.18 + pct * 0.65).toFixed(2)})`
      : "#1a1f2e";
  }
}

async function snapMatrix() {
  try {
    curMatrix = await api("/api/matrix");
    renderMatrix();
  } catch (e) { toast(e.message, true); }
}

function toggleStream() {
  const btn = document.getElementById("streamBtn");
  if (streamTimer) {
    clearInterval(streamTimer);
    streamTimer = null;
    btn.textContent = "Start Live Stream (15 Hz)";
    btn.classList.remove("primary");
  } else {
    btn.textContent = "Stop Live Stream";
    btn.classList.add("primary");
    snapMatrix();
    streamTimer = setInterval(snapMatrix, 66);
  }
}

async function selectKey(idx) {
  document.querySelectorAll(".key.sel").forEach(e => e.classList.remove("sel"));
  const el = document.getElementById("k_" + idx);
  if (el) el.classList.add("sel");
  selKey = idx;
  try {
    const d = await api("/api/key?idx=" + idx);
    const h = d.hall, s = d.sensor;
    document.getElementById("keyDetail").innerHTML = `
      <strong>Key #${d.key_idx} (${d.name})</strong>
      <span class="muted">Raw: <b>${s.raw}</b> | Base: <b>${s.baseline}</b> | Bot: <b>${s.bottom}</b> | Span: <b>${s.span}</b> | Travel: <b>${(s.travel_cmm/100).toFixed(2)} mm</b></span>
      <label class="muted">Act (0.01mm): <input id="kdAct" type="number" min="10" max="350" value="${h.actuation_cmm}" style="width:66px"/></label>
      <label class="muted"><input id="kdRt" type="checkbox" ${h.rt_enable ? "checked" : ""}/> RT</label>
      <label class="muted"><input id="kdCrt" type="checkbox" ${h.continuous_rt ? "checked" : ""}/> Cont-RT</label>
      <span class="muted">RT Sens: ${(h.rt_press_cmm/100).toFixed(2)}/${(h.rt_release_cmm/100).toFixed(2)}mm</span>
      <button onclick="saveKeyHall(${d.key_idx})">Apply Key</button>
    `;
  } catch (e) { toast(e.message, true); }
}

async function saveKeyHall(idx) {
  try {
    await api("/api/key_hall", {
      key_idx: idx,
      actuation_cmm: parseInt(document.getElementById("kdAct").value, 10),
      rt_enable: document.getElementById("kdRt").checked,
      continuous_rt: document.getElementById("kdCrt").checked,
    });
    toast("Updated key #" + idx + " (click Save All to Flash to persist)");
    selectKey(idx);
  } catch (e) { toast(e.message, true); }
}

async function refreshAll() {
  try {
    const s = await api("/api/status");
    curStatus = s;
    const cp = document.getElementById("connPill");
    cp.textContent = `${s.vid}:${s.pid} (v${s.fw_version})`;
    cp.className = "pill ok";
    document.getElementById("pollPill").textContent = `${s.polling_hz} Hz HS`;
    const gp = document.getElementById("gpPill");
    gp.textContent = `Gamepad: ${s.device_settings.gamepad_mode.toUpperCase()} (${s.gamepad_hid_count} HID)`;
    gp.className = "pill " + (s.gamepad_hid_count === 0 ? "ok" : "");

    document.querySelectorAll("#gpSeg button").forEach(b => b.classList.toggle("active", b.dataset.v === s.device_settings.gamepad_mode));
    document.querySelectorAll("#pollSeg button").forEach(b => b.classList.toggle("active", b.dataset.v === String(s.polling_hz)));
    document.querySelectorAll("#nkroSeg button").forEach(b => b.classList.toggle("active", b.dataset.v === (s.device_settings.nkro ? "1" : "0")));
    document.getElementById("swName").textContent = s.switch_name || "—";
    document.getElementById("filterShift").value = String(s.adc_filter_shift);
    document.getElementById("effFilter").textContent = s.effective_filter_shift === 0
      ? (s.tachyon ? "0 — Zero-Filter Raw (Tachyon Override)" : "0 — Zero-Filter Raw")
      : `${s.effective_filter_shift} (EMA shift)`;

    const ps = document.getElementById("profSeg");
    ps.innerHTML = s.profile_names.map((n, i) =>
      `<button class="${i === s.active_profile ? "active" : ""}" onclick="setProfile(${i})">P${i}: ${n}</button>`
    ).join("");
    document.querySelectorAll("#tachSeg button").forEach(b => b.classList.toggle("active", b.dataset.v === (s.tachyon ? "1" : "0")));

    document.getElementById("stAvg").textContent = s.bench.avg_us + " µs";
    document.getElementById("stHz").textContent = s.perf.scan_hz + " Hz";
    document.getElementById("stMinMax").textContent = `${s.bench.min_us} / ${s.bench.max_us}`;
    document.getElementById("stTemp").textContent = `${s.thermal.temp_c}°C`;
    document.getElementById("stVdda").textContent = `${s.thermal.vdda_mv} mV`;
    document.getElementById("stDrift").textContent = `${s.thermal.drift_lsb} LSB`;

    const maxH = Math.max(1, ...s.bench.hist);
    document.getElementById("histBars").innerHTML = s.bench.hist.map(v =>
      `<div class="hbar" style="height:${Math.max(4, Math.round(v / maxH * 100))}%" title="${v} frames"></div>`
    ).join("");

    document.getElementById("tCol").value = s.scan_timing.settle_col_us_x10;
    document.getElementById("tMux").value = s.scan_timing.settle_mux_us_x10;
    document.getElementById("tAdc").value = s.scan_timing.adc_sampletime;
    document.getElementById("tBreak").textContent =
      `Breakdown: col=${s.scan_timing.col_us}µs, cb=${s.scan_timing.cb_us}µs, mux=${s.scan_timing.mux_us}µs, adc=${s.scan_timing.adc_us}µs (div=${s.scan_timing.adc_div})`;
  } catch (e) {
    const cp = document.getElementById("connPill");
    cp.textContent = "Disconnected";
    cp.className = "pill err";
    toast(e.message, true);
  }
}

async function setGamepad(mode) {
  try {
    toast("Switching Gamepad Mode -> " + mode.toUpperCase() + " (reconnecting USB)...");
    await api("/api/device_settings", {
      gamepad_mode: mode,
      nkro: curStatus ? curStatus.device_settings.nkro : true,
      force_fs: curStatus ? curStatus.device_settings.force_fs : false,
    });
    await refreshAll();
    toast("Gamepad Mode set to " + mode.toUpperCase() + " and saved to Flash!");
  } catch (e) { toast(e.message, true); }
}
async function setPolling(hz) {
  try {
    toast("Setting USB Polling Rate to " + hz + " Hz (brief USB reconnect)...");
    await api("/api/device_settings", {
      gamepad_mode: curStatus ? curStatus.device_settings.gamepad_mode : "off",
      nkro: curStatus ? curStatus.device_settings.nkro : true,
      force_fs: hz <= 1000,
    });
    await refreshAll();
    toast("USB Polling Rate set to " + hz + " Hz and saved to Flash!");
  } catch (e) { toast(e.message, true); }
}
async function setNkro(nkro) {
  try {
    await api("/api/device_settings", {
      gamepad_mode: curStatus ? curStatus.device_settings.gamepad_mode : "off",
      nkro,
      force_fs: curStatus ? curStatus.device_settings.force_fs : false,
    });
    await refreshAll();
    toast("Rollover set to " + (nkro ? "NKRO" : "6KRO"));
  } catch (e) { toast(e.message, true); }
}
async function setFilter() {
  try {
    const shift = parseInt(document.getElementById("filterShift").value, 10);
    const hz = curStatus ? curStatus.polling_hz : 8000;
    await api("/api/polling_filter", { polling_hz: hz, filter_shift: shift });
    await refreshAll();
    toast("Non-Tachyon ADC filter shift set to " + shift + " (click Save All to Flash to persist)");
  } catch (e) { toast(e.message, true); }
}
async function setProfile(i) {
  try { await api("/api/profile", { profile: i }); await refreshAll(); toast("Switched to Profile " + i); }
  catch (e) { toast(e.message, true); }
}
async function setTachyon(on) {
  try { await api("/api/tachyon", { enabled: on }); await refreshAll(); toast("Tachyon Mode " + (on ? "ON (Zero-Filter Raw)" : "OFF")); }
  catch (e) { toast(e.message, true); }
}
async function applyPreset(preset) {
  try {
    const p = curStatus ? curStatus.active_profile : 0;
    await api("/api/preset", { preset, profile: p });
    await refreshAll();
    toast(`Applied preset '${preset}' to Profile ${p} & saved to Flash!`);
  } catch (e) { toast(e.message, true); }
}
async function applyRgb() {
  try {
    await api("/api/rgb", {
      effect: parseInt(document.getElementById("rgbEff").value, 10),
      brightness: parseInt(document.getElementById("rgbBri").value, 10),
      speed: 4,
    });
    toast("RGB updated (click Save All to Flash to persist)");
  } catch (e) { toast(e.message, true); }
}
async function applyScanTiming(reset) {
  try {
    await api("/api/scan_timing", {
      col_us_x10: parseInt(document.getElementById("tCol").value, 10),
      mux_us_x10: parseInt(document.getElementById("tMux").value, 10),
      adc_sampletime: parseInt(document.getElementById("tAdc").value, 10),
      reset_defaults: reset,
    });
    await refreshAll();
    toast(reset ? "Restored safe crosstalk-free scan timing!" : "Applied RAM-only scan timing!");
  } catch (e) { toast(e.message, true); }
}
async function resetBench() {
  try { await api("/api/reset_bench", {}); await refreshAll(); toast("Benchmark window reset"); }
  catch (e) { toast(e.message, true); }
}
async function setSocd() {
  try {
    await api("/api/socd", {
      slot: parseInt(document.getElementById("socdSlot").value, 10),
      key_a: parseInt(document.getElementById("socdA").value, 10),
      key_b: parseInt(document.getElementById("socdB").value, 10),
      mode: parseInt(document.getElementById("socdMode").value, 10),
    });
    toast("SOCD slot updated (click Save All to Flash to persist)");
  } catch (e) { toast(e.message, true); }
}
async function setRappy(en) {
  try {
    await api("/api/rappy", {
      slot: parseInt(document.getElementById("rapSlot").value, 10),
      key_a: parseInt(document.getElementById("rapA").value, 10),
      key_b: parseInt(document.getElementById("rapB").value, 10),
      enabled: en,
      hyst_cmm: parseInt(document.getElementById("rapHyst").value, 10),
    });
    toast("Rappy Snappy slot updated (click Save All to Flash to persist)");
  } catch (e) { toast(e.message, true); }
}
async function loadLog(clear) {
  try {
    const r = await api("/api/cmd_log?clear=" + (clear ? "1" : "0"));
    document.getElementById("logBody").innerHTML = r.entries.map((e, i) =>
      `<tr><td>${i}</td><td>${e.cmd}</td><td>${e.a0}</td><td>${e.a1}</td><td>${e.status}</td></tr>`
    ).join("") || `<tr><td colspan="5" class="muted">No logged commands</td></tr>`;
  } catch (e) { toast(e.message, true); }
}
async function saveFlash() {
  try { await api("/api/save", {}); toast("Saved all settings to Flash!"); }
  catch (e) { toast(e.message, true); }
}
async function softReconnect() {
  try { toast("Triggering USB Soft Reconnect..."); await api("/api/soft_reconnect", {}); await refreshAll(); toast("USB reconnected cleanly!"); }
  catch (e) { toast(e.message, true); }
}
async function enterBootloader() {
  if (!confirm("Reboot keyboard into RY5088 Bootloader (3151:502A) for flashing?")) return;
  try { const r = await api("/api/bootloader", {}); toast(r.message); }
  catch (e) { toast(e.message, true); }
}

buildKeyboard();
refreshAll().then(() => { snapMatrix(); selectKey(45); loadLog(false); });
</script>
</body>
</html>
"""


def make_handler(client: KeyboardClient):
    html_bytes = HTML_UI.replace("__KEYS_JSON__", json.dumps(KEYS_82)).encode("utf-8")

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, fmt: str, *args: Any) -> None:
            return

        def _send_json(self, code: int, obj: Any) -> None:
            raw = json.dumps(obj).encode("utf-8")
            self.send_response(code)
            self.send_header("Content-Type", "application/json; charset=utf-8")
            self.send_header("Content-Length", str(len(raw)))
            self.end_headers()
            self.wfile.write(raw)

        def do_GET(self) -> None:
            parsed = urllib.parse.urlparse(self.path)
            qs = urllib.parse.parse_qs(parsed.query)
            try:
                if parsed.path in ("/", "/index.html"):
                    self.send_response(200)
                    self.send_header("Content-Type", "text/html; charset=utf-8")
                    self.send_header("Content-Length", str(len(html_bytes)))
                    self.end_headers()
                    self.wfile.write(html_bytes)
                elif parsed.path == "/api/status":
                    self._send_json(200, client.get_status())
                elif parsed.path == "/api/matrix":
                    self._send_json(200, client.get_matrix_snapshot())
                elif parsed.path == "/api/key":
                    idx = int(qs.get("idx", ["45"])[0])
                    self._send_json(200, client.get_key_detail(idx))
                elif parsed.path == "/api/cmd_log":
                    clr = qs.get("clear", ["0"])[0] == "1"
                    self._send_json(200, client.get_cmd_log(clr))
                else:
                    self._send_json(404, {"error": "Not found"})
            except Exception as e:
                self._send_json(500, {"error": str(e)})

        def do_POST(self) -> None:
            parsed = urllib.parse.urlparse(self.path)
            length = int(self.headers.get("Content-Length", "0"))
            body = json.loads(self.rfile.read(length).decode("utf-8")) if length > 0 else {}
            try:
                if parsed.path == "/api/device_settings":
                    self._send_json(200, client.set_device_settings(
                        body["gamepad_mode"], bool(body.get("nkro", True)), bool(body.get("force_fs", False))))
                elif parsed.path == "/api/polling_filter":
                    self._send_json(200, client.set_polling_and_filter(int(body.get("polling_hz", 8000)), int(body["filter_shift"])))
                elif parsed.path == "/api/profile":
                    self._send_json(200, client.set_active_profile(int(body["profile"])))
                elif parsed.path == "/api/tachyon":
                    self._send_json(200, client.set_tachyon(bool(body["enabled"])))
                elif parsed.path == "/api/preset":
                    self._send_json(200, client.apply_preset(str(body["preset"]), int(body["profile"])))
                elif parsed.path == "/api/rgb":
                    self._send_json(200, client.set_rgb_quick(int(body["effect"]), int(body["brightness"]), int(body.get("speed", 4))))
                elif parsed.path == "/api/scan_timing":
                    self._send_json(200, client.set_scan_timing(
                        int(body.get("col_us_x10", 60)), int(body.get("mux_us_x10", 30)),
                        int(body.get("adc_sampletime", 4)), bool(body.get("reset_defaults", False)),
                    ))
                elif parsed.path == "/api/reset_bench":
                    self._send_json(200, client.reset_bench())
                elif parsed.path == "/api/key_hall":
                    self._send_json(200, client.set_key_hall(
                        int(body["key_idx"]), int(body["actuation_cmm"]),
                        bool(body["rt_enable"]), bool(body["continuous_rt"]),
                    ))
                elif parsed.path == "/api/socd":
                    self._send_json(200, client.set_socd_pair(int(body["slot"]), int(body["key_a"]), int(body["key_b"]), int(body["mode"])))
                elif parsed.path == "/api/rappy":
                    self._send_json(200, client.set_rappy_pair(int(body["slot"]), int(body["key_a"]), int(body["key_b"]), bool(body["enabled"]), int(body.get("hyst_cmm", 5))))
                elif parsed.path == "/api/save":
                    self._send_json(200, client.save_flash())
                elif parsed.path == "/api/soft_reconnect":
                    self._send_json(200, client.soft_reconnect())
                elif parsed.path == "/api/bootloader":
                    self._send_json(200, client.enter_bootloader())
                else:
                    self._send_json(404, {"error": "Not found"})
            except Exception as e:
                self._send_json(500, {"error": str(e)})

    return Handler


def main() -> None:
    ap = argparse.ArgumentParser(description="MonsGeek M1 V5 TMR — Stage 2 CFW Control Panel & CLI")
    sub = ap.add_subparsers(dest="cmd")

    p_srv = sub.add_parser("serve", help="Run local Web Control Panel (default)")
    p_srv.add_argument("--port", type=int, default=8765)
    p_srv.add_argument("--no-browser", action="store_true")

    sub.add_parser("status", help="Print live keyboard status JSON")
    p_flt = sub.add_parser("filter", help="Set non-Tachyon ADC filter shift (0..3)")
    p_flt.add_argument("shift", type=int, choices=[0, 1, 2, 3])
    p_gp = sub.add_parser("gamepad", help="Set USB Gamepad mode (off | classic | xbox)")
    p_gp.add_argument("mode", choices=["off", "classic", "xbox"])
    p_pr = sub.add_parser("profile", help="Switch active profile (0..3)")
    p_pr.add_argument("index", type=int, choices=[0, 1, 2, 3])
    p_ta = sub.add_parser("tachyon", help="Toggle Tachyon mode on active profile")
    p_ta.add_argument("state", choices=["on", "off"])
    p_st = sub.add_parser("scan-timing", help="Tune RAM-only scan timing (col_us_x10 mux_us_x10 adc_st) or --reset")
    p_st.add_argument("--col", type=int, default=60)
    p_st.add_argument("--mux", type=int, default=30)
    p_st.add_argument("--adc", type=int, default=4)
    p_st.add_argument("--reset", action="store_true")
    sub.add_parser("save", help="Commit current settings to Flash (0xA2)")
    sub.add_parser("reconnect", help="Trigger USB Soft Reconnect (25)")

    args = ap.parse_args()
    client = KeyboardClient()

    if args.cmd == "status":
        print(json.dumps(client.get_status(), indent=2))
        return
    if args.cmd == "filter":
        print(json.dumps(client.set_polling_and_filter(8000, args.shift)))
        return
    if args.cmd == "gamepad":
        print(json.dumps(client.set_device_settings(args.mode)))
        return
    if args.cmd == "profile":
        print(json.dumps(client.set_active_profile(args.index)))
        return
    if args.cmd == "tachyon":
        print(json.dumps(client.set_tachyon(args.state == "on")))
        return
    if args.cmd == "scan-timing":
        print(json.dumps(client.set_scan_timing(args.col, args.mux, args.adc, args.reset)))
        return
    if args.cmd == "save":
        print(json.dumps(client.save_flash()))
        return
    if args.cmd == "reconnect":
        print(json.dumps(client.soft_reconnect()))
        return

    port = getattr(args, "port", 8765)
    no_browser = getattr(args, "no_browser", False)
    url = f"http://127.0.0.1:{port}/"
    try:
        srv = ThreadingHTTPServer(("127.0.0.1", port), make_handler(client))
    except OSError:
        # Already running on this port — just open the UI and exit cleanly
        if not no_browser:
            webbrowser.open(url)
        return
    print(f"M1 V5 TMR CFW Control Panel running at {url} (Ctrl+C to stop)")
    if not no_browser:
        threading.Timer(0.4, lambda: webbrowser.open(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        srv.shutdown()


if __name__ == "__main__":
    main()
