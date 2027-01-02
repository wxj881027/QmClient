"""QPI 双端测试的本机 UDP 延迟队列，只记录转发时刻，不解析报文。"""
from __future__ import annotations

import csv
import ctypes
import heapq
import random
import select
import socket
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from dataclasses import dataclass


@dataclass
class LinkProfile:
	name: str = "steady"
	seed: int = 201
	start_ns: int | None = None

	def extra_ms(self, slot, now, to_server=True):
		if self.start_ns is None or now < self.start_ns:
			return 0
		elapsed = now - self.start_ns
		if self.name == "burst" and elapsed % 1_290_000_000 < 120_000_000:
			return 16 if slot else 10
		if 3_200_000_000 <= elapsed < 8_000_000_000:
			if self.name == "step":
				return 15 if slot else 20
			if slot and self.name in ("route", "uplink" if to_server else "downlink"):
				return 40
		return 0


@contextmanager
def link_timer(precise):
	# Windows 默认等待粒度可能给每个转发方向额外引入接近一拍的抖动。
	# 仅由测试进程请求更短的等待周期。即使队列或客户端异常也要配对释放。
	if not precise:
		yield
		return
	api = ctypes.WinDLL("winmm")
	if api.timeBeginPeriod(1):
		raise OSError("无法为测试链路申请 1 ms 计时周期")
	try:
		yield
	finally:
		if api.timeEndPeriod(1):
			raise OSError("无法释放测试链路的计时周期")


@contextmanager
def delayed_link(port, delay, jitter, slot, profile, log, *, precise=True):
	if not delay and not jitter and profile.name == "steady":
		yield port
		return
	address = ("127.0.0.1", port)
	stop = threading.Event()
	rng = random.Random(profile.seed + slot)
	records = []

	ready = threading.Condition()
	queue = []
	# 新到的数据最快也要等基础延迟减去最大抖动。若下限为零，每次短等后再看是否有更早的包。
	recheck_ns = min(20_000_000, max(500_000, round((delay - jitter) * 1e6)))

	def forward(sock):
		while not stop.is_set():
			with ready:
				if not ready.wait_for(lambda: queue or stop.is_set(), timeout=.1):
					continue
				if stop.is_set():
					return
				remaining = queue[0][0] - time.monotonic_ns()
				if remaining <= 0:
					due, seq, data, dest, entry, extra = heapq.heappop(queue)
				elif not precise:
					ready.wait(min(.02, remaining / 1e9))
					continue
			if remaining > 0:
				# 后台窗口不可见时，Windows 的 select 超时仍可能多等约 15 ms。使用独立高精度等待，
				# 让接收线程可以同时给下一个包记录真实到达时刻。
				time.sleep(min(remaining, recheck_ns) / 1e9)
				continue
			sock.sendto(data, dest)
			records.append((seq, int(dest == address), entry, due, time.monotonic_ns(), extra))

	def receive(sock):
		client = None
		serial = 0
		while not stop.is_set():
			if not select.select([sock], [], [], .02)[0]:
				continue
			data, sender = sock.recvfrom(65535)
			entry = time.monotonic_ns()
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
			extra = profile.extra_ms(slot, entry, dest == address)
			due = entry + round(max(0, delay + extra + rng.uniform(-jitter, jitter)) * 1e6)
			with ready:
				heapq.heappush(queue, (due, serial, data, dest, entry, extra))
				ready.notify()

	with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock, ThreadPoolExecutor(2) as pool:
		sock.bind(("127.0.0.1", 0))
		sock.settimeout(.5)
		workers = []
		try:
			for run in (receive, forward):
				workers.append(pool.submit(run, sock))
			yield sock.getsockname()[1]
		finally:
			with ready:
				stop.set()
				ready.notify()
			for worker in workers:
				worker.result(timeout=2)
			with log.open("x", encoding="utf-8", newline="") as stream:
				table = csv.writer(stream)
				table.writerow(("serial", "to_server", "entry_ns", "due_ns", "sent_ns", "extra_ms"))
				table.writerows(records)
				table.writerow(("end", len(records)))


def queue_times(records, start, end, commands=()):
	"""按两端共同的操作窗口统计入队的包。转发耗时不含客户端或服务器等待下一帧的时间。"""
	# 首个输入早于服务器应用，改期后尤其可能落在物理窗口以外。忽略启动时的空操作和远端预告。
	for samples in commands:
		for sample in samples:
			if not sample["remote"] and any(sample[key] for key in ("direction", "hook", "jump", "fire")):
				start = min(start, sample["at_ns"])
				break
	for direction, value in (("uplink", 1), ("downlink", 0)):
		group = [r for r in records if r["to_server"] == value and start <= r["entry_ns"] <= end]
		if not group or any(not r["entry_ns"] <= r["due_ns"] <= r["sent_ns"] for r in group):
			raise ValueError(f"{direction} 转发记录缺失或时间倒退")
		yield direction + "_ms", [(r["sent_ns"] - r["entry_ns"]) / 1e6 for r in group]
		yield direction + "_overshoot_ms", [(r["sent_ns"] - r["due_ns"]) / 1e6 for r in group]
