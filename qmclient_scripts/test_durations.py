#!/usr/bin/env python3
"""汇总 gtest JSON 输出的单用例耗时，定位全量测试的墙钟大头。

数据源是每个测试二进制的 --gtest_output=json:<文件> 输出（由 run_cxx_tests 脚本在
QM_GTEST_DURATION_DIR 环境变量下统一开启）。运行分片（GTEST_SHARD_INDEX/TOTAL）时同一
二进制会产生多个 JSON 文件，全部合并统计；某套件被拆到多个分片时 suite 汇总仍按
套件名合并。只报告现状，不设耗时上限拦截。
"""

from __future__ import annotations

import argparse
import json
from collections import defaultdict
from pathlib import Path

TEST_BINARY_NAMES = ("testrunner", "qm-ui-popup-tests", "qm-prediction-tests", "qm-nmt-tests", "qm-script-allocation-tests", "qm-tsf-allocation-tests")


def _time_seconds(value) -> float:
	# gtest JSON 的 time 是 "0.065s" 形式的字符串（少数版本为数值秒），统一成秒。
	if isinstance(value, str):
		return float(value.removesuffix("s") or 0)
	return float(value or 0)


def parse_gtest_json(export: dict, binary: str) -> list[dict]:
	"""从一个 gtest JSON 输出中提取逐用例记录（真实结构：testsuites[].testsuite[]）。"""
	records = []
	suites = export.get("testsuites") or export.get("suites") or []
	for suite in suites:
		cases = suite.get("testsuite") or suite.get("testcase") or []
		for case in cases:
			records.append({
				"binary": binary,
				"suite": case.get("classname") or suite.get("name", ""),
				"test": case.get("name", ""),
				"file": case.get("file", ""),
				"line": case.get("line", 0),
				"status": case.get("status", ""),
				"result": case.get("result", ""),
				"time_ms": round(_time_seconds(case.get("time")) * 1000.0, 3),
			})
	return records


def summarize_durations(records: list[dict], binaries=(), top: int = 30) -> dict:
	"""逐用例总表按 suite 聚合（计数/总时长/最慢单例），另给全场最慢 Top-N。"""
	suites: dict[str, dict] = defaultdict(lambda: {"tests": 0, "total_time_ms": 0.0, "max_time_ms": 0.0})
	for record in records:
		bucket = suites[record["suite"]]
		bucket["tests"] += 1
		bucket["total_time_ms"] += record["time_ms"]
		bucket["max_time_ms"] = max(bucket["max_time_ms"], record["time_ms"])
	suite_rows = [
		{"suite": name, "tests": bucket["tests"], "total_time_ms": round(bucket["total_time_ms"], 3), "max_time_ms": round(bucket["max_time_ms"], 3)}
		for name, bucket in suites.items()
	]
	suite_rows.sort(key=lambda item: (-item["total_time_ms"], item["suite"]))
	slowest = sorted(records, key=lambda item: (-item["time_ms"], item["suite"], item["test"]))[:top]
	return {
		"binaries": list(binaries),
		"tests": len(records),
		"total_time_ms": round(sum(record["time_ms"] for record in records), 3),
		"slowest": slowest,
		"suites": suite_rows,
	}


def load_records(duration_dir: Path) -> tuple[list[dict], list[str]]:
	"""读取目录下全部 gtest JSON；文件名以二进制名为前缀（允许分片后缀）。"""
	records: list[dict] = []
	binaries: list[str] = []
	for path in sorted(duration_dir.glob("*.json")):
		binary = next((name for name in TEST_BINARY_NAMES if path.name.startswith(name)), path.stem)
		if binary not in binaries:
			binaries.append(binary)
		records.extend(parse_gtest_json(json.loads(path.read_text(encoding="utf-8")), binary))
	return records, binaries


def render_markdown(summary: dict) -> str:
	out = [
		"# 测试耗时报告",
		"",
		f"数据来源：`--gtest_output=json:` 共 {summary['tests']} 个用例，"
		f"逐用例串行时长合计 {summary['total_time_ms']:.0f} ms（分片/并行时墙钟更短，此值仅作分布参考）。",
		"",
		"## 最慢的用例",
		"",
		"| 用例 | 耗时 (ms) | 二进制 | 文件 |",
		"| --- | --- | --- | --- |",
	]
	for item in summary["slowest"]:
		out.append(f"| `{item['suite']}.{item['test']}` | {item['time_ms']:.1f} | {item['binary']} | {item['file']}:{item['line']} |")
	out += [
		"",
		"## 按 suite 汇总（总时长降序）",
		"",
		"| suite | 用例数 | 总时长 (ms) | 最慢单例 (ms) |",
		"| --- | --- | --- | --- |",
	]
	for item in summary["suites"]:
		out.append(f"| `{item['suite']}` | {item['tests']} | {item['total_time_ms']:.1f} | {item['max_time_ms']:.1f} |")
	out.append("")
	return "\n".join(out)


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--duration-dir", type=Path, default=Path("gtest-durations"), help="gtest JSON 所在的目录（run_cxx_tests 脚本按 QM_GTEST_DURATION_DIR 写入）")
	parser.add_argument("--output-dir", type=Path, default=Path("test-durations-report"))
	parser.add_argument("--top", type=int, default=30)
	args = parser.parse_args()

	if not args.duration_dir.is_dir():
		raise SystemExit(f"目录不存在：{args.duration_dir}（先运行带 QM_GTEST_DURATION_DIR 的 run_cxx_tests）")
	records, binaries = load_records(args.duration_dir)
	if not records:
		raise SystemExit(f"{args.duration_dir} 下没有 gtest JSON 用例记录")
	summary = summarize_durations(records, binaries=binaries, top=args.top)
	args.output_dir.mkdir(parents=True, exist_ok=True)
	(args.output_dir / "test-durations-summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=1), encoding="utf-8")
	(args.output_dir / "test-durations.md").write_text(render_markdown(summary), encoding="utf-8")
	print(render_markdown(summary))
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
