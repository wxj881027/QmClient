"""PresentMon 2.6 默认 CSV 与 QPC 时间轴。保持提交、显示和输入三个口径独立。"""

from __future__ import annotations

import csv
import ctypes
import math
import os
import shutil
import statistics
import subprocess
import time
import uuid
from collections import Counter
from pathlib import Path


def counter():
	if os.name != "nt":
		return time.perf_counter_ns(), 1_000_000_000
	now, hz = ctypes.c_longlong(), ctypes.c_longlong()
	ctypes.windll.kernel32.QueryPerformanceFrequency(ctypes.byref(hz))
	ctypes.windll.kernel32.QueryPerformanceCounter(ctypes.byref(now))
	return now.value, hz.value


def executable(explicit=None):
	for name in (explicit,) if explicit else ("PresentMon.exe", "PresentMon-2.6.0-x64.exe"):
		if name and (path := shutil.which(str(name))):
			return path
	raise FileNotFoundError("未找到 PresentMon 2.6 CLI。请从 https://github.com/GameTechDev/PresentMon/releases/tag/v2.6.0 下载并传 --presentmon-exe 路径")


class Capture:
	def __init__(self, tool, pid, folder, seconds):
		self.csv = folder / "presentmon.csv"
		self.log = folder / "presentmon.log"
		self.seconds = math.ceil(seconds) + 3
		self.session = "Qm-" + uuid.uuid4().hex
		self.tool = tool
		if self.csv.exists():
			raise FileExistsError(self.csv)
		with self.log.open("wb") as log:
			self.proc = subprocess.Popen([
				tool, "--process_id", str(pid), "--session_name", self.session,
				"--output_file", str(self.csv), "--no_console_stats", "--qpc_time",
				"--track_frame_type", "--set_circular_buffer_size", "32768",
				"--timed", str(self.seconds), "--terminate_after_timed", "--terminate_on_proc_exit",
			], stdout=log, stderr=subprocess.STDOUT, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))

	def check(self):
		if self.proc.poll() is not None:
			raise RuntimeError(f"PresentMon 提前退出，需管理员或 Performance Log Users 权限。详见 {self.log}")

	def finish(self):
		try:
			code = self.proc.wait(timeout=self.seconds + 6)
		except subprocess.TimeoutExpired:
			# 只停止本次创建的独立 ETW 会话。
			subprocess.run([self.tool, "--session_name", self.session, "--terminate_existing_session"],
			               capture_output=True, timeout=5, check=False)
			self.proc.wait(timeout=5)
			raise
		if code or not self.csv.is_file():
			raise RuntimeError(f"PresentMon 采集失败（{code}），详见 {self.log}")


def warnings(path):
	data = path.read_bytes()
	encoding = "utf-16" if data.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
	return data.decode(encoding, errors="replace").splitlines()


def number(value):
	try:
		x = float(value)
		return x if math.isfinite(x) else None
	except (TypeError, ValueError):
		return None


def distribution(values):
	values = sorted(values)
	if not values:
		return {"n": 0}
	def quantile(p):
		index = (len(values) - 1) * p
		low = int(index)
		return values[low] + (values[math.ceil(index)] - values[low]) * (index - low)
	return {"n": len(values), "p50": quantile(.5), "p95": quantile(.95), "p99": quantile(.99),
	        "p99.9": quantile(.999), "sd": statistics.pstdev(values), "mean": statistics.fmean(values)}


def intervals(samples):
	"""每项为 (相对秒, 毫秒)。None 表示不连续，不能跨缺口计算相邻差。"""
	values, changes, spikes = [], [], []
	prev = None
	for at, ms in samples:
		if ms is None or not math.isfinite(ms) or ms <= 0:
			prev = None
			continue
		values.append(ms)
		if prev is not None:
			changes.append(abs(ms - prev))
		prev = ms
		if ms > 8:
			spikes.append({"at_s": round(at, 7), "ms": ms})
	# Low 取最慢一组帧的平均间隔再换算，保留所有尖峰。不能对逐帧的 FPS 求平均。
	fps = {}
	if values:
		values.sort(reverse=True)
		for name, divisor in (("mean", 1), ("low_1pct", 100), ("low_0.1pct", 1000)):
			count = (len(values) + divisor - 1) // divisor
			fps[name] = 1000 / statistics.fmean(values[:count])
	return {"ms": distribution(values), "fps": fps, "abs_delta_ms": distribution(changes),
	        "over_ms": {str(t): sum(row["ms"] > t for row in spikes) for t in (8, 16, 33)}, "spikes": spikes}


def read_csv(path, pid=None):
	with Path(path).open(encoding="utf-8-sig", newline="") as source:
		reader = csv.DictReader(source)
		required = {"TimeInQPC", "MsBetweenPresents", "MsBetweenDisplayChange", "MsUntilDisplayed", "SwapChainAddress", "ProcessID"}
		if missing := required.difference(reader.fieldnames or []):
			raise ValueError(f"需要 PresentMon 2.6 默认指标和 --qpc_time，缺少 {sorted(missing)}")
		rows = [r for r in reader if (pid is None or r["ProcessID"] == str(pid)) and (r["TimeInQPC"] or "").isdigit()]
	if not rows:
		raise ValueError("PresentMon 没有目标进程的有效帧")
	if len({r["ProcessID"] for r in rows}) != 1:
		raise ValueError("存在多个进程，请指定 --pid")
	# 不交错不同交换链。重建交换链时只报告主链，显式列出舍弃量。
	chains = Counter(r["SwapChainAddress"] for r in rows)
	chain = chains.most_common(1)[0][0]
	return sorted((r for r in rows if r["SwapChainAddress"] == chain), key=lambda r: int(r["TimeInQPC"])), dict(chains)


def displayed(row):
	latency = number(row.get("MsUntilDisplayed"))
	return latency is not None and latency >= 0 and row.get("Dropped") != "1"


def summarize(rows, start, hz, refresh, warmup=False):
	if hz <= 0 or refresh <= 0:
		raise ValueError("计数器频率和屏幕刷新率必须为正数")
	def samples(key):
		for r in rows:
			value = number(r.get(key))
			if value is not None and value >= 0:
				yield value
	period = 1000 / refresh
	presents, displays, errors = [], [], []
	for r in rows:
		t = (int(r["TimeInQPC"]) - start) / hz
		present = number(r["MsBetweenPresents"])
		presents.append((t, present if present is not None and (warmup or t * 1000 >= present) else None))
		if not displayed(r):
			continue
		t += float(r["MsUntilDisplayed"]) / 1000
		ms = number(r["MsBetweenDisplayChange"])
		if ms is None or ms <= 0 or (not warmup and t * 1000 < ms):
			displays.append((t, None))
			continue
		displays.append((t, ms))
		errors.append(abs(ms - max(1, round(ms / period)) * period))
	types = Counter(r.get("FrameType", "unknown") for r in rows)
	repeats = sum(count for name, count in types.items() if "repeat" in (name or "").lower())
	return {
		"rows": len(rows), "present_mode": dict(Counter(r.get("PresentMode") for r in rows)),
		"runtime": dict(Counter(r.get("PresentRuntime") for r in rows)),
		"frame_types": dict(types), "explicit_repeats": repeats if repeats else None,
		"not_displayed": sum(not displayed(r) for r in rows) if displays else None,
		"presents": intervals(presents), "display": intervals(displays),
		"refresh_period_ms": period, "nearest_period_error_ms": distribution(errors),
		"sub_period_half": sum(ms is not None and ms < period / 2 for _, ms in displays),
		"until_displayed_ms": distribution(samples("MsUntilDisplayed")),
		"input_to_photon_ms": distribution(samples("MsAllInputToPhotonLatency")),
		"click_to_photon_ms": distribution(samples("MsClickToPhotonLatency")),
	}
