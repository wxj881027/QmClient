#!/usr/bin/env python3
"""隔离桌面下的独立客户端回归，按各自显示时刻比对同一台回环服的物理端点。"""
from __future__ import annotations

import argparse
import heapq
import json
import math
import os
import random
import select
import socket
import sys
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from pathlib import Path

if not __package__:
	sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from qmclient_scripts.integration.qpi_test_arena import (
	ROOT, arena, distribution, isolated_build, launch, rows, write_tiles,
)
from qmclient_scripts.runtime_diagnostics import server_inputs


def map_for(path, mode):
	width, height = 48, 32
	x, y = width // 2, height - 3
	tiles = bytearray(width * height * 4)

	def tile(col, row, value):
		tiles[(row * width + col) * 4] = value

	for col in range(width):
		tile(col, y + 1, 1)
	for row in range(y + 1):
		for col in (x - 6, x + 6):
			tile(col, row, 1)
	rescue = mode in ("rescue", "dummy")
	tile(x - 3, y - 4 if rescue else y, 192)
	if rescue:
		# 出生点按地图行序遍历。两人从同一高度落下，只有右侧目标经过冻区。
		tile(x + 3, y - 4, 192)
		tile(x + 3, y - 2, 9)
	elif mode != "solo":
		tile(x + 3, y, 192)
	write_tiles(path, width, height, tiles)


@contextmanager
def delayed_link(port, delay, jitter, slot):
	"""每个客户端独立的双向延迟队列。只连这次分配的回环端口，不解析数据包。"""
	if not delay and not jitter:
		yield port
		return
	address = ("127.0.0.1", port)
	stop = threading.Event()
	rng = random.Random(201 + slot)

	def forward(sock):
		client = None
		queue = []
		serial = 0
		while not stop.is_set():
			now = time.monotonic()
			while queue and queue[0][0] <= now:
				_, _, data, dest = heapq.heappop(queue)
				sock.sendto(data, dest)
			wait = min(.02, queue[0][0] - now) if queue else .02
			if not select.select([sock], [], [], wait)[0]:
				continue
			data, sender = sock.recvfrom(65535)
			if sender == address:
				if client is None:
					continue
				dest = client
			elif sender[0] == "127.0.0.1" and client in (None, sender):
				client = sender
				dest = address
			else:
				continue
			serial += 1
			due = time.monotonic() + max(0, delay + rng.uniform(-jitter, jitter)) / 1000
			heapq.heappush(queue, (due, serial, data, dest))

	with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock, ThreadPoolExecutor(1) as pool:
		sock.bind(("127.0.0.1", 0))
		sock.settimeout(.5)
		worker = pool.submit(forward, sock)
		try:
			yield sock.getsockname()[1]
		finally:
			stop.set()
			worker.result(timeout=2)


def play(clients, mode):
	start = time.monotonic()

	def event(ms, slot, direction=0, hook=0, jump=0, fire=0):
		time.sleep(max(0, start + ms / 1000 - time.monotonic()))
		sign = 1 if slot == 0 else -1
		clients[slot].command(f"qm_test_tee_input {160 * sign} 0 {direction} {hook} {jump} {fire}")

	if mode in ("rescue", "dummy"):
		# 目标全程不出手。仅救人者挂钩、等对方进入锤击范围、单击一次并松钩。
		event(0, 0, hook=1)
		event(1080, 0, hook=1, fire=1)
		event(1140, 0, hook=1)
		event(1200, 0)
	elif mode == "solo":
		for i in range(5):
			t = 800 * i
			event(t, 0, 1, 1)
			event(t + 120, 0, -1)
			event(t + 180, 0, -1, 1)
			event(t + 300, 0, 1, 1, 1)
			event(t + 420, 0)
	else:
		# 拉到近身、松开重挂、双方反打、互勾，再退到两边。场景是否发生由服务器轨迹决定。
		for i in range(5):
			t = 1600 * i
			event(t, 0, hook=1)
			event(t + 100, 1, 1)
			event(t + 240, 1, -1)
			event(t + 320, 0)
			event(t + 380, 0, -1, 1)
			event(t + 460, 1, 1, 1)
			event(t + 580, 0, 1, 1)
			event(t + 640, 1, -1, 1)
			event(t + 800, 0, -1)
			event(t + 800, 1, 1)
			event(t + 1080, 0, 1, 1)
			event(t + 1160, 1, -1)
			event(t + 1280, 0, -1)
			event(t + 1280, 1, 1)
			event(t + 1520, 0)
			event(t + 1520, 1)


def scenario(root, build, args):
	with arena(build, root, lambda path: map_for(path, args.mode)) as (scope, api, name, desktop, server, port):
		server.set_value("sv_preinput", args.preinput)
		clients = []
		for i in range(1 if args.mode in ("solo", "dummy") else 2):
			client = scope.enter_context(launch(api, name, build / "DDNet.exe", root / f"client{i}", [
				"cl_show_welcome 0", "qm_steam_auto_launch 0", "qm_websocket_url disabled", "cl_download_skins 0",
				"gfx_fullscreen 0", "gfx_screen_width 640", "gfx_screen_height 480", "gfx_backend Vulkan", "qm_graphics_mode -1",
				"gfx_vsync 0", "cl_save_settings 0", "snd_enable 0", "cl_auto_demo_record 0", "cl_auto_race_record 0", "cl_replays 0",
				"qm_background_refresh_mode 1", "cl_refresh_rate 144", "cl_refresh_rate_inactive 144",
				f"player_name qpi{i}", "cl_predict 1", "cl_predict_dummy 1", "cl_antiping 1", "cl_antiping_players 1", "cl_antiping_preinput 1",
				"cl_antiping_weapons 1", "cl_antiping_grenade 1", "cl_antiping_gunfire 1", f"cl_antiping_smooth {int(args.smoothing == 'classic')}",
				f"qm_antiping_improved {int(args.smoothing == 'improved')}", "qm_fast_input 0", f"qm_qpi {args.qpi}", "qm_motion_probe 1",
			]))
			client.expect("client: version ", timeout=45)
			client.until(lambda: api.game_window(desktop, client.info), "隔离窗口")
			link = scope.enter_context(delayed_link(port, args.delay, args.jitter, i))
			client.command(f"connect 127.0.0.1:{link}")
			server.expect(f"server: player has entered the game. ClientId={i} ")
			client.until(lambda: ready(client, i), "角色可控制")
			client.command("+weapon1")
			clients.append(client)
		if args.mode == "dummy":
			clients[0].command("dummy_connect")
			server.expect("server: player has entered the game. ClientId=1 ")
			# 分身上线时引擎会自动切换控制。等新的本地角色回报，不能沿用连接前的主号日志。
			client = clients[0]
			client.set_value("cl_dummy", 0)
			before = client.log().count("qm/test: tee_input local=0 ")
			client.until(lambda: ready(client, 0, before), "切回救人主号")
			client.command("+weapon1")
		# 为首轮预测保留连续快照，救援要在自然解冻前开始。
		time.sleep(.65 if args.mode in ("rescue", "dummy") else 1.5)
		play(clients, args.mode)
		time.sleep(.65)


def ready(client, slot, before=0):
	client.command("qm_test_tee_input 160 0 0 0 0 0")
	return client.log().count(f"qm/test: tee_input local={slot} ") > before


def sample(physics, slot, tick):
	base = math.floor(tick)
	a, b = physics.get((base, slot)), physics.get((base + 1, slot))
	if not a or not b:
		return None
	return tuple((a[k] + (b[k] - a[k]) * (tick - base)) / (256 if k.startswith("v") else 1)
	             for k in ("x", "y", "vx", "vy"))


def inputs(root, slot, count, dummy):
	path, = (root / f"client{0 if dummy else slot}/tmp").glob("qm_deliveries_*.csv")
	sent, echoes, swings = [], [], []
	fire = 0
	last = (0, 0, 0)
	for row in rows(path):
		if dummy and row["slot"] != slot:
			continue
		if not dummy and row["slot"] != 0:
			raise AssertionError("独立客户端意外使用了分身连接")
		keys = tuple(int(row[k]) for k in ("direction", "hook", "jump"))
		if keys != last:
			sent.append((int(row["tick"]), *keys))
			last = keys
		if int(row["fire"]) & 1 and row["fire"] != fire:
			swings.append(int(row["tick"]))
		fire = int(row["fire"])
		if row["received_ns"] >= 0:
			echoes.append((row["received_ns"] - row["sent_ns"]) / 1e6)
	applied = server_inputs.character_edges(root / "server" / server_inputs.FILENAME, slot, connections=count)
	return {"sent": sent, "applied": applied, "matching": len(set(sent) & set(applied)), "swings": swings, "echo_ms": distribution(echoes)}


def trajectory(root, slot, physics, start, end, count):
	path, = (root / f"client{slot}/tmp").glob("qm_smoothness_*.csv")
	metrics = {k: [] for k in ("lead", "frame_ms", "regular_distance", "ahead_distance", "last_ahead_distance",
	                           "local_error", "other_error", "relative_error", "relative_velocity_error",
	                           "other_phase_step", "tension_lag_ms", "pull_error", "pull_velocity_error", "pull_acceleration_error",
	                           "attach_error", "release_error", "hit_error")}
	missing = 0
	prev = None
	for row in rows(path):
		pred = int(row["pred_tick"])
		if not start <= pred <= end:
			continue
		lead = row["qpi_lead_ticks"]
		if (not row["present_ok"] or row["local_id"] != slot or row["local_path"] != 2 or lead < 0
		        or (count == 2 and (row["other_id"] != 1 - slot or row["other_path"] != 2 or row["other_phase"] < 0))):
			missing += 1
			prev = None
			continue
		t = pred - 1 + row["pred_intra"] + lead
		other_t = pred - 1 + row["other_phase"]
		local = sample(physics, slot, t)
		other = sample(physics, 1 - slot, other_t) if count == 2 else None
		if not local or (count == 2 and not other):
			missing += 1
			prev = None
			continue
		metrics["lead"].append(lead)
		for field in ("regular_distance", "ahead_distance", "last_ahead_distance"):
			if row[field] >= 0:
				metrics[field].append(row[field])
		if prev:
			metrics["frame_ms"].append((row["render_real_ns"] - prev[0]) / 1e6)
		body = tuple(row["local_" + k] for k in ("x", "y", "vx", "vy"))
		metrics["local_error"].append(math.dist(body[:2], local[:2]))
		pull_velocity = None
		if other:
			peer = tuple(row["other_" + k] for k in ("x", "y", "vx", "vy"))
			metrics["other_error"].append(math.dist(peer[:2], other[:2]))
			# 各自端点误差与同一时刻的相对运动分开。后者包含两人显示时间不同造成的偏差。
			target = sample(physics, 1 - slot, t)
			if not target:
				raise ValueError("缺少同拍远端物理端点")
			delta = tuple((b - a) - (d - c) for a, b, c, d in zip(body, peer, local, target, strict=True))
			distance, speed = math.hypot(*delta[:2]), math.hypot(*delta[2:])
			metrics["relative_error"].append(distance)
			metrics["relative_velocity_error"].append(speed)
			if prev:
				metrics["other_phase_step"].append(abs((other_t - t) - prev[1]))
			tick = math.ceil(t)
			for i in (0, 1):
				before = physics[tick - 1, i]["hooked_slot"] == 1 - i
				now = physics[tick, i]["hooked_slot"] == 1 - i
				if before != now:
					metrics["attach_error" if now else "release_error"].append(distance)
				if physics[tick, i]["hit"]:
					metrics["hit_error"].append(distance)
			if any(physics[tick, i]["hooked_slot"] == 1 - i for i in (0, 1)):
				metrics["tension_lag_ms"].append((1 - lead) * 20)
				metrics["pull_error"].append(distance)
				metrics["pull_velocity_error"].append(speed)
				pull_velocity = delta[2:]
				# 用实际显示的时间跨度做差分。跳帧、时钟暂停或倒退时不把一次纠偏摊到虚构的时间上。
				if prev and prev[2] and 0 < t - prev[3] <= 1:
					metrics["pull_acceleration_error"].append(math.dist(pull_velocity, prev[2]) / (t - prev[3]))
		prev = row["render_real_ns"], other_t - t, pull_velocity, t
	result = {k: distribution(v) for k, v in metrics.items()}
	result["phase_jumps"] = sum(step > .25 for step in metrics["other_phase_step"])
	result["missing"] = missing
	return result


def measure(root, mode):
	server = rows(root / "server/qm_flight.csv", complete=True)
	physics = {(int(r["tick"]), int(r["slot"])): r for r in server}
	count = 1 if mode == "solo" else 2
	if len(physics) != len(server) or set(s for _, s in physics) != set(range(count)):
		raise ValueError("服务器角色或物理端点异常")
	packets = [inputs(root, slot, count, mode == "dummy") for slot in range(count)]
	edges = [t for p in packets for t, *_ in p["applied"]]
	hits = [(t, s) for (t, s), r in physics.items() if r["hit"]]
	edges.extend(t for t, _ in hits)
	if not edges:
		raise ValueError("没有真实操作")
	start, end = min(edges) - 2, max(edges) + 6
	attachments = [(t, s) for (t, s), r in physics.items() if r["hooked_slot"] == 1 - s
	               and physics.get((t - 1, s), {}).get("hooked_slot") != 1 - s]
	both = [t for t in range(start, end + 1) if all(physics[t, s]["hooked_slot"] == 1 - s for s in range(count))]
	directions = [{t: d for t, d, _, _ in p["applied"]} for p in packets]
	current = [0] * count
	opposing = 0
	for t in range(start, end + 1):
		for s in range(count):
			current[s] = directions[s].get(t, current[s])
		if count == 2 and current[0] * current[1] < 0:
			opposing += 1
	near = [t for t in range(start, end + 1) if count == 2 and
	        math.hypot(*(physics[t, 0][axis] - physics[t, 1][axis] for axis in ("x", "y"))) < 35]
	rescues = []
	for tick, owner in hits:
		if owner != 0 or not physics[tick - 1, 1]["frozen"] or physics[tick, 1]["frozen"]:
			continue
		# 必须是这条钩子把被冻结的目标拉近，不能把自然解冻、近身空挥或无关的锤击算成救人。
		grabs = [t for t, s in attachments if s == 0 and t < tick]
		if not grabs or not all(physics[t, 0]["hooked_slot"] == 1 and physics[t, 1]["frozen"] for t in range(grabs[-1], tick)):
			continue
		grab = grabs[-1]
		travel = physics[grab - 1, 1]["x"] - physics[tick - 1, 1]["x"]
		if travel > 32:
			rescues.append({"grab": grab, "hit": tick, "travel": travel})
	return {
		"inputs": packets, "attach": attachments, "hit": hits, "mutual_ticks": len(both), "near_ticks": len(near), "opposing_ticks": opposing,
		"wall_grabs": sum(r["hook_state"] == 5 and r["hooked_slot"] == -1 for r in server),
		"height": max(r["y"] for r in server if r["slot"] == 0) - min(r["y"] for r in server if r["slot"] == 0),
		"rescues": rescues,
		"clients": [trajectory(root, s, physics, start, end, count) for s in range(1 if mode == "dummy" else count)],
	}


def validate(result, args):
	for slot, player in enumerate(result["clients"]):
		record = result["inputs"][slot]
		frames = player["lead"]["n"]
		if frames < 40 or player["missing"] > frames / 10 or not player["regular_distance"]["n"]:
			raise AssertionError("缺少可核对的画面或预测样本")
		if bool(player["lead"]["max"]) != bool(args.qpi):
			raise AssertionError("预览提前量与 QPI 设置不符")
		active = slot == 0 or args.mode == "duel"
		if not record["echo_ms"]["n"] or (active and not record["matching"]):
			raise AssertionError("缺少可核对的发包及生效记录")
		if not args.delay and not args.jitter and record["sent"] != record["applied"]:
			raise AssertionError("回环输入没有按原拍生效")
		if args.mode != "solo" and not player["pull_acceleration_error"]["n"]:
			raise AssertionError("没有成功挂钩期间的对照画面")
		if args.qpi and (not player["last_ahead_distance"]["n"] or player["lead"]["max"] > 1):
			raise AssertionError("预览端点缺少服务器确认，或超出了下一拍")
	if args.mode == "duel":
		if len(result["attach"]) < 6 or not result["mutual_ticks"] or not result["near_ticks"] or not result["opposing_ticks"]:
			raise AssertionError("缺少连续重挂、互勾或近身接触")
		if any(not c["attach_error"]["n"] or not c["release_error"]["n"] for c in result["clients"]):
			raise AssertionError("挂钩或松钩时没有可对照的画面")
		for p in result["inputs"]:
			if not {-1, 1}.issubset({d for _, d, _, _ in p["applied"]}):
				raise AssertionError("双方没有实际反打")
	if args.mode in ("rescue", "dummy"):
		main, target = result["inputs"]
		if target["applied"] or target["sent"] or target["swings"]:
			raise AssertionError("被救者有主动操作")
		if len(main["swings"]) != 1 or len(result["hit"]) != 1 or len(result["rescues"]) != 1:
			raise AssertionError("没有由同一人钩住、拉近并一锤解冻")
		if [hook for _, _, hook, _ in main["applied"]] != [1, 0] or len(result["attach"]) != 1:
			raise AssertionError("服务器未执行完整的出钩和松钩")
		rescue = result["rescues"][0]
		if not main["applied"][0][0] <= rescue["grab"] < rescue["hit"] < main["applied"][1][0]:
			raise AssertionError("出钩、挂人、锤醒、松钩的服务器顺序不符")
		if any(not c["hit_error"]["n"] or not c["release_error"]["n"] for c in result["clients"]):
			raise AssertionError("锤醒和松钩时没有可核对的画面")
	if args.mode == "solo" and (not result["wall_grabs"] or result["height"] < 32):
		raise AssertionError("没有完成单人挂墙和跳跃")


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--build", type=Path, default=Path("cmake-build-fast"))
	parser.add_argument("--mode", choices=("rescue", "dummy", "duel", "solo"), default="rescue")
	parser.add_argument("--delay", type=int, default=0, help="每个方向的附加毫秒数")
	parser.add_argument("--jitter", type=int, default=0, help="每个方向的随机变化范围，毫秒")
	parser.add_argument("--qpi", type=int, choices=(0, 1), default=1)
	parser.add_argument("--preinput", type=int, choices=(0, 1), default=1)
	parser.add_argument("--smoothing", choices=("none", "classic", "improved"), default="none", help="其他玩家的 AntiPing 平滑")
	args = parser.parse_args()
	if args.mode == "dummy" and (args.delay or args.jitter):
		parser.error("单进程分身回归使用直连回环，双向网络注入请用独立客户端")
	if os.name != "nt" or not 0 <= args.delay <= 120 or not 0 <= args.jitter <= 50:
		parser.error("需要 Windows，单向延迟 0～120 ms，抖动 0～50 ms")
	build = isolated_build(args.build)
	root = Path(tempfile.mkdtemp(dir=ROOT / "tmp", prefix=f"qpi-{args.mode}-{args.qpi}-{args.delay}-{args.jitter}-"))
	print(root, flush=True)
	(root / "request.json").write_text(json.dumps(vars(args), default=str), encoding="utf-8")
	scenario(root, build, args)
	result = measure(root, args.mode)
	(root / "measured.json").write_text(json.dumps(result, indent=2, allow_nan=False), encoding="utf-8")
	print(f"attach={len(result['attach'])} mutual={result['mutual_ticks']} hits={len(result['hit'])} rescues={result['rescues']}")
	for i, r in enumerate(result["clients"]):
		print(f"{i}: lead={r['lead']} pull={r['pull_error']} missing={r['missing']}")
	validate(result, args)


if __name__ == "__main__":
	main()
