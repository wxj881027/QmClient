#!/usr/bin/env python3
"""把逐 zoom 档位的多轮 runtime_diagnostics report.json 汇成基线曲线表。

用法：python zoom_curve.py <report.json> [...]

每份报告须带 condition.set 里的 cl_default_zoom=<档>；缺该项的报告被跳过并在表头注明。
排除启动段 stage（video_modes_prewarm）后比较分布；样本 <50 的档位标注样本不足。
输出 Markdown 表到 stdout（落盘由调用方决定）。"""

from __future__ import annotations

import json
import sys
from pathlib import Path

EXCLUDED_STAGES = {"video_modes_prewarm"}
MIN_SAMPLES = 50


def zoom_of(report: dict) -> int | None:
	for item in report.get("condition", {}).get("set", []):
		if item.startswith("cl_default_zoom="):
			try:
				return int(item.split("=", 1)[1])
			except ValueError:
				return None
	return None


def load_rows(report_path: Path) -> list[float]:
	"""回读报告同目录的 perf 日志，逐行提取 duration_ms 并排除启动段，返回数值列表。"""
	import re

	report = json.loads(report_path.read_text(encoding="utf-8"))
	perf_name = report.get("perf_log", "")
	perf_path = report_path.parent / perf_name if perf_name else None
	if perf_path is None or not perf_path.is_file():
		return []
	values: list[float] = []
	pattern = re.compile(r'"?duration_ms"?\s*[:=]\s*"?([0-9]+(?:\.[0-9]+)?)')
	for line in perf_path.read_text(encoding="utf-8", errors="replace").splitlines():
		if "duration_ms" not in line:
			continue
		if any(f'"stage":"{s}"' in line or f"stage={s}" in line for s in EXCLUDED_STAGES):
			continue
		m = pattern.search(line)
		if m:
			values.append(float(m.group(1)))
	return values


def pct(sorted_values: list[float], p: float) -> float | None:
	if not sorted_values:
		return None
	return sorted_values[min(int(p * len(sorted_values)), len(sorted_values) - 1)]


def fmt(value: float | None) -> str:
	return "-" if value is None else f"{value:.3f}"


def render(report_paths: list[Path]) -> str:
	rows: list[tuple[int, Path, list[float]]] = []
	skipped: list[str] = []
	for path in report_paths:
		report = json.loads(path.read_text(encoding="utf-8"))
		zoom = zoom_of(report)
		if zoom is None:
			skipped.append(path.parent.name)
			continue
		rows.append((zoom, path, load_rows(path)))
	rows.sort(key=lambda r: r[0])
	lines = ["# Zoom 档位基线曲线（demo 回放，剔除 video_modes_prewarm 启动段）", ""]
	if skipped:
		lines.append(f"跳过（无 cl_default_zoom）：{', '.join(skipped)}")
		lines.append("")
	lines.append("| zoom 档 | 样本数 | 中位 ms | p95 ms | 最大 ms | 备注 |")
	lines.append("|---|---|---|---|---|---|")
	for zoom, _path, values in rows:
		sorted_values = sorted(values)
		note = "样本不足" if len(values) < MIN_SAMPLES else ""
		lines.append(f"| {zoom} | {len(values)} | {fmt(pct(sorted_values, 0.5))} | {fmt(pct(sorted_values, 0.95))} | {fmt(pct(sorted_values, 1.0))} | {note} |")
	lines.append("")
	lines.append("口径：每档为独立进程一轮 20s demo 回放；数值为 qm_perf 阶段行 duration_ms 分布，样本 <50 不作结论。")
	return "\n".join(lines) + "\n"


def main() -> int:
	if len(sys.argv) < 2:
		print(__doc__)
		return 2
	print(render([Path(p) for p in sys.argv[1:]]), end="")
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
