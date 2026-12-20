#!/usr/bin/env python3
"""派发 QmClient PR 任务到 Orca 临时 worktree。

入口示例：
  python qmclient_scripts/pr_workflow.py dispatch my-feature --title "feat: ..." --task-file tmp/task.md
  python qmclient_scripts/pr_workflow.py dispatch my-feature --task "实现并验证 ..." --dry-run

脚本只负责创建独立 worktree、分支和启动 agent；合并 PR 仍需人工或显式授权的操作。
Orca 的 worktree create 支持 --branch/--base-branch/--agent/--prompt，故用单条命令完成派发。
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import textwrap
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
SPEC_DIR = REPO_ROOT / "tmp" / "pr-tasks"
DEFAULT_REPO = "name:QmClient"
DEFAULT_AGENT = "omp"
DEFAULT_BASE = "origin/master"
BRANCH_PREFIX = "codex/"
SLUG_RE = re.compile(r"^[a-z0-9]+(?:-[a-z0-9]+)*$")


def build_spec(slug: str, title: str, branch: str, base: str, task: str) -> str:
    return textwrap.dedent(
        f"""\
        你是 QmClient 的单任务 PR 执行者。只处理下面的任务，不要扩展到无关改动。

        ## 任务
        - 标题: {title}
        - 期望分支: {branch}（用 `git branch --show-current` 确认当前 worktree 实际分支；以实际当前分支为准，不要另建分支）
        - 基线: {base}
        - Orca 工作树名: pr-{slug}

        ## 工作规则
        1. 先阅读仓库根 `AGENTS.md` 和命中的 `.agents/skills/`；实现和验证按仓库规范执行。
        2. 若 `ddnet-libs` 子模块未检出，执行 `git submodule update --init --recursive`。
        3. 按 `qmclient-verification-gate` 选择本任务所需的最小验证，覆盖改动和请求中的边界情况；构建和日志留在本 worktree 的 `tmp/`，不要使用其他工作树目录。
        4. 提交信息遵守 `qmclient_scripts/check_commit_msg.py`，只提交本任务改动；并行工作区里的其他改动保持原样。
        5. 本任务已授权：将当前分支 push 到 `origin` 并创建 base 为 `master` 的 PR。不要合并 PR，不要推送 `master`，不要修改其他分支。
        6. PR 标题和正文按 `.github/pull_request_template.md` 编写，说明实际问题、最终行为、验证和已知限制。
        7. 完成后汇报 PR URL、分支、工作树名、验证命令和结果、剩余风险。

        ## 任务内容
        {task.strip()}
        """
    )


def resolve_orca(explicit: str | None) -> str:
    candidate = explicit or os.environ.get("ORCA_CLI_COMMAND") or shutil.which("orca")
    if not candidate:
        raise RuntimeError("找不到 Orca CLI；使用 --orca 指定路径或设置 ORCA_CLI_COMMAND")
    return candidate


def write_spec(slug: str, spec: str) -> Path:
    SPEC_DIR.mkdir(parents=True, exist_ok=True)
    path = SPEC_DIR / f"{slug}.md"
    path.write_text(spec, encoding="utf-8")
    return path


def build_command(orca: str, args: argparse.Namespace, spec: str) -> list[str]:
    return [
        orca,
        "worktree",
        "create",
        "--environment",
        "local",
        "--repo",
        args.repo,
        "--name",
        f"pr-{args.slug}",
        "--branch",
        f"{BRANCH_PREFIX}{args.slug}",
        "--base-branch",
        args.base,
        "--no-parent",
        "--setup",
        "skip",
        "--agent",
        args.agent,
        "--prompt",
        spec,
        "--json",
    ]


def dispatch(args: argparse.Namespace) -> int:
    if not SLUG_RE.fullmatch(args.slug):
        print("[error] slug 只能包含小写字母、数字和连字符，且不能以连字符开头或结尾", file=sys.stderr)
        return 2
    task = args.task
    if args.task_file:
        task = sys.stdin.read() if args.task_file == "-" else Path(args.task_file).read_text(encoding="utf-8")
    if not task or not task.strip():
        print("[error] 需要 --task 或非空的 --task-file", file=sys.stderr)
        return 2
    title = args.title or args.slug
    branch = f"{BRANCH_PREFIX}{args.slug}"
    spec = build_spec(args.slug, title, branch, args.base, task)
    spec_path = write_spec(args.slug, spec)
    try:
        orca = resolve_orca(args.orca)
    except RuntimeError as error:
        print(f"[error] {error}", file=sys.stderr)
        return 1
    command = build_command(orca, args, spec)
    if args.dry_run:
        print(f"[dry-run] 工作树: pr-{args.slug}  分支: {branch}  基线: {args.base}")
        print(f"[dry-run] 任务说明: {spec_path}")
        print(f"[dry-run] Orca: {orca} worktree create --repo {args.repo} --name pr-{args.slug} --branch {branch} --base-branch {args.base} --agent {args.agent} ...")
        return 0
    try:
        process = subprocess.run(
            command,
            cwd=REPO_ROOT,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=180,
        )
    except (OSError, subprocess.SubprocessError) as error:
        print(f"[error] 启动 Orca 失败: {error}", file=sys.stderr)
        return 1
    if process.returncode != 0:
        if process.stdout.strip():
            print(process.stdout.strip(), file=sys.stderr)
        if process.stderr.strip():
            print(process.stderr.strip(), file=sys.stderr)
        print(f"[error] Orca 派发失败（exit={process.returncode}）；任务说明保留在 {spec_path}", file=sys.stderr)
        return process.returncode or 1
    if args.json:
        print(process.stdout.strip())
        return 0
    print(f"已派发 PR 任务: {title}")
    print(f"分支: {branch}")
    print(f"工作树: pr-{args.slug}")
    print(f"任务说明: {spec_path}")
    try:
        payload = json.loads(process.stdout)
    except json.JSONDecodeError:
        payload = None
    if isinstance(payload, dict):
        result = payload.get("result", payload)
        launch = result.get("launch") if isinstance(result, dict) else None
        if isinstance(launch, dict):
            outcome = launch.get("outcome")
            if isinstance(outcome, dict) and outcome.get("handle"):
                print(f"Orca 启动句柄: {outcome['handle']}")
    return 0


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="派发 QmClient PR 任务到 Orca 临时 worktree")
    subparsers = parser.add_subparsers(dest="command", required=True)
    dispatch_parser = subparsers.add_parser("dispatch", help="创建临时 worktree、分支并启动 agent")
    dispatch_parser.add_argument("slug", help="任务短名，用作 codex/<slug> 分支和 pr-<slug> 工作树")
    dispatch_parser.add_argument("--title", default="", help="任务/PR 标题，默认使用 slug")
    dispatch_parser.add_argument("--task", default="", help="任务内容文本")
    dispatch_parser.add_argument("--task-file", default="", help="从文件读取任务内容，支持 - 从 stdin 读取")
    dispatch_parser.add_argument("--agent", default=DEFAULT_AGENT, help=f"Orca agent id，默认 {DEFAULT_AGENT}")
    dispatch_parser.add_argument("--repo", default=DEFAULT_REPO, help=f"Orca repo selector，默认 {DEFAULT_REPO}")
    dispatch_parser.add_argument("--base", default=DEFAULT_BASE, help=f"基线分支，默认 {DEFAULT_BASE}")
    dispatch_parser.add_argument("--orca", default="", help="Orca CLI 路径，默认读取 ORCA_CLI_COMMAND")
    dispatch_parser.add_argument("--dry-run", action="store_true", help="只生成任务说明和命令，不调用 Orca")
    dispatch_parser.add_argument("--json", action="store_true", help="原样输出 Orca JSON 结果")
    dispatch_parser.set_defaults(func=dispatch)
    return parser


def main(argv: list[str] | None = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    if args.command == "dispatch" and not args.task and not args.task_file:
        parser.error("dispatch 需要 --task 或 --task-file")
    return args.func(args)


if __name__ == "__main__":
    raise SystemExit(main())
