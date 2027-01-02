"""隔离回环服的输入、PreInput 和画面时间对齐。只在离线分析中读取另一端的真实输入。"""
from __future__ import annotations

import bisect
import math
import statistics
from dataclasses import dataclass


@dataclass(frozen=True, slots=True)
class PairError:
	same_time: tuple[float, ...]
	own_time: tuple[float, float]
	server_velocity: tuple[float, float]

	def change(self, before):
		# 两个模长可能互相抵消。始终先做向量差，再分别记录总跳变和各自采样时刻上的预测纠偏。
		return math.dist(self.same_time[:2], before.same_time[:2]), math.dist(self.own_time, before.own_time)

	def response(self, before):
		# 沿服务器实际的相对速度变化方向投影。近乎匀速的帧无法可靠区分加速和舍入误差。
		dx, dy = (x - y for x, y in zip(self.server_velocity, before.server_velocity, strict=True))
		denominator = dx * dx + dy * dy
		if denominator < .25 ** 2:
			return None
		ex, ey = (x - y for x, y in zip(self.same_time[2:], before.same_time[2:], strict=True))
		return 1 + (ex * dx + ey * dy) / denominator


def compare_pair(body, peer, local, other, target):
	"""local 和 target 按主控实际显示时间取样，other 按对方实际显示时间取样。"""
	same = tuple((b - a) - (d - c) for a, b, c, d in zip(body, peer, local, target, strict=True))
	own = (same[0] + target[0] - other[0], same[1] + target[1] - other[1])
	velocity = (target[2] - local[2], target[3] - local[3])
	return PairError(same, own, velocity)


@dataclass(frozen=True, slots=True)
class FrameSample:
	row: dict
	phase_difference: float
	pull_velocity_error: tuple[float, ...] | None
	tick: float
	pair: PairError | None
	hooked: tuple[bool, bool]
	both_known: bool
	regular_tick: float
	speed: float | None


def local_sample_tick(row):
	# 旧构建在额外时间映射之前只记录名义提前量，负的冻结偏移无法从这些旧样本推算。
	phase = row["local_phase"] if "local_phase" in row else row["pred_intra"] + row["qpi_lead_ticks"]
	return int(row["pred_tick"]) - 1 + phase


def in_sample_window(row, start, end):
	# 一拍表示截至该物理端点的区间。按预测拍截断会漏掉仍在回看冻结历史的画面。
	return start <= math.ceil(local_sample_tick(row)) <= end


def sample(physics, slot, tick):
	base = math.floor(tick)
	a, b = physics.get((base, slot)), physics.get((base + 1, slot))
	if not a or not b:
		return None
	return tuple((a[k] + (b[k] - a[k]) * (tick - base)) / (256 if k.startswith("v") else 1)
	             for k in ("x", "y", "vx", "vy"))


def sample_ticks(row):
	origin = int(row["pred_tick"]) - 1
	regular = origin + row["pred_intra"]
	if row.get("other_path") == 1:
		# 仅交互时预测会在接触前显示快照。快照可能隔好几拍，-1 同时也是合法的冻结预测偏移。
		if "prev_game_tick" not in row:
			raise ValueError("缺少快照插值的起始拍")
		start = row["prev_game_tick"]
		other = start + (row["game_tick"] - start) * row["intra"]
	else:
		other = origin + row["other_phase"]
	return regular, local_sample_tick(row), other


def closing_progress(physics, before: FrameSample, after: FrameSample):
	"""按相邻画面的实际提交间隔，核对持续牵引时两人之间缩短的距离。"""
	if before.pull_velocity_error is None or after.pull_velocity_error is None:
		return
	if after.row["frame"] != before.row["frame"] + 1 or not 0 < after.tick - before.tick <= 1:
		return
	if any(abs(item.phase_difference) > 1e-5 or item.row.get("other_filter") for item in (before, after)):
		return
	elapsed = (after.row["present_ns"] - before.row["present_ns"]) / 20_000_000
	if not .05 <= elapsed <= 1:
		return

	start, end = before.tick, before.tick + elapsed
	# 必须由同一方持续挂人，避免将换手或者松钩后的惯性算成牵引。
	ticks = range(math.ceil(start), math.ceil(max(end, after.tick)) + 1)
	if not any(all(physics.get((t, i), {}).get("hooked_slot") == 1 - i for t in ticks) for i in (0, 1)):
		return
	poses = [sample(physics, i, t) for t in (start, end) for i in (0, 1)]
	if not all(poses):
		return
	a, b, c, d = poses
	expected = math.dist(a[:2], b[:2]) - math.dist(c[:2], d[:2])

	def separation(row):
		return math.hypot(row["other_x"] - row["local_x"], row["other_y"] - row["local_y"])

	shown = separation(before.row) - separation(after.row)
	yield "pull_present_error", abs(shown - expected)
	# 两人近乎并行或只移动了坐标舍入量时，比值对轻微的帧间隔变化过于敏感。
	if before.both_known and after.both_known and expected >= max(.25, 2 * elapsed):
		yield "pull_known_closing_ratio", shown / expected


def filter_metrics(row, physics, slot, reference):
	"""速度和钩态使用姿势时刻。坐标可以分别回看历史，方向滤波没有唯一的物理时刻。"""
	mode = row.get("other_filter", 0)
	if not mode:
		return
	raw = row["other_unfiltered_x"], row["other_unfiltered_y"]
	shown = row["other_x"], row["other_y"]
	yield "filter_shift", math.dist(raw, shown)
	yield "filter_before_error", math.dist(raw, reference[:2])
	yield "filter_after_error", math.dist(shown, reference[:2])
	if mode == 1:
		x, y = row["other_phase_x"], row["other_phase_y"]
		yield "filter_axis_distance", abs(x - y)
		yield "filter_history_lag", row["other_phase"] - min(x, y)
		start = int(row["pred_tick"]) - 1
		a, b = sample(physics, slot, start + x), sample(physics, slot, start + y)
		if a and b:
			yield "filter_history_error", math.dist(shown, (a[0], b[1]))


def source_change(before, row):
	# 预测与快照使用不同的时间原点。静止角色也可能倒退数拍，要将时钟和实际位移分开记录。
	if row["other_path"] == before["other_path"]:
		return
	displacement = (row["other_" + axis] - before["other_" + axis] for axis in ("x", "y"))
	yield "to_snapshot_step" if row["other_path"] == 1 else "to_prediction_step", math.hypot(*displacement)
	step = sample_ticks(row)[2] - sample_ticks(before)[2]
	if abs(step) > .0001:
		yield "source_rewind" if step < 0 else "source_advance", abs(step)


def clock_steps(before, row, regular, shown):
	# 两条时钟可能一起跳。除了相对常规预测的速率，分别对照帧起点和图形后端实际提交的间隔。
	frame = (row["render_ns"] - before["render_ns"]) / 1e6
	present = (row["present_ns"] - before["present_ns"]) / 1e6
	yield "frame_ms", (row["render_real_ns"] - before["render_real_ns"]) / 1e6
	yield "regular_step_error_ms", abs(regular * 20 - frame)
	yield "sample_step_error_ms", abs(shown * 20 - frame)
	yield "present_step_error_ms", abs(shown * 20 - present)


def geometry(row, paired):
	"""只比较同一画面内实际进入绘制的绳端和目标，完全不依赖服务器预期状态。"""
	def distance(a, b):
		return math.hypot(*(row[a + k] - row[b + k] for k in ("x", "y")))

	yield "camera_error", distance("camera_", "local_")
	if "local_hook_owner" not in row:
		return
	for side, target in (("local_", "other_"), ("other_", "local_")):
		if side == "other_" and not paired:
			continue
		if row[side + "hook_owner"] != row[side + "id"]:
			continue
		yield "rope_error", distance(side + "rope_", side)
		if paired and row[side + "hooked"] == row[target + "id"]:
			yield "tip_error", distance(side + "tip_", target)


def collision_ticks(physics, start, end):
	"""平地无钩对撞。前一拍进入推挤范围，双方仍迎面运动，下一拍分离方向的相对速度确实上升。"""
	impulses = set()
	for t in range(start + 1, end + 1):
		a, b = physics[t - 1, 0], physics[t - 1, 1]
		c, d = physics[t, 0], physics[t, 1]
		gap = b["x"] - a["x"]
		if 0 < gap < 35 and a["y"] == b["y"] and a["vx"] > 0 > b["vx"]:
			if d["vx"] - c["vx"] > b["vx"] - a["vx"] and not any(r["hooked_slot"] >= 0 or r["hit"] for r in (a, b, c, d)):
				impulses.add(t)
	return impulses


def sustained_pulls(physics, start, end, packets):
	"""按实际挂人区间归组，统计双方在绳上改变方向的次数和重新挂住前的空档。"""
	edges = []
	for player in packets:
		direction = 0
		times = []
		for t, d, _, _ in player["applied"]:
			if d != direction:
				times.append(t)
				direction = d
		edges.append(times)
	holds = []
	grab = None
	for t in range(start, end + 1):
		if physics[t, 0]["hooked_slot"] == 1:
			if grab is None:
				grab = t
		elif grab is not None:
			holds.append({"grab": grab, "release": t, "length": t - grab,
			              "gap": grab - holds[-1]["release"] if holds else None,
			              "turns": [sum(grab <= k < t for k in times) for times in edges]})
			grab = None
	return holds


def pull_trials(physics, holds):
	"""将每次独立出钩与此前同位置、同速度的空等区间对照，水平方向朝对方为正。"""
	trials = []
	for hold in holds:
		grab, release = hold["grab"], hold["release"]
		length = release - grab
		start = grab - 2 * length
		def pair(t):
			return physics[t, 0], physics[t, 1]
		def separation(t):
			left, right = pair(t)
			return right["x"] - left["x"]
		def closing(t):
			left, right = pair(t)
			return (left["vx"] - right["vx"]) / 256
		setup = pair(grab - 1)
		if any(r["vx"] for r in setup) or any(hold["turns"]):
			raise AssertionError("牵引开始前仍在横移或牵引中改向")
		for t in range(start - 1, start + length):
			for r, expected in zip(pair(t), setup, strict=True):
				if r["hooked_slot"] >= 0 or any(r[k] != expected[k] for k in ("x", "y", "vx", "vy", "frozen")):
					raise AssertionError("空等区间和牵引前的角色状态不同")
		speeds = [closing(grab + i) - closing(start + i) for i in range(length)]
		distance = separation(start + length - 1) - separation(release - 1)
		if max(speeds) <= 0 or distance <= 0 or min(separation(t) for t in range(grab, release)) <= 40:
			raise AssertionError("缺少独立牵引或已经发生近身碰撞")
		trials.append({"control": start, "grab": grab, "release": release, "distance_start": separation(grab - 1),
		               "distance": distance, "closing": speeds})
	return trials


def physical_path(physics, count, start, end):
	"""按相同起点逐拍比较两次独立运行，不纳入各自的墙钟与出生耗时。"""
	fields = ("x", "y", "vx", "vy", "hook_state", "hooked_slot", "hit", "frozen")
	return [tuple(int(physics[t, slot][k]) for k in fields)
	        for t in range(start, end + 1) for slot in range(count)]


class Timeline:
	def __init__(self, samples, slot, peer, hits):
		self.slot = slot
		# 单调钟由同一台机器上的三个 Windows 进程共享。引擎内的相对时间各自从进程首次读钟起算。
		self.origin = statistics.median(s["at_ns"] - s["local_ns"] for s in samples)
		self.local = [s for s in samples if not s["remote"] and s["owner"] == slot]
		self.scheduled_at = {s["tick"]: s["local_ns"] for s in self.local if s["tick"] >= 0}
		self.sampled_at = self.scheduled_at.copy()
		self.received = [s for s in samples if s["remote"] and s["owner"] == 1 - slot]
		self.remote = {int(s["tick"]): s for s in self.received if s.get("preinput", 1)}
		self.edges = {}
		self.mismatches = {}
		if peer:
			for t, direction, hook, jump in peer["applied"]:
				s = self.remote.get(t)
				matches = s and (s["direction"], s["hook"], s["jump"]) == (direction, hook, jump)
				self.edges[t] = s["local_ns"] if matches else float("inf")
			# 服务器会在入队时广播 PreInput。同拍旧包抢占调度槽时，收到的预告动作可能提前一拍。
			ticks = [edge[0] for edge in peer["applied"]]
			for t, s in self.remote.items():
				pos = bisect.bisect_right(ticks, t) - 1
				expected = tuple(peer["applied"][pos][1:]) if pos >= 0 else (0, 0, 0)
				if (s["direction"], s["hook"], s["jump"]) != expected:
					self.mismatches[t] = s["local_ns"]
			for t, owner in hits:
				if owner == 1 - slot:
					s = self.remote.get(t)
					at = s["local_ns"] if s and int(s["fire"]) & 1 else float("inf")
					self.edges[t] = max(self.edges.get(t, 0), at)
		self.ticks = sorted(self.edges)
		self.frames = []

	def waiting(self, snapshot, tick, frame_ns):
		# 提前收到错误预告之后、快照纠正之前，也不能把当前帧视为已经知道两端的实际输入。
		if self.mismatches and any(snapshot < t <= tick and at <= frame_ns for t, at in self.mismatches.items()):
			return True
		# 已进入快照的动作无需再等预输入。只有物理模拟走过输入生效拍后才需要该消息。
		start = bisect.bisect_right(self.ticks, snapshot)
		for i in range(start, len(self.ticks)):
			t = self.ticks[i]
			if t > tick:
				break
			if self.edges[t] > frame_ns:
				return True
		return False

	def sampled(self, tick, frame_ns):
		# 按键只在控制器真正执行后才属于可用信息。低刷新率下，上一帧可能已经预演到这次按键的目标拍。
		return self.sampled_at.get(tick, -1) <= frame_ns

	def jump_revisions(self, applied):
		# 早到时可能从未显示命中。没有相邻提交帧时也不能证明这次重演改变了哪一帧。
		changes = []
		held = False
		for tick, direction, hook, jump in applied:
			pressed = jump and not held
			held = bool(jump)
			if not pressed:
				continue
			signal = self.remote.get(tick)
			if not signal or (signal["direction"], signal["hook"], signal["jump"]) != (direction, hook, jump):
				continue
			i = bisect.bisect_left(self.frames, signal["local_ns"], key=lambda r: r["render_real_ns"])
			if not 0 < i < len(self.frames):
				continue
			before, after = self.frames[i - 1:i + 1]
			if after["frame"] != before["frame"] + 1:
				continue
			_, previous, peer = sample_ticks(before)
			_, current, other = sample_ticks(after)
			changes.append({
				"jump": tick, "same_tick": before["pred_tick"] == after["pred_tick"],
				"cancelled": before["local_hooked"] == 1 - self.slot and after["local_hooked"] < 0,
				"local_step": current - previous, "peer_step": other - peer,
				"visual_step": math.hypot(*(after["other_" + k] - before["other_" + k] for k in ("x", "y"))),
			})
		return changes

	def unmatched_ticks(self):
		return sorted(t for t, when in self.sampled_at.items() if not math.isfinite(when))

	def commands(self):
		return [[int(s[k]) for k in ("tick", "x", "y", "direction", "hook", "jump", "fire")]
		        for s in self.local if s["tick"] >= 0]

	def planned(self):
		motion, swings = [], []
		last, fire = (0, 0, 0), False
		for s in self.local:
			if s["tick"] < 0:
				continue
			keys = tuple(int(s[k]) for k in ("direction", "hook", "jump"))
			if keys != last:
				motion.append((int(s["tick"]), *keys))
				last = keys
			if s["fire"] and not fire:
				swings.append(int(s["tick"]))
			fire = bool(s["fire"])
		return motion, swings

	def _stroke_transitions(self, key, display):
		# 画面本来就在所需状态时不记成零延迟。松开后才出现在屏幕上的旧动作也不能配给下一次按下。
		edges = []
		previous = 0
		for event in self.local:
			if event[key] != previous:
				previous = event[key]
				edges.append((event["local_ns"], previous))
		frame = 1
		for i, (when, value) in enumerate(edges):
			until = edges[i + 1][0] if i + 1 < len(edges) else float("inf")
			while frame < len(self.frames) and self.frames[frame]["render_real_ns"] < until:
				before, current = self.frames[frame - 1], self.frames[frame]
				frame += 1
				if current["render_real_ns"] >= when and before[display] != value and current[display] == value:
					yield value, when, before, current
					break

	def _stroke_latencies(self, key, display):
		latencies = {key + "_on_ms": [], key + "_off_ms": []}
		for value, when, _, shown in self._stroke_transitions(key, display):
			latencies[key + ("_on_ms" if value else "_off_ms")].append((shown["present_ns"] - when) / 1e6)
		return latencies

	def resume(self, physics, release):
		# 解冻后第一次接管的按键提交和位移分别计量，不能用锤击本身引起的位移代替。
		for value, when, before, current in self._stroke_transitions("direction", "direction"):
			if value and not current["local_frozen"]:
				delta = [current[k] - before[k] for k in ("local_x", "local_y")]
				regular, start, _ = sample_ticks(before)
				now, end, _ = sample_ticks(current)
				# 先按上一帧的偏移量走过本帧，再只改变偏移量。剩余矢量是两帧相对服务器的误差变化。
				first = sample(physics, self.slot, start)
				fixed = sample(physics, self.slot, start + now - regular)
				last = sample(physics, self.slot, end)
				if not first or not fixed or not last:
					raise ValueError("起步帧缺少对照物理端点")
				residual = [diff - (last[i] - first[i]) for i, diff in enumerate(delta)]
				# 服务器在计划中已经松钩，起步时客户端仍可能只见过牵引。只把匹配的预输入算作松钩证据。
				packet = self.edges.get(release, math.inf)
				return {
					"step": round(math.hypot(*delta), 4),
					"direction_ms": round((current["present_ns"] - when) / 1e6, 4),
					"advance": round(end - start, 4),
					"motion_step": round(math.dist(fixed[:2], first[:2]), 4),
					"clock_step": round(math.dist(last[:2], fixed[:2]), 4),
					"correction_step": round(math.hypot(*residual), 4),
					"skipped_release": math.ceil(start) < release < math.ceil(end),
					"attached": current["other_hooked"] == self.slot,
					"release_known": current["game_tick"] >= release or packet <= current["render_real_ns"],
					"preinput_after_key_ms": round((packet - when) / 1e6, 4) if math.isfinite(packet) else None,
				}
		return None

	def rehooks(self, physics, *, reverse=True):
		# 单人要反向挂墙，双人继续挂同一人。在空档前后都要看到绳子，提前自动脱钩不能算成功。
		edges = []
		for e in self.local:
			if e["tick"] >= 0 and e["hook"] != (edges[-1]["hook"] if edges else 0):
				edges.append(e)
		times = [row["render_real_ns"] for row in self.frames]
		gaps = []
		for index in range(1, len(edges) - 1):
			before, off, on = edges[index - 1:index + 2]
			t = int(off["tick"])
			if off["hook"] or on["tick"] != t + 1 or (reverse and before["x"] * on["x"] >= 0):
				continue
			states = [physics[k, self.slot]["hook_state"] for k in (t - 1, t, t + 1)]
			server = states[0] in (4, 5) and states[1] == 0 and states[2] in (4, 5)
			# 低帧率时，按键到来前画面可能已用旧方向预演这拍。把可观测性和真正画过的状态分开。
			end = edges[index + 2]["local_ns"] if index + 2 < len(edges) else math.inf
			bounds = (before["local_ns"], off["local_ns"], on["local_ns"], end)
			windows = [self.frames[bisect.bisect_left(times, lo):bisect.bisect_left(times, hi)] for lo, hi in zip(bounds[:-1], bounds[1:], strict=True)]
			exact = [[r for r in window if math.ceil(local_sample_tick(r)) == tick]
			         for window, tick in zip(windows, (t - 1, t, t + 1), strict=True)]

			def drew_all(parts):
				return all(any(bool(r["hook_drawn"]) == expected for r in part)
				           for part, expected in zip(parts, (True, False, True), strict=True))

			gaps.append({"release": t, "server": server, "frames": len(exact[1]), "shown": drew_all(exact),
			             "available": all(exact), "between": len(windows[1]), "visible": drew_all(windows)})
		return gaps

	def remote_breaks(self, actions):
		# 对方的两次消息可能同帧到达，快照也可能一次跨过空档。将收到的顺序和实际绘制分开记。
		runs = []
		for t, _, hook, _ in actions:
			if hook != (runs[-1][1] if runs else 0):
				runs.append((t, hook))
		out = []
		for (release, off), (again, _) in zip(runs, runs[1:]):
			if off or again - release > 8:
				continue
			stop = self.remote.get(release)
			start = self.remote.get(again)
			interval = None
			if stop and not stop["hook"] and start and start["hook"]:
				interval = (start["local_ns"] - stop["local_ns"]) / 1e6
			had_rope = shown = False
			free = None
			for r in self.frames:
				t = sample_ticks(r)[2]
				if not release - 2 <= t <= again + 12:
					continue
				if r["other_hook_owner"] == 1 - self.slot and r["other_hooked"] == self.slot:
					if free is not None:
						shown = True
						break
					had_rope = True
				elif had_rope and r["other_hook_owner"] < 0 and t > release - 1 and free is None:
					free = t
			out.append({"release": release, "gap": again - release, "preinput_gap_ms": interval,
			            "free_sample": free, "shown": shown})
		return out

	def hook_latencies(self):
		return self._stroke_latencies("hook", "hook_drawn")

	def direction_latencies(self):
		return self._stroke_latencies("direction", "direction")

	def delivery(self, packets, applied, hits, physics, selected=None):
		# 一拍有多个包或客户端和服务器动作不符时，不猜测哪一次发包生效。
		server = {t: (d, h, j) for t, d, h, j in applied}
		swings = {t for t, owner in hits if owner == self.slot}
		# 墙钟操作的目标拍要由发包与实际生效记录共同确定。匹配失败不能被当成已经按下。
		self.sampled_at = dict.fromkeys(server.keys() | swings, math.inf)
		self.sampled_at.update(self.scheduled_at)
		group = {}
		for packet in packets:
			if packet["slot"] == 0:
				group.setdefault(packet["tick"], []).append(packet)
		result = {"sample_to_send_ms": [], "sample_to_server_ms": [], "send_to_server_ms": [], "slack_ms": [], "margin_ms": []}
		result.update(send_to_queue_ms=[], queue_to_dispatch_ms=[], dispatch_to_physics_ms=[])
		edges = [p for t, sent in group.items() if t in server or t in swings for p in sent]
		for i, event in enumerate(self.local):
			t = event["tick"]
			if t < 0:
				# 按墙钟发出的操作没有预定拍。只认下一次按键之前实际发出、且在服务端发生变化的唯一一包。
				until = self.local[i + 1]["local_ns"] if i + 1 < len(self.local) else math.inf
				matches = [p for p in edges if event["local_ns"] <= p["sent_ns"] < until]
				if len(matches) != 1:
					continue
				t = matches[0]["tick"]
			if len(group.get(t, ())) != 1:
				continue
			packet, = group[t]
			keys = tuple(event[k] for k in ("direction", "hook", "jump"))
			if keys != tuple(packet[k] for k in ("direction", "hook", "jump")) or bool(event["fire"]) != bool(int(packet["fire"]) & 1):
				continue
			if t not in server and t not in swings:
				continue
			if (t in server and keys != server[t]) or (t in swings and not event["fire"]):
				continue
			if selected is not None and t not in selected:
				continue
			if event["tick"] < 0:
				self.sampled_at[t] = event["local_ns"]
			instant = physics[t, self.slot]["at_ns"]
			submit = packet["sent_ns"] + self.origin
			result["sample_to_send_ms"].append((submit - event["at_ns"]) / 1e6)
			result["sample_to_server_ms"].append((instant - event["at_ns"]) / 1e6)
			result["send_to_server_ms"].append((instant - submit) / 1e6)
			if selected is not None:
				queued, dispatched = selected[t]
				if queued is not None:
					result["send_to_queue_ms"].append((queued - submit) / 1e6)
					result["queue_to_dispatch_ms"].append((dispatched - queued) / 1e6)
					result["dispatch_to_physics_ms"].append((instant - dispatched) / 1e6)
			if packet["received_ns"] >= 0:
				result["slack_ms"].append(packet["left_ms"])
				result["margin_ms"].append(packet["margin_ms"])
		return result

	def recovery(self, release):
		# 空手等队友救援时可能整段使用历史端点。单独等待正偏移和下一拍服务器确认，
		# 不把松钩后大量静止帧混入牵引误差、速度和原始轨迹摘要。
		after = [r for r in self.frames if r["pred_tick"] >= release and not r["local_frozen"]]
		confirmed = [r for r in after if r["qpi_lead_ticks"] > 0 and r["last_ahead_distance"] >= 0]
		ticks = [sample_ticks(r)[1] for r in after]
		return {
			"frames": len(after),
			"max_lead": max((r["qpi_lead_ticks"] for r in after), default=0),
			"confirmed": len(confirmed),
			"first_confirmed": int(confirmed[0]["pred_tick"] - release) if confirmed else None,
			"backwards": sum(b < a - .0001 for a, b in zip(ticks, ticks[1:])),
		}

	def rescue(self, physics, grab, hit, sent, release):
		# 相对服务器物理拍的负值表示画面提前。关注的是首次提交的目标与冻解状态，不能把输入回报当命中。
		key = "other_frozen" if self.slot == 0 else "local_frozen"
		hooked = "local_hooked" if self.slot == 0 else "other_hooked"
		result = {}
		grab_index = 0
		wake_index = -1
		for name, tick, edge, field, expected in (
			("grab", grab, sent, hooked, 1),
			("wake", hit, hit, key, 0),
			("release", release, release, hooked, -1),
		):
			# 上一帧必须存在且状态有变化。开头已经解冻、重复状态或中途漏掉的动作均不能作首次命中的依据。
			index = next((i for i in range(grab_index + 1, len(self.frames))
			              if self.frames[i - 1][field] != expected and self.frames[i][field] == expected), None)
			if index is None:
				break
			shown = self.frames[index]["present_ns"] + self.origin
			# 挂钩和松钩看出钩者的实际端点，解冻看受助者。两人可能处在不同区间。
			_, local, remote = sample_ticks(self.frames[index])
			at = local if (name == "wake") == (self.slot == 1) else remote
			result[name + "_phase"] = round(at - tick, 4)
			pos = "other_" if self.slot == 0 else "local_"
			dx, dy = (self.frames[index][pos + k] - self.frames[index - 1][pos + k] for k in ("x", "y"))
			result[name + "_step"] = round((dx * dx + dy * dy) ** .5, 4)
			result[name + "_vs_server_ms"] = round((shown - physics[tick, 0]["at_ns"]) / 1e6, 4)
			if self.slot == 1 and edge in self.remote:
				result[name + "_vs_preinput_ms"] = round((shown - self.remote[edge]["at_ns"]) / 1e6, 4)
			if name == "grab":
				grab_index = index
			elif name == "wake":
				wake_index = index
				result["refreeze_frames"] = sum(bool(f[key]) for f in self.frames[index + 1:])
				# 单次锤醒时，观察实际给挥锤姿势的进度。攻击拍可能仍是旧快照，隐藏武器也不能算已呈现。
				phase = "local_hammer_phase" if self.slot == 0 else "other_hammer_phase"
				drops = [b["present_ns"] for a, b in zip(self.frames[grab_index:], self.frames[grab_index + 1:])
				         if 0 <= b.get(phase, -1) < a.get(phase, -1) - .0001]
				if drops:
					result["swing_vs_wake_ms"] = round((drops[0] - self.frames[index]["present_ns"]) / 1e6, 4)
					result["swing_rewinds"] = len(drops) - 1
			elif name == "release":
				# 接近自动脱钩时，收不到 PreInput 的一端可能先看到超时，再从快照看见解冻。
				result["release_before_wake"] = index < wake_index
				result["reattach_frames"] = sum(f[hooked] == 1 for f in self.frames[index + 1:])
		return result
