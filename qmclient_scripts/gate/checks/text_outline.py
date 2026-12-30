#!/usr/bin/env python3
"""文本描边默认 RGBA 防回潮检查。"""

from __future__ import annotations

from pathlib import Path

from lib import runner
from lib.report import ResultCollector


REPO_ROOT = Path(__file__).resolve().parents[3]
AUDIT_SCRIPT = REPO_ROOT / "qmclient_scripts" / "audit_text_outline.py"

TRIGGER_PREFIXES = ("src/game/client/", "src/engine/")


def should_run(changed: list[str]) -> bool:
	normalized = [path.replace("\\", "/") for path in changed]
	return any(path.startswith(TRIGGER_PREFIXES) for path in normalized)


def run(results: ResultCollector, changed: list[str], dry_run: bool = False) -> None:
	if not should_run(changed):
		results.add_not_applicable("文本描边默认 RGBA 防回潮", "改动范围未触及 UI/引擎渲染层")
		return
	if dry_run:
		results.add("INFO", "文本描边默认 RGBA 防回潮", "DryRun，仅展示命令")
		return
	code, out = runner.run_python(
		str(AUDIT_SCRIPT),
		"--check",
		title="文本描边默认 RGBA 防回潮",
		check=False,
	)
	summary = out.strip().splitlines()[-1] if out.strip() else "无输出"
	if code != 0:
		results.add("FAIL", "文本描边默认 RGBA 防回潮", out.strip() or "audit 脚本退出码非零")
		return
	results.add("PASS", "文本描边默认 RGBA 防回潮", summary)
