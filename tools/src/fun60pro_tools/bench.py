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


def run_hardware_bench(
    channel_hidraw: Path,
    *,
    duration_s: float = 3.0,
    noise_samples: int = 120,
    crosstalk_sec: float = 0.0,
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
                    f"  耗時拆解：硬體掃描+欄運算={bench.hw_scan_avg_us} µs ({hw_pct:.1f}%) | "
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
    if crosstalk_sec > 0.0 and noise_summary is not None:
        rest_means = tuple(m.mean_adc for m in noise_summary.per_key)
        lines.append(f"[串擾監測] 正在採集 {crosstalk_sec:.1f}s（期間請單獨按壓任一按鍵到底）...")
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

    if json_output is not None:
        json_output.parent.mkdir(parents=True, exist_ok=True)
        json_output.write_text(
            json.dumps(report_data, ensure_ascii=False, indent=2),
            encoding="utf-8",
        )
        lines.append(f"[匯出] 基準報表已儲存至：{json_output}")

    return (perf is not None or bench is not None), lines
