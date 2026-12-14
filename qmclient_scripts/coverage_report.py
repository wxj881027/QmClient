#!/usr/bin/env python3
"""把 Clang 源级覆盖率（.profraw）汇总为 line/function/region 报告。

口径必须说清（见 src/test/AGENTS.md）：只统计仓库 src/ 下（排除 src/test/）、被测试
二进制实际编译过的实现源文件；不含 Rust、不含未运行的客户端/服务端二进制、不含仓外
头文件。本报告不设阈值、不拦截合并——先让覆盖率可知，再谈下限。
"""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
from pathlib import Path

TEST_BINARY_NAMES = ("testrunner", "qm-ui-popup-tests", "qm-prediction-tests", "qm-nmt-tests", "qm-script-allocation-tests", "qm-tsf-allocation-tests")


def _percent(covered: int, count: int) -> float:
	return round(covered * 100.0 / count, 2) if count else 0.0


def _ratio(entry: dict, key: str) -> tuple[int, int]:
	# llvm-cov export 把三项计数放在文件条目的 summary 子对象里。
	summary = entry.get("summary", entry).get(key, {})
	return int(summary.get("covered", 0)), int(summary.get("count", 0))


def parse_llvm_cov_export(export: dict, source_root: str) -> list[dict]:
	"""从 llvm-cov export JSON 里挑出仓库生产源文件并数未覆盖行。

	未覆盖行按 segment 判断：同一源码行有任一计数 > 0 即算覆盖。路径统一成相对仓库根
	的 posix 路径；仓外文件与测试自身文件直接排除。
	"""
	root = Path(source_root).resolve()
	files = []
	for block in export.get("data", []):
		for entry in block.get("files", []):
			path = Path(entry.get("filename", ""))
			try:
				relative = path.resolve().relative_to(root)
			except ValueError:
				continue
			posix = relative.as_posix()
			if not posix.startswith("src/") or posix.startswith("src/test/"):
				continue
			lines_covered, lines = _ratio(entry, "lines")
			functions_covered, functions = _ratio(entry, "functions")
			regions_covered, regions = _ratio(entry, "regions")
			covered_lines = {
				int(segment[0])
				for segment in entry.get("segments", [])
				if len(segment) >= 4 and segment[3] and segment[2]
			}
			files.append({
				"path": posix,
				"lines": lines,
				"lines_covered": lines_covered,
				"functions": functions,
				"functions_covered": functions_covered,
				"regions": regions,
				"regions_covered": regions_covered,
				"uncovered_lines": max(lines - len(covered_lines), 0),
			})
	files.sort(key=lambda item: item["path"])
	return files


def summarize_totals(files: list[dict], top: int = 30) -> dict:
	def total(key_count: str, key_covered: str) -> dict:
		count = sum(int(item[key_count]) for item in files)
		covered = sum(int(item[key_covered]) for item in files)
		return {"count": count, "covered": covered, "percent": _percent(covered, count)}

	return {
		"lines": total("lines", "lines_covered"),
		"functions": total("functions", "functions_covered"),
		"regions": total("regions", "regions_covered"),
		"files": len(files),
		"worst_files": sorted(files, key=lambda item: (-item["uncovered_lines"], item["path"]))[:top],
	}


def render_markdown(summary: dict) -> str:
	def row(name: str, item: dict) -> str:
		return f"| {name} | {item['covered']} / {item['count']} | {item['percent']:.2f}% |"

	out = [
		"# C++ 覆盖率报告（Clang 源级）",
		"",
		"口径：仅统计仓库 `src/`（排除 `src/test/`）下被测试二进制编译过的实现文件；"
		"不含 Rust、未运行的客户端/服务端二进制与仓外头文件。无阈值拦截，仅供观察。",
		"",
		f"纳入文件：{summary['files']}",
		"",
		"| 指标 | 覆盖 | 比例 |",
		"| --- | --- | --- |",
		row("line", summary["lines"]),
		row("function", summary["functions"]),
		row("region（近似 branch）", summary["regions"]),
		"",
		"## 未覆盖行最多的文件",
		"",
		"| 文件 | 未覆盖行 | 总行 |",
		"| --- | --- | --- |",
	]
	for item in summary["worst_files"]:
		if item["uncovered_lines"]:
			out.append(f"| `{item['path']}` | {item['uncovered_lines']} | {item['lines']} |")
	if not summary["worst_files"]:
		out.append("| （无） | 0 | 0 |")
	out.append("")
	return "\n".join(out)


def _run(command: list[str]) -> str:
	result = subprocess.run(command, capture_output=True, text=True)
	if result.returncode != 0:
		raise SystemExit(f"命令失败：{' '.join(command)}\n{result.stderr}")
	return result.stdout


def discover_binaries(build_dir: Path) -> list[Path]:
	found = []
	for name in TEST_BINARY_NAMES:
		for candidate in (build_dir / name, build_dir / f"{name}.exe"):
			if candidate.is_file():
				found.append(candidate)
	return sorted(found)


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--build-dir", type=Path, default=Path("build"))
	parser.add_argument("--source-root", type=Path, default=Path("."))
	parser.add_argument("--profile-dir", type=Path, default=None, help="存放 .profraw 的目录；默认构建目录下的 coverage 子目录")
	parser.add_argument("--output-dir", type=Path, default=Path("coverage-report"))
	parser.add_argument("--binary", action="append", type=Path, default=[], help="显式指定测试二进制（可重复）；默认自动发现")
	parser.add_argument("--top", type=int, default=30)
	args = parser.parse_args()

	profdata_tool = shutil.which("llvm-profdata")
	cov_tool = shutil.which("llvm-cov")
	if not profdata_tool or not cov_tool:
		raise SystemExit("缺少 llvm-profdata / llvm-cov：请用 Clang 工具链运行（见 .github/workflows/coverage.yml）")

	binaries = list(args.binary) or discover_binaries(args.build_dir)
	missing = [str(path) for path in binaries if not path.is_file()]
	if missing or not binaries:
		raise SystemExit(f"未找到测试二进制（构建目录 {args.build_dir}）：{missing or '无显式也无自动发现结果'}")

	profile_dir = args.profile_dir or (args.build_dir / "coverage")
	profraws = sorted(profile_dir.glob("*.profraw")) or sorted(args.build_dir.rglob("*.profraw"))
	if not profraws:
		raise SystemExit(f"{profile_dir} 下没有 .profraw：测试必须在 LLVM_PROFILE_FILE 环境下运行，见覆盖率 workflow")

	args.output_dir.mkdir(parents=True, exist_ok=True)
	merged = args.output_dir / "default.profdata"
	_run([profdata_tool, "merge", "-sparse", "-o", str(merged), *[str(path) for path in profraws]])
	objects = [arg for path in binaries[1:] for arg in ("-object", str(path))]
	export_text = _run([cov_tool, "export", "-instr-profile", str(merged), str(binaries[0]), *objects])
	files = parse_llvm_cov_export(json.loads(export_text), str(args.source_root.resolve()))
	if not files:
		raise SystemExit("覆盖率导出里没有本仓库 src/ 实现文件：检查编译插桩与 --source-root 是否一致")
	summary = summarize_totals(files, top=args.top)
	(args.output_dir / "coverage-summary.json").write_text(json.dumps(summary, ensure_ascii=False, indent=1), encoding="utf-8")
	(args.output_dir / "coverage.md").write_text(render_markdown(summary), encoding="utf-8")
	print(render_markdown(summary))
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
