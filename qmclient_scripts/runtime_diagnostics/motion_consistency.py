#!/usr/bin/env python3
"""把客户端环形缓冲与 PresentMon CSV 按同一进程的 QPC 时间对齐。"""

from __future__ import annotations

import argparse
import bisect
import csv
import json
import math
import statistics
from collections import Counter
from pathlib import Path

if __package__:
	from . import presentmon as pm
else:
	import presentmon as pm


def cv(values):
	"""总体变异系数。静止、单样本没有可解释的 CV。"""
	if len(values) < 2:
		return None
	mean = statistics.fmean(values)
	return statistics.pstdev(values) / mean if mean > 0 else None


def read_frames(path):
	with Path(path).open(encoding="utf-8-sig", newline="") as stream:
		rows = []
		for raw in csv.DictReader(stream):
			# 时钟列保留整数，长时间运行后相邻两个计数仍可能只差一个单位。
			row = {name: int(v) if isinstance(v, str) and v.isdecimal() else pm.number(v) for name, v in raw.items()}
			if None in row.values() or row["counter_hz"] <= 0:
				raise ValueError(f"无效帧 {raw.get('frame')}")
			if rows and (row["frame"] <= rows[-1]["frame"] or row["counter_hz"] != rows[-1]["counter_hz"]):
				raise ValueError("帧号倒退或计数器频率变化")
			rows.append(row)
	if not rows:
		raise ValueError("没有客户端帧")
	return rows


def match_displays(frames, events):
	"""只认唯一落在该帧后端调用起止之间的 Present。相邻显示序号用于识别丢失的匹配。"""
	ticks = [int(event["TimeInQPC"]) for event in events]
	visible = {}
	for i, event in enumerate(events):
		if pm.displayed(event):
			visible[i] = len(visible)
	matched = 0
	last_event = -1
	for row in frames:
		row.pop("display_index", None)
		row.pop("display_qpc", None)
		if not row["present_ok"]:
			continue
		a = bisect.bisect_left(ticks, row["present_begin_qpc"])
		b = bisect.bisect_right(ticks, row["present_end_qpc"])
		if b != a + 1 or a <= last_event:
			continue
		last_event = a
		matched += 1
		if a in visible:
			row["display_index"] = visible[a]
			row["display_qpc"] = ticks[a] + float(events[a]["MsUntilDisplayed"]) * row["counter_hz"] / 1000
	return {"matched_presents": matched, "matched_displays": sum("display_qpc" in r for r in frames),
	        "visible_events": len(visible)}


def pair_data(frames, role, threshold, target_speed, min_ms):
	"""用物理速度选段，不能用待测的逐帧位移反过来剔除抖动帧。"""
	segments = []
	segment = []
	def eligible(prev, row):
		if not (row["motion"] and row["focused"] and row[role + "_ground"] and row[role + "_id"] >= 0):
			return False
		if row[role + "_path"] != (2 if role == "local" else 1):
			return False
		vx, vy = row[role + "_vx"], row[role + "_vy"]
		# 落地时物理核心仍可能保留半个重力步的竖直速度，使用速率变化与接地标记。
		speed = math.hypot(vx, vy)
		if abs(vx) < .1:
			return False
		if target_speed is not None and abs(speed - target_speed) >= threshold:
			return False
		if prev is None:
			return True
		return (row["frame"] == prev["frame"] + 1 and row["render_ns"] > prev["render_ns"]
		        and all(prev[k] == row[k] for k in (role + "_id", "state", "dummy"))
		        and vx * prev[role + "_vx"] > 0
		        and abs(speed - math.hypot(prev[role + "_vx"], prev[role + "_vy"])) < threshold)

	for row in frames:
		if segment and not eligible(segment[-1], row):
			segments.append(segment)
			segment = []
		if segment or eligible(None, row):
			segment.append(row)
	if segment:
		segments.append(segment)
	for segment in segments:
		if len(segment) < 3 or segment[-1]["render_ns"] - segment[0]["render_ns"] < min_ms * 1e6:
			continue
		last_display = None
		for i, row in enumerate(segment):
			if i:
				yield "render", segment[i - 1], row
			if "display_index" in row:
				if last_display and row["display_index"] == last_display["display_index"] + 1:
					yield "display", last_display, row
				last_display = row


def motion(frames, role, threshold=.2, target_speed=None, min_ms=40):
	def point(r, kind):
		result = []
		for axis in ("x", "y"):
			pos = r[role + "_" + axis]
			if kind == "screen":
				pos -= r["origin_" + axis]
			elif kind == "scene":
				pos = -r["camera_" + axis]
			result.append(pos * r["scale_" + axis])
		return result

	kinds = ("screen", "scene", "world_px")
	data = {key: {"all": [], "render": [], "display": []} for key in kinds}
	relative = []
	for source, prev, row in pair_data(frames, role, threshold, target_speed, min_ms):
		render_s = (row["render_ns"] - prev["render_ns"]) / 1e9
		if source == "display":
			display_s = (row["display_qpc"] - prev["display_qpc"]) / row["counter_hz"]
			if display_s <= 0:
				continue
		else:
			relative.append(math.hypot(*(row[role + "_" + a] - row["camera_" + a] -
			                              (prev[role + "_" + a] - prev["camera_" + a]) for a in ("x", "y"))))
		for kind in kinds:
			distance = math.dist(point(row, kind), point(prev, kind))
			if source == "display":
				data[kind]["display"].append(distance / display_s)
				data[kind]["render"].append(distance / render_s)
			else:
				data[kind]["all"].append(distance / render_s)
	result = {"render_pairs": len(relative), "display_pairs": len(data["screen"]["display"]),
	          "relative_step_world": pm.distribution(relative)}
	for kind, rates in data.items():
		display, render = cv(rates["display"]), cv(rates["render"])
		result[kind] = {"display_cv": display, "render_cv_matched": render,
		                "difference": None if display is None or render is None else display - render,
		                "render_cv_all": cv(rates["all"])}
	return result


def backend_presents(frames, start, end, hz):
	"""只测相邻成功的后端 Present 调用入口。使用后端自己的时钟边界，不跨失败、漏帧或预热。"""
	samples = []
	prev = None
	for row in frames:
		tick = row["present_begin_qpc"]
		if not row["present_ok"] or not 0 < tick <= row["present_end_qpc"] or not start <= tick < end:
			prev = None
			continue
		ms = None
		if prev and row["frame"] == prev["frame"] + 1:
			ms = (tick - prev["present_begin_qpc"]) * 1000 / hz
		samples.append(((tick - start) / hz, ms))
		prev = row
	return pm.intervals(samples)


def correlated_gpu(row, hz):
	"""只接受同一帧内的有效设备记录，时长仍可脱离 QPC 单独使用。"""
	submit = row.get("gpu_submit_qpc", 0)
	first = row.get("gpu_start_qpc", 0)
	last = row.get("gpu_end_qpc", 0)
	elapsed = row.get("gpu_duration_ns", 0)
	deviation = row.get("gpu_calibration_deviation_ns", -1)
	if not (row.get("gpu_requested") and row["present_ok"] and submit >= row["render_qpc"] and submit > 0
	        and 0 < first <= last and elapsed > 0 and 0 <= deviation <= 100_000):
		return False
	# 两个端点分别取整。不要把负等待截成 0 或用 Present 返回时间替代 GPU 完成。
	return abs(last - first - elapsed * hz / 1e9) <= 2 and first - submit >= -math.ceil(deviation * hz / 1e9) - 1


def gpu_timings(rows, hz):
	"""从首个图形提交到帧尾时间戳，不代表扫描输出或全程 GPU 忙碌时间。"""
	requested = [r for r in rows if r.get("gpu_requested")]
	measured = [r for r in requested if r.get("gpu_submit_qpc", 0) > 0 and r.get("gpu_duration_ns", 0) > 0]
	joined = [r for r in measured if correlated_gpu(r, hz)]
	return {
		"requested": len(requested), "missing": len(requested) - len(measured),
		"correlated": len(joined), "duration_only": len(measured) - len(joined),
		"frame_span_ms": pm.distribution([r["gpu_duration_ns"] / 1e6 for r in measured]),
		"render_to_submit_ms": pm.distribution([(r["gpu_submit_qpc"] - r["render_qpc"]) * 1000 / hz for r in joined]),
		"submit_to_start_ms": pm.distribution([(r["gpu_start_qpc"] - r["gpu_submit_qpc"]) * 1000 / hz for r in joined]),
		"render_to_end_ms": pm.distribution([(r["gpu_end_qpc"] - r["render_qpc"]) * 1000 / hz for r in joined]),
		"calibration_deviation_us": pm.distribution([r["gpu_calibration_deviation_ns"] / 1000 for r in joined]),
	}


def posted_responses(frames, phases, start, end, hz):
	"""从本次窗口消息投递到首次呈现，按方向与钩子分别对齐，不跨下一次同类输入追认。"""
	rows = [r for r in frames if start <= r["render_qpc"] < end]
	times = [r["render_qpc"] for r in rows]
	result = {}
	channels = [("direction", "AD"), ("hook", "K")]
	if rows and "hook_drawn" in rows[0]:
		channels.append(("hook_drawn", "K"))
	for name, keys in channels:
		posts = [p for p in phases if "post_qpc" in p and p["label"][0] in keys and start <= p["post_qpc"] < end]
		if not posts:
			continue
		events = []
		observed = 0
		short = {"paired": 0, "eligible": 0, "matched": 0, "render_before_release": 0, "present_before_release": 0}
		for i, post in enumerate(posts):
			t = post["post_qpc"]
			stop = posts[i + 1]["post_qpc"] if i + 1 < len(posts) else end
			key, action = post["label"].split()
			paired = action == "down" and i + 1 < len(posts) and posts[i + 1]["label"] == key + " up"
			# 两次投递开始的间隔短于一个 50 Hz 游戏时刻，窗口外的松键不补记。
			tap = paired and 0 < (stop - t) * 50 < hz
			short["paired"] += tap
			want = (1 if key != "A" else -1) if action == "down" else 0
			index = bisect.bisect_left(times, t)
			if not index or index == len(rows):
				continue
			def value(row):
				if not (row["focused"] and row["input"] and row["present_ok"] and row["dummy"] == 0 and row["local_id"] >= 0):
					return None
				if name == "direction":
					return row["direction"]
				if name == "hook_drawn":
					return row["hook_drawn"] if row.get("motion") else None
				if row.get("qpi_lead_ticks", -1) < 0:
					return None
				return int(row["hook_state"] > 0)
			previous = value(rows[index - 1])
			if previous is None or previous == want:
				continue
			observed += 1
			# 短按保留可能在松手后才看到按下状态。只在下一次同类操作前观察，
			# 不把这些晚出现的状态追记到原有按键响应事件或延时分布。
			observe_until = stop
			if tap:
				short["eligible"] += 1
				observe_until = posts[i + 2]["post_qpc"] if i + 2 < len(posts) else end
			for j in range(index, bisect.bisect_left(times, observe_until)):
				row = rows[j]
				seen = value(row)
				if seen is None or row["frame"] != rows[j - 1]["frame"] + 1 or row["local_id"] != rows[index - 1]["local_id"]:
					break
				if seen != want:
					continue
				if row["present_end_qpc"] < row["render_qpc"]:
					break
				if tap:
					short["matched"] += 1
					if row["render_qpc"] >= stop:
						break
					short["render_before_release"] += 1
					short["present_before_release"] += row["present_end_qpc"] < stop
				item = {"label": post["label"], "frame": int(row["frame"]), "at_s": (t - start) / hz,
				        "post_cost_ms": (post["posted_qpc"] - t) * 1000 / hz,
				        "to_render_ms": (row["render_qpc"] - t) * 1000 / hz,
				        "to_present_ms": (row["present_end_qpc"] - t) * 1000 / hz}
				if paired:
					item["hold_ms"] = (stop - t) * 1000 / hz
					item["present_before_release"] = row["present_end_qpc"] < stop
				if correlated_gpu(row, hz):
					item["to_gpu_end_ms"] = (row["gpu_end_qpc"] - t) * 1000 / hz
				if "display_qpc" in row:
					item["to_display_ms"] = (row["display_qpc"] - t) * 1000 / hz
				events.append(item)
				break
		result[name] = {"posted": len(posts), "transitions": observed, "events": events, "short_presses": short,
		                **{metric: pm.distribution([r[metric] for r in events if metric in r])
		                   for metric in ("post_cost_ms", "to_render_ms", "to_present_ms", "to_gpu_end_ms", "to_display_ms")}}
	return result


def loop_times(rows):
	"""只比较本次循环内的单调时钟。跳过中途打开探针和未走完全部阶段的帧。"""
	names = ("input", "before_pump", "network", "game_update", "snapshot_prediction", "after_prediction", "before_render")
	fields = ("input_end_ns", "pump_start_ns", "pump_end_ns", "game_update_end_ns", "prediction_end_ns", "update_end_ns")
	values = {name: [] for name in names}
	total = []
	slowest = None
	for row in rows:
		steps = [0, *(row.get(field, -1) for field in fields), row["render_real_ns"] - row["render_ns"]]
		if not row["motion"] or any(a > b for a, b in zip(steps, steps[1:])):
			continue
		total.append(steps[-1] / 1e6)
		for name, a, b in zip(names, steps, steps[1:]):
			values[name].append((b - a) / 1e6)
		if slowest is None or total[-1] > slowest["total_ms"]:
			slowest = {"frame": int(row["frame"]), "total_ms": total[-1],
			           "parts_ms": {k: v[-1] for k, v in values.items()}}
	return {"total_ms": pm.distribution(total), "incomplete": len(rows) - len(total), "slowest": slowest,
	        "parts_ms": {k: pm.distribution(v) for k, v in values.items()}}


def _motion_changed(prev, row):
	return any(row[k] != prev[k] for k in ("direction", "hook", "jump"))


def _delivery_counts(packets):
	confirmed = sum(r["received_ns"] >= 0 for r in packets)
	return {"sent": len(packets), "timing_replies": confirmed, "without_reply": len(packets) - confirmed,
	        "late_replies": sum(r["received_ns"] >= 0 and r["left_ms"] < 0 for r in packets)}


def _delivery_groups(packets, in_window):
	"""只用同一连接的发送顺序。跟进指变化后下一拍发送了相同动作，无法据此识别发送原因。"""
	groups = {name: [] for name in ("motion_change", "next_tick", "regular", "same_tick", "unknown")}
	prev = None
	prev_changed = False
	for i, row in enumerate(packets):
		tick = row["tick"]
		rewound = i > 0 and (tick < packets[i - 1]["tick"] or row["sent_ns"] < packets[i - 1]["sent_ns"])
		# 同一拍有多次提交时，反馈可能只指向最后一次。整拍单列，避免把前一次误计为变化未送达。
		if ((i and tick == packets[i - 1]["tick"]) or
		    (i + 1 < len(packets) and tick == packets[i + 1]["tick"])):
			kind = "same_tick"
		elif rewound or prev is None:
			kind = "unknown"
		elif _motion_changed(prev, row):
			kind = "motion_change"
		elif prev_changed and tick == prev["tick"] + 1:
			kind = "next_tick"
		else:
			kind = "regular"
		if in_window(row):
			groups[kind].append(row)
		prev_changed = kind == "motion_change"
		prev = None if rewound or kind == "same_tick" else row
	return {name: _delivery_counts(group) for name, group in groups.items()}


def delivery_stats(path, frames, start, end, hz):
	"""按实际发包时刻筛选。回报缺失可能来自乱序、丢包或采集截止，不能推定服务器未执行。"""
	if not frames or hz <= 0 or end <= start:
		raise ValueError("输入采集缺少有效时间范围")
	anchor = min(frames, key=lambda r: abs(r["render_qpc"] - start))
	# 用相对时间的整数交叉乘积处理半开区间，避免先把绝对纳秒数转成浮点数。
	lower = (start - anchor["render_qpc"]) * 1_000_000_000
	upper = (end - anchor["render_qpc"]) * 1_000_000_000

	def in_window(row):
		return lower <= (row["sent_ns"] - anchor["render_real_ns"]) * hz < upper

	slots = {0: [], 1: []}
	with Path(path).open(encoding="utf-8-sig", newline="") as stream:
		for raw in csv.DictReader(stream):
			row = {k: int(v) for k, v in raw.items()}
			slot = row["slot"]
			if slot not in slots or row["sent_ns"] < 0 or row["tick"] < 0:
				raise ValueError("输入采集包含无效连接或时间")
			if row["received_ns"] != -1 and row["received_ns"] < row["sent_ns"]:
				raise ValueError("服务器回报早于输入提交")
			slots[slot].append(row)
	result = {}
	for slot, packets in slots.items():
		active = [r for r in packets if in_window(r)]
		if not active:
			continue
		confirmed = [r for r in active if r["received_ns"] >= 0]
		edges = []
		for prev, row, after in zip(packets, packets[1:], packets[2:]):
			if in_window(row) and prev["tick"] < row["tick"] < after["tick"] and _motion_changed(prev, row):
				edges.append(after["tick"] - row["tick"])
		result[str(slot)] = {
			**_delivery_counts(active),
			"by_motion": _delivery_groups(packets, in_window),
			"left_ms": pm.distribution([r["left_ms"] for r in confirmed]),
			"margin_ms": pm.distribution([r["margin_ms"] for r in confirmed]),
			"round_trip_ms": pm.distribution([(r["received_ns"] - r["sent_ns"]) / 1e6 for r in confirmed]),
			"after_motion_change_ticks": dict(Counter(edges)),
		}
	return result


def _step_evidence(prev, row, prediction):
	"""列出突变时可以核对的证据。时间追赶和服务器修正可以同帧发生，不推断唯一原因。"""
	loop_ns = row["render_ns"] - prev["render_ns"]
	previous_work = prev["render_real_ns"] - prev["render_ns"]
	# render_ns 是循环起点，render_real_ns 是进入绘制的时刻。上一轮更新耗时长时，
	# 两次绘制的间隔会小于模拟所经历的时间。仅把实际积压并在本次追上的时间单列。
	current_work = row["render_real_ns"] - row["render_ns"]
	catchup = current_work >= 0 and previous_work - current_work >= 2_000_000
	error = prediction is not None and prediction["regular_distance"] > 0
	if catchup and error:
		kind = "both"
	elif catchup:
		kind = "clock_catchup"
	elif error:
		kind = "same_tick_error"
	else:
		kind = "unknown"
	return {"kind": kind, "frame": int(row["frame"]), "game_tick": row.get("game_tick"),
	        "prediction_frame": int(prediction["frame"]) if prediction is not None else None,
	        "regular_distance": prediction["regular_distance"] if prediction is not None else None,
	        "render_gap_ms": (row["render_real_ns"] - prev["render_real_ns"]) / 1e6,
	        "loop_gap_ms": loop_ns / 1e6, "previous_work_ms": previous_work / 1e6}


def prediction_continuity(rows):
	"""分别记录提前量中断和快速位移。快速位移可能来自传送或高速钩拉，不能直接判为错误。"""
	steps = []
	cameras = []
	pending = {}
	evidence = []
	counts = dict.fromkeys(("clock_catchup", "same_tick_error", "both", "unknown"), 0)
	drops = 0
	equal_tick_zero = 0
	equal_tick_frames = 0
	for row in rows:
		if row["qpi_lead_ticks"] >= 0 and "pred_tick" in row and row["pred_tick"] == row["game_tick"]:
			equal_tick_frames += 1
			equal_tick_zero += row["qpi_lead_ticks"] == 0
	for prev, row in zip(rows, rows[1:]):
		if (row["frame"] != prev["frame"] + 1 or row["local_id"] < 0 or not prev["focused"] or not row["focused"]
		    or prev["qpi_lead_ticks"] < 0 or row["qpi_lead_ticks"] < 0
		    or any(prev[k] != row[k] for k in ("state", "dummy", "local_id", "local_path"))):
			pending.clear()
			continue
		# 探针把权威误差回填到当初预测该拍的首帧。只查当前连续片段，不能拿刚到的
		# 快照去匹配另一位角色、另一条连接或这一帧刚算出的未来预测。
		prediction = None
		game = row.get("game_tick", -1)
		previous = prev.get("game_tick", -1)
		tick = prev.get("pred_tick", -1)
		if (not 0 <= previous <= game or tick < 0 or row.get("pred_tick", -1) < tick
		    or row["render_real_ns"] <= prev["render_real_ns"] or row["render_ns"] < prev["render_ns"]):
			pending.clear()
		else:
			if tick > previous and prev.get("regular_distance", -1) >= 0:
				pending[tick] = prev
			if game > previous:
				prediction = pending.get(game)
				pending = {t: r for t, r in pending.items() if t > game}
		drops += prev["qpi_lead_ticks"] > 0 and row["qpi_lead_ticks"] == 0
		if 0 < row["render_real_ns"] - prev["render_real_ns"] < 2_000_000:
			steps.append(math.hypot(row["local_x"] - prev["local_x"], row["local_y"] - prev["local_y"]))
			cameras.append(math.hypot(row["camera_x"] - prev["camera_x"], row["camera_y"] - prev["camera_y"]))
			if steps[-1] > 4:
				item = _step_evidence(prev, row, prediction)
				item.update(player_step=steps[-1], camera_step=cameras[-1])
				evidence.append(item)
				counts[item["kind"]] += 1
	return {"equal_tick_frames": equal_tick_frames, "zero_lead_at_equal_tick": equal_tick_zero,
	        "lead_dropouts": drops, "pairs_under_2ms": len(steps), "player_step": pm.distribution(steps),
	        "camera_step": pm.distribution(cameras), "player_steps_over_4": sum(x > 4 for x in steps),
	        "camera_steps_over_4": sum(x > 4 for x in cameras),
	        "player_steps_over_4_by_evidence": counts, "player_step_events": evidence}


def prediction(rows):
	"""逐帧统计实际取景提前量，每个预测端点只用服务器同一 tick 的回报核对一次。"""
	samples = [row for row in rows if row["qpi_lead_ticks"] >= 0]
	lead = [row["qpi_lead_ticks"] for row in samples]
	result = {"frames": len(samples), "lead_ticks": pm.distribution(lead),
	          "advanced_frames": sum(value > 0 for value in lead),
	          "hook_states": dict(Counter(int(row["hook_state"]) for row in samples))}
	result["continuity"] = prediction_continuity(rows)
	for endpoint in ("regular", "ahead", "last_ahead"):
		distance = f"{endpoint}_distance"
		if not rows or distance not in rows[0]:
			continue
		# -2 从未采到这个端点，-1 在窗口结束前未得到同 tick 确认，不能当作误差为零。
		confirmed = [row for row in samples if row[distance] >= 0]
		unconfirmed = sum(row[distance] == -1 for row in samples)
		check = result[endpoint] = {"recorded": len(confirmed) + unconfirmed, "confirmed": len(confirmed),
		                            "unconfirmed": unconfirmed, "distance": pm.distribution([row[distance] for row in confirmed])}
		for kind in ("hook", "freeze"):
			field = f"{endpoint}_{kind}_error"
			values = [row[field] for row in confirmed if row[field] >= 0]
			check[kind] = {"known": len(values), "mismatches": sum(value != 0 for value in values)}
		if endpoint == "last_ahead":
			for name, value in (("changed", 1), ("unchanged", 0)):
				group = [r for r in confirmed if r["preview_action_changed"] == value and r["ahead_distance"] >= 0]
				check[name] = {"pairs": len(group),
				               "first_distance": pm.distribution([r["ahead_distance"] for r in group]),
				               "last_distance": pm.distribution([r[distance] for r in group])}
	return result


def analyze(frames, events, start, end, hz, refresh, threshold=.2, target_speed=None, min_ms=40):
	if threshold <= 0 or min_ms < 0 or hz <= 0 or refresh <= 0 or start >= end:
		raise ValueError("采样窗口、刷新率或速度阈值无效")
	result = {"start_qpc": start, "end_qpc": end, "counter_hz": hz, "refresh_hz": refresh,
	          "velocity_delta": threshold, "target_speed": target_speed, "min_segment_ms": min_ms}
	for label, lower, upper in (("warmup", 0, start), ("steady", start, end)):
		rows = [r for r in frames if lower <= r["render_qpc"] < upper]
		pm_rows = [r for r in events if lower <= int(r["TimeInQPC"]) < upper]
		phase = result[label] = {}
		if pm_rows:
			phase["presentmon"] = pm.summarize(pm_rows, start, hz, refresh, label == "warmup")
		if not rows:
			continue
		phase["frames"] = len(rows)
		if "update_end_ns" in rows[0] and any(r["motion"] for r in rows):
			phase["loop"] = loop_times(rows)
		if any(r.get("gpu_requested") for r in rows):
			phase["gpu"] = gpu_timings(rows, hz)
		phase["states"] = dict(Counter(int(row["state"]) for row in rows))
		phase["backend_presents"] = backend_presents(frames, lower, upper, hz)
		phase["present_failures"] = sum(not row["present_ok"] for row in rows)
		phase["render_span_s"] = (rows[-1]["render_qpc"] - rows[0]["render_qpc"]) / hz
		if "game_tick" in rows[0]:
			phase["game_ticks"] = [int(rows[0]["game_tick"]), int(rows[-1]["game_tick"])]
		phase["unfocused"] = sum(not r["focused"] for r in rows)
		phase["render"] = pm.intervals(
			((row["render_qpc"] - start) / hz, (row["render_ns"] - prev["render_ns"]) / 1e6
			 if row["frame"] == prev["frame"] + 1 else None) for prev, row in zip(rows, rows[1:]))
		if label == "warmup":
			continue
		if "qpi_lead_ticks" in rows[0]:
			phase["prediction"] = prediction(rows)
		matching = phase["matching"] = match_displays(rows, pm_rows)
		# 驱动可异步提交，少量时间重叠可能纯属巧合。按两端较大样本数保守检查覆盖率。
		matching["present_coverage"] = matching["matched_presents"] / max(len(rows), len(pm_rows))
		matching["join_accepted"] = matching["present_coverage"] >= .99
		if not matching["join_accepted"]:
			for row in rows:
				row.pop("display_index", None)
				row.pop("display_qpc", None)
		for role in ("local", "other"):
			phase[role] = motion(rows, role, threshold, target_speed, min_ms)
		for field in ("key_ns", "mouse_read_ns"):
			latencies = []
			for r in rows:
				if not (r["focused"] and r["input"] and r["present_ok"] and 0 < r[field] <= r["present_ns"]):
					continue
				item = {"frame": int(r["frame"]), "at_s": (r["render_qpc"] - start) / hz,
				        "to_present_ms": (r["present_ns"] - r[field]) / 1e6}
				if correlated_gpu(r, hz):
					item["to_gpu_end_ms"] = (r["gpu_end_qpc"] - r["render_qpc"]) * 1000 / hz + (r["render_real_ns"] - r[field]) / 1e6
				if "display_qpc" in r:
					item["to_display_ms"] = (r["display_qpc"] - r["render_qpc"]) * 1000 / hz + (r["render_real_ns"] - r[field]) / 1e6
				latencies.append(item)
			phase[field] = {"events": latencies, "to_present_ms": pm.distribution([v["to_present_ms"] for v in latencies]),
			                "to_gpu_end_ms": pm.distribution([v["to_gpu_end_ms"] for v in latencies if "to_gpu_end_ms" in v]),
			                "to_display_ms": pm.distribution([v["to_display_ms"] for v in latencies if "to_display_ms" in v])}
	return result


def main():
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("frames", type=Path)
	parser.add_argument("--presentmon", type=Path)
	parser.add_argument("--pid", type=int)
	parser.add_argument("--refresh-hz", type=float, required=True)
	parser.add_argument("--warmup", type=float, default=0, help="从首个保留帧起排除的秒数")
	parser.add_argument("--start-qpc", type=int)
	parser.add_argument("--end-qpc", type=int)
	parser.add_argument("--velocity-delta", type=float, default=.2)
	parser.add_argument("--target-speed", type=float)
	parser.add_argument("--min-segment-ms", type=float, default=40)
	parser.add_argument("--output", type=Path)
	args = parser.parse_args()
	rows = read_frames(args.frames)
	hz = rows[0]["counter_hz"]
	events, chains = pm.read_csv(args.presentmon, args.pid) if args.presentmon else ([], {})
	start = args.start_qpc or rows[0]["render_qpc"] + args.warmup * hz
	end = args.end_qpc or rows[-1]["render_qpc"] + 1
	report = analyze(rows, events, start, end, hz, args.refresh_hz, args.velocity_delta, args.target_speed, args.min_segment_ms)
	report["swapchains"] = chains
	report["overwritten"] = int(rows[0]["frame"] - 1)
	text = json.dumps(report, indent=2, allow_nan=False)
	if args.output:
		args.output.write_text(text, encoding="utf-8")
	else:
		print(text)


if __name__ == "__main__":
	main()
