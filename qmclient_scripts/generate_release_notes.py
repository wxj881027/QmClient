# 请抬头享受阳光｜日子很好 我很我---------致咩子
#!/usr/bin/env python3
"""
根据 tag / ref 区间内的 commit 生成 GitHub Release 说明。

通道：
- stable（正式版）：新 tag 形如 vX.Y，保留历史版本的说明生成能力
- pre-release（预览版）：新 tag 形如 vX.Y-preview.N，对应 GitHub Pre-release
- candidate（候选版）：tag 为 vX.Y，但 Release 以 Pre-release 状态发出，只进预览通道

输出按「功能领域」分组、中文优先，并对条目做确定性自动润色：
- Conventional type → 中文玩家前缀（feat→新增 等）
- 同领域性质单一时省略前缀
- 同领域相同/近相同 release_zh 去重
- 「其他」上限 4 条并附未列出提示
- 轻量文案清理（空白折叠、去句末标点）

工程类 commit（ci/build/gate 等）解析但不渲染。
优先读取 commit body：

    Release-ZH: 中文发布说明

缺失时回退 subject 描述。

Nightly 终稿即本脚本输出（无需人工润色）；正式版可选手动再改。
规范见 docs/RELEASE_NOTE_TEMPLATE.md。
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[1]
COMMIT_SEPARATOR = "\x1e"
FIELD_SEPARATOR = "\x1f"

SUBJECT_RE = re.compile(
    r"^(?P<type>[A-Za-z]+)(?:\((?P<scope>[^)]+)\))?(?P<breaking>!)?[:：]\s*(?P<desc>.+)$"
)
TRAILER_RE = re.compile(r"^Release-ZH:\s*(?P<text>.+)$")
# 保留旧正式 tag 的识别，用于计算跨版本的历史说明范围。
STABLE_TAG_RE = re.compile(r"^v?(?P<ver>\d+(?:\.\d+){0,2})$")
# 预览 tag 的识别，用于在同一基础版本内找上一批次。
PREVIEW_TAG_RE = re.compile(r"^v?(?P<base>\d+(?:\.\d+){1,2})-preview\.(?P<num>\d+)$")
PRE_RELEASE_HINT_RE = re.compile(
    r"(?i)(nightly|rc\d*|alpha|beta|pre|preview|snapshot|dev)"
)

# 玩家可感知的 commit type。
# refactor 默认不进发布说明（实现重构玩家无感）；可用 --include-refactor 打开。
PLAYER_TYPES = {"feat", "fix", "perf", "improve", "revert"}
OPTIONAL_PLAYER_TYPES = {"refactor"}

# Conventional type → 玩家向中文前缀（确定性，不调用外部 AI）
TYPE_LABEL: dict[str, str] = {
    "feat": "新增",
    "fix": "修复",
    "perf": "优化",
    "improve": "改进",
    "revert": "回退",
    "refactor": "重构",
}

# 组内排序：feat 在前，revert 在后
TYPE_PRIORITY = {
    "feat": 0,
    "improve": 1,
    "fix": 2,
    "perf": 3,
    "refactor": 4,
    "revert": 5,
}

# 「其他」领域展示上限（超出后追加省略提示）
FALLBACK_DOMAIN_CAP = 4

DOMAIN_ORDER = [
    "界面与视觉",
    "聊天与社交",
    "翻译与语言",
    "语音",
    "输入与操作",
    "媒体与渲染",
    "设置页",
    "平台适配",
    "客户端与核心",
    "其他",
]

INTERNAL_DOMAIN = "开发者与构建"
FALLBACK_DOMAIN = "其他"

SCOPE_TO_DOMAIN: dict[str, str] = {
    "ui": "界面与视觉",
    "hud": "界面与视觉",
    "qmhud": "界面与视觉",
    "hud-editor": "界面与视觉",
    "nameplate": "界面与视觉",
    "nameplates": "界面与视觉",
    "scoreboard": "界面与视觉",
    "menus": "界面与视觉",
    "menu": "界面与视觉",
    "menus_demo": "界面与视觉",
    "pie_menu": "界面与视觉",
    "particles": "界面与视觉",
    "skins": "界面与视觉",
    "entity-bg": "界面与视觉",
    "gores": "界面与视觉",
    "image": "界面与视觉",
    "assets": "界面与视觉",
    "资源页面": "界面与视觉",
    "chat": "聊天与社交",
    "聊天交互": "聊天与社交",
    "friends": "聊天与社交",
    "spectator": "聊天与社交",
    "console": "聊天与社交",
    "通知栏": "聊天与社交",
    "translate": "翻译与语言",
    "i18n": "翻译与语言",
    "翻译模块": "翻译与语言",
    "macos与翻译": "翻译与语言",
    "ime": "翻译与语言",
    "agents": "翻译与语言",
    "voice": "语音",
    "语音": "语音",
    "语音模块": "语音",
    "voicesrv": "语音",
    "input": "输入与操作",
    "input-overlay": "输入与操作",
    "bind": "输入与操作",
    "fast-practice": "输入与操作",
    "practice": "输入与操作",
    "lyrics": "媒体与渲染",
    "sound": "媒体与渲染",
    "vulkan": "媒体与渲染",
    "live": "媒体与渲染",
    "game": "媒体与渲染",
    "modes": "媒体与渲染",
    "collision": "媒体与渲染",
    "trajectory": "媒体与渲染",
    "player_points": "媒体与渲染",
    "settings": "设置页",
    "settings-ui": "设置页",
    "config": "设置页",
    "spec": "设置页",
    "macos": "平台适配",
    "linux": "平台适配",
    "windows": "平台适配",
    "android": "平台适配",
    "setup": "平台适配",
    "qmclient": "客户端与核心",
    "client": "客户端与核心",
    "客户端": "客户端与核心",
    "tclient": "客户端与核心",
    "core": "客户端与核心",
    "update": "客户端与核心",
    "updater": "客户端与核心",
    "qimeng": "客户端与核心",
    "qmrt": "客户端与核心",
    "section-loader": "客户端与核心",
    "sync": "客户端与核心",
    "demo": "客户端与核心",
    "editor": "客户端与核心",
    "perf": "客户端与核心",
    "ci": INTERNAL_DOMAIN,
    "build": INTERNAL_DOMAIN,
    "gate": INTERNAL_DOMAIN,
    "clang-tidy": INTERNAL_DOMAIN,
    "git": INTERNAL_DOMAIN,
    "workflow": INTERNAL_DOMAIN,
    "version": INTERNAL_DOMAIN,
    "release": INTERNAL_DOMAIN,
    "tooling": INTERNAL_DOMAIN,
    "tidy": INTERNAL_DOMAIN,
    "strict-build": INTERNAL_DOMAIN,
    "asan": INTERNAL_DOMAIN,
    "nightly": INTERNAL_DOMAIN,
    "eol": INTERNAL_DOMAIN,
    "gitignore": INTERNAL_DOMAIN,
    "ddnet-libs": INTERNAL_DOMAIN,
    "github": INTERNAL_DOMAIN,
    "wiki": INTERNAL_DOMAIN,
    "pr": INTERNAL_DOMAIN,
    "pr156": INTERNAL_DOMAIN,
    "merge": INTERNAL_DOMAIN,
    "master": INTERNAL_DOMAIN,
    "main": INTERNAL_DOMAIN,
    "monitoring": INTERNAL_DOMAIN,
    "logging": INTERNAL_DOMAIN,
    "explore": INTERNAL_DOMAIN,
    "plan": INTERNAL_DOMAIN,
    "backlog": INTERNAL_DOMAIN,
    "test": INTERNAL_DOMAIN,
    "ai": INTERNAL_DOMAIN,
    "scripts": INTERNAL_DOMAIN,
    "timeout": INTERNAL_DOMAIN,
    "all": INTERNAL_DOMAIN,
}

_WARNINGS: list[tuple[str, str]] = []


@dataclass
class CommitNote:
    commit_hash: str
    commit_type: str
    scope: str
    description: str
    release_zh: str
    domain: str

    def format_prefix(self) -> str:
        """调试/兼容用：英文 conventional 前缀。渲染玩家文案请用 format_player_prefix。"""
        if self.scope:
            return f"{self.commit_type}({self.scope})"
        return self.commit_type

    def format_player_prefix(self) -> str:
        return TYPE_LABEL.get(self.commit_type, self.commit_type)


def run_git(args: list[str]) -> str:
    result = subprocess.run(
        ["git", *args],
        cwd=REPO_ROOT,
        check=True,
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    return result.stdout.strip()


def git_ref_exists(ref: str) -> bool:
    result = subprocess.run(
        ["git", "rev-parse", "--verify", "--quiet", ref],
        cwd=REPO_ROOT,
        capture_output=True,
        text=True,
    )
    return result.returncode == 0


def detect_channel(tag: str) -> str:
    """返回 stable 或 pre-release。"""
    name = tag.strip()
    if not name:
        return "pre-release"
    if name == "nightly" or name.startswith("nightly/"):
        return "pre-release"
    if PRE_RELEASE_HINT_RE.search(name):
        return "pre-release"
    if STABLE_TAG_RE.match(name):
        return "stable"
    # 无法识别时按预发布处理，避免误标正式版
    return "pre-release"


def resolve_domain(scope: str, commit_hash: str) -> str:
    key = scope.strip().lower()
    if not key:
        return FALLBACK_DOMAIN
    if key in SCOPE_TO_DOMAIN:
        return SCOPE_TO_DOMAIN[key]
    _WARNINGS.append((scope, commit_hash))
    return FALLBACK_DOMAIN


def parse_trailers(body: str) -> str:
    for line in body.splitlines():
        match = TRAILER_RE.match(line.strip())
        if match:
            return match.group("text").strip()
    return ""


def parse_commit(
    commit_hash: str,
    subject: str,
    body: str,
    player_types: set[str] | None = None,
) -> CommitNote | None:
    match = SUBJECT_RE.match(subject.strip())
    if not match:
        return None
    commit_type = match.group("type").lower()
    allowed = player_types if player_types is not None else PLAYER_TYPES
    if commit_type not in allowed:
        return None
    scope = (match.group("scope") or "").strip()
    description = match.group("desc").strip()
    release_zh = parse_trailers(body) or description
    domain = resolve_domain(scope, commit_hash)
    if domain == INTERNAL_DOMAIN:
        return None
    return CommitNote(
        commit_hash=commit_hash,
        commit_type=commit_type,
        scope=scope,
        description=description,
        release_zh=release_zh,
        domain=domain,
    )


def cleanup_release_text(text: str) -> str:
    """轻量清理：折叠空白、去掉句末句号/点号。"""
    cleaned = re.sub(r"\s+", " ", (text or "").strip())
    cleaned = re.sub(r"[。.．.]+$", "", cleaned).strip()
    return cleaned


def normalize_for_dedupe(text: str) -> str:
    """近相同判定：清理后再去掉常见标点与空白差异。"""
    cleaned = cleanup_release_text(text)
    return re.sub(r"[\s，,。．.!！?？:：;；、]+", "", cleaned).casefold()


def dedupe_notes(notes: list[CommitNote]) -> list[CommitNote]:
    """同领域内按近相同 release_zh 去重，保留首次出现。"""
    seen: set[str] = set()
    result: list[CommitNote] = []
    for note in notes:
        key = normalize_for_dedupe(note.release_zh)
        if not key or key in seen:
            continue
        seen.add(key)
        result.append(note)
    return result


def format_player_bullet(note: CommitNote, *, omit_prefix: bool) -> str:
    text = cleanup_release_text(note.release_zh)
    if omit_prefix:
        return f"- {text}"
    return f"- {note.format_player_prefix()}：{text}"


def list_tags_by_creatordate() -> list[str]:
    raw = run_git(["tag", "--sort=-creatordate"])
    return [line.strip() for line in raw.splitlines() if line.strip()]


def list_stable_tags() -> list[str]:
    # 只认 QmClient 发布用的 vX.Y（及历史 vX.Y.Z）Tag；上游同步带来的纯数字
    # Tag（如 20.2.1）没有对应 Release，不能作为发布说明基线。
    return [
        tag
        for tag in list_tags_by_creatordate()
        if tag.startswith("v") and STABLE_TAG_RE.match(tag)
    ]


def resolve_previous_preview_tag(current_tag: str) -> str | None:
    """同一基础版本的上一个预览 tag（如 v3.4-preview.171 → v3.4-preview.175 的起点）。

    预览批次之间才是本批真正的增量。若每条说明都回溯到最近正式版，几百个
    提交会每晚重复一遍，玩家反而看不到这一批改了什么。
    """
    current = PREVIEW_TAG_RE.match(current_tag)
    if current is None:
        return None
    base = current.group("base")
    number = int(current.group("num"))
    tags = run_git(["tag", "--merged", current_tag, "--sort=-creatordate"]).splitlines()
    best: tuple[int, str] | None = None
    for tag in tags:
        tag = tag.strip()
        match = PREVIEW_TAG_RE.match(tag)
        if match is None or match.group("base") != base:
            continue
        candidate = int(match.group("num"))
        if candidate >= number:
            continue
        if best is None or candidate > best[0]:
            best = (candidate, tag)
    return best[1] if best is not None else None


def resolve_previous_tag(current_tag: str, channel: str) -> str | None:
    """上一个发布基线：预览版取同基础版本上一批次；正式版取上一个 Tag。

    正式版不再固定回溯上一个正式 Release，而是承接最近一次发布（通常是同基础
    版本的最后一个预览批次），避免一次列出数月累积的上千条变更。
    """
    if channel == "pre-release":
        previous_preview = resolve_previous_preview_tag(current_tag)
        if previous_preview is not None:
            return previous_preview
        for tag in list_stable_tags():
            if tag != current_tag:
                return tag
        return None

    tags = run_git(["tag", "--sort=-creatordate", "--merged", current_tag]).splitlines()
    for tag in tags:
        tag = tag.strip()
        if tag and tag != current_tag and tag.startswith("v") and (
            STABLE_TAG_RE.match(tag) or PREVIEW_TAG_RE.match(tag)
        ):
            return tag
    return None

def collect_notes(
    current_tag: str,
    previous_tag: str | None,
    player_types: set[str] | None = None,
) -> list[CommitNote]:
    revspec = f"{previous_tag}..{current_tag}" if previous_tag else current_tag
    raw = run_git(
        [
            "log",
            "--reverse",
            f"--format=%H{FIELD_SEPARATOR}%s{FIELD_SEPARATOR}%b{COMMIT_SEPARATOR}",
            revspec,
        ]
    )
    notes: list[CommitNote] = []
    for entry in raw.split(COMMIT_SEPARATOR):
        if not entry.strip():
            continue
        parts = entry.split(FIELD_SEPARATOR, 2)
        if len(parts) != 3:
            continue
        note = parse_commit(
            parts[0].strip(),
            parts[1].strip(),
            parts[2],
            player_types=player_types,
        )
        if note is not None:
            notes.append(note)
    return notes


def render_domain(domain: str, notes: list[CommitNote]) -> list[str]:
    grouped = [note for note in notes if note.domain == domain]
    if not grouped:
        return []
    grouped.sort(key=lambda note: TYPE_PRIORITY.get(note.commit_type, 99))
    grouped = dedupe_notes(grouped)
    if not grouped:
        return []

    omitted = 0
    if domain == FALLBACK_DOMAIN and len(grouped) > FALLBACK_DOMAIN_CAP:
        omitted = len(grouped) - FALLBACK_DOMAIN_CAP
        grouped = grouped[:FALLBACK_DOMAIN_CAP]

    types = {note.commit_type for note in grouped}
    omit_prefix = len(types) == 1

    lines = [f"### {domain}"]
    for note in grouped:
        lines.append(format_player_bullet(note, omit_prefix=omit_prefix))
    if omitted:
        lines.append(f"- …另有 {omitted} 条未列出，见完整变更")
    lines.append("")
    return lines



def render_header(
    *,
    channel: str,
    current_tag: str,
    previous_tag: str | None,
    commit: str | None,
    built_at: str | None,
    branch: str | None,
) -> list[str]:
    lines: list[str] = []
    if channel == "stable":
        lines.append("> **通道**：正式版（Stable） · 建议日常使用")
        lines.append(f"> **Tag**：`{current_tag}`")
    elif channel == "candidate":
        lines.append("> **通道**：候选版（Pre-release） · 只进「预览版」更新通道")
        lines.append("> **说明**：正式发布前的候选构建；稳定通道用户不会收到本次更新。")
        lines.append(f"> **Tag**：`{current_tag}`")
    else:
        lines.append("> **通道**：预览版（Pre-release）")
        if current_tag == "nightly":
            lines.append("> **注意**：旧 Nightly 构建可能不稳定，**不建议当主力客户端**")
        else:
            lines.append("> **注意**：预览版用于测试，**不建议当主力客户端**；对应 Tag 和安装包保留，不覆盖。")
        lines.append(
            "> **说明来源**：由区间内 commit **自动汇总并润色**"
            "（中文前缀 / 同质省略前缀 / 去重 / 「其他」上限；"
            "含 `feat`/`fix`/`perf`/`improve`/`revert`，默认不含 `refactor`/工程类；"
            "无需人工润色）"
        )
        lines.append(f"> **Tag**：`{current_tag}`")
        if branch:
            lines.append(f"> **分支**：`{branch}`")
        if built_at:
            lines.append(f"> **构建时间**：{built_at}")

    if commit:
        lines.append(f"> **Commit**：`{commit}`")
    if previous_tag:
        lines.append(f"> **范围**：`{previous_tag}..{current_tag}`")
    else:
        lines.append(f"> **范围**：`{current_tag}`")
    lines.append("")
    return lines


DOWNLOAD_ASSETS: list[tuple[str, list[tuple[str, str]], str]] = [
    (
        "Windows x64",
        [("安装包", "QmClient-Setup.exe"), ("便携版", "QmClient-windows-portable.7z")],
        "64 位 Windows 首选安装包；不想安装、解压即用选便携版。",
    ),
    (
        "Windows ARM64",
        [("安装包", "QmClient-Setup-arm64.exe")],
        "仅 Windows on ARM 设备选这个；Intel/AMD 机器请下载 Windows x64。",
    ),
    (
        "Linux x86_64",
        [("tar.xz", "QmClient-ubuntu-24.04.tar.xz")],
        "适用于 Ubuntu 24.04 及更新版本（glibc 2.39+）的 x86_64 系统。",
    ),
    (
        "macOS",
        [("dmg", "QmClient-macOS.dmg")],
        "macOS 用户下载 dmg，打开后把 QmClient 拖入应用程序目录。",
    ),
    (
        "Android",
        [
            ("通用 APK", "QmClient-android.apk"),
            ("arm64-v8a", "QmClient-android-arm64-v8a.apk"),
            ("armeabi-v7a", "QmClient-android-armeabi-v7a.apk"),
        ],
        "不确定架构选通用包；主流 64 位手机选 arm64-v8a 更省空间；仅 32 位旧设备选 armeabi-v7a。",
    ),
    (
        "iOS",
        [("IPA（未签名，需自行签名安装）", "QmClient-iOS.ipa")],
        "未签名 IPA，需自备 Apple 开发者证书和 provisioning profile 重签后安装。",
    ),
    (
        "HarmonyOS",
        [("HAP（未签名，需自行签名安装）", "QmClient-harmonyos-unsigned.hap")],
        "未签名 HAP，需自备华为开发者证书与 Profile 签名后安装。",
    ),
]


def render_downloads(current_tag: str, repo: str) -> list[str]:
    """生成按平台分类的下载链接和选择指南，避免用户在一堆更新校验文件里找安装包。"""
    if not repo or current_tag == "nightly":
        return []
    base = f"https://github.com/{repo}/releases/download/{current_tag}"
    lines = ["# 下载", "", "| 平台 | 下载 | 下载指南 |", "|---|---|---|"]
    for platform, assets, guide in DOWNLOAD_ASSETS:
        links = " · ".join(f"[{label}]({base}/{name})" for label, name in assets)
        lines.append(f"| {platform} | {links} | {guide} |")
    lines.append("")
    lines.append(
        "> `*.sig` 和 `*-update.json` 是客户端自动更新用的校验文件，普通用户无需下载。"
    )
    lines.append("")
    return lines


def render_markdown(
    *,
    current_tag: str,
    previous_tag: str | None,
    notes: list[CommitNote],
    channel: str,
    commit: str | None = None,
    built_at: str | None = None,
    branch: str | None = None,
    baseline_tag: str | None = None,
    repo: str | None = None,
) -> str:
    lines = render_header(
        channel=channel,
        current_tag=current_tag,
        previous_tag=previous_tag,
        commit=commit,
        built_at=built_at,
        branch=branch,
    )
    if repo:
        lines.extend(render_downloads(current_tag, repo))
    lines.append("# 更新日志")
    lines.append("")
    if not notes:
        if channel == "pre-release":
            lines.append("### 说明")
            # 预览批次是按提交攒的：没有新提交就说明这批和上一批完全一样，
            # 别让玩家以为「没解析到提交」是工具出错了。
            lines.append("- 当前没有新增提交，本预览与上一批次内容相同，无需重复更新。")
            lines.append("")
        else:
            lines.append("### 说明")
            lines.append("- 本区间未解析到面向玩家的提交（或仅有工程类变更）。")
            lines.append("")
    else:
        for domain in DOMAIN_ORDER:
            lines.extend(render_domain(domain, notes))

    lines.append("# 完整变更")
    if previous_tag:
        lines.append(
            f"- 对比：`{previous_tag}...{current_tag}`（GitHub Compare / `git log`）"
        )
    else:
        lines.append(f"- 起点：`{current_tag}`")
    if baseline_tag and baseline_tag != previous_tag:
        lines.append(
            f"- 自 `{baseline_tag}` 起累计（含此前各预览批次）"
            f"：`{baseline_tag}...{current_tag}`"
        )
    lines.append("")
    return "\n".join(lines).rstrip() + "\n"


def emit_warnings() -> None:
    if not _WARNINGS:
        return
    print(
        "[release-notes] 以下 scope 未在映射表中，已归入「其他」，"
        "可考虑补充 SCOPE_TO_DOMAIN：",
        file=sys.stderr,
    )
    for scope, commit_hash in _WARNINGS:
        print(f"  - {scope} (commit {commit_hash[:12]})", file=sys.stderr)


def resolve_repo_path(path: Path | None) -> Path | None:
    if path is None:
        return None
    if path.is_absolute():
        return path
    return REPO_ROOT / path


def main() -> int:
    parser = argparse.ArgumentParser(description="生成 GitHub Release 说明（正式版 / 预发布）")
    parser.add_argument("--current-tag", required=True, help="当前 tag/ref，如 v3.3 或 v3.4-preview.1")
    parser.add_argument("--previous-tag", default=None, help="上一个 tag；不传则按通道自动推断")
    parser.add_argument(
        "--channel",
        choices=("auto", "stable", "candidate", "pre-release"),
        default="auto",
        help=(
            "发布通道；auto 根据 tag 名推断（vX.Y=stable，vX.Y-preview.N=pre-release）；"
            "候选版传 candidate"
        ),
    )
    parser.add_argument(
        "--repo",
        default=None,
        help="GitHub 仓库 slug（owner/name），用于生成下载链接；默认读 GITHUB_REPOSITORY",
    )
    parser.add_argument("--commit", default=None, help="预发布展示用完整 commit SHA")
    parser.add_argument("--branch", default=None, help="预发布展示用分支名")
    parser.add_argument(
        "--built-at",
        default=None,
        help="预发布构建时间（UTC 字符串）；不传则不写",
    )
    parser.add_argument(
        "--output",
        type=Path,
        default=None,
        help="输出 Markdown 路径；不传则打印到 stdout",
    )
    parser.add_argument(
        "--include-refactor",
        action="store_true",
        help="把 refactor 提交也写入发布说明（默认排除）",
    )
    args = parser.parse_args()

    channel = detect_channel(args.current_tag) if args.channel == "auto" else args.channel

    if not git_ref_exists(args.current_tag):
        print(
            f"错误：当前 tag/ref 不存在：{args.current_tag}。"
            "CI 场景请传真实 tag；本地预演请改用仓库里已存在的 tag。",
            file=sys.stderr,
        )
        return 2
    if args.previous_tag and not git_ref_exists(args.previous_tag):
        print(f"错误：上一个 tag/ref 不存在：{args.previous_tag}", file=sys.stderr)
        return 2

    previous_tag = args.previous_tag or resolve_previous_tag(args.current_tag, channel)
    # 预览说明只列本批增量，但要留一条回到最近正式版的累计入口；正式版同样保留
    # 自上一正式版起的累计对比链接。
    baseline_tag = None
    if channel in ("pre-release", "stable"):
        baseline_tag = next(
            (tag for tag in list_stable_tags() if tag != args.current_tag), None
        )
    output_path = resolve_repo_path(args.output)
    player_types = set(PLAYER_TYPES)
    if args.include_refactor:
        player_types |= OPTIONAL_PLAYER_TYPES
    notes = collect_notes(args.current_tag, previous_tag, player_types=player_types)
    markdown = render_markdown(
        current_tag=args.current_tag,
        previous_tag=previous_tag,
        notes=notes,
        channel=channel,
        commit=args.commit,
        built_at=args.built_at,
        branch=args.branch,
        baseline_tag=baseline_tag,
        repo=args.repo or os.environ.get("GITHUB_REPOSITORY", ""),
    )

    if output_path is not None:
        output_path.parent.mkdir(parents=True, exist_ok=True)
        output_path.write_text(markdown, encoding="utf-8")
        print(f"已写入发布说明：{output_path}（通道={channel}）")
    else:
        print(markdown, end="")

    emit_warnings()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
