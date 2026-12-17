#!/usr/bin/env python3
"""自动同步 README 的「下载」区域。

按最新 Release（包含预览版）的附件列表重新生成平台下载表，
并回写 README.md / README_en.md 中 qm-downloads 标记之间的内容。
在仓库根目录执行：python qmclient_scripts/update_readme_downloads.py
可选环境变量 GH_TOKEN / GITHUB_TOKEN，用于提高 GitHub API 限额。
"""

import json
import os
import re
import sys
import urllib.request
from pathlib import Path

REPO = "wxj881027/QmClient"
ROOT = Path(__file__).resolve().parent.parent
BEGIN = "<!-- qm-downloads:begin -->"
END = "<!-- qm-downloads:end -->"


def fetch_latest_release() -> dict:
    url = f"https://api.github.com/repos/{REPO}/releases?per_page=20"
    headers = {
        "Accept": "application/vnd.github+json",
        "User-Agent": "QmClient-README-Updater",
    }
    token = os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")
    if token:
        headers["Authorization"] = f"Bearer {token}"
    req = urllib.request.Request(url, headers=headers)
    with urllib.request.urlopen(req, timeout=30) as resp:
        releases = json.load(resp)
    candidates = [r for r in releases if not r.get("draft")]
    if not candidates:
        raise RuntimeError("GitHub API 未返回任何正式发布的 Release")
    # API 默认按创建时间倒序；取创建时间最新者（含预览版），与页眉徽章口径一致。
    return max(candidates, key=lambda r: r["created_at"])


def find_asset(names: list, exact: str = None, pattern: str = None):
    # 先精确匹配文件名，找不到再按正则匹配（兼容附件改名，如 ubuntu 包名变化）。
    if exact and exact in names:
        return exact
    if pattern:
        rx = re.compile(pattern, re.IGNORECASE)
        for name in sorted(names):
            if rx.match(name):
                return name
    return None


def dl_url(tag: str, asset: str) -> str:
    return f"https://github.com/{REPO}/releases/download/{tag}/{asset}"


def badge(tag: str, asset: str, label: str) -> str:
    badge_url = f"https://img.shields.io/github/downloads/{REPO}/{asset}?style=flat-square"
    return f"[![{label}]({badge_url})]({dl_url(tag, asset)})"


def collect_assets(names: list) -> dict:
    # 按平台归集附件名；精确名优先，正则兜底兼容改名。
    return {
        "win_main": find_asset(names, "QmClient-Setup.exe") or find_asset(names, pattern=r"^QmClient-windows.*\.zip$") or find_asset(names, "QmClient-windows.7z"),
        "win_portable": find_asset(names, "QmClient-windows-portable.7z"),
        "win_arm64": find_asset(names, "QmClient-Setup-arm64.exe"),
        "mac": find_asset(names, pattern=r"^QmClient-macOS\.dmg$"),
        "linux": find_asset(names, pattern=r"^QmClient-ubuntu.*\.tar\.xz$"),
        "android": find_asset(names, "QmClient-android.apk"),
        "android_arm64": find_asset(names, "QmClient-android-arm64-v8a.apk"),
        "android_v7a": find_asset(names, "QmClient-android-armeabi-v7a.apk"),
        "ios": find_asset(names, pattern=r"^QmClient-iOS\.ipa$"),
        "harmony": find_asset(names, pattern=r"^QmClient-harmonyos.*\.hap$"),
    }


def zh_section(tag: str, is_pre: bool, a: dict) -> str:
    kind = "最新预览版" if is_pre else "最新正式版"
    intro = f"以下直链对应当前{kind} `{tag}`。"
    if is_pre:
        intro += "预览版用于测试，不建议作为主力客户端；"
    intro += f"正式版与历史版本见 [Releases](https://github.com/{REPO}/releases)。"
    label = "下载量"
    rows = []
    if a["win_main"]:
        cell = f"[安装包]({dl_url(tag, a['win_main'])}) {badge(tag, a['win_main'], label)}"
        if a["win_portable"]:
            cell += f" · [便携版]({dl_url(tag, a['win_portable'])})"
        if a["win_arm64"]:
            cell += f" · [ARM64 安装包]({dl_url(tag, a['win_arm64'])})"
        req = "Windows x64；ARM64 设备使用 ARM64 安装包" if a["win_arm64"] else "Windows x64"
        rows.append(f"| Windows | {cell} | {req} |")
    if a["mac"]:
        rows.append(f"| macOS | [DMG]({dl_url(tag, a['mac'])}) {badge(tag, a['mac'], label)} | macOS |")
    if a["linux"]:
        linux_req = "Ubuntu 24.04 x86_64" if "24.04" in a["linux"] else "Ubuntu x86_64"
        rows.append(f"| Linux | [tar.xz]({dl_url(tag, a['linux'])}) {badge(tag, a['linux'], label)} | {linux_req} |")
    if a["android"]:
        cell = f"[通用 APK]({dl_url(tag, a['android'])}) {badge(tag, a['android'], label)}"
        if a["android_arm64"]:
            cell += f" · [arm64-v8a]({dl_url(tag, a['android_arm64'])})"
        if a["android_v7a"]:
            cell += f" · [armeabi-v7a]({dl_url(tag, a['android_v7a'])})"
        rows.append(f"| Android | {cell} | Android，按设备架构选择，或直接使用通用 APK |")
    if a["ios"]:
        rows.append(f"| iOS | [IPA（未签名）]({dl_url(tag, a['ios'])}) {badge(tag, a['ios'], label)} | 需自行签名安装；移动端定位为观战 |")
    if a["harmony"]:
        rows.append(f"| HarmonyOS | [HAP（未签名）]({dl_url(tag, a['harmony'])}) | 需自行签名安装 |")
    table = "| 平台 | 获取 | 系统要求 |\n| --- | --- | --- |\n" + "\n".join(rows)
    return f"{intro}\n\n{table}"


def en_section(tag: str, is_pre: bool, a: dict) -> str:
    kind = "latest preview" if is_pre else "latest stable release"
    intro = f"The direct links below point to the current {kind}, `{tag}`. "
    if is_pre:
        intro += "Previews are for testing and are not recommended as a daily client; "
    intro += f"see [Releases](https://github.com/{REPO}/releases) for stable and older versions."
    label = "Downloads"
    rows = []
    if a["win_main"]:
        cell = f"[Installer]({dl_url(tag, a['win_main'])}) {badge(tag, a['win_main'], label)}"
        if a["win_portable"]:
            cell += f" · [Portable]({dl_url(tag, a['win_portable'])})"
        if a["win_arm64"]:
            cell += f" · [ARM64 installer]({dl_url(tag, a['win_arm64'])})"
        req = "Windows x64; ARM64 devices use the ARM64 installer" if a["win_arm64"] else "Windows x64"
        rows.append(f"| Windows | {cell} | {req} |")
    if a["mac"]:
        rows.append(f"| macOS | [DMG]({dl_url(tag, a['mac'])}) {badge(tag, a['mac'], label)} | macOS |")
    if a["linux"]:
        linux_req = "Ubuntu 24.04 x86_64" if "24.04" in a["linux"] else "Ubuntu x86_64"
        rows.append(f"| Linux | [tar.xz]({dl_url(tag, a['linux'])}) {badge(tag, a['linux'], label)} | {linux_req} |")
    if a["android"]:
        cell = f"[Universal APK]({dl_url(tag, a['android'])}) {badge(tag, a['android'], label)}"
        if a["android_arm64"]:
            cell += f" · [arm64-v8a]({dl_url(tag, a['android_arm64'])})"
        if a["android_v7a"]:
            cell += f" · [armeabi-v7a]({dl_url(tag, a['android_v7a'])})"
        rows.append(f"| Android | {cell} | Android; pick by device architecture or use the universal APK |")
    if a["ios"]:
        rows.append(f"| iOS | [IPA (unsigned)]({dl_url(tag, a['ios'])}) {badge(tag, a['ios'], label)} | Self-signing required; mobile is for spectating |")
    if a["harmony"]:
        rows.append(f"| HarmonyOS | [HAP (unsigned)]({dl_url(tag, a['harmony'])}) | Self-signing required |")
    table = "| Platform | Download | Requirements |\n| --- | --- | --- |\n" + "\n".join(rows)
    return f"{intro}\n\n{table}"


def update_file(path: Path, section: str) -> bool:
    text = path.read_text(encoding="utf-8")
    begin = text.find(BEGIN)
    end = text.find(END)
    if begin < 0 or end < 0 or end < begin:
        print(f"{path.name} 缺少 qm-downloads 标记，跳过", file=sys.stderr)
        return False
    head = text[: begin + len(BEGIN)]
    tail = text[end:]
    new_text = f"{head}\n\n{section}\n\n{tail}"
    if new_text == text:
        print(f"{path.name} 已是最新")
        return False
    path.write_text(new_text, encoding="utf-8", newline="")
    print(f"{path.name} 已更新")
    return True


def main() -> int:
    release = fetch_latest_release()
    tag = release["tag_name"]
    is_pre = bool(release.get("prerelease"))
    names = [a["name"] for a in release.get("assets", [])]
    assets = collect_assets(names)
    if not any(assets.values()):
        print(f"最新 Release {tag} 未找到可识别的平台附件，未写入", file=sys.stderr)
        return 2
    update_file(ROOT / "README.md", zh_section(tag, is_pre, assets))
    update_file(ROOT / "README_en.md", en_section(tag, is_pre, assets))
    print(f"Latest release: {tag} (prerelease={is_pre})")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
