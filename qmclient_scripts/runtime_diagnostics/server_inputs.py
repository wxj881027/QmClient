"""把本轮回环服的入队、实际分发和角色输入按槽位与游戏时刻对齐。"""

from __future__ import annotations

import csv
from collections import Counter, defaultdict
from pathlib import Path

ENV_KEY = "QMCLIENT_TEST_SERVER_INPUT_ROOT"
FILENAME = "qm_server_inputs.csv"
_FIELDS = "event,slot,tick,index,requested,scheduled,direction,hook,jump".split(",")


def launch(env, commands, work):
	"""只把采集目录交给这一次服务端子进程，不影响同一测试环境中的客户端。"""
	work = Path(work).resolve()
	path = work / FILENAME
	if path.exists() or path.is_symlink():
		raise ValueError("本轮目录已有服务端输入记录，请使用新目录")
	options = env.runner.extra_env_vars
	if ENV_KEY in options:
		raise ValueError("本轮服务端采集目录不能继承自另一轮")
	options[ENV_KEY] = work.as_posix()
	try:
		server = env.server([*commands, "bindaddr 127.0.0.1", "sv_ipv4only 1"])
	finally:
		del options[ENV_KEY]
	server.wait_for_startup(timeout=30)
	server.wait_for_log_exact("qm/server-inputs: enabled", timeout=5)
	return server


class _Connection:
	def __init__(self):
		self.ring = {}
		self.requested = defaultdict(list)
		self.waiting = defaultdict(list)
		self.dispatched = None
		self.last_tick = -1
		self.character_tick = -1
		self.motion = (0, 0, 0)
		self.motion_edges = []
		self.reused = 0
		self.conflicts = []

	def queue(self, line, tick, index, requested, scheduled, motion, at_ns):
		if index < 0 or scheduled <= tick or scheduled < requested or requested < 0:
			raise ValueError(f"第 {line} 行输入排期无效")
		old = self.ring.get(index)
		if old and old["status"] == "pending":
			old.update(status="overwritten", overwritten_by=line)
		item = {"line": line, "index": index, "arrival_tick": tick, "requested": requested,
		        "scheduled": scheduled, "motion": motion, "status": "pending"}
		item["queued_ns"] = at_ns
		self.ring[index] = item
		self.requested[requested].append(item)
		self.waiting[scheduled].append(item)

	def dispatch(self, line, tick, index, motion, at_ns):
		if tick <= self.last_tick or index < -1:
			raise ValueError(f"第 {line} 行分发时刻倒退或槽位无效")
		self.last_tick = tick
		self.dispatched = self.ring.get(index)
		candidates = [item for item in self.waiting.pop(tick, []) if item["status"] == "pending"]
		if index == -1 and not candidates:
			return
		# 同拍多个输入可能动作完全相同。只能对照实际读取的环形槽，不能猜最早或最后到达者。
		chosen = self.dispatched
		if chosen is None or chosen not in candidates or chosen["motion"] != motion:
			raise ValueError(f"第 {line} 行无法对应实际分发的输入")
		for item in candidates:
			if item is chosen:
				item.update(status="dispatched", dispatch_tick=tick, dispatched_ns=at_ns)
			else:
				item["status"] = "not_selected"
		if len(candidates) > 1:
			self.conflicts.append({"tick": tick, "selected_line": chosen["line"], "candidates": candidates,
			                       "different_motion": any(c["motion"] != motion for c in candidates)})

	def character(self, line, tick, motion):
		if tick != self.last_tick or tick <= self.character_tick:
			raise ValueError(f"第 {line} 行角色输入缺少同拍分发或重复")
		self.character_tick = tick
		# 入队后还可能延期或被同拍另一份输入取代。只记录角色最终执行的变化。
		if motion != self.motion:
			self.motion = motion
			self.motion_edges.append((tick, *motion))
		if self.dispatched is None:
			# 本拍没有从环形队列取到输入，游戏层仍可能沿用上一份实际输入。
			self.reused += 1
		else:
			self.dispatched.update(character_tick=tick, character_motion=motion)

	def summary(self):
		items = [item for group in self.requested.values() for item in group]
		if not items or self.last_tick < 0:
			raise ValueError("本轮缺少服务端入队或分发记录")
		return {
			"queued": len(items), "retargeted": sum(i["requested"] != i["scheduled"] for i in items),
			"by_status": dict(Counter(i["status"] for i in items)),
			"dispatched_to_character": sum("character_tick" in i for i in items),
			"character_without_new_input": self.reused,
			"conflicts": self.conflicts,
			"overwritten": [i for i in items if i["status"] == "overwritten"],
		}


def _read(path, connections=2):
	# 连接按进服次序编号。重连或额外连接会使这个对应关系失效。
	peers = []
	with Path(path).open(encoding="utf-8", newline="") as stream:
		reader = csv.reader(stream)
		fields = next(reader, None)
		if fields not in (_FIELDS, [*_FIELDS, "at_ns"]):
			raise ValueError("服务端输入记录表头无效")
		previous = 0
		for row in reader:
			line = reader.line_num
			if len(row) == 3 and row[0] == "end":
				if int(row[2]) != 0:
					raise ValueError(f"服务端输入记录溢出，缺少 {row[2]} 条")
				if int(row[1]) != line - 2 or next(reader, None) is not None or len(peers) != connections:
					raise ValueError("服务端输入记录行数或回环连接数量不符")
				return peers
			if len(row) != len(fields):
				raise ValueError(f"服务端输入记录第 {line} 行不完整")
			slot, tick, index, requested, scheduled, direction, hook, jump = map(int, row[1:len(_FIELDS)])
			at_ns = None
			if len(fields) > len(_FIELDS):
				at_ns = int(row[-1])
				if at_ns < previous:
					raise ValueError(f"第 {line} 行服务端采样时刻倒退")
				previous = at_ns
			if tick < 0:
				raise ValueError(f"第 {line} 行服务端时刻无效")
			if row[0] == "join" and slot == len(peers) and slot < connections:
				peers.append(_Connection())
				continue
			if not 0 <= slot < len(peers):
				raise ValueError(f"第 {line} 行出现未预期的连接")
			peer = peers[slot]
			motion = (direction, hook, jump)
			if row[0] == "queue":
				peer.queue(line, tick, index, requested, scheduled, motion, at_ns)
			elif row[0] == "dispatch":
				peer.dispatch(line, tick, index, motion, at_ns)
			elif row[0] == "character":
				peer.character(line, tick, motion)
			else:
				raise ValueError(f"第 {line} 行事件类型无效")
	raise ValueError("服务端输入记录缺少结束行，可能未正常退出")


def action_outcomes(path, *, connections=2):
	"""按连接区分服务器改期、同拍冲突和旧包实际挤掉的不同动作。"""
	if connections not in (1, 2, 3):
		raise ValueError("无效的回环连接数")
	outcomes = []
	for peer in _read(path, connections):
		displaced = []
		for conflict in peer.conflicts:
			tick, candidates = conflict["tick"], conflict["candidates"]
			chosen = next(c for c in candidates if c["line"] == conflict["selected_line"])
			# 同拍有多包不一定丢动作。只有选中了旧包且该拍的不同动作确实落选才计入。
			if chosen["requested"] < tick and any(c["requested"] == tick and c["motion"] != chosen["motion"] for c in candidates):
				displaced.append(tick)
		# 按键值相同也可能是被改期的旧包。必须同时核实实际派发的环形槽、原目标拍和角色输入。
		selected = {}
		for tick, requests in peer.requested.items():
			if len(requests) != 1:
				continue
			item, = requests
			if item.get("character_tick") == tick and item["character_motion"] == item["motion"]:
				selected[tick] = item["queued_ns"], item["dispatched_ns"]
		outcomes.append({
			"selected": selected,
			"applied": peer.motion_edges,
			"retargeted": [(t, e["scheduled"]) for t, group in peer.requested.items() for e in group if t != e["scheduled"]],
			"conflicts": [c["tick"] for c in peer.conflicts],
			"displaced": displaced,
		})
	return outcomes


def character_edges(path, slot: int, *, connections=2) -> list[tuple[int, int, int, int]]:
	"""返回角色实际执行输入变化的游戏拍、方向、钩子和跳跃状态。"""
	if connections not in (1, 2) or not 0 <= slot < connections:
		raise ValueError("无效的回环连接编号")
	return _read(path, connections)[slot].motion_edges


def analyze(path, deliveries, frames, start, end, hz):
	"""保留全连接冲突，并按客户端发包窗口单列稳态数据。未匹配不代表丢包。"""
	peers = _read(path)
	if not frames or hz <= 0 or end <= start:
		raise ValueError("客户端采样窗口无效")
	anchor = min(frames, key=lambda r: abs(r["render_qpc"] - start))
	lower = (start - anchor["render_qpc"]) * 1_000_000_000
	upper = (end - anchor["render_qpc"]) * 1_000_000_000
	sent = [defaultdict(list) for _ in peers]
	with Path(deliveries).open(encoding="utf-8-sig", newline="") as stream:
		for row in csv.DictReader(stream):
			packet = {k: int(v) for k, v in row.items()}
			slot = packet["slot"]
			if not 0 <= slot < len(peers):
				raise ValueError("无效的客户端输入连接编号")
			sent[slot][packet["tick"]].append(packet)
	result = {}
	for slot, peer in enumerate(peers):
		stats = Counter()
		changed = []
		for tick, group in sent[slot].items():
			for row in group:
				if not lower <= (row["sent_ns"] - anchor["render_real_ns"]) * hz < upper:
					continue
				stats["sent"] += 1
				queued = peer.requested.get(tick, [])
				if not queued:
					stats["no_queue_match"] += 1
					continue
				if len(group) != 1 or len(queued) != 1:
					stats["ambiguous_tick"] += 1
					continue
				item = queued[0]
				if item["motion"] != (row["direction"], row["hook"], row["jump"]):
					stats["different_motion"] += 1
					continue
				stats["matched"] += 1
				stats[item["status"]] += 1
				stats["retargeted"] += item["scheduled"] != tick
				if row["received_ns"] < 0:
					stats["without_reply_but_queued"] += 1
				elif row["left_ms"] < 0:
					# 负余量按服务端计时器计算，游戏线程可能仍在追拍，独立统计实际改期。
					stats["negative_reply"] += 1
					stats["negative_and_retargeted"] += item["scheduled"] != tick
				stats["character"] += "character_tick" in item
				if item["scheduled"] != tick or item.get("character_motion") != item["motion"]:
					changed.append(dict(item, sent_ns=row["sent_ns"], left_ms=row["left_ms"] if row["received_ns"] >= 0 else None))
		if not stats["matched"]:
			raise ValueError(f"连接 {slot} 没有可核对的同拍同动作输入")
		result[str(slot)] = {"connection": peer.summary(), "steady_sends": dict(stats), "exceptions": changed}
	return result
