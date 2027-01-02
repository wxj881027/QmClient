#!/usr/bin/env python3
"""隔离桌面下的独立客户端回归，按各自显示时刻比对同一台回环服的物理端点。"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import random
import re
import sys
import tempfile
import time
from pathlib import Path

if not __package__:
	sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from qmclient_scripts.integration.qpi_test_arena import (
	ROOT, arena, distribution, isolated_build, launch, rows, write_tiles,
)
from qmclient_scripts.integration.qpi_test_link import LinkProfile, delayed_link, link_timer, queue_times
from qmclient_scripts.runtime_diagnostics import server_inputs
from qmclient_scripts.runtime_diagnostics.qpi_timeline import (
	FrameSample, Timeline, clock_steps, closing_progress, collision_ticks, compare_pair, filter_metrics, geometry,
	in_sample_window, physical_path, pull_trials, sample, sample_ticks, source_change, sustained_pulls,
)


def map_for(path, mode, bystander=False, half_width=6):
	width, height = 48, 32
	x, y = width // 2, height - 3
	tiles = bytearray(width * height * 4)

	def tile(col, row, value):
		tiles[(row * width + col) * 4] = value

	for col in range(width):
		tile(col, y + 1, 1)
	for row in range(y + 1):
		for col in (x - half_width, x + half_width):
			tile(col, row, 1)
	rescue = mode in ("rescue", "dummy")
	# 出生点按地图行序遍历。两人从同一高度落下，只有右侧目标经过冻区。
	spawn_y = y - (1 if bystander else 4) if rescue else y
	spawn = half_width // 2
	tile(x - spawn, spawn_y, 192)
	if rescue:
		tile(x + 3, spawn_y, 192)
		tile(x + 3, y if bystander else y - 2, 9)
		if bystander:
			tile(x - 5, y, 192)
	elif mode != "solo":
		tile(x + spawn, y, 192)
	write_tiles(path, width, height, tiles)


def actions(mode, cycles, wake_tick, *, gap=3, release_ticks=6, dodge_ticks=0):
	events = []

	def event(ms, slot, direction=0, hook=0, jump=0, fire=0, aim_y=0):
		sign = 1 if slot == 0 else -1
		events.append((ms, slot, f"qm_test_tee_input {160 * sign} {aim_y} {direction} {hook} {jump} {fire}"))

	if mode in ("rescue", "dummy"):
		# 目标全程不出手。仅救人者挂钩、等对方进入锤击范围、单击一次并松钩。
		event(0, 0, hook=1)
		event(wake_tick * 20, 0, hook=1, fire=1)
		if release_ticks > 3:
			event((wake_tick + 3) * 20, 0, hook=1)
		event((wake_tick + release_ticks) * 20, 0)
	elif mode == "collision":
		# 两边都持续向前按，直到近身受力。分开回到两侧再进场，期间没有钩键或开火。
		for i in range(cycles):
			t = i * 1400
			for slot, direction in ((0, 1), (1, -1)):
				event(t, slot, direction)
				event(t + 500, slot, -direction)
				event(t + 1100, slot)
		events.sort()
	elif mode == "tension":
		# 两人先退到墙边停住，留出同样长的空等区间。出钩、牵引和放手期间均不再按方向。
		for i in range(cycles):
			t = i * 1600
			event(t, 0, -1)
			event(t, 1, 1)
			event(t + 320, 0)
			event(t + 320, 1)
			event(t + 1120, 0, hook=1)
			event(t + 1360, 0)
	elif mode == "tether":
		# 同一条钩绳持续约一秒。双方交替松方向和反打，之后短松钩重挂，目标全程不出钩。
		for i in range(cycles):
			t = i * 2400
			for tick, direction, hook in (
				(0, -1, 0), (18, 0, 1), (31, 1, 1), (35, -1, 1), (37, 0, 1), (46, -1, 1),
				(50, 1, 1), (55, -1, 1), (60, 0, 1), (64, -1, 1), (70, -1, 0),
				(70 + gap, -1, 1), (79, 1, 1), (86, -1, 1), (91, -1, 0), (114, 0, 0),
			):
				event(t + tick * 20, 0, direction, hook)
			for tick, direction in (
				(0, 1), (23, 0), (28, -1), (33, 1), (40, 0), (43, 1), (53, -1),
				(58, 1), (77, -1), (87, 1), (114, 0),
			):
				event(t + tick * 20, 1, direction)
		events.sort()
	elif mode == "aerial":
		# 目标沿墙起跳时两人仍在远离。出钩者斜向拉住上升中的人，随后双方反打、松钩和归位。
		for i in range(cycles):
			t = i * 2100
			event(t, 0, -1, aim_y=-50)
			event(t, 1, 1)
			event(t + 500, 1, 1, jump=1)
			event(t + 580, 1, 1)
			event(t + 620, 0, -1, 1, aim_y=-50)
			event(t + 780, 0, 1, 1, aim_y=-50)
			event(t + 840, 1, -1)
			event(t + 920, 0, -1, aim_y=-50)
			event(t + 1000, 1, 1)
			event(t + 1840, 0, aim_y=-50)
			event(t + 1840, 1)
	elif mode == "approach":
		# 先分开到两侧，待前一轮接触结束，再迎面加速。只让一人出钩，隔离首次挂住移动目标的显示跳变。
		for i in range(cycles):
			t = i * 1600
			event(t, 0, -1)
			event(t, 1, 1)
			event(t + 660, 0, 1)
			event(t + 660, 1, -1)
			event(t + 820, 0, 1, 1)
			event(t + 1000, 0, -1, 1)
			event(t + 1060, 1, 1)
			event(t + 1160, 0, -1)
			event(t + 1520, 0)
			event(t + 1520, 1)
	elif mode == "chase":
		# 从两侧归位，让被追的一方先折返。目标被钩住前两人已经在同向全速移动。
		for i in range(cycles):
			t = i * 2000
			event(t, 0, -1)
			event(t, 1, 1)
			event(t + 640, 1, -1)
			event(t + 1060, 1, 1)
			event(t + 1080, 0, 1)
			event(t + 1280, 0, 1, 1)
			event(t + 1460, 0, -1, 1)
			event(t + 1580, 0, -1)
			event(t + 1900, 0)
			event(t + 1900, 1)
	elif mode == "solo":
		for i in range(cycles):
			t = 800 * i
			event(t, 0, 1, 1)
			event(t + 120, 0, -1)
			event(t + 180, 0, -1, 1)
			event(t + 300, 0, 1, 1, 1)
			event(t + 420, 0)
	else:
		# 拉到近身、松开重挂、双方反打、互勾，再退到两边。场景是否发生由服务器轨迹决定。
		for i in range(cycles):
			t = 1600 * i
			if dodge_ticks:
				# 对方先跳，横钩从脚下穿过。起跳预告到达前，出钩端可能已经显示命中。
				t = 3400 * i
				event(t, 0, -1)
				event(t, 1, 1)
				event(t + 340, 0)
				event(t + 340, 1)
				event(t + 560, 1, jump=1)
				event(t + 620, 1)
				event(t + 560 + 20 * dodge_ticks, 0, hook=1)
				event(t + 740 + 20 * dodge_ticks, 0)
				t += 1740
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

	return sorted(events) if dodge_ticks else events


def one_tick_actions(cycles):
	# 交替挂左右墙。每次反挂只有一拍松钩，中途穿插一拍起跳、空中反打和方向轻点。
	pattern = (
		(0, 160, -50, 1, 0, 1), (1, 160, -50, 1, 0, 0), (3, 160, -50, 0, 0, 0), (8, 160, -50, -1, 0, 0),
		(9, 160, -50, 0, 1, 0), (14, -160, -20, 1, 0, 0), (15, -160, -20, 1, 1, 0), (16, -160, -20, 0, 1, 0),
		(20, 160, -40, 0, 0, 0), (21, 160, -40, 0, 1, 0), (25, 160, -40, -1, 1, 0),
		(27, -160, 0, -1, 0, 0), (28, -160, 0, -1, 1, 0), (31, -160, 0, 0, 1, 0), (35, -160, 0, 0, 0, 0),
		(43, 160, 0, 1, 0, 0), (44, 160, 0, 0, 0, 0), (55, 160, 0, -1, 0, 0), (72, 160, 0, 0, 0, 0),
	)
	return [((i * 85 + t) * 20, 0, f"qm_test_tee_input {x} {y} {d} {h} {j} 0")
	        for i in range(cycles) for t, x, y, d, h, j in pattern]


def play(root, clients, args, wait):
	if args.one_tick and args.mode == "solo":
		events = one_tick_actions(args.cycles)
	elif args.one_tick:
		events = actions(args.mode, args.cycles, args.wake_tick, gap=1)
	elif args.dodge_ticks:
		events = actions(args.mode, args.cycles, args.wake_tick, dodge_ticks=args.dodge_ticks)
	elif args.mode in ("rescue", "dummy"):
		events = actions(args.mode, args.cycles, args.wake_tick, release_ticks=args.release_ticks)
	else:
		events = actions(args.mode, args.cycles, args.wake_tick)
	if args.bystander == "wall":
		for tick in (14, 32):
			events.append((tick * 20, 2, "qm_test_tee_input -160 0 0 1 0 0"))
			events.append(((tick + 8) * 20, 2, "qm_test_tee_input -160 0 0 0 0 0"))
		events.sort()
	if args.resume_ticks:
		# 仅在独立的锤醒救援完成之后让被救者走一步。全程不开火、不出钩。
		move = (args.wake_tick + args.release_ticks + args.resume_ticks) * 20
		events.extend([(move, 1, "qm_test_tee_input -160 0 1 0 0 0"), (move + 200, 1, "qm_test_tee_input -160 0 0 0 0 0")])
	if not args.sync_ticks:
		if args.phase_seed is not None:
			# 两端的按键独立错开 0～19ms。保留原来的先后顺序，避免只覆盖固定的帧内相位。
			rng = random.Random(args.phase_seed)
			events = sorted((ms + rng.randrange(20), slot, command) for ms, slot, command in events)
		start = time.monotonic() + wait
		for ms, slot, command in events:
			time.sleep(max(0, start + ms / 1000 - time.monotonic()))
			clients[slot].command(command)
		return

	# 两个游戏进程只约定开始拍。脚本不读取对方的未来按键，也不改客户端时钟或发包。
	ticks = []
	for i, client in enumerate(clients):
		prefix = f"qm/test: tee_input local={i} tick="
		count = client.log().count(prefix)
		client.command("qm_test_tee_input 160 0 0 0 0 0")
		client.expect(prefix, count + 1)
		ticks.append(int(re.findall(prefix + r"(\d+)", client.log())[-1]))
	first = max(ticks) + math.ceil(wait * 50)
	last = {}
	plan = [[] for _ in clients]
	for ms, slot, command in events:
		if ms % 20:
			raise ValueError("同步操作必须落在整数拍")
		last[slot] = first + ms // 20
		plan[slot].append([last[slot], *map(int, command.split()[1:])])
		clients[slot].command(f"{command} {last[slot]}" + (" 1" if args.after_send else ""))
	(root / "plan.json").write_text(json.dumps(plan), encoding="utf-8")
	for slot, tick in last.items():
		clients[slot].expect(f"qm/test: input_plan done={tick}", timeout=wait + events[-1][0] / 1000 + 10)


def scenario(root, build, args):
	with arena(build, root, lambda path: map_for(path, args.mode, bool(args.bystander), args.half_width)) as (scope, api, name, desktop, server, port):
		server.set_value("sv_preinput", args.preinput)
		shaped = args.delay or args.jitter or args.peer_delay or args.peer_jitter or args.link_profile != "steady"
		profile = LinkProfile(args.link_profile, args.link_seed)
		scope.enter_context(link_timer(shaped and args.link_timer == "precise"))

		def open_client(i):
			qpi = args.peer_qpi if i == 1 and args.peer_qpi is not None else args.qpi
			auto_margin = args.peer_auto_margin if i == 1 and args.peer_auto_margin is not None else args.auto_margin
			client = scope.enter_context(launch(api, name, build / "DDNet.exe", root / f"client{i}", [
				"cl_show_welcome 0", "qm_steam_auto_launch 0", "qm_websocket_url disabled", "cl_download_skins 0",
				"gfx_fullscreen 0", "gfx_screen_width 640", "gfx_screen_height 480", "gfx_backend Vulkan", "qm_graphics_mode -1",
				"gfx_vsync 0", "cl_save_settings 0", "snd_enable 0", "cl_auto_demo_record 0", "cl_auto_race_record 0", "cl_replays 0",
				"qm_background_refresh_mode 1", f"cl_refresh_rate {args.rate}", f"cl_refresh_rate_inactive {args.rate}",
				f"player_name qpi{i}", "cl_predict 1", "cl_predict_dummy 1", "cl_antiping 1", f"cl_antiping_players {args.predict_players}", f"cl_antiping_preinput {args.client_preinput}",
				"cl_antiping_weapons 1", "cl_antiping_grenade 1", "cl_antiping_gunfire 1", f"cl_antiping_smooth {int(args.smoothing == 'classic')}",
				f"qm_antiping_improved {int(args.smoothing == 'improved')}", f"qm_fast_input {int(args.all_ahead)}", f"qm_fast_input_others {int(args.all_ahead)}",
				f"qm_qpi {qpi}", f"qm_auto_margin {auto_margin}", "qm_motion_probe 1",
			]))
			client.expect("client: version ", timeout=45)
			client.until(lambda: api.game_window(desktop, client.info), "隔离窗口")
			return client

		# 先把第三人的窗口准备好。等目标进入冻区才启动进程，可能错过自然解冻前的操作窗口。
		third = open_client(2) if args.bystander else None
		clients = []
		count = 1 if args.mode in ("solo", "dummy") else 2
		for i in range(count + int(third is not None)):
			client = third if i == 2 else open_client(i)
			delay = args.peer_delay if i == 1 and args.peer_delay is not None else args.delay
			jitter = args.peer_jitter if i == 1 and args.peer_jitter is not None else args.jitter
			link = port if i == 2 else scope.enter_context(delayed_link(port, delay, jitter, i, profile, root / f"link{i}.csv", precise=args.link_timer == "precise"))
			client.command(f"connect 127.0.0.1:{link}")
			server.expect(f"server: player has entered the game. ClientId={i} ")
			client.until(lambda: ready(client, i), "角色可控制")
			if i == 0 or args.mode == "duel":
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
		wait = .65 if args.mode in ("rescue", "dummy") else args.warmup
		profile.start_ns = time.monotonic_ns() + round(wait * 1e9)
		play(root, clients, args, wait)
		time.sleep(1.1 if args.mode == "rescue" else .65)


def ready(client, slot, before=0):
	client.command("qm_test_tee_input 160 0 0 0 0 0")
	return client.log().count(f"qm/test: tee_input local={slot} ") > before


def inputs(root, slot, outcome, dummy):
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
	actions = {t for t, *_ in outcome["applied"]} | set(swings)
	selected = {t: when for t, when in outcome["selected"].items() if t in actions}
	return {**outcome, "selected": selected, "sent": sent, "matching": len(set(sent) & set(outcome["applied"])), "swings": swings, "echo_ms": distribution(echoes)}


def trajectory(root, slot, physics, start, end, count, timeline, contacts):
	path, = (root / f"client{slot}/tmp").glob("qm_smoothness_*.csv")
	metrics = {k: [] for k in ("lead", "frame_ms", "regular_distance", "ahead_distance", "last_ahead_distance",
	                           "local_error", "other_error", "relative_error", "relative_velocity_error",
	                           "other_phase_step", "tension_lag_ms", "pull_error", "pull_velocity_error", "pull_acceleration_error",
	                           "attach_error", "release_error", "hit_error", "pull_known_error", "pull_waiting_error",
	                           "pull_known_velocity_error", "pull_both_known_error", "pull_before_key_error",
	                           "relative_step", "clock_lead_ms", "attach_step", "entry_phase_step", "shown_attach_step",
	                           "shown_release_step", "pull_known_acceleration_error", "pull_known_step", "camera_error",
	                           "rope_error", "tip_error", "actual_lead", "phase_speed_error", "phase_speed_change", "phase_step",
	                           "regular_step_error_ms", "sample_step_error_ms", "present_step_error_ms",
	                           "peer_step", "shown_attach_correction", "shown_attach_clock", "shown_release_correction", "shown_release_clock",
	                           "to_snapshot_step", "to_prediction_step", "source_rewind", "source_advance",
	                           "filter_shift", "filter_before_error", "filter_after_error",
	                           "filter_axis_distance", "filter_history_lag", "filter_history_error",
	                           "pull_present_error", "pull_known_closing_ratio",
	                           "pull_known_response", "pull_known_pacing", "contact_error", "contact_step", "contact_velocity_error")}
	missing, snapshot_frames = 0, 0
	prev = None
	for row in rows(path):
		pred = int(row["pred_tick"])
		if not start - 1 <= pred <= end + 36:
			continue
		lead = row["qpi_lead_ticks"]
		if row["present_ok"] and row["local_id"] == slot and row["local_path"] == 2 and (count == 1 or row["other_id"] == 1 - slot):
			timeline.frames.append(row)
		if not in_sample_window(row, start, end):
			continue
		snapshot = row["other_path"] == 1 and "prev_game_tick" in row
		predicted = row["other_path"] == 2 and (row["other_phase"] >= 0 or "local_phase" in row)
		if (not row["present_ok"] or row["local_id"] != slot or row["local_path"] != 2 or lead < 0
		        or (count == 2 and (row["other_id"] != 1 - slot or not (snapshot or predicted)))):
			missing += 1
			prev = None
			continue
		regular, t, other_t = sample_ticks(row)
		local = sample(physics, slot, t)
		other = sample(physics, 1 - slot, other_t) if count == 2 else None
		if not local or (count == 2 and not other):
			missing += 1
			prev = None
			continue
		actual_lead = t - regular
		metrics["actual_lead"].append(actual_lead)
		metrics["lead"].append(lead)
		for key, value in geometry(row, count == 2):
			metrics[key].append(value)
		# 显示相位除以同一帧间隔内常规时钟的增量，剔除限帧和网络校时的影响。
		phase_speed = None
		if prev:
			metrics["phase_step"].append(t - prev.tick)
			if 0.01 <= regular - prev.regular_tick <= 1:
				phase_speed = (t - prev.tick) / (regular - prev.regular_tick)
				metrics["phase_speed_error"].append(abs(phase_speed - 1))
				if prev.speed is not None:
					metrics["phase_speed_change"].append(abs(phase_speed - prev.speed))
		for field in ("regular_distance", "ahead_distance", "last_ahead_distance"):
			if row[field] >= 0:
				metrics[field].append(row[field])
		if prev:
			for key, value in clock_steps(prev.row, row, regular - prev.regular_tick, t - prev.tick):
				metrics[key].append(value)
		body = tuple(row["local_" + k] for k in ("x", "y", "vx", "vy"))
		metrics["local_error"].append(math.dist(body[:2], local[:2]))
		pull_velocity = None
		both_known = False
		pair = None
		shown = (row["local_hooked"] == 1 - slot, row["other_hooked"] == slot)
		if other:
			snapshot_frames += int(snapshot)
			if prev:
				for key, value in source_change(prev.row, row):
					metrics[key].append(value)
			peer = tuple(row["other_" + k] for k in ("x", "y", "vx", "vy"))
			metrics["other_error"].append(math.dist(peer[:2], other[:2]))
			for key, value in filter_metrics(row, physics, 1 - slot, other):
				metrics[key].append(value)
			# 各自端点误差与同一时刻的相对运动分开。后者包含两人显示时间不同造成的偏差。
			target = sample(physics, 1 - slot, t)
			if not target:
				raise ValueError("缺少同拍远端物理端点")
			pair = compare_pair(body, peer, local, other, target)
			delta = pair.same_time
			distance, speed = math.hypot(*delta[:2]), math.hypot(*delta[2:])
			metrics["relative_error"].append(distance)
			metrics["relative_velocity_error"].append(speed)
			if prev:
				metrics["other_phase_step"].append(abs((other_t - t) - prev.phase_difference))
				metrics["peer_step"].append(other_t - prev.tick - prev.phase_difference)
				step, correction = pair.change(prev.pair)
				metrics["relative_step"].append(step)
				# 预测可以提前命中，另一端也可能收到 PreInput 后才纠偏。分别度量服务器的命中拍与画面真的接钩那帧。
				for was, now in zip(prev.hooked, shown, strict=True):
					if was != now:
						event = "shown_attach" if now else "shown_release"
						metrics[event + "_step"].append(step)
						metrics[event + "_correction"].append(correction)
						# 固定上一帧的两端时差，用真实服务器轨迹计算这次换时刻本身产生的位移。
						fixed = sample(physics, 1 - slot, t + prev.phase_difference)
						if fixed:
							metrics[event + "_clock"].append(math.dist(other[:2], fixed[:2]))
			tick = math.ceil(t)
			if tick in contacts:
				metrics["contact_error"].append(distance)
				metrics["contact_velocity_error"].append(speed)
				if prev and math.ceil(prev.tick) != tick:
					metrics["contact_step"].append(step)
			if prev and any(physics[tick, i]["hooked_slot"] == 1 - i and
			                physics[math.ceil(prev.tick), i]["hooked_slot"] != 1 - i for i in (0, 1)):
				metrics["attach_step"].append(step)
			if prev and other_t - t - prev.phase_difference > 1e-5:
				metrics["entry_phase_step"].append((other_t - t) - prev.phase_difference)
			for i in (0, 1):
				before = physics[tick - 1, i]["hooked_slot"] == 1 - i
				now = physics[tick, i]["hooked_slot"] == 1 - i
				if before != now:
					metrics["attach_error" if now else "release_error"].append(distance)
				if physics[tick, i]["hit"]:
					metrics["hit_error"].append(distance)
			if any(physics[tick, i]["hooked_slot"] == 1 - i for i in (0, 1)):
				metrics["tension_lag_ms"].append((1 - actual_lead) * 20)
				metrics["pull_error"].append(distance)
				if timeline.waiting(row["game_tick"], tick, row["render_real_ns"]):
					metrics["pull_waiting_error"].append(distance)
				else:
					metrics["pull_known_error"].append(distance)
					metrics["pull_known_velocity_error"].append(speed)
					both_known = timeline.sampled(tick, row["render_real_ns"])
					metric = "pull_both_known_error" if both_known else "pull_before_key_error"
					metrics[metric].append(distance)
				server_ns = physics[tick, 0]["at_ns"]
				server_ns -= (tick - t) * (server_ns - physics[tick - 1, 0]["at_ns"])
				metrics["clock_lead_ms"].append((server_ns - timeline.origin - row["present_ns"]) / 1e6)
				metrics["pull_velocity_error"].append(speed)
				pull_velocity = delta[2:]
				# 用实际显示的时间跨度做差分。跳帧、时钟暂停或倒退时不把一次纠偏摊到虚构的时间上。
				if prev and prev.pull_velocity_error and 0 < t - prev.tick <= 1:
					acceleration_error = math.dist(pull_velocity, prev.pull_velocity_error) / (t - prev.tick)
					metrics["pull_acceleration_error"].append(acceleration_error)
					if both_known and prev.both_known:
						metrics["pull_known_acceleration_error"].append(acceleration_error)
						metrics["pull_known_step"].append(step)
						response = pair.response(prev.pair)
						if response is not None and phase_speed is not None:
							metrics["pull_known_response"].append(response)
							metrics["pull_known_pacing"].append(abs(response * phase_speed - 1))
		current = FrameSample(row, other_t - t, pull_velocity, t, pair, shown, both_known, regular, phase_speed)
		if prev and other:
			for key, value in closing_progress(physics, prev, current):
				metrics[key].append(value)
		prev = current
	metrics.update(timeline.hook_latencies())
	metrics.update(timeline.direction_latencies())
	result = {k: distribution(v) for k, v in metrics.items()}
	result["backwards"] = sum(step < -0.0001 for step in metrics["phase_step"])
	result["peer_backwards"] = sum(step < -0.0001 for step in metrics["peer_step"])
	result["phase_jumps"] = sum(step > .25 for step in metrics["other_phase_step"])
	result["snapshot_frames"] = snapshot_frames
	result["closing_slow"] = sum(ratio < .95 for ratio in metrics["pull_known_closing_ratio"])
	result["closing_fast"] = sum(ratio > 1.05 for ratio in metrics["pull_known_closing_ratio"])
	result["source_changes"] = len(metrics["to_snapshot_step"]) + len(metrics["to_prediction_step"])
	result["missing"] = missing
	result["hook_geometry"] = any("local_hook_owner" in row for row in timeline.frames)
	return result


def bystander_evidence(root, outcome, plan):
	# 物理探针只记录救援双方。第三人另外核对自己的按键、实发和服务器派发，再看实际挂墙和被救者的收到记录。
	packets = inputs(root, 2, outcome, False)
	actions = [(tick, d, hook, jump) for tick, x, y, d, hook, jump, fire in plan]
	if packets["swings"] or actions != packets["applied"] or actions != packets["sent"]:
		raise AssertionError("旁人未按计划执行独立勾墙操作")
	if any(d or jump or fire or x >= 0 or y for _, x, y, d, _, jump, fire in plan):
		raise AssertionError("旁人仅可朝左勾墙")
	received = rows(root / "client1/tmp/qm_interactions.csv", complete=True)
	seen = {r["tick"] for r in received if r["owner"] == 2 and r["remote"] and r["hook"] and r["preinput"]}
	path, = (root / "client2/tmp").glob("qm_smoothness_*.csv")
	frames = [r for r in rows(path) if r["local_id"] == 2 and r["present_ok"]]
	if not frames or any(r["local_hooked"] >= 0 for r in frames):
		raise AssertionError("缺少第三人的画面或第三人挂住了玩家")
	walls = [sample_ticks(r)[1] for r in frames if r["hook_state"] == 5]
	visible = [t for (t, _, hook, _), (end, _, _, _) in zip(actions, actions[1:])
	           if hook and any(t - 1 <= at < end for at in walls)]
	return {"actions": actions, "wall_frames": len(walls), "received": sorted(seen), "visible": visible}


def measure(root, mode):
	server = rows(root / "server/qm_flight.csv", complete=True)
	physics = {(int(r["tick"]), int(r["slot"])): r for r in server}
	count = 1 if mode == "solo" else 2
	if len(physics) != len(server) or set(s for _, s in physics) != set(range(count)):
		raise ValueError("服务器角色或物理端点异常")
	plan_path = root / "plan.json"
	plan = json.loads(plan_path.read_text(encoding="utf-8")) if plan_path.exists() else []
	third = mode == "rescue" and len(plan) == 3
	outcomes = server_inputs.action_outcomes(root / "server" / server_inputs.FILENAME, connections=count + int(third))
	bystander = bystander_evidence(root, outcomes[2], plan[2]) if third else None
	outcomes = outcomes[:count]
	packets = [inputs(root, slot, outcome, mode == "dummy") for slot, outcome in enumerate(outcomes)]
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
	chasing = sum(owner == 0 and all(physics.get((tick - 1, i), {}).get("vx", 0) > 0 for i in (0, 1))
	               for tick, owner in attachments)
	rising = [t for t, owner in attachments if owner == 0 and physics[t, 1]["vy"] < 0
	          and physics[t, 0]["y"] - physics[t, 1]["y"] >= 64]
	contacts = collision_ticks(physics, start, end) if mode == "collision" else set()
	views = []
	commands = [rows(root / f"client{slot}/tmp/qm_interactions.csv", complete=True) for slot in range(1 if mode == "dummy" else count)]
	for slot, samples in enumerate(commands):
		peer = packets[1 - slot] if mode in ("duel", "rescue", "approach", "chase", "aerial", "tether", "tension", "collision") else None
		timeline = Timeline(samples, slot, peer, hits)
		deliveries, = (root / f"client{slot}/tmp").glob("qm_deliveries_*.csv")
		timing = timeline.delivery(rows(deliveries), packets[slot]["applied"], hits, physics, packets[slot]["selected"])
		view = trajectory(root, slot, physics, start, end, count, timeline, contacts)
		link = root / f"link{slot}.csv"
		if link.exists():
			waits = queue_times(rows(link, complete=True), physics[start, 0]["at_ns"], physics[end, 0]["at_ns"], commands)
			view["link"] = {key: distribution(samples) for key, samples in waits}
		if mode == "solo" or (mode == "tether" and slot == 0):
			view["rehooks"] = timeline.rehooks(physics, reverse=mode == "solo")
		if mode == "tether" and slot == 1:
			view["remote_breaks"] = timeline.remote_breaks(packets[0]["applied"])
		if mode == "duel" and slot == 0:
			other = packets[1]["applied"]
			view["jump_revisions"] = timeline.jump_revisions(other)
			view["dodged"] = [t for t, _, _, jump in other if jump and physics[t, 1]["vy"] < 0 and any(
				physics[at, 0]["hook_state"] == 5 and physics[at, 0]["hooked_slot"] < 0 and
				physics[at, 1]["y"] < physics[at, 0]["y"] for at in range(t, min(end + 1, t + 20))
			)]
		view["unmatched_local_ticks"] = timeline.unmatched_ticks()
		view.update({key: distribution(value) for key, value in timing.items()})
		view["preinput_count"] = len(timeline.received)
		view["usable_preinputs"] = len(timeline.remote)
		view["mismatched_preinputs"] = sorted(timeline.mismatches)
		view["plan_complete"] = bool(plan) and timeline.commands() == plan[slot]
		view["planned"], view["planned_swings"] = timeline.planned()
		if rescues and len(packets[0]["applied"]) == 2:
			on, off = packets[0]["applied"]
			view["rescue"] = timeline.rescue(physics, rescues[0]["grab"], rescues[0]["hit"], on[0], off[0])
			if mode == "rescue" and slot == 1:
				view["recovery"] = timeline.recovery(off[0])
				view["resume"] = timeline.resume(physics, off[0])
		views.append(view)
	path = physical_path(physics, count, start, end)
	holds = sustained_pulls(physics, start, end, packets) if mode in ("tether", "tension") else []
	return {
		"physical_samples": len(path),
		"physical_sha256": hashlib.sha256(json.dumps(path, separators=(",", ":")).encode("ascii")).hexdigest(),
		"inputs": packets, "attach": attachments, "hit": hits, "mutual_ticks": len(both), "near_ticks": len(near), "opposing_ticks": opposing,
		"wall_grabs": sum(r["hook_state"] == 5 and r["hooked_slot"] == -1 for r in server),
		"height": max(r["y"] for r in server if r["slot"] == 0) - min(r["y"] for r in server if r["slot"] == 0),
		"chasing": chasing, "rising": rising, "rescues": rescues, "collision_ticks": sorted(contacts),
		"holds": holds, "trials": pull_trials(physics, holds) if mode == "tension" else [],
		"bystander": bystander, "clients": views,
	}


def validate(result, args):
	if args.mode not in ("rescue", "dummy") and (result["hit"] or any(x["swings"] for x in result["inputs"])):
		raise AssertionError("仅允许在锤醒救援中开火")
	for slot, player in enumerate(result["clients"]):
		qpi = args.peer_qpi if slot and args.peer_qpi is not None else args.qpi
		record = result["inputs"][slot]
		if args.sync_ticks and (not player["plan_complete"] or player["planned"] != record["sent"] or player["planned_swings"] != record["swings"]):
			raise AssertionError("有计划按键未在指定拍发出，不能用于逐拍对照")
		if not args.preinput and player["preinput_count"]:
			raise AssertionError("关闭 PreInput 后仍收到远端输入")
		if not args.client_preinput and player["usable_preinputs"]:
			raise AssertionError("本地禁用 PreInput 后仍将消息用于重演")
		if args.predict_players == 1 and player["snapshot_frames"]:
			raise AssertionError("全程预测的场景中有角色回退到快照")
		if args.predict_players > 1 and (not player["snapshot_frames"] or not player["source_changes"]):
			raise AssertionError("未在交互时从快照切换到预测")
		frames = player["lead"]["n"]
		if frames < 40 or player["missing"] > frames / 10 or not player["regular_distance"]["n"]:
			raise AssertionError("缺少可核对的画面或预测样本")
		recovery = player.get("recovery")
		max_lead = player["lead"]["max"]
		confirmed = player["last_ahead_distance"]["n"]
		if recovery:
			if not recovery["frames"] or recovery["backwards"] or (qpi and not recovery["confirmed"]):
				raise AssertionError("施救后没有连续恢复到经服务器核对的预演区间")
			max_lead = max(max_lead, recovery["max_lead"])
			confirmed += recovery["confirmed"]
		if bool(max_lead) != bool(qpi):
			raise AssertionError("预览提前量与 QPI 设置不符")
		if player["backwards"]:
			raise AssertionError(f"客户端 {slot} 实际显示时间倒退")
		if args.mode != "collision" and player["hook_geometry"] and not player["rope_error"]["n"]:
			raise AssertionError("缺少钩绳起点的实际绘制记录")
		if player["hook_geometry"] and args.mode not in ("dummy", "solo", "collision") and not player["tip_error"]["n"]:
			raise AssertionError("缺少挂人期间的钩头绘制记录")
		if player["camera_error"]["max"] > 0.01 or player["rope_error"].get("max", 0) > 0.01:
			raise AssertionError("固定视角的镜头中心或钩绳起点与角色位置不一致")
		if args.mode not in ("dummy", "solo") and player["tip_error"].get("max", 0) > 0.01:
			raise AssertionError("挂人状态下钩头没有和另一端的实际绘制位置对齐")
		active = slot == 0 or args.mode in ("duel", "approach", "chase", "aerial", "tether", "tension", "collision")
		if not record["echo_ms"]["n"] or (active and not record["matching"]):
			raise AssertionError("缺少可核对的发包及生效记录")
		if (args.sync_ticks or not (args.delay or args.jitter or args.peer_delay or args.peer_jitter)) and record["sent"] != record["applied"]:
			raise AssertionError(f"客户端 {slot} 的部分方向、钩或跳跃输入没有按目标拍生效")
		if args.sync_ticks and record["swings"] != [tick for tick, owner in result["hit"] if owner == slot]:
			raise AssertionError(f"客户端 {slot} 的救援挥锤没有按目标拍命中")
		if args.mode not in ("solo", "collision") and not player["pull_acceleration_error"]["n"]:
			raise AssertionError("没有成功挂钩期间的对照画面")
		if qpi and (not confirmed or max_lead > 1):
			raise AssertionError("预览端点缺少服务器确认，或超出了下一拍")
	if args.mode == "collision":
		contacts = result["collision_ticks"]
		if result["attach"] or any(hook for p in result["inputs"] for _, _, hook, _ in p["sent"]):
			raise AssertionError("对撞期间出现了钩子")
		if any(not c["contact_step"]["n"] or c["rope_error"]["n"] for c in result["clients"]):
			raise AssertionError("缺少独立对撞的近身画面")
		# 必须有多次分开再相撞。一次长时间挤压不能充当所有轮次。
		if not contacts or 1 + sum(b - a > 30 for a, b in zip(contacts, contacts[1:])) < args.cycles:
			raise AssertionError("未完成每轮双方迎面靠近并减速的物理过程")
	if args.mode == "aerial":
		rising = result["rising"]
		if (len(rising) != args.cycles or len(result["attach"]) != args.cycles or not result["opposing_ticks"]
		        or any(b - a < 50 for a, b in zip(rising, rising[1:]))):
			raise AssertionError("未逐轮斜向挂住仍在上升的玩家并反打")
		if any(not c["attach_step"]["n"] or not c["shown_release_step"]["n"] for c in result["clients"]):
			raise AssertionError("缺少斜向挂人或松钩的画面")
	if args.mode in ("approach", "chase"):
		if len(result["attach"]) < args.cycles or not result["opposing_ticks"] or result["mutual_ticks"]:
			raise AssertionError("两端没有反向移动或未完成每轮单向挂钩")
		if not all(c["attach_step"]["n"] for c in result["clients"]):
			raise AssertionError("没有挂住移动目标前后的连续画面")
		if args.mode == "chase" and result["chasing"] < args.cycles:
			raise AssertionError("未能在两端同向移动时挂住目标")
	if (args.mode in ("approach", "chase", "aerial") and args.sync_ticks and args.qpi and args.predict_players == 1
	        and args.smoothing == "none" and not (args.delay or args.peer_delay or args.jitter or args.peer_jitter)):
		if result["clients"][0]["phase_jumps"]:
			raise AssertionError("稳定直连时出钩方看见对方在接触前后跳过超过四分之一拍")
		if args.mode == "aerial" and args.peer_qpi != 0 and result["clients"][1]["phase_jumps"]:
			raise AssertionError("稳定直连时跳跃方看见出钩者在接触前后跳过超过四分之一拍")
	if args.mode == "tension":
		for slot, player in enumerate(result["inputs"]):
			if any(j or (slot and h) for _, _, h, j in player["applied"]):
				raise AssertionError("静止牵引不得起跳或反勾")
		if len({h["distance_start"] for h in result["trials"]}) != 1:
			raise AssertionError("各轮出钩时两人间距不同")
		if len(result["trials"]) != args.cycles or any(x["length"] < 6 for x in result["holds"]):
			raise AssertionError("每轮须完成一次单向静止起钩和持续牵引")
		if any(not c["shown_attach_step"]["n"] or not c["shown_release_step"]["n"] for c in result["clients"]):
			raise AssertionError("未实际呈现牵引和松钩")
	if args.mode == "tether":
		holds = result["holds"]
		if len(holds) != 2 * args.cycles or any(hook for t, d, hook, j in result["inputs"][1]["applied"]):
			raise AssertionError("每轮仅出钩方应先持续牵引，再松开重新挂住同一目标")
		for long, short in zip(holds[::2], holds[1::2], strict=True):
			if long["length"] < 40 or min(long["turns"]) < 4 or short["length"] < 8 or not 1 <= short["gap"] <= 8:
				raise AssertionError("缺少绳上多次改向、长牵引或短间隔重挂")
		if any(not c["shown_attach_step"]["n"] or not c["shown_release_step"]["n"] for c in result["clients"]):
			raise AssertionError("牵引和松钩缺少可核对的画面")
	if args.mode == "duel":
		if args.dodge_ticks:
			jumps = result["clients"][0]["dodged"]
			if len(jumps) != args.cycles or any(t <= at < t + 50 for t in jumps for at, _ in result["attach"]):
				raise AssertionError("服务器没有记录每轮起跳躲开横钩")
			revisions = result["clients"][0]["jump_revisions"]
			if args.qpi and args.smoothing == "none" and any(
			        r["cancelled"] and r["same_tick"] and r["peer_step"] < -.0001 for r in revisions):
				raise AssertionError("起跳预告撤销已显示的命中时对方采样时刻倒退")
		if len(result["attach"]) < 6 or not result["mutual_ticks"] or not result["near_ticks"] or not result["opposing_ticks"]:
			raise AssertionError("缺少连续重挂、互勾或近身接触")
		if any(not c["attach_error"]["n"] or not c["release_error"]["n"] for c in result["clients"]):
			raise AssertionError("挂钩或松钩时没有可对照的画面")
		for p in result["inputs"]:
			if not {-1, 1}.issubset({d for _, d, _, _ in p["applied"]}):
				raise AssertionError("双方没有实际反打")
	if args.mode in ("rescue", "dummy"):
		main, target = result["inputs"]
		if args.bystander:
			r = result["bystander"]
			active = args.bystander == "wall"
			expected = [1, 0, 1, 0] if active else []
			if not r or [h for t, d, h, j in r["actions"]] != expected or bool(r["wall_frames"]) != active:
				raise AssertionError("第三人应按设定保持静止或勾墙两次")
			if r["visible"] != [t for t, d, h, j in r["actions"] if h] or r["received"] != r["visible"]:
				raise AssertionError("未在被救者一端核对第三人的两次出钩")
		if target["swings"]:
			raise AssertionError("被救者不能开火")
		if len(main["swings"]) != 1 or len(result["hit"]) != 1 or len(result["rescues"]) != 1:
			raise AssertionError("没有由同一人钩住、拉近并一锤解冻")
		if [hook for _, _, hook, _ in main["applied"]] != [1, 0] or len(result["attach"]) != 1:
			raise AssertionError("服务器未执行完整的出钩和松钩")
		rescue = result["rescues"][0]
		if not main["applied"][0][0] <= rescue["grab"] < rescue["hit"] < main["applied"][1][0]:
			raise AssertionError("出钩、挂人、锤醒、松钩的服务器顺序不符")
		if args.sync_ticks and main["applied"][1][0] - rescue["hit"] != args.release_ticks:
			raise AssertionError("实际锤醒至松钩的间隔与计划不符")
		if args.resume_ticks:
			move = main["applied"][1][0] + args.resume_ticks
			if target["applied"] != [(move, 1, 0, 0), (move + 10, 0, 0, 0)] or not result["clients"][1]["resume"]:
				raise AssertionError("被救者未按计划在松钩后起步和停下")
		elif target["applied"] or target["sent"]:
			raise AssertionError("被救者有主动操作")
		if any(not c["hit_error"]["n"] or not c["release_error"]["n"] for c in result["clients"]):
			raise AssertionError("锤醒和松钩时没有可核对的画面")
		if any("release_vs_server_ms" not in c["rescue"] for c in result["clients"]):
			raise AssertionError("缺少挂人、锤醒或松钩的提交记录")
		if any(c["rescue"]["release_before_wake"] for c in result["clients"]):
			raise AssertionError("画面先脱钩后锤醒，与服务器的顺序不符")
	if args.one_tick:
		gaps = result["clients"][0]["rehooks"]
		expected = args.cycles * (3 if args.mode == "solo" else 1)
		if len(gaps) != expected or not all(g["server"] for g in gaps):
			raise AssertionError("重挂的前后两钩和中间一拍空档没有按计划在服务器生效")
		if args.mode == "tether" and [h["gap"] for h in result["holds"][1::2]] != [1] * expected:
			raise AssertionError("重新挂人时没有保留指定的一拍物理空档")
		if not all(g["shown"] for g in gaps):
			raise AssertionError("未全部呈现一拍松钩及前后的钩绳")
	if args.mode == "solo" and (not result["wall_grabs"] or result["height"] < 32):
		raise AssertionError("没有完成单人挂墙和跳跃")


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--build", type=Path, default=Path("cmake-build-fast"))
	parser.add_argument("--mode", choices=("rescue", "dummy", "duel", "approach", "chase", "aerial", "tether", "tension", "collision", "solo"), default="rescue")
	parser.add_argument("--delay", type=int, default=0, help="每个方向的附加毫秒数")
	parser.add_argument("--jitter", type=int, default=0, help="每个方向的随机变化范围，毫秒")
	parser.add_argument("--peer-delay", type=int, help="第二个独立客户端的单向附加延迟，默认同第一个")
	parser.add_argument("--peer-jitter", type=int, help="第二个独立客户端的单向抖动，默认同第一个")
	parser.add_argument("--bystander", choices=("idle", "wall"), help="救援时第三人直连，静止或朝反方向勾墙两次")
	parser.add_argument("--link-timer", choices=("precise", "system"), default="precise", help="转发队列请求 1 ms 计时周期，或保留系统默认周期")
	parser.add_argument("--link-profile", choices=("steady", "step", "route", "burst", "uplink", "downlink"), default="steady", help="固定范围、两侧延迟上升、第二人双向或单向换路、周期性抖动")
	parser.add_argument("--link-seed", type=int, default=201, help="网络抖动种子，第二个客户端在此基础上加一")
	parser.add_argument("--sync-ticks", action="store_true", help="两台客户端按相同的目标拍安排按键，并核对实际发包拍")
	parser.add_argument("--after-send", action="store_true", help="指定拍测试时在前一拍发包后、读取预览按键前执行计划")
	parser.add_argument("--phase-seed", type=int, help="按墙钟测试两人连续动作时，随机错开各按键的毫秒数所用种子")
	parser.add_argument("--dodge-ticks", type=int, choices=range(9), default=0, help="每轮互勾前让对方先起跳，隔几拍出横钩。0 为直接互勾")
	parser.add_argument("--one-tick", action="store_true", help="单人反向挂墙或双人持续牵引，每次只松钩一拍即重挂")
	parser.add_argument("--cycles", type=int, default=5, help="互勾或单人操作的轮数")
	parser.add_argument("--rate", type=int, default=144, help="两端客户端刷新率上限")
	parser.add_argument("--all-ahead", action="store_true", help="对照已有的全员提前预览选项")
	parser.add_argument("--warmup", type=float, default=1.5, help="互勾或单人开始前预热秒数")
	parser.add_argument("--wake-tick", type=int, default=54, help="出钩输入后第几拍挥锤，46～54")
	parser.add_argument("--release-ticks", type=int, default=6, help="救援挥锤后等待几拍松钩，最迟在出钩后第 60 拍")
	parser.add_argument("--half-width", type=int, choices=range(2, 7), default=6, help="静止牵引时两侧墙壁离中心的格数")
	parser.add_argument("--resume-ticks", type=int, default=0, help="独立救援松钩后再等几拍让被救者起步，0 为保持静止")
	parser.add_argument("--auto-margin", type=int, choices=(0, 1), default=1, help="自动预测余量")
	parser.add_argument("--peer-auto-margin", type=int, choices=(0, 1), help="第二个客户端的自动预测余量")
	parser.add_argument("--peer-qpi", type=int, choices=(0, 1), help="第二个客户端的 QPI 状态")
	parser.add_argument("--qpi", type=int, choices=(0, 1), default=1)
	parser.add_argument("--preinput", type=int, choices=(0, 1), default=1, help="服务器端是否发送 PreInput")
	parser.add_argument("--client-preinput", type=int, choices=(0, 1), default=1, help="本地是否使用远端 PreInput")
	parser.add_argument("--predict-players", type=int, choices=(1, 2, 3), default=1, help="按 cl_antiping_players 切换全程预测或仅交互预测")
	parser.add_argument("--smoothing", choices=("none", "classic", "improved"), default="none", help="其他玩家的 AntiPing 平滑")
	args = parser.parse_args()
	if args.half_width != 6 and args.mode != "tension":
		parser.error("只在静止牵引时改变起始距离")
	if (args.release_ticks != 6 and args.mode not in ("rescue", "dummy")) or not 2 <= args.release_ticks <= 60 - args.wake_tick:
		parser.error("救援至少在挥锤两拍后松开，且应在自然脱钩之前")
	if args.after_send and not args.sync_ticks:
		parser.error("发包后采样需要按指定拍执行")
	if args.dodge_ticks and (args.mode != "duel" or not args.sync_ticks):
		parser.error("起跳躲钩需要按拍安排双方的互勾")
	if args.one_tick and (args.mode not in ("solo", "tether") or not args.sync_ticks):
		parser.error("一拍松钩测试需要单人挂墙或双人持续牵引按拍执行")
	if args.predict_players != 1 and args.mode not in ("duel", "collision", "approach", "chase", "aerial", "tether"):
		parser.error("预测与快照切换测试需要连续交互")
	if args.link_profile != "steady" and (args.mode != "duel" or args.cycles < 6):
		parser.error("网络突变测试需要至少六轮互勾以覆盖恢复阶段")
	if args.bystander and (args.mode != "rescue" or not args.sync_ticks or not args.preinput or not args.client_preinput):
		parser.error("旁人对照要求独立双端救援按拍执行并启用 PreInput")
	if args.mode == "tension" and not args.sync_ticks:
		parser.error("独立牵引与空等对照要求双方按指定拍执行")
	if args.phase_seed is not None and (args.mode != "duel" or args.sync_ticks):
		parser.error("随机错开按键时刻仅用于按墙钟执行的两人连续操作")
	if args.resume_ticks and (args.mode != "rescue" or not args.sync_ticks or not 1 <= args.resume_ticks <= 50):
		parser.error("起步测试仅用于按指定拍执行的独立双端救援，等待 1～50 拍")
	if not 2 <= args.cycles <= 20 or not 50 <= args.rate <= 500:
		parser.error("连续动作 2～20 轮，刷新率上限 50～500 Hz")
	if args.all_ahead and (not args.qpi or args.peer_qpi == 0):
		parser.error("全员预览对照要求两端开启 QPI")
	if not 1.5 <= args.warmup <= 30 or not 46 <= args.wake_tick <= 54:
		parser.error("预热需 1.5～30 秒，挥锤需第 46～54 拍")
	if args.mode in ("solo", "dummy") and any(v is not None for v in (args.peer_delay, args.peer_jitter, args.peer_auto_margin, args.peer_qpi)):
		parser.error("单进程场景没有第二条独立链路")
	if args.mode == "dummy" and (args.delay or args.jitter):
		parser.error("单进程分身回归使用直连回环，双向网络注入请用独立客户端")
	if (os.name != "nt" or any(not 0 <= ms <= 120 for ms in (args.delay, args.peer_delay or 0))
	        or any(not 0 <= ms <= 50 for ms in (args.jitter, args.peer_jitter or 0))):
		parser.error("需要 Windows，单向延迟 0～120 ms，抖动 0～50 ms")
	build = isolated_build(args.build)
	root = Path(tempfile.mkdtemp(dir=ROOT / "tmp", prefix=f"qpi-{args.mode}-{args.qpi}-{args.delay}-{args.jitter}-"))
	print(root, flush=True)
	(root / "request.json").write_text(json.dumps(vars(args), default=str), encoding="utf-8")
	scenario(root, build, args)
	result = measure(root, args.mode)
	(root / "measured.json").write_text(json.dumps(result, indent=2, allow_nan=False), encoding="utf-8")
	print(f"physics={result['physical_samples']} sha256={result['physical_sha256']}")
	print(f"attach={len(result['attach'])} mutual={result['mutual_ticks']} hits={len(result['hit'])} rescues={result['rescues']}")
	for i, r in enumerate(result["clients"]):
		print(f"{i}: lead={r['lead']} pull={r['pull_error']} missing={r['missing']}")
	validate(result, args)


if __name__ == "__main__":
	main()
