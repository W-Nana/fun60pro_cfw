"""MonsGeek FUN60 Pro 自定義韌體實機基準與磁軸雜訊／串擾診斷工具（純唯讀）。"""

from __future__ import annotations

import json
import math
import struct
import time
from dataclasses import asdict, dataclass
from pathlib import Path

from .woot_test import (
    WootPerfStats,
    parse_perf_stats,
    parse_woot_reply,
    woot_send_feature_and_read,
)

CMD_GET_PERF_STATS = 0xAF
CMD_GET_BENCH_STATS = 0xB4
CMD_GET_ALL_RAW_ADC = 0xB5
CMD_SCAN_TIMING = 0xB6
CMD_GET_THERMAL_INFO = 0xB7

ADC_SAMPLETIME_LABELS: tuple[str, ...] = ("1.5 cyc", "7.5 cyc", "13.5 cyc")

# Phase 2 RAM-Only 正交掃描檔位：(col_us_x10, mux_us_x10, adc_sampletime)
# 分別單獨掃描 col_us（固定 mux=1.0）與 mux_us（固定 col=5.0），最後再測組合甜蜜點
SWEEP_PROFILES: tuple[tuple[int, int, int], ...] = (
    (50, 10, 1),  # 5.0 µs / 1.0 µs / 7.5 cyc（歷史基準）
    (50, 5, 1),   # 5.0 µs / 0.5 µs / 7.5 cyc（現行正式預設甜蜜點）
    (35, 10, 1),  # 僅降 col 至 3.5 µs（測霍爾欄上電拐點）
    (25, 10, 1),  # 僅降 col 至 2.5 µs
    (15, 10, 1),  # 僅降 col 至 1.5 µs
    (50, 8, 1),   # 僅降 mux 至 0.8 µs（測多工器切換拐點）
    (50, 6, 1),   # 僅降 mux 至 0.6 µs
    (30, 8, 1),   # 組合檔 1：3.0 µs / 0.8 µs / 7.5 cyc
    (25, 7, 1),   # 組合檔 2：2.5 µs / 0.7 µs / 7.5 cyc
    (20, 6, 1),   # 組合檔 3：2.0 µs / 0.6 µs / 7.5 cyc
)

HIST_BUCKET_COUNT = 8
HIST_BUCKET_LABELS: tuple[str, ...] = (
    "<100 µs",
    "100-124 µs",
    "125-149 µs",
    "150-174 µs",
    "175-199 µs",
    "200-249 µs",
    "250-299 µs",
    ">=300 µs",
)
# 各區間保守上界（用於直方圖分位數估算）
HIST_BUCKET_UPPER_US: tuple[int, ...] = (99, 124, 149, 174, 199, 249, 299, 350)


@dataclass(frozen=True)
class BenchWindowStats:
    """韌體 GET_BENCH_STATS (0xB4) 視窗耗時拆解與直方圖。"""

    min_scan_us: int
    max_scan_us: int
    avg_scan_us: int
    hw_scan_avg_us: int
    sw_post_avg_us: int
    window_frames: int
    hist_buckets: tuple[int, ...]

    @property
    def approx_scan_hz(self) -> float:
        """以平均單幀耗時換算等效掃描率（Hz）。"""
        return (1_000_000.0 / self.avg_scan_us) if self.avg_scan_us > 0 else 0.0

    def percentile_upper_us(self, q: float) -> int:
        """由 8 區間直方圖估算分位數上界（例如 q=0.95 / 0.99）。"""
        total = sum(self.hist_buckets)
        if total <= 0:
            return 0
        target = max(1, math.ceil(total * q))
        acc = 0
        for idx, count in enumerate(self.hist_buckets):
            acc += count
            if acc >= target:
                upper = HIST_BUCKET_UPPER_US[idx]
                return min(upper, self.max_scan_us) if self.max_scan_us > 0 else upper
        return self.max_scan_us


@dataclass(frozen=True)
class KeyNoiseMetric:
    """單鍵靜止雜訊與基線指標。"""

    key_index: int
    mean_adc: float
    rms_lsb: float
    p2p_lsb: int
    rms_cmm: float
    baseline_adc: int
    bottom_adc: int
    span_adc: int


@dataclass(frozen=True)
class NoiseSummary:
    """全盤 61 鍵靜止雜訊彙整報表。"""

    sample_count: int
    key_count: int
    avg_rms_lsb: float
    max_rms_lsb: float
    max_p2p_lsb: int
    avg_rms_cmm: float
    max_rms_cmm: float
    worst_keys: tuple[KeyNoiseMetric, ...]
    per_key: tuple[KeyNoiseMetric, ...]


@dataclass(frozen=True)
class ScanTimingDiag:
    """韌體 SCAN_TIMING (0xB6) 執行期掃描參數與 4 段硬體微秒拆解。"""

    settle_col_cycles: int
    settle_mux_cycles: int
    adc_sampletime: int
    adc_div: int
    col_settle_us: int
    col_cb_us: int
    mux_settle_us: int
    adc_conv_us: int

    @property
    def col_us(self) -> float:
        return self.settle_col_cycles / 216.0

    @property
    def mux_us(self) -> float:
        return self.settle_mux_cycles / 216.0

    @property
    def sampletime_label(self) -> str:
        if 0 <= self.adc_sampletime < len(ADC_SAMPLETIME_LABELS):
            return ADC_SAMPLETIME_LABELS[self.adc_sampletime]
        return f"raw({self.adc_sampletime})"


@dataclass(frozen=True)
class ThermalInfo:
    """韌體 GET_THERMAL_INFO (0xB7) 磁軸溫壓補償即時遙測。"""

    cur_temp_c_x10: int
    ref_temp_c_x10: int
    cur_vdda_mv: int
    ref_vdda_mv: int
    common_shift_lsb: int
    span_scale_permille: int
    update_count: int

    @property
    def cur_temp_c(self) -> float:
        return self.cur_temp_c_x10 / 10.0

    @property
    def delta_temp_c(self) -> float:
        return (self.cur_temp_c_x10 - self.ref_temp_c_x10) / 10.0


def parse_thermal_info(payload: bytes) -> ThermalInfo | None:
    """解析 GET_THERMAL_INFO (0xB7) 16-byte 溫壓補償封包。"""
    if len(payload) < 16:
        return None
    cur_t, ref_t, cur_v, ref_v, shift, scale, cnt = struct.unpack_from("<hhHHhHI", payload, 0)
    return ThermalInfo(
        cur_temp_c_x10=cur_t,
        ref_temp_c_x10=ref_t,
        cur_vdda_mv=cur_v,
        ref_vdda_mv=ref_v,
        common_shift_lsb=shift,
        span_scale_permille=scale,
        update_count=cnt,
    )


def parse_scan_timing(payload: bytes) -> ScanTimingDiag | None:
    """解析 SCAN_TIMING (0xB6) 24-byte 硬體內部微秒拆解封包。"""
    if len(payload) < 24:
        return None
    col_cyc, mux_cyc, st, div, _rsv, col_us, cb_us, mux_us, adc_us = struct.unpack_from(
        "<HHBBH4I", payload, 0
    )
    return ScanTimingDiag(
        settle_col_cycles=col_cyc,
        settle_mux_cycles=mux_cyc,
        adc_sampletime=st,
        adc_div=div,
        col_settle_us=col_us,
        col_cb_us=cb_us,
        mux_settle_us=mux_us,
        adc_conv_us=adc_us,
    )


def parse_bench_stats(payload: bytes) -> BenchWindowStats | None:
    """解析 GET_BENCH_STATS (0xB4) 56-byte 回應封包。"""
    if len(payload) < 56:
        return None
    fields = struct.unpack_from("<6I8I", payload, 0)
    return BenchWindowStats(
        min_scan_us=fields[0],
        max_scan_us=fields[1],
        avg_scan_us=fields[2],
        hw_scan_avg_us=fields[3],
        sw_post_avg_us=fields[4],
        window_frames=fields[5],
        hist_buckets=tuple(fields[6:14]),
    )


def parse_all_u16_snapshot(payload: bytes, expected_keys: int = 61) -> tuple[int, ...] | None:
    """解析 GET_ALL_RAW_ADC (0xB5) 全盤 61 鍵 16-bit 小端快照。"""
    need = expected_keys * 2
    if len(payload) < need:
        return None
    return struct.unpack_from(f"<{expected_keys}H", payload, 0)


def compute_noise_summary(
    samples: list[tuple[int, ...]],
    baselines: tuple[int, ...] | None = None,
    bottoms: tuple[int, ...] | None = None,
    full_travel_cmm: int = 400,
) -> NoiseSummary:
    """依多次全鍵 ADC 快照計算每鍵 RMS 雜訊、峰對峰與換算鍵程抖動（0.01 mm）。"""
    if not samples:
        raise ValueError("samples 不可為空")
    key_count = len(samples[0])
    if key_count == 0:
        raise ValueError("samples 中每幀至少需包含 1 顆按鍵")
    if any(len(frame) != key_count for frame in samples):
        raise ValueError("samples 中各幀按鍵數不一致")
    n = len(samples)
    metrics: list[KeyNoiseMetric] = []

    for k in range(key_count):
        vals = [frame[k] for frame in samples]
        mean = sum(vals) / n
        var = sum((v - mean) ** 2 for v in vals) / n
        rms = math.sqrt(var)
        p2p = max(vals) - min(vals)
        base = baselines[k] if baselines is not None and k < len(baselines) else int(round(mean))
        btm = bottoms[k] if bottoms is not None and k < len(bottoms) else max(0, base - 1000)
        span = abs(base - btm)
        rms_cmm = (rms * full_travel_cmm / span) if span >= 64 else 0.0
        metrics.append(
            KeyNoiseMetric(
                key_index=k,
                mean_adc=round(mean, 2),
                rms_lsb=round(rms, 3),
                p2p_lsb=p2p,
                rms_cmm=round(rms_cmm, 3),
                baseline_adc=base,
                bottom_adc=btm,
                span_adc=span,
            )
        )

    avg_rms_lsb = sum(m.rms_lsb for m in metrics) / key_count
    max_rms_lsb = max(m.rms_lsb for m in metrics)
    max_p2p_lsb = max(m.p2p_lsb for m in metrics)
    avg_rms_cmm = sum(m.rms_cmm for m in metrics) / key_count
    max_rms_cmm = max(m.rms_cmm for m in metrics)
    worst = tuple(sorted(metrics, key=lambda m: (m.rms_lsb, m.p2p_lsb), reverse=True)[:5])

    return NoiseSummary(
        sample_count=n,
        key_count=key_count,
        avg_rms_lsb=round(avg_rms_lsb, 3),
        max_rms_lsb=round(max_rms_lsb, 3),
        max_p2p_lsb=max_p2p_lsb,
        avg_rms_cmm=round(avg_rms_cmm, 3),
        max_rms_cmm=round(max_rms_cmm, 3),
        worst_keys=worst,
        per_key=tuple(metrics),
    )


def analyze_crosstalk(
    frames: list[tuple[int, ...]],
    rest_means: tuple[float, ...],
    active_threshold_lsb: float = 150.0,
) -> tuple[int | None, float, list[tuple[int, float]]]:
    """從連續快照偵測被按壓主鍵，並計算其餘非按壓鍵的最大串擾偏移量（LSB）。"""
    if not frames or not rest_means:
        return None, 0.0, []
    key_count = len(rest_means)
    best_frame_idx = -1
    best_key = -1
    best_delta = 0.0

    for fi, frame in enumerate(frames):
        for k in range(min(key_count, len(frame))):
            delta = abs(rest_means[k] - frame[k])
            if delta > best_delta:
                best_delta = delta
                best_key = k
                best_frame_idx = fi

    if best_frame_idx < 0 or best_delta < active_threshold_lsb:
        return None, best_delta, []

    peak_frame = frames[best_frame_idx]
    other_shifts: list[tuple[int, float]] = []
    for k in range(min(key_count, len(peak_frame))):
        if k == best_key:
            continue
        shift = round(abs(rest_means[k] - peak_frame[k]), 2)
        if shift < active_threshold_lsb:
            other_shifts.append((k, shift))
    other_shifts.sort(key=lambda item: item[1], reverse=True)
    return best_key, round(best_delta, 2), other_shifts[:5]


def _query_u16_snapshot(channel_hidraw: Path, mode: int) -> tuple[int, ...] | None:
    raw = woot_send_feature_and_read(channel_hidraw, CMD_GET_ALL_RAW_ADC, bytes([mode]))
    parsed = parse_woot_reply(raw)
    if parsed is None or parsed[1] != 0x88:
        return None
    return parse_all_u16_snapshot(parsed[2])


def _query_scan_timing(channel_hidraw: Path) -> ScanTimingDiag | None:
    raw = woot_send_feature_and_read(channel_hidraw, CMD_SCAN_TIMING, b"\x00")
    parsed = parse_woot_reply(raw)
    if parsed is None or parsed[1] != 0x88:
        return None
    return parse_scan_timing(parsed[2])


def _apply_scan_timing(
    channel_hidraw: Path,
    col_us_x10: int,
    mux_us_x10: int,
    adc_sampletime: int,
) -> ScanTimingDiag | None:
    raw = woot_send_feature_and_read(
        channel_hidraw,
        CMD_SCAN_TIMING,
        bytes([1, col_us_x10 & 0xFF, mux_us_x10 & 0xFF, adc_sampletime & 0xFF]),
    )
    parsed = parse_woot_reply(raw)
    if parsed is None or parsed[1] != 0x88:
        return None
    return parse_scan_timing(parsed[2])


def run_hardware_bench(
    channel_hidraw: Path,
    *,
    duration_s: float = 3.0,
    noise_samples: int = 120,
    crosstalk_sec: float = 0.0,
    sweep: bool = False,
    json_output: Path | None = None,
) -> tuple[bool, list[str]]:
    """對運行中的自定義韌體執行純唯讀掃描頻率、雜訊與串擾基準測試。"""
    lines: list[str] = []
    report_data: dict[str, object] = {}

    # 1. 讀取基礎效能資訊 (0xAF)
    raw_perf = woot_send_feature_and_read(channel_hidraw, CMD_GET_PERF_STATS, b"")
    parsed_perf = parse_woot_reply(raw_perf)
    perf: WootPerfStats | None = None
    if parsed_perf is not None and parsed_perf[1] == 0x88:
        perf = parse_perf_stats(parsed_perf[2])
    if perf is not None:
        lines.append(
            f"[基礎遙測 0xAF] polling={perf.polling_hz} Hz | tachyon={perf.tachyon_mode} | "
            f"avg={perf.avg_scan_us} µs (~{perf.approx_scan_hz:.0f} Hz) | "
            f"peak={perf.peak_scan_us} µs | 總幀數={perf.scan_frames}"
        )
        report_data["perf_legacy"] = asdict(perf)

    # 2. 重置並量測精準時間視窗 (0xB4)
    rst_raw = woot_send_feature_and_read(channel_hidraw, CMD_GET_BENCH_STATS, b"\x01")
    rst_parsed = parse_woot_reply(rst_raw)
    bench: BenchWindowStats | None = None
    if rst_parsed is not None and rst_parsed[1] == 0x88:
        t0 = time.monotonic()
        time.sleep(max(0.2, duration_s))
        end_raw = woot_send_feature_and_read(channel_hidraw, CMD_GET_BENCH_STATS, b"\x00")
        elapsed_s = time.monotonic() - t0
        end_parsed = parse_woot_reply(end_raw)
        if end_parsed is not None and end_parsed[1] == 0x88:
            bench = parse_bench_stats(end_parsed[2])
            if bench is not None:
                eff_hz = bench.window_frames / elapsed_s if elapsed_s > 0 else 0.0
                p50 = bench.percentile_upper_us(0.50)
                p95 = bench.percentile_upper_us(0.95)
                p99 = bench.percentile_upper_us(0.99)
                lines.append(
                    f"[視窗基準 0xB4] 視窗={elapsed_s:.2f}s | 幀數={bench.window_frames} "
                    f"({eff_hz:.0f} Hz 實測)"
                )
                lines.append(
                    f"  耗時分布：min={bench.min_scan_us} µs | avg={bench.avg_scan_us} µs "
                    f"(~{bench.approx_scan_hz:.0f} Hz) | P50<={p50} µs | P95<={p95} µs | "
                    f"P99<={p99} µs | max={bench.max_scan_us} µs"
                )
                hw_pct = (
                    (bench.hw_scan_avg_us * 100.0 / bench.avg_scan_us)
                    if bench.avg_scan_us > 0
                    else 0.0
                )
                sw_pct = (
                    (bench.sw_post_avg_us * 100.0 / bench.avg_scan_us)
                    if bench.avg_scan_us > 0
                    else 0.0
                )
                lines.append(
                    f"  耗時拆解：硬體掃描+按鍵級磁軸運算={bench.hw_scan_avg_us} µs "
                    f"({hw_pct:.1f}%) | "
                    f"後段鍵位/手把/USB={bench.sw_post_avg_us} µs ({sw_pct:.1f}%)"
                )
                lines.append("  微秒直方圖：")
                total_h = max(1, sum(bench.hist_buckets))
                for label, cnt in zip(HIST_BUCKET_LABELS, bench.hist_buckets, strict=True):
                    pct = cnt * 100.0 / total_h
                    bar = "#" * int(round(pct / 2.5))
                    lines.append(f"    {label:11s}: {cnt:7d} ({pct:5.1f}%) {bar}")
                report_data["bench_window"] = {
                    **asdict(bench),
                    "elapsed_s": round(elapsed_s, 3),
                    "measured_hz": round(eff_hz, 1),
                    "p50_upper_us": p50,
                    "p95_upper_us": p95,
                    "p99_upper_us": p99,
                }
    else:
        lines.append("[提示] 裝置韌體尚未包含 0xB4/0xB5 基準擴充指令（請刷入 Phase 0+ 韌體）。")

    # 2.5 硬體掃描內部 4 段微秒拆解 (0xB6)
    timing_diag = _query_scan_timing(channel_hidraw)
    if timing_diag is not None:
        lines.append(
            f"[硬體拆解 0xB6] col={timing_diag.col_us:.2f} µs ({timing_diag.settle_col_cycles} cyc)"
            f" | mux={timing_diag.mux_us:.2f} µs ({timing_diag.settle_mux_cycles} cyc)"
            f" | ADC=div{timing_diag.adc_div} / {timing_diag.sampletime_label}"
        )
        lines.append(
            f"  單幀內部耗時：14欄穩壓={timing_diag.col_settle_us} µs"
            f"（其中61鍵磁軸運算累計={timing_diag.col_cb_us} µs，重疊於空檔）|"
            f" 47列MUX={timing_diag.mux_settle_us} µs |"
            f" 61次ADC+並發等待={timing_diag.adc_conv_us} µs"
        )
        report_data["scan_timing_diag"] = asdict(timing_diag)

    # 2.6 磁軸雙向溫壓補償即時遙測 (0xB7)
    th_raw = woot_send_feature_and_read(channel_hidraw, CMD_GET_THERMAL_INFO, b"")
    th_parsed = parse_woot_reply(th_raw)
    if th_parsed is not None and th_parsed[1] == 0x88:
        th_info = parse_thermal_info(th_parsed[2])
        if th_info is not None:
            lines.append(
                f"[溫壓補償 0xB7] 晶片溫度={th_info.cur_temp_c:.1f}°C "
                f"(Δ{th_info.delta_temp_c:+.1f}°C) | "
                f"VDDA={th_info.cur_vdda_mv} mV (基準 {th_info.ref_vdda_mv} mV) | "
                f"共模零點補償={th_info.common_shift_lsb:+d} LSB | "
                f"跨度係數={th_info.span_scale_permille / 10.0:.1f}% "
                f"(累計 {th_info.update_count} 週期)"
            )
            report_data["thermal_info"] = asdict(th_info)

    # 3. 全盤 61 鍵靜止雜訊量測 (0xB5)
    noise_summary: NoiseSummary | None = None
    if noise_samples > 0:
        baselines = _query_u16_snapshot(channel_hidraw, 1)
        bottoms = _query_u16_snapshot(channel_hidraw, 3)
        frames: list[tuple[int, ...]] = []
        if baselines is not None:
            for _ in range(noise_samples):
                snap = _query_u16_snapshot(channel_hidraw, 0)
                if snap is not None:
                    frames.append(snap)
        if frames:
            noise_summary = compute_noise_summary(frames, baselines, bottoms)
            lines.append(
                f"[靜止雜訊 0xB5] 採樣={noise_summary.sample_count} 幀 × "
                f"{noise_summary.key_count} 鍵"
            )
            lines.append(
                f"  全盤平均 RMS={noise_summary.avg_rms_lsb:.3f} LSB "
                f"({noise_summary.avg_rms_cmm / 100:.4f} mm) | "
                f"最差鍵 RMS={noise_summary.max_rms_lsb:.3f} LSB "
                f"({noise_summary.max_rms_cmm / 100:.4f} mm) | "
                f"最大峰對峰={noise_summary.max_p2p_lsb} LSB"
            )
            lines.append("  雜訊 Top 5 鍵位：")
            for m in noise_summary.worst_keys:
                lines.append(
                    f"    key={m.key_index:2d}: mean={m.mean_adc:7.2f} rms={m.rms_lsb:.3f} LSB "
                    f"({m.rms_cmm / 100:.4f} mm) p2p={m.p2p_lsb:2d} "
                    f"base={m.baseline_adc} span={m.span_adc}"
                )
            report_data["noise"] = asdict(noise_summary)

    # 4. 選配串擾測試（需使用者於監測期間按下單鍵到底）
    if crosstalk_sec > 0.0:
        if noise_summary is None:
            lines.append(
                "[串擾監測] 已略過：需先取得靜止基準"
                "（請確保 --noise-samples > 0 且韌體支援 0xB5）。"
            )
        else:
            rest_means = tuple(m.mean_adc for m in noise_summary.per_key)
            lines.append(
                f"[串擾監測] 正在採集 {crosstalk_sec:.1f}s（期間請單獨按壓任一按鍵到底）..."
            )
            ct_frames: list[tuple[int, ...]] = []
            deadline = time.monotonic() + crosstalk_sec
            while time.monotonic() < deadline:
                snap = _query_u16_snapshot(channel_hidraw, 0)
                if snap is not None:
                    ct_frames.append(snap)
            pressed_key, peak_delta, shifts = analyze_crosstalk(ct_frames, rest_means)
            if pressed_key is None:
                lines.append(f"  未偵測到明顯按鍵壓下（最大變動 {peak_delta:.1f} LSB）。")
            else:
                lines.append(
                    f"  偵測到主按鍵 key={pressed_key}（峰值變化 {peak_delta:.1f} LSB），"
                    "其餘非按壓鍵最大偏移 Top 5："
                )
                for k, sh in shifts:
                    lines.append(f"    key={k:2d}: 偏移 {sh:.2f} LSB")
                report_data["crosstalk"] = {
                    "pressed_key": pressed_key,
                    "peak_delta_lsb": peak_delta,
                    "top_other_shifts": shifts,
                }

    # 5. Phase 2 RAM-Only 自動時序拐點掃描（不寫 Flash，結束自動恢復預設值）
    if sweep and timing_diag is None:
        lines.append("[Phase 2 時序掃描] 已略過：目前韌體未支援 SCAN_TIMING (0xB6) 指令。")
    elif sweep and timing_diag is not None:
        lines.append("[Phase 2 時序掃描] 正在以純 RAM 模式逐檔測試（絕不寫 Flash，結束自動還原）：")
        lines.append(
            "  檔位(col/mux/adc)    | avg µs (  Hz) | col/cb/mux/adc µs  | "
            "avgRMS | maxRMS | maxDC偏移"
        )
        sweep_rows: list[dict[str, object]] = []
        base_means: tuple[float, ...] | None = None
        baselines = _query_u16_snapshot(channel_hidraw, 1)
        bottoms = _query_u16_snapshot(channel_hidraw, 3)
        restored: ScanTimingDiag | None = None
        try:
            for col_x10, mux_x10, st in SWEEP_PROFILES:
                applied = _apply_scan_timing(channel_hidraw, col_x10, mux_x10, st)
                if applied is None:
                    lines.append(f"  {col_x10 / 10:.1f}/{mux_x10 / 10:.1f}/st{st} -> 套用失敗")
                    continue
                time.sleep(0.08)
                _ = woot_send_feature_and_read(channel_hidraw, CMD_GET_BENCH_STATS, b"\x01")
                t_s = time.monotonic()
                time.sleep(0.8)
                b_raw = woot_send_feature_and_read(channel_hidraw, CMD_GET_BENCH_STATS, b"\x00")
                dt_s = time.monotonic() - t_s
                b_parsed = parse_woot_reply(b_raw)
                b_stat = (
                    parse_bench_stats(b_parsed[2])
                    if (b_parsed is not None and b_parsed[1] == 0x88)
                    else None
                )
                t_now = _query_scan_timing(channel_hidraw)
                snaps: list[tuple[int, ...]] = []
                for _ in range(max(40, min(noise_samples if noise_samples > 0 else 60, 80))):
                    s = _query_u16_snapshot(channel_hidraw, 0)
                    if s is not None:
                        snaps.append(s)
                if not snaps or b_stat is None:
                    continue
                ns = compute_noise_summary(snaps, baselines, bottoms)
                means = tuple(m.mean_adc for m in ns.per_key)
                if base_means is None:
                    base_means = means
                max_dc_shift = max(
                    abs(a - b) for a, b in zip(means, base_means, strict=True)
                )
                eff_hz = b_stat.window_frames / dt_s if dt_s > 0 else 0.0
                st_label = (
                    t_now.sampletime_label
                    if t_now is not None
                    else (
                        ADC_SAMPLETIME_LABELS[st]
                        if 0 <= st < len(ADC_SAMPLETIME_LABELS)
                        else f"raw({st})"
                    )
                )
                label = f"{col_x10 / 10:.1f}µs/{mux_x10 / 10:.1f}µs/{st_label}"
                if t_now is not None:
                    seg_str = (
                        f"{t_now.col_settle_us:3d}/{t_now.col_cb_us:3d}/"
                        f"{t_now.mux_settle_us:3d}/{t_now.adc_conv_us:3d}  "
                    )
                else:
                    seg_str = "N/A (0xB6 讀取逾時)"
                lines.append(
                    f"  {label:20s} | {b_stat.avg_scan_us:4d} ({eff_hz:5.0f}) | "
                    f"{seg_str:18s} | "
                    f"{ns.avg_rms_lsb:6.3f} | {ns.max_rms_lsb:6.3f} | {max_dc_shift:6.2f} LSB"
                )
                sweep_rows.append(
                    {
                        "col_us": col_x10 / 10.0,
                        "mux_us": mux_x10 / 10.0,
                        "adc_sampletime": st,
                        "avg_scan_us": b_stat.avg_scan_us,
                        "measured_hz": round(eff_hz, 1),
                        "col_settle_us": t_now.col_settle_us if t_now is not None else None,
                        "col_cb_us": t_now.col_cb_us if t_now is not None else None,
                        "mux_settle_us": t_now.mux_settle_us if t_now is not None else None,
                        "adc_conv_us": t_now.adc_conv_us if t_now is not None else None,
                        "avg_rms_lsb": ns.avg_rms_lsb,
                        "max_rms_lsb": ns.max_rms_lsb,
                        "max_dc_shift_lsb": round(max_dc_shift, 2),
                    }
                )
        finally:
            # 確保無論成功或中斷皆嘗試恢復預設安全掃描時序
            try:
                restored = _apply_scan_timing(channel_hidraw, 0, 0, 0)
            except OSError:
                restored = None
        if restored is not None:
            lines.append(
                f"  已自動恢復預設安全掃描時序（{restored.col_us:.1f} µs / "
                f"{restored.mux_us:.1f} µs / {restored.sampletime_label}）。"
            )
        else:
            lines.append(
                "  [警告] 恢復預設掃描時序失敗或裝置已離線，請重新插拔鍵盤以重置 RAM 參數。"
            )
        report_data["sweep"] = sweep_rows

    if json_output is not None:
        json_output.parent.mkdir(parents=True, exist_ok=True)
        json_output.write_text(
            json.dumps(report_data, ensure_ascii=False, indent=2),
            encoding="utf-8",
        )
        lines.append(f"[匯出] 基準報表已儲存至：{json_output}")

    return (perf is not None or bench is not None), lines
