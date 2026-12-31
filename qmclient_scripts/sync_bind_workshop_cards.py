#!/usr/bin/env python3
"""从站点公开 API 拉取 Bind 卡片标题与说明，生成工坊内置文案表。

默认请求 https://ddrace.cn/api/community/v1/bind-cards；可用 --input 读取本地
已保存的响应。生成目标：
src/game/client/components/qmclient/bind_workshop_site_text.inc
"""

from __future__ import annotations

import argparse
import json
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
OUTPUT = ROOT / "src/game/client/components/qmclient/bind_workshop_site_text.inc"
DEFAULT_URL = "https://ddrace.cn/api/community/v1/bind-cards"

# 客户端预设 id -> 站点卡片定位键。优先用 sortOrder / slug，标题改动不影响匹配。
CARD_KEYS: dict[str, tuple[str, object]] = {
	"join_team": ("id", "bind-加入队伍-95ec719d4b51"),
	"practice_mode": ("sortOrder", 1),
	"rescue": ("sortOrder", 2),
	"lasttp": ("sortOrder", 3),
	"teleport": ("sortOrder", 4),
	"teleport_cursor": ("sortOrder", 5),
	"lock_team": ("sortOrder", 6),
	"invincible": ("sortOrder", 7),
	"team0_mode": ("sortOrder", 8),
	"unsolo": ("sortOrder", 9),
	"change_name": ("sortOrder", 1010),
	"default_zoom": ("sortOrder", 1011),
	"fast_zoom": ("sortOrder", 1012),
	"mouse_fast_zoom": ("sortOrder", 1013),
	"mouse_zoom": ("sortOrder", 1014),
	"mouse_swift_weapons": ("sortOrder", 1015),
	"pause_spec": ("sortOrder", 1016),
	"kill_protect": ("sortOrder", 1017),
	"three_tiles_jump": ("sortOrder", 1018),
	"dummy_connect": ("sortOrder", 2019),
	"keys_lock": ("sortOrder", 2020),
	"auto_hammer": ("sortOrder", 2021),
	"gun_hammer_switch": ("sortOrder", 2022),
	"dummy_switch": ("sortOrder", 2023),
	"dummy_sync": ("sortOrder", 2024),
	"dummy_control": ("sortOrder", 2025),
	"dummy_hook": ("sortOrder", 2026),
	"dummy_jump": ("sortOrder", 2027),
	"dummy_keys": ("sortOrder", 2028),
	"default_mouse_sense": ("sortOrder", 3029),
	"low_sens_aim": ("sortOrder", 3030),
	"super_low_sens": ("sortOrder", 3031),
	"angle_45": ("sortOrder", 3032),
	"auto_3_grenade": ("sortOrder", 3033),
	"delay_jump": ("sortOrder", 3034),
	"weapon_master": ("sortOrder", 3035),
	"df_mode": ("sortOrder", 4036),
	"hdf_mode": ("sortOrder", 4037),
	"pf_mode": ("sortOrder", 4038),
	"normal_mode": ("sortOrder", 4039),
	"df_hdf_switch": ("sortOrder", 4040),
	"three_fly": ("sortOrder", 4041),
	"three_fly_hammer": ("sortOrder", 4042),
	"shitfly": ("sortOrder", 4043),
	"hookfly": ("sortOrder", 4044),
	"number_key_hdf_df": ("sortOrder", 4045),
	"hdf_df_no_stuck": ("sortOrder", 4047),
	"kog_mode": ("sortOrder", 5048),
	"no_ninja": ("sortOrder", 6049),
	"ninja_jetpack": ("sortOrder", 6050),
	"afk_emote": ("sortOrder", 6051),
	"nameplates": ("sortOrder", 6052),
	"demo_render": ("sortOrder", 6053),
	"dummy_spec": ("slug", "bind-submission-14"),
	"solo_mode": ("slug", "bind-submission-15"),
}


def fetch_cards(url: str) -> list[dict]:
	request = urllib.request.Request(url, headers={"User-Agent": "QmClient-BindWorkshopSync/1.0"})
	with urllib.request.urlopen(request, timeout=30) as response:
		body = json.load(response)
	return body.get("data", {}).get("binds", [])


def cpp_raw_string(value: str, delimiter: str = "QM_DESC") -> str:
	if delimiter in value:
		raise ValueError(f"raw string delimiter {delimiter} conflicts with card text")
	return f'R"{delimiter}({value}){delimiter}"'


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--api-url", default=DEFAULT_URL)
	parser.add_argument("--input", type=Path, help="读取已保存的 API JSON 而非联网")
	args = parser.parse_args()

	if args.input is not None:
		cards = json.loads(args.input.read_text(encoding="utf-8")).get("data", {}).get("binds", [])
	else:
		cards = fetch_cards(args.api_url)
	if not cards:
		print("站点返回的 Bind 卡片为空", file=sys.stderr)
		return 1

	by_id: dict[str, dict] = {}
	by_sort: dict[object, dict] = {}
	by_slug: dict[str, dict] = {}
	for card in cards:
		if card.get("id"):
			by_id[str(card["id"])] = card
		if card.get("sortOrder") is not None:
			by_sort[card["sortOrder"]] = card
		if card.get("slug"):
			by_slug[str(card["slug"])] = card

	rows: list[tuple[str, str, str]] = []
	missing: list[str] = []
	for preset_id, (kind, wanted) in CARD_KEYS.items():
		card = None
		if kind == "sortOrder":
			card = by_sort.get(wanted)
		elif kind == "slug":
			card = by_slug.get(str(wanted))
		elif kind == "id":
			card = by_id.get(str(wanted))
		if card is None:
			missing.append(f"{preset_id} ({kind}={wanted})")
			continue
		title = str(card.get("title") or "")
		description = str(card.get("description") or "")
		rows.append((preset_id, title, description))

	if missing:
		print("以下预设未匹配到站点卡片，未生成:", file=sys.stderr)
		for item in missing:
			print("  -", item, file=sys.stderr)
		if len(missing) == len(CARD_KEYS):
			return 1

	lines = [
		"// 由 qmclient_scripts/sync_bind_workshop_cards.py 从站点公开 API 生成，勿手改。",
		f"// 来源: {args.api_url if args.input is None else args.input}",
		"// 字段: 客户端预设 id / 站点标题 / 站点说明（保留原始换行与【方案N】标记）。",
		"static const SBindCardText s_aBindCardText[] = {",
	]
	for preset_id, title, description in rows:
		title_escaped = json.dumps(title, ensure_ascii=False)
		lines.append(f'\t{{"{preset_id}", {title_escaped}, {cpp_raw_string(description)}}},')
	lines.append("};")
	lines.append("")
	OUTPUT.write_text("\n".join(lines), encoding="utf-8", newline="\n")
	print(f"已生成 {OUTPUT}: {len(rows)} 张卡片")
	if missing:
		print(f"未匹配 {len(missing)} 张卡片", file=sys.stderr)
		return 1
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
