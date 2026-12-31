#!/usr/bin/env python3
"""Windows 隔离桌面的双人锤飞回归。用本轮回环服的实际命中和物理位置校验画面。"""
from __future__ import annotations

import argparse
import json
import math
import os
import re
import sys
import tempfile
import time
from pathlib import Path

if not __package__:
	sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from qmclient_scripts.integration.qpi_test_arena import ROOT, arena, distribution, isolated_build, launch, rows, write_tiles
from qmclient_scripts.runtime_diagnostics import server_inputs

# 在 10240 高的地图上，浮点坐标和 CSV 取整都存在误差。容许四个单精度步长。
POSITION_EPSILON = 1 / 256


def write_arena(path: Path, upper: int) -> None:
	# 地面只有一个出生格。左侧的实心格让第二名角色在正上方出生，起飞后两侧完全开阔。
	width, height = 64, 320
	x, y = width // 2, height - 3
	tiles = bytearray(width * height * 4)
	tiles[4 * (y * width + x)] = 192
	tiles[4 * (y * width + x - 1)] = 1
	if upper == 0:
		# 主号先从上方落下，分身选择离它更远的地面出生点。
		tiles[4 * ((y - 16) * width + x)] = 192
	for col in range(width):
		tiles[4 * ((y + 1) * width + col)] = 1
	write_tiles(path, width, height, tiles)


def scenario(build: Path, root: Path, args: argparse.Namespace) -> None:
	upper, qpi, backend, rate = args.upper, args.qpi, args.backend, args.rate
	with arena(build, root, lambda path: write_arena(path, upper)) as (scope, api, name, desktop, server, port):
		client = scope.enter_context(launch(api, name, build / "DDNet.exe", root / "client", [
			"cl_show_welcome 0", "qm_steam_auto_launch 0", "qm_websocket_url disabled", "cl_download_skins 0",
			"gfx_fullscreen 0", "gfx_screen_width 640", "gfx_screen_height 480", f"gfx_backend {backend}", "qm_graphics_mode -1",
			"gfx_vsync 0", "cl_save_settings 0", "snd_enable 0", "cl_auto_demo_record 0", "cl_auto_race_record 0", "cl_replays 0",
			"qm_background_refresh_mode 1", f"cl_refresh_rate {rate}", f"cl_refresh_rate_inactive {rate}",
			"player_name upper0", "dummy_name upper1", "cl_predict 1", "cl_predict_dummy 1", "cl_antiping 1",
			f"cl_antiping_players {args.antiping_players}", "cl_antiping_weapons 1", "cl_antiping_grenade 1", "cl_antiping_gunfire 1",
			f"qm_qpi {qpi}", "qm_motion_probe 1",
			*(["qm_perf 1", "qm_perf_auto_record 1", "qm_graphics_trace 2", "qm_input_latency_probe 2"] if args.trace else []),
		]))
		client.expect("client: version ", timeout=45)
		client.until(lambda: api.game_window(desktop, client.info), "隔离窗口")
		contexts = re.findall(r" I gfx: Created (\S+)[^\n]* context", client.log())
		if not contexts or contexts[-1] != backend:
			raise AssertionError(f"图形后端不符合请求 {backend}, {contexts}")
		client.command(f"connect 127.0.0.1:{port}")
		entry = "server: player has entered the game. ClientId="
		server.expect(entry + "0 ")
		client.command("dummy_connect")
		server.expect(entry + "1 ")
		if args.delay:
			server.set_value("sv_net_fake_rtt", args.delay * 2)
		if args.jitter:
			server.set_value("sv_net_fake_jitter", args.jitter)
		client.set_value("cl_dummy", upper)
		client.set_value("qm_qpi", qpi)

		def ready():
			client.command("qm_test_pair_hook 0")
			return f"qm/test: pair_hook=0 local={upper} slot={upper}" in client.log()

		client.until(ready, "上方角色可控制", 10)
		# 固定起飞前的静止期，真实按住钩子，每隔一段时间松开后重新拉钩。
		time.sleep(2)
		client.command("qm_test_pair_hook 1")
		client.expect(f"qm/test: pair_hook=1 local={upper} slot={upper}")
		client.command("cl_dummy_hammer 1")
		start = time.monotonic()
		edges = range(args.offset_ms, args.seconds * 1000 - 80, args.cycle_ms)
		for index, ms in enumerate(edges):
			edge = start + ms / 1000
			time.sleep(max(0, edge - time.monotonic()))
			client.command("qm_test_pair_hook 0")
			if args.strafe:
				# 控制台会在同一轮按下并松开，走真实的短按保留路径。反打留到下一拍。
				first, second = ("+right", "+left") if index % 2 == 0 else ("+left", "+right")
				client.command(first)
				time.sleep(max(0, edge + .03 - time.monotonic()))
				client.command(second)
			time.sleep(max(0, edge + .06 - time.monotonic()))
			client.command("qm_test_pair_hook 1")
		time.sleep(max(0, start + args.seconds - time.monotonic()))
		client.command("cl_dummy_hammer 0")
		client.command("qm_test_pair_hook 0")
		client.expect(f"qm/test: pair_hook=1 local={upper} slot={upper}", len(edges) + 1, 2)
		time.sleep(.4)


def load_flight(root: Path):
	options = json.loads((root / "request.json").read_text(encoding="utf-8"))
	upper = options["upper"]
	server = rows(root / "server/qm_flight.csv", complete=True)
	physics = {(int(r["tick"]), int(r["slot"])): r for r in server}
	if len(physics) != len(server) or any(slot not in (0, 1) for _, slot in physics):
		raise ValueError("服务端出现未知角色或重复的物理位置")
	hits = [t for (t, slot), r in physics.items() if slot != upper and r["hit"]]
	pulls = [t for (t, slot), r in physics.items() if slot == upper and r["hooked_slot"] == 1 - upper and
			 physics.get((t - 1, slot), {}).get("hooked_slot") != 1 - upper]
	frames, = (root / "client/tmp").glob("qm_smoothness_*.csv")
	deliveries, = (root / "client/tmp").glob("qm_deliveries_*.csv")
	sent = rows(deliveries)
	swings = []
	last = 0
	for packet in sent:
		if packet["slot"] == 1 - upper:
			fire = int(packet["fire"])
			if fire & 1 and fire != last:
				swings.append(int(packet["tick"]))
			last = fire
	if not swings:
		raise ValueError("没有记录到下方角色的开火边沿")
	samples = rows(frames)
	log = (root / "client/game.log").read_text(encoding="utf-8", errors="replace")
	if f"qm/probe: tmp/{frames.name} frames={len(samples)} overwritten=0" not in log:
		raise ValueError("客户端帧记录不完整或被覆盖")
	return options, upper, physics, hits, pulls, swings, samples, sent


def align_frames(frames, physics, upper, start, end):
	# 以画面已经选定的时刻查询服务器实际轨迹。只比已显示的两人，不推测缺失帧的内容。
	result = []
	dropped = 0
	for frame in frames:
		pred = int(frame["pred_tick"])
		if not start <= pred <= end:
			continue
		lead = frame["qpi_lead_ticks"]
		if not frame["present_ok"] or (frame["local_id"], frame["other_id"]) != (upper, 1 - upper) or lead < 0:
			dropped += 1
			continue
		t = pred - 1 + frame["pred_intra"] + lead
		base = math.floor(t)
		if any((tick, slot) not in physics for tick in (base, base + 1) for slot in (0, 1)):
			dropped += 1
			continue
		row = {**frame, "display_tick": t}
		for name, slot in (("local", upper), ("other", 1 - upper)):
			a, b = physics[base, slot], physics[base + 1, slot]
			for axis in ("x", "y", "vx", "vy"):
				value = a[axis] + (b[axis] - a[axis]) * (t - base)
				field = name + "_" + axis
				row[field + "_delta"] = frame[field] - value / (256 if axis.startswith("v") else 1)
			row[name + "_error"] = math.hypot(row[name + "_x_delta"], row[name + "_y_delta"])
		if result:
			prev = result[-1]
			row["ms"] = (frame["render_real_ns"] - prev["render_real_ns"]) / 1000000
			if row["ms"] <= 0:
				raise ValueError("客户端渲染时钟没有前进")
			for name in ("local", "other"):
				row[name + "_jump"] = math.hypot(*(row[name + "_" + axis + "_delta"] - prev[name + "_" + axis + "_delta"] for axis in ("x", "y")))
		result.append(row)
	return result, dropped


def motion_intervals(path: Path, upper: int, sent: list, active: list) -> dict:
	changes = server_inputs.character_edges(path, upper)
	delivered = []
	held = (0, 0, 0)
	for packet in sent:
		if packet["slot"] != upper:
			continue
		motion = (int(packet["direction"]), int(packet["hook"]), int(packet["jump"]))
		if motion != held:
			delivered.append((int(packet["tick"]), *motion))
			held = motion

	# 画面可能先于实际按键预览下一拍。分开统计动作正在改变的区间和端点已经确定的区间。
	changed = {entry[0] for entry in changes}
	steady, adjusting = [], []
	for frame in active:
		t = frame["display_tick"]
		target = adjusting if math.ceil(t) in changed and t != math.floor(t) else steady
		target.append(max(frame["local_error"], frame["other_error"]))
	return {
		"sent": delivered, "applied": changes,
		"adjusting": distribution(adjusting), "steady": distribution(steady),
		"steady_errors": sum(error > POSITION_EPSILON for error in steady),
	}


def measure(root: Path) -> dict:
	options, upper, physics, hits, pulls, swings, frames, sent = load_flight(root)
	active, missing = align_frames(frames, physics, upper, swings[0] - 2, swings[-1] + 6)
	if not active:
		raise ValueError("没有可与实际服务器轨迹对齐的双人画面")

	def near(events):
		# 一拍到达，一拍离开。无法采到画面的命中单独计数。
		# 只用两侧都采到帧的事件判断反复跳变。总体分布仍纳入所有可用帧。
		selected = []
		peaks = []
		for tick in events:
			window = [r for r in active if tick - 1 <= r["display_tick"] < tick + 1]
			selected.extend(window)
			if any(r["display_tick"] < tick for r in window) and any(r["display_tick"] >= tick for r in window):
				peaks.append(max(r["local_error"] for r in window))
		result = {"events": len(events), "frames": len(selected), "per_event_max": distribution(peaks)}
		for field in ("local_error", "other_error", "local_jump", "other_jump", "ms"):
			result[field] = distribution(r[field] for r in selected if field in r)
		return result

	switches = [r for r in sent if r["slot"] == upper and swings[0] - 3 <= r["tick"] <= swings[-1] + 6]
	results = {
		"qpi": options["qpi"], "upper": upper, "swings": len(swings), "frames": len(active), "missing": missing,
		"motion": motion_intervals(root / "server" / server_inputs.FILENAME, upper, sent, active),
		"strafe": options.get("strafe", False),
		"horizontal": round(max(r["local_x"] for r in active) - min(r["local_x"] for r in active), 3),
		"flight_span": (pulls[-1] - pulls[0]) if pulls else 0,
		"swing_span": swings[-1] - swings[0],
		"height": round(active[0]["local_y"] - min(r["local_y"] for r in active), 3),
		"hit": near(hits), "attach": near(pulls), "lead": distribution(r["qpi_lead_ticks"] for r in active),
		"frame_ms": distribution(r["ms"] for r in active[1:]),
		"other_error": distribution(r["other_error"] for r in active),
		"local_error": distribution(r["local_error"] for r in active),
		"echo_ms": distribution((r["received_ns"] - r["sent_ns"]) / 1e6 for r in switches if r["received_ns"] >= 0),
		"predicted_both": sum(r["local_path"] == r["other_path"] == 2 for r in active),
	}
	return results


def validate(result: dict) -> None:
	if result["missing"] or result["predicted_both"] != result["frames"]:
		raise AssertionError("锤飞期间存在未对齐或未同时预测的画面")
	if result["strafe"]:
		directions = {direction for _, direction, _, _ in result["motion"]["applied"]}
		if result["horizontal"] < 1 or not {-1, 1}.issubset(directions):
			raise AssertionError("未观察到实际左右反打")
	if result["flight_span"] * 2 < result["swing_span"]:
		raise AssertionError("成功挂钩的时间跨度不足飞行测试的一半，不能用于持续锤飞对照")
	if result["height"] < 32:
		raise AssertionError("本轮没有实际飞离地面一格")
	if (result["qpi"] and result["lead"]["p50"] <= 0) or (not result["qpi"] and result["lead"]["max"] > 0):
		raise AssertionError("QPI 提前量与请求的开关状态不符")
	for key in ("hit", "attach"):
		events = result[key]
		n = events["per_event_max"]["n"]
		if n < 2 or 2 * n < events["events"]:
			raise AssertionError(f"{key} 在前后两拍采到画面的次数不足 {n}/{events['events']}")
	motion = result["motion"]
	if not motion["sent"] or motion["sent"] != motion["applied"]:
		raise AssertionError("方向键或钩子的实际生效拍与客户端发送的动作不符")
	# 任一动作未改变的区间都应对齐。锤击叠加松钩时也要检查反复出现的偏差。
	if not motion["steady"]["n"] or motion["steady_errors"]:
		raise AssertionError(f"未切换动作的区间有 {motion['steady_errors']} 帧偏离实际轨迹，请检查 measured.json")
	if result["hit"]["per_event_max"]["p50"] > POSITION_EPSILON:
		raise AssertionError("锤击前后主控角色反复偏离实际轨迹，请检查 measured.json")


def main() -> None:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--build", default="cmake-build-engine", type=Path)
	parser.add_argument("--qpi", choices=(0, 1), type=int, default=1)
	parser.add_argument("--upper", choices=(0, 1), type=int, default=1, help="控制上方角色，0 为主号，1 为分身")
	parser.add_argument("--antiping-players", choices=(1, 2, 3), type=int, default=1)
	parser.add_argument("--seconds", type=int, default=8)
	parser.add_argument("--rate", type=int, default=240)
	parser.add_argument("--delay", type=int, default=0, help="服务端额外推迟收包的毫秒数，单向")
	parser.add_argument("--jitter", type=int, default=0, help="服务端收包抖动范围，毫秒")
	parser.add_argument("--cycle-ms", type=int, default=1000)
	parser.add_argument("--offset-ms", type=int, default=750)
	parser.add_argument("--strafe", action="store_true", help="每次松钩时左右快速反打，交替改变起始方向")
	parser.add_argument("--trace", action="store_true", help="同时开 GPU 和各阶段耗时采样")
	parser.add_argument("--backend", choices=("Vulkan", "OpenGL"), default="Vulkan")
	args = parser.parse_args()
	if os.name != "nt" or not (4 <= args.seconds <= 30 and 50 <= args.rate <= 1000 and 0 <= args.delay <= 120 and 0 <= args.jitter <= 50):
		parser.error("仅支持 Windows 隔离构建，时长 4～30 秒，50～1000 Hz，单向收包延迟 0～120 ms 和抖动 0～50 ms")
	if args.strafe and not args.qpi:
		parser.error("左右反打场景需要 QPI 保留同一轮内按下并松开的方向键")
	if not 200 <= args.cycle_ms <= 1200 or not 100 <= args.offset_ms <= 1200:
		parser.error("松钩间隔须在 200～1200 毫秒，第一次松钩在 100～1200 毫秒")
	build = isolated_build(args.build)
	tmp = ROOT / "tmp"
	root = Path(tempfile.mkdtemp(dir=tmp, prefix=f"qm-flight-{args.qpi}-{args.rate}-{args.delay}-{args.jitter}-")).resolve()
	print(root, flush=True)
	(root / "request.json").write_text(json.dumps(vars(args), default=str), encoding="utf-8")
	scenario(build, root, args)
	result = measure(root)
	(root / "measured.json").write_text(json.dumps(result, indent=2, allow_nan=False), encoding="utf-8")
	for key in ("hit", "attach"):
		event = result[key]
		print(f"{key}: events={event['events']} sampled={event['per_event_max']} local={event['local_error']} other={event['other_error']}")
	print(f"frames={result['frames']} missing={result['missing']} both={result['predicted_both']} lead={result['lead']}")
	print(f"motion changes={len(result['motion']['applied'])} adjusting={result['motion']['adjusting']} steady={result['motion']['steady']}")
	validate(result)


if __name__ == "__main__":
	main()
