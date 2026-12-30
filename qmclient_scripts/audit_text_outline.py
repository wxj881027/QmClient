#!/usr/bin/env python3
"""审计文本描边是否脱离默认 RGBA。

普通 UI/计分板文本的描边固定沿用引擎 DefaultTextOutlineColor()（0, 0, 0, 0.3），
只允许通过 FadeAlpha 进行整体淡入淡出；禁止就地构造 TextOutlineColor(ColorRGBA(...))、
变参 TextOutlineColor(r, g, b, a)，或对描边使用 .WithAlpha(...) 覆盖透明度。
历史视觉组件按具体代码行登记豁免，新增或改动该行会重新触发审计。
"""

from __future__ import annotations

import argparse
import re
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]

SCAN_ROOTS = [
	"src/game/client/QmUi",
	"src/game/client/components/qmclient",
	"src/game/client/components/scoreboard.cpp",
	"src/game/client/components/hud.cpp",
	"src/game/client/components/menus_browser.cpp",
	"src/game/client/components/menus_settings.cpp",
	"src/game/client/ui.cpp",
]

SCAN_SUFFIXES = (".h", ".cpp")

# 历史组件按精确代码行豁免；替换/新增同类写法会失败，迫使走默认 RGBA 或登记组件 token。
LINE_ALLOWLIST = {
	("src/game/client/QmUi/QmConsoleUi.h", "pUi->TextRender()->TextOutlineColor(ResolveUiSurfaceForeground(pPalette->m_aColors[QmConsoleAppearance::TEXT]).WithAlpha(pUi->TextRender()->GetTextOutlineColor().a));"),
	("src/game/client/QmUi/QmFinishSummary.cpp", "TextRender.TextOutlineColor(0, 0, 0, 0.25f * Alpha);"),
	("src/game/client/QmUi/QmIslandMessage.cpp", "TextRender.TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f * Alpha);"),
	("src/game/client/QmUi/QmLegacyMediaHud.cpp", "TextRender.TextOutlineColor(0.0f, 0.0f, 0.0f, 0.30f);"),
	("src/game/client/QmUi/QmLyricsHud.cpp", "TextRender.TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f * Alpha);"),
	("src/game/client/components/qmclient/chat_command_hud_render.h", "pTextRender->TextOutlineColor(ResolveUiSurfaceForeground(Ime.m_Text).WithAlpha(pTextRender->GetTextOutlineColor().a));"),
	("src/game/client/components/qmclient/chat_emoji_hud_render.h", "pTextRender->TextOutlineColor(ResolveUiSurfaceForeground(Ime.m_Text).WithAlpha(pTextRender->GetTextOutlineColor().a));"),
	("src/game/client/components/qmclient/checkpoint_guide_render.h", "TextRender.TextOutlineColor(ui_token::color::NEUTRAL_BLACK.WithAlpha(0.8f));"),
	("src/game/client/components/qmclient/input_overlay.cpp", "TextRender()->TextOutlineColor(ColorRGBA(0.0f, 0.0f, 0.0f, Opacity));"),
	("src/game/client/components/hud.cpp", "TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f);"),
	("src/game/client/components/hud.cpp", "TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.36f);"),
	("src/game/client/components/hud.cpp", "TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f * EntranceContentAlpha);"),
	("src/game/client/components/hud.cpp", "TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.45f);"),
	("src/game/client/components/hud.cpp", "TextRender()->TextOutlineColor(0.0f, 0.0f, 0.0f, 0.42f);"),
	("src/game/client/ui.cpp", "TextRender()->TextOutlineColor(ColorRGBA(1, 1, 1, 1));"),
	("src/game/client/ui.cpp", "TextRender()->TextOutlineColor(TextRender()->GetTextOutlineColor().WithAlpha(TextRender()->GetTextOutlineColor().a * 0.65f));"),
	("src/game/client/ui.cpp", "TextRender()->TextOutlineColor(ColorRGBA(0.0f, 0.0f, 0.0f, 0.0f));"),
	("src/game/client/ui.cpp", "TextRender()->TextOutlineColor(ResolveUiSurfaceForeground(Fallback).WithAlpha(TextRender()->GetTextOutlineColor().a));"),
}

BANNED = (
	(
		"手动构造描边 RGBA",
		re.compile(r"\bTextOutlineColor\s*\(\s*(?:ColorRGBA\s*\(|-?\d+(?:\.\d+)?f?\s*,)"),
	),
	(
		"手动覆盖描边透明度",
		re.compile(r"\bTextOutlineColor\s*\([^;\n]*\.WithAlpha\s*\("),
	),
	(
		"传入绝对描边 alpha",
		re.compile(r"\bResolveUiTextOutlineColor\s*\([^,\n]+,\s*(?:-?\d+(?:\.\d+)?f?)\s*\)"),
	),
)


def iter_scan_files() -> list[Path]:
	files: list[Path] = []
	for root in SCAN_ROOTS:
		path = REPO_ROOT / root
		if path.is_file():
			files.append(path)
			continue
		if not path.is_dir():
			continue
		for candidate in sorted(path.rglob("*")):
			if candidate.suffix in SCAN_SUFFIXES and candidate.is_file():
				files.append(candidate)
	return files


def strip_line_comment(line: str) -> str:
	index = line.find("//")
	return line if index < 0 else line[:index]


def scan_file(path: Path) -> list[dict]:
	rel = path.relative_to(REPO_ROOT).as_posix()
	hits: list[dict] = []
	text = path.read_text(encoding="utf-8", errors="replace")
	for line_no, line in enumerate(text.splitlines(), 1):
		code = strip_line_comment(line)
		for reason, pattern in BANNED:
			if pattern.search(code):
				hits.append({"file": rel, "line": line_no, "reason": reason, "text": line.strip()})
	return hits


def main() -> int:
	parser = argparse.ArgumentParser()
	parser.add_argument("--check", action="store_true", help="存在未登记的手动描边写法时返回非零")
	parser.add_argument("--report", action="store_true", help="打印所有命中")
	args = parser.parse_args()

	all_hits: list[dict] = []
	violations: list[dict] = []
	for path in iter_scan_files():
		for hit in scan_file(path):
			all_hits.append(hit)
			if (hit["file"], hit["text"]) not in LINE_ALLOWLIST:
				violations.append(hit)

	if args.report:
		for hit in all_hits:
			mark = "ALLOW" if (hit["file"], hit["text"]) in LINE_ALLOWLIST else "FAIL"
			print(f"{mark} {hit['file']}:{hit['line']} [{hit['reason']}] {hit['text']}")

	if args.check and violations:
		for hit in violations:
			print(f"FAIL {hit['file']}:{hit['line']} [{hit['reason']}] {hit['text']}")
		print(f"文本描边审计失败：{len(violations)} 处未登记的描边 RGBA 手动改写")
		return 1

	print(f"文本描边审计通过：{len(all_hits) - len(violations)} 处豁免，{len(violations)} 处违规")
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
