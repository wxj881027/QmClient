# 请抬头享受阳光｜日子很好 我很我---------致咩子
#!/usr/bin/env python3
"""Rust 依赖审计：优先运行 cargo deny check，缺失时回退 cargo audit。"""

from __future__ import annotations

import os
import shutil
from pathlib import Path

from lib import runner
from lib.report import ResultCollector

REPO_ROOT = Path(__file__).resolve().parents[3]
TITLE = "Rust 依赖审计"


def _resolve_tool(name: str) -> str | None:
	resolved = shutil.which(name)
	if resolved:
		return resolved
	cargo = shutil.which("cargo")
	if not cargo:
		return None
	suffix = ".exe" if Path(cargo).suffix.lower() == ".exe" else ""
	sibling = Path(cargo).with_name(name + suffix)
	return str(sibling) if sibling.exists() else None


def run(results: ResultCollector, included: list[str], dry_run: bool = False) -> None:
	deny = _resolve_tool("cargo-deny")
	audit = None if deny else _resolve_tool("cargo-audit")
	if not deny and not audit:
		detail = "PATH 中未找到 cargo-deny / cargo-audit"
		if os.environ.get("GITHUB_ACTIONS") == "true":
			results.add("FAIL", TITLE, f"{detail}，CI 必须安装依赖审计工具")
		else:
			results.add("WARN", TITLE, f"{detail}，已跳过")
		return
	if dry_run:
		results.add("INFO", TITLE, "DryRun，仅展示命令")
		return
	if deny:
		code, out = runner.run([deny, "check"], title="cargo deny check", cwd=REPO_ROOT, check=False)
	else:
		code, out = runner.run([audit, "audit"], title="cargo audit", cwd=REPO_ROOT, check=False)
	if code != 0:
		results.add("FAIL", TITLE, out)
		return
	results.add("PASS", TITLE, "cargo deny check 通过" if deny else "cargo audit 通过")
