#!/usr/bin/env python3
"""把构建/测试的原始日志精简成可一眼判读的摘要，原文留在 --log 指定的文件里。

用法示例：
  python qmclient_scripts/build_summary.py --log tmp/build.log
  cmd 侧把任意命令的完整输出重定向到 tmp/build.log 后，再对此文件运行本脚本。

判读规则（只识别、不修复）：
  - error/warning/fatal/FAILED 行全部保留（含 MSVC 的 error C####、clang 的 error:、
    Ninja 的 FAILED: 与 CMake 的 CMake Error）；
  - 进度行 [x/y]、Running/Built target、LINK 等例行噪声折叠为计数；
  - 编译器例行提示（注意: 包含文件:）整类丢弃。
原文不被改动，摘要末尾给出原 log 路径与行数，agent 需要细节时按路径回读。
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

# 只认编译器/构建系统真正产出的报错形状，避免含 Error/FAILED 字样的测试名被误报：
# MSVC "foo.cpp(42,5): error C2065:"、clang/gcc "foo.cpp:42:5: error:"、
# Ninja "FAILED:"、CMake "CMake Error" 与 gtest 的 "[  FAILED  ]"。
ERROR_RE = re.compile(
	r"\(\d+,\d+\):\s*(?:fatal\s+)?error\b|:\d+:\d+:\s*(?:fatal\s+)?error[:\s]|"
	r"\berror\s+[A-Z]\d{3,4}\b|fatal error|FAILED:|CMake Error|undefined reference|"
	r"ninja: build stopped|\[\s*FAILED\s*\]",
	re.IGNORECASE,
)
WARNING_RE = re.compile(r"\(\d+,\d+\):\s*warning\b|:\d+:\d+:\s*warning[:\s]|\bwarning\s+[A-Z]\d{3,4}\b", re.IGNORECASE)
PROGRESS_RE = re.compile(r"^\[\s*\d+/\d+\]|Building CXX|Linking|Running |Built target|^\[\d+%\]")
INCLUDE_NOTE = "注意: 包含文件:"


def summarize_lines(lines: list[str], log_path: str) -> str:
	"""把一行一条的原始输出压成错误/警告原文 + 例行行计数 + 原文指针。"""
	errors: list[str] = []
	warnings: list[str] = []
	progress = 0
	skipped_notes = 0
	for line in lines:
		if line.startswith(INCLUDE_NOTE):
			skipped_notes += 1
		elif ERROR_RE.search(line):
			errors.append(line)
		elif WARNING_RE.search(line):
			warnings.append(line)
		elif PROGRESS_RE.search(line):
			progress += 1
	out = [f"# 构建日志摘要 — 原文 {len(lines)} 行: {Path(log_path).as_posix()}", ""]
	if errors:
		out.append(f"## 错误 {len(errors)} 条")
		out.append("")
		out.extend(errors)
		out.append("")
	if warnings:
		out.append(f"## 警告 {len(warnings)} 条")
		out.append("")
		out.extend(warnings)
		out.append("")
	if not errors and not warnings:
		out.append("未发现 error/warning/FAILED 行。")
		out.append("")
	out.append(
		f"（例行行 {progress} 行已折叠，编译器包含文件提示 {skipped_notes} 行已丢弃；"
		f"完整原文: {Path(log_path).as_posix()}）"
	)
	return "\n".join(out) + "\n"


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--log", type=Path, required=True, help="完整构建日志文件（不被改动）")
	parser.add_argument("--output", type=Path, default=None, help="摘要输出文件；省略则打印到 stdout")
	args = parser.parse_args()

	if not args.log.is_file():
		raise SystemExit(f"日志文件不存在：{args.log}")
	text = args.log.read_text(encoding="utf-8", errors="replace")
	summary = summarize_lines(text.splitlines(), str(args.log))
	if args.output:
		args.output.write_text(summary, encoding="utf-8")
		print(summary)
	else:
		print(summary)
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
