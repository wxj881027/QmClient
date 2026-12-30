#!/usr/bin/env python3
"""Runtime diagnostics: spawn client+server, record qm_perf frames, optional RenderDoc capture.

独立 tmp 工作区跑一轮：启服务端→启客户端（Vulkan、窗口化）→连接→sleep --duration→
回收客户端日志里的 qm_perf 帧行并汇总分布；--renderdoc 时额外注入抓一帧。
输出落 tmp/runtime-diagnostics/run-<id>/（report.json + 原始日志 + 抓帧文件）。
进程启停复用 integration 脚手架（ddnet_integration 的 TestEnvironment/Client/Server），
不另写一套进程管理。
"""

from __future__ import annotations

import argparse
import ctypes
import hashlib
import json
import math
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "qmclient_scripts" / "integration"))
import ddnet_integration  # noqa: E402
from process_harness import Process  # noqa: E402

if __package__:
	from . import motion_consistency, presentmon, server_inputs
else:
	import motion_consistency
	import presentmon
	import server_inputs


def _process_sample(pid):
	"""仅在测量窗口两端读取 Windows 进程累计量，不在逐帧路径轮询。"""
	if os.name != "nt":
		return None
	from ctypes import wintypes
	class MemoryCounters(ctypes.Structure):
		_fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
			(key, ctypes.c_size_t) for key in ("peak_ws", "ws", "peak_pp", "pp", "peak_np", "np", "page", "peak_page", "private")]
	kernel = ctypes.WinDLL("kernel32")
	kernel.OpenProcess.restype = wintypes.HANDLE
	handle = kernel.OpenProcess(0x0410, False, pid)
	if not handle:
		return None
	handle = wintypes.HANDLE(handle)
	try:
		counters = MemoryCounters()
		counters.size = ctypes.sizeof(counters)
		times = [ctypes.c_uint64() for _ in range(4)]
		if not kernel.GetProcessTimes(handle, *(ctypes.byref(t) for t in times)):
			return None
		if not kernel.K32GetProcessMemoryInfo(handle, ctypes.byref(counters), counters.size):
			return None
		return {"cpu_seconds": (times[2].value + times[3].value) / 1e7, "working_set_bytes": counters.ws,
		        "peak_working_set_bytes": counters.peak_ws, "private_bytes": counters.private, "page_faults": counters.faults}
	finally:
		kernel.CloseHandle(handle)


def _find_renderdoccmd() -> str | None:
	candidates = [
		shutil.which("renderdoccmd"),
		str(REPO_ROOT.parent / "renderdoc" / "current" / "bin" / "renderdoccmd.exe"),
		"D:\\Scoop\\apps\\renderdoc\\current\\bin\\renderdoccmd.exe",
		"D:\\Scoop\\apps\\renderdoc\\1.47\\renderdoccmd.exe",
	]
	for candidate in candidates:
		if candidate and Path(candidate).is_file():
			return candidate
	return shutil.which("renderdoccli")


def _frame_rows(lines: list[str]) -> list[str]:
	# qm_perf 阶段行格式（perf_logging.h）：stage=<名> duration_ms=<值> frame=<id> session=<id>
	return [line for line in lines if "duration_ms" in line]


def summarize_frames(rows: list[str]) -> dict:
	"""只统计明确的帧耗时数值行；格式未知时如实返回行数与前 5 行样本，不臆测列义。"""

	numbers: list[float] = []
	stage_buckets: dict[str, list[float]] = {}
	for row in rows:
		# 日志有两份书写：纯文本 stage=<名> duration_ms=<值> 与 JSON "duration_ms":<值>
		match = re.search(r'"?duration_ms"?\s*[:=]\s*"?([0-9]+(?:\.[0-9]+)?)', row)
		if not match:
			continue
		value = float(match.group(1))
		numbers.append(value)
		stage_match = re.search(r'"stage"\s*:\s*"([^"]+)"|stage=([^\s"]+)', row)
		if stage_match:
			stage = stage_match.group(1) or stage_match.group(2)
			stage_buckets.setdefault(stage, []).append(value)
	result: dict = {"matched_rows": len(rows), "numeric_samples": len(numbers), "sample_rows": rows[:5]}
	if numbers:
		sorted_nums = sorted(numbers)
		def pct(p: float) -> float:
			return sorted_nums[min(int(p * len(sorted_nums)), len(sorted_nums) - 1)]
		result.update({
			"min_ms": sorted_nums[0], "median_ms": pct(0.5), "p95_ms": pct(0.95),
			"max_ms": sorted_nums[-1], "mean_ms": round(sum(numbers) / len(numbers), 3),
			"by_stage": {
				stage: {"samples": len(values), "median_ms": sorted(values)[len(values) // 2], "max_ms": max(values)}
				for stage, values in stage_buckets.items()
			},
		})
	return result



def _send_f12_to_client(pid: int) -> bool:
	"""向桌面合成一次真实 F12 按键并尝试把客户端窗口带到前台。

	RenderDoc 的 Vulkan 层在 Present 钩子里轮询 GetAsyncKeyState(VK_F12)，
	PostMessage 只进消息队列、不改异步键状态。SendInput 必须给出正确的
	x64 INPUT 布局（40 字节：type@0、wVk@8、dwFlags@12、dwExtraInfo@24），
	cbSize 不符时系统直接拒绝。代价：这次按键是真实桌面输入（明示于日志），频率为每轮诊断至多一次。"""
	if os.name != "nt":
		return False
	try:
		import struct as _struct

		kernel32 = ctypes.windll.kernel32
		user32 = ctypes.windll.user32
		kernel32.GetLastError.restype = ctypes.c_ulong
		user32.SendInput.argtypes = [ctypes.c_uint, ctypes.c_void_p, ctypes.c_int]
		user32.SendInput.restype = ctypes.c_uint

		hwnd = _find_visible_window(pid)
		if hwnd:
			_attach_foreground(hwnd)

		# 按住约 0.5 秒再释放：RenderDoc 在 Present 钩子里轮询异步键当前是否按下，
		# 瞬时按下+释放可能整段落在两帧之间被错过。
		down = ctypes.create_string_buffer(40)
		_struct.pack_into("<I", down, 0, 1)
		_struct.pack_into("<H", down, 8, 0x7B)  # wVk = VK_F12
		up = ctypes.create_string_buffer(40)
		_struct.pack_into("<I", up, 0, 1)
		_struct.pack_into("<H", up, 8, 0x7B)
		_struct.pack_into("<I", up, 12, 0x0002)  # KEYEVENTF_KEYUP
		if user32.SendInput(1, ctypes.byref(down), 40) != 1:
			return False
		time.sleep(0.5)
		return user32.SendInput(1, ctypes.byref(up), 40) == 1
	except Exception:
		return False


def _renderdoc_capture_second_client(renderdoc_cmd, client_exe, build_dir, server_port, out_dir) -> tuple[str, str]:
	"""经 renderdoccmd capture 拉起第二个客户端连同一服务器并抓一帧（已实测路径）。

	inject 已运行进程在本机未挂上钩子（日志只有 Injecting into PID、无后续），而
	capture 启动路径实测可抓（cap_frame<N>.rdc）。第二个客户端需要自己的隔离存储
	根（QMCLIENT_TEST_STORAGE_ROOT），与脚手架客户端分开；F12 经 SendInput 合成。
	返回 (capture_file, error)。"""
	template = out_dir / "capture"
	storage_root = (out_dir / "capture-storage").resolve()
	storage_root.mkdir(parents=True, exist_ok=True)
	env = dict(os.environ)
	env["QMCLIENT_TEST_STORAGE_ROOT"] = str(storage_root)
	proc = subprocess.Popen(
		[renderdoc_cmd, "capture", "-c", str(template), str(client_exe),
		 "gfx_backend Vulkan", "gfx_fullscreen 0", "cl_save_settings 0",
		 "cl_input_fifo rdprobe_fifo", f"connect localhost:{server_port}"],
		stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env,
		cwd=str(storage_root),
	)
	child_pid = 0
	try:
		# 等渲染循环跑起来再发 F12；探针实测约十余秒可抓。
		time.sleep(6)
		child_pid = _find_newest_ddnet_pid(exclude=proc.pid)
		sent = _send_f12_to_client(child_pid) if child_pid else False
		time.sleep(4)
	finally:
		try:
			proc.kill()
			out, _ = proc.communicate(timeout=10)
		except Exception:
			out = ""
		if child_pid:
			subprocess.run(["powershell", "-NoProfile", "-Command", f"Stop-Process -Id {child_pid} -Force -ErrorAction SilentlyContinue"], capture_output=True)
	(out_dir / "renderdoc-capture.log").write_text(out or "", encoding="utf-8")
	matches = sorted(out_dir.glob("capture_frame*.rdc")) if out_dir.is_dir() else []
	if matches:
		return str(matches[-1]), ""
	return "", "未生成 .rdc（renderdoccmd capture 路径未抓到帧，见 renderdoc-capture.log）"


def _find_newest_ddnet_pid(exclude: int) -> int:
	out = subprocess.run(
		["powershell", "-NoProfile", "-Command",
		 "Get-Process DDNet -ErrorAction SilentlyContinue | Sort-Object StartTime -Descending | Select-Object -First 3 -ExpandProperty Id"],
		capture_output=True, text=True,
	).stdout
	for line in out.splitlines():
		line = line.strip()
		if line.isdigit() and int(line) != exclude:
			return int(line)
	return 0


def _find_visible_window(pid: int) -> int:
	user32 = ctypes.windll.user32
	found: list[int] = []

	def _cb(hwnd, _lparam):
		owner = ctypes.c_ulong(0)
		user32.GetWindowThreadProcessId(hwnd, ctypes.byref(owner))
		if owner.value == pid and user32.IsWindowVisible(hwnd):
			found.append(hwnd)
			return False
		return True

	Callback = ctypes.WINFUNCTYPE(ctypes.c_bool, ctypes.c_void_p, ctypes.c_void_p)
	callback = Callback(_cb)  # 持有引用到枚举结束，否则回调对象被回收
	user32.EnumWindows(callback, 0)
	return found[0] if found else 0


def _attach_foreground(hwnd: int) -> None:
	user32 = ctypes.windll.user32
	kernel32 = ctypes.windll.kernel32
	fg = user32.GetForegroundWindow()
	if not fg or fg == hwnd:
		return
	fg_thread = user32.GetWindowThreadProcessId(fg, None)
	win_thread = user32.GetWindowThreadProcessId(hwnd, None)
	cur_thread = kernel32.GetCurrentThreadId()
	if fg_thread and win_thread and cur_thread:
		user32.AttachThreadInput(cur_thread, fg_thread, True)
		user32.AttachThreadInput(cur_thread, win_thread, True)
		user32.SetForegroundWindow(hwnd)
		user32.AttachThreadInput(cur_thread, fg_thread, False)
		user32.AttachThreadInput(cur_thread, win_thread, False)


_CHAT_POOL = [
	"流畅度测试 {i}：这一轮注入一些比较长的中文聊天消息看文本冷渲染",
	"broadcast style announcement {i} with some english words mixed in for layout",
	"iiiiiiiiiiiiiiiiiiiiiiiiiiiiiiii {i}",
	"短{i}",
]


def _foreground(pid):
	if os.name != "nt":
		return None
	owner = ctypes.c_ulong()
	user32 = ctypes.windll.user32
	user32.GetWindowThreadProcessId(user32.GetForegroundWindow(), ctypes.byref(owner))
	return owner.value == pid


def _movement_events(duration, hook):
	# 覆盖短于一个物理 tick 的轻点、短钩和持续牵引。时间是投递目标，真实时刻另记。
	for step in range(int(duration / .65)):
		base = step * .65
		key = ord("D" if step % 2 == 0 else "A")
		yield base + .10, key, True
		if hook:
			yield base + .16, ord("K"), True
			yield base + .16 + (.008, .07, .30)[step % 3], ord("K"), False
		yield base + .49, key, False


def _server_receive(values):
	# 仅服务端收包方向，服务器内部把 sv_net_fake_rtt 除二。报告保存用户指定的单向毫秒数。
	delay, jitter, loss, reorder = values
	if not (0 <= delay <= 1000 and 0 <= jitter <= 1000 and 0 <= loss <= 100 and 0 <= reorder <= 100):
		raise ValueError("服务端收包延迟和抖动须为 0 至 1000 毫秒，丢包和乱序概率须为 0 至 100")
	return {"sv_net_fake_rtt": 2 * delay, "sv_net_fake_jitter": jitter,
	        "sv_net_fake_loss": loss, "sv_net_fake_reorder": reorder}


def _configure_receive(server, values):
	# 主号与分身都完成握手后再注入。逐项回读，旧服务端不支持时本轮不能用于对照。
	for name, value in _server_receive(values).items():
		server.command(f"{name} {value}")
		server.command(name)
		server.wait_for_log_exact(f"config: Value: {value}", timeout=3)


def _switch_back_to_main(client):
	# 服务端入服消息可能早于分身的 CON_READY。等客户端完成自动切换后再切回主号。
	deadline = time.monotonic() + 10
	while time.monotonic() < deadline:
		client.command("cl_dummy")
		value = client.wait_for_log(lambda log: log.line in ("config: Value: 0", "config: Value: 1"),
		                            "current dummy connection", timeout=3)
		if value.line.endswith("1"):
			client.command("cl_dummy 0")
			client.command("cl_dummy")
			client.wait_for_log_exact("config: Value: 0", timeout=3)
			return
		time.sleep(.02)
	raise RuntimeError("分身未在期限内完成连接")


def _move(client, hwnd, duration, phases, inject_mouse, hook):
	# 只投递到本轮客户端窗口，不向桌面发送全局按键。失焦或中断时松开已按下的键。
	pid = client.process.pid
	if not hwnd or not _foreground(pid):
		raise RuntimeError("移动采样需要本轮客户端处于前台")
	user = ctypes.windll.user32
	def post(key, down):
		scan = user.MapVirtualKeyW(key, 0)
		before, _ = presentmon.counter()
		if not user.PostMessageW(hwnd, 0x100 if down else 0x101, key, 1 | (scan << 16) | (0 if down else 0xc0000000)):
			raise RuntimeError("无法向测试窗口投递移动事件")
		after, _ = presentmon.counter()
		if inject_mouse and key != ord("K") and user.GetForegroundWindow() == hwnd and _foreground(pid):
			# 合成相对位移只在显式请求时使用，不点击鼠标。
			user.mouse_event(1, 4 if down else -4, 0, 0, 0)
		phases.append({"label": chr(key) + (" down" if down else " up"), "at": time.time(),
		               "post_qpc": before, "posted_qpc": after})
	start = time.monotonic()
	phases.append({"label": "start", "at": time.time()})
	held = set()
	events = iter(_movement_events(duration, hook))
	pending = next(events, None)
	try:
		while (elapsed := time.monotonic() - start) < duration:
			if not _foreground(pid) or client.process.poll() is not None:
				raise RuntimeError("移动采样期间客户端失焦或退出")
			if pending is not None and elapsed >= pending[0]:
				_, key, down = pending
				post(key, down)
				if down:
					held.add(key)
				else:
					held.discard(key)
				pending = next(events, None)
				continue
			time.sleep(min(.01, (pending[0] if pending else duration) - elapsed))
	finally:
		if client.process.poll() is None:
			for key in sorted(held):
				post(key, False)
	phases.append({"label": "end", "at": time.time()})


def _sample(client, server, connected: bool, duration: float, inject_chat: int, zoom_cycle: bool, phases: list) -> None:
	"""采样期主循环：按 0.25s 步进执行计划内动作并记录相位边界（epoch 秒）。

	聊天注入在采样窗内均匀分布（say/broadcast 交替），zoom_cycle 在 1/3、2/3 处发
	zoom 0 / zoom 20（zoom 10 为起始相位）。demo 模式没有服务端聊天链路，inject_chat 如实跳过。"""
	start = time.time()
	phases.append({"label": "start", "at": start})
	chat_at = [start + duration * (k + 1) / (inject_chat + 1) for k in range(inject_chat)] if inject_chat > 0 and connected else []
	zoom_at = [(start + duration / 3, "zoom 0"), (start + 2 * duration / 3, "zoom 20")] if zoom_cycle else []
	chat_i = 0
	while time.time() - start < duration:
		now = time.time()
		while chat_at and now >= chat_at[0]:
			chat_at.pop(0)
			text = _CHAT_POOL[chat_i % len(_CHAT_POOL)].format(i=chat_i)
			server.command(f"{'broadcast' if chat_i % 2 else 'say'} {text}")
			phases.append({"label": f"chat_{'broadcast' if chat_i % 2 else 'say'}_{chat_i}", "at": now})
			chat_i += 1
		while zoom_at and now >= zoom_at[0][0]:
			_, cmd = zoom_at.pop(0)
			client.command(cmd)
			phases.append({"label": cmd, "at": now})
		time.sleep(0.25)
	phases.append({"label": "end", "at": time.time()})


def _rows_by_phase(rows: list[str], phases: list) -> dict:
	"""按 perf 日志行首时间戳（秒级）把帧行切进 zoom 状态区间并逐态汇总。

	桶键是当前生效的 zoom 命令（起始相位 zoom 10）；chat_* 只是时间标注、不单独成桶，
	其效应看"注入时刻之后第一个 zoom 桶内的 text/chat 相关 stage"。无时间戳行归 unmatched。"""
	import re as _re
	from datetime import datetime as _dt

	zoom_bounds = [(p["at"], p["label"]) for p in phases if p["label"].startswith("zoom")]
	buckets: dict[str, list[str]] = {"zoom 10 (initial)": []}
	for _, lab in zoom_bounds:
		buckets.setdefault(lab, [])
	unmatched: list[str] = []
	for row in rows:
		m = _re.match(r"(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2})", row)
		if not m:
			unmatched.append(row)
			continue
		ts = _dt.strptime(m.group(1), "%Y-%m-%d %H:%M:%S").timestamp()
		label = "zoom 10 (initial)"
		for at, lab in zoom_bounds:
			if ts >= at - 1.0:  # 秒级戳容差 -1s
				label = lab
		buckets.setdefault(label, []).append(row)
	out = {label: summarize_frames(bucket) for label, bucket in buckets.items() if bucket}
	if unmatched:
		out["unmatched_timestamp"] = summarize_frames(unmatched)
	return out


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--build-dir", type=Path, default=Path("cmake-build-fast"))
	parser.add_argument("--duration", type=float, required=True, help="进游戏后的采样时长（秒），必填")
	parser.add_argument("--server-exe", type=Path, help="单独指定同工作区构建的本地服务端，可用 Debug 服务端搭配 Release 客户端")
	parser.add_argument("--server-inputs", action="store_true", help="仅随 --motion-run，核对隔离测试服的实际输入入队、分发和角色接收")
	parser.add_argument("--server-rx", type=int, nargs=4, default=[0, 0, 0, 0],
	                    metavar=("DELAY_MS", "JITTER_MS", "LOSS_PCT", "REORDER_PCT"),
	                    help="连接后仅在本地服务器收包时模拟单向延迟、抖动及丢包和乱序概率")
	parser.add_argument("--particles", type=int, default=0, help="隔离客户端的彩色烟雾粒子压力负载，限本地连接")
	parser.add_argument("--dummies", type=int, default=0, help="本地多人压力场景，需支持 dbg_dummies 的服务端")
	parser.add_argument("--map", help="默认 dm1，--motion-run 默认 Tsunami")
	parser.add_argument("--renderdoc", action="store_true", help="连接后注入 RenderDoc 抓一帧")
	parser.add_argument("--demo", type=Path, default=None, help="回放 demo 压帧（替代 connect；默认夹具 pumpl_stress.demo）")
	parser.add_argument("--demo-fixture", action="store_true", help="使用仓内夹具 demo（qmclient_scripts/integration/fixtures/pumpl_stress.demo）")
	parser.add_argument("--set", action="append", default=[], metavar="KEY=VALUE",
	                    help="客户端启动时追加的配置命令，可重复；记录进 report.condition.set")
	parser.add_argument("--inject-chat", type=int, default=0, metavar="N",
	                    help="采样期内经服务端 say/broadcast 注入 N 条消息（含中文长句，触发文本冷渲染）；仅 connect 模式")
	parser.add_argument("--zoom-cycle", action="store_true",
	                    help="采样期在 1/3、2/3 处发 zoom 10→0→20-consoles 命令（平滑过渡用 --set cl_smooth_zoom_time 控制），按相位切分帧统计")
	parser.add_argument("--output-dir", type=Path, default=None)
	parser.add_argument("--presentmon", action="store_true", help="用 PresentMon 2.6 按本轮 PID 采集上屏节奏")
	parser.add_argument("--presentmon-exe", type=Path)
	parser.add_argument("--warmup", type=float, default=0, help="进服或开始回放后额外预热秒数")
	parser.add_argument("--foreground", action="store_true", help="要求本次客户端在前台采样")
	parser.add_argument("--motion-run", action="store_true", help="Windows 本地进服，连接分身并向游戏窗口交替投递 D/A")
	parser.add_argument("--motion-hook", action="store_true", help="仅随 --motion-run，向本轮客户窗口交替投递轻点、短钩与持续钩")
	parser.add_argument("--motion-mouse", action="store_true", help="仅随 --motion-run，在本轮前台窗口内向系统注入微小鼠标相对位移")
	args = parser.parse_args()
	try:
		_server_receive(args.server_rx)
	except ValueError as error:
		parser.error(str(error))
	if any(args.server_rx) and (args.demo or args.demo_fixture):
		parser.error("--server-rx 仅适用于本地实时连接")
	if not 0 <= args.particles <= 8192 or (args.particles and (args.demo or args.demo_fixture or args.motion_run or args.duration + args.warmup >= 120)):
		parser.error("--particles 只用于不足 120 秒的本地连接，粒子数范围为 0 到 8192")
	if not 0 <= args.dummies <= 127 or (args.dummies and (args.demo or args.demo_fixture or args.motion_run)):
		parser.error("--dummies 只用于本地连接场景，人数范围为 0 到 127")
	if (args.motion_mouse or args.motion_hook) and not args.motion_run:
		parser.error("--motion-mouse 和 --motion-hook 需要 --motion-run")
	if not math.isfinite(args.duration) or args.duration <= 0 or not math.isfinite(args.warmup) or args.warmup < 0:
		parser.error("采样时长必须为正数，预热时间不能为负数")
	if (args.presentmon or args.motion_run or args.foreground) and os.name != "nt":
		parser.error("--presentmon、--foreground 和 --motion-run 需要 Windows")
	if args.motion_run and (args.demo or args.demo_fixture or args.inject_chat or args.zoom_cycle):
		parser.error("--motion-run 仅适用于无聊天和缩放注入的 connect 模式")
	if args.map is None:
		args.map = "Tsunami" if args.motion_run else "dm1"
	settings = dict(item.split("=", 1) for item in args.set if "=" in item)
	explicit = set(settings)
	if "gfx_backend" in settings:
		settings.setdefault("qm_graphics_mode", "-1")
	if args.motion_run:
		settings.setdefault("cl_predict_dummy", "0")
		settings.setdefault("cl_default_zoom", "6")
		settings.setdefault("cl_show_others", "1")
		settings.setdefault("qm_input_latency_probe", "1")
		settings.setdefault("cl_antiping_players", "0")
		settings.setdefault("qm_motion_probe", "1")
	if args.server_inputs and (not args.motion_run or args.renderdoc or settings.get("qm_motion_probe") != "1"):
		parser.error("--server-inputs 需要 --motion-run、qm_motion_probe 1 和单个客户端进程")
	try:
		tool = presentmon.executable(args.presentmon_exe) if args.presentmon else None
	except FileNotFoundError as exc:
		parser.error(str(exc))
	if tool and int(settings.get("gfx_screen_refresh_rate", "0")) <= 0:
		# 未指定时只读主显示器刷新率，探针启动日志里的实际值优先。
		user = ctypes.windll.user32
		dc = user.GetDC(0)
		try:
			refresh_hint = ctypes.windll.gdi32.GetDeviceCaps(dc, 116)
		finally:
			user.ReleaseDC(0, dc)
	else:
		refresh_hint = int(settings.get("gfx_screen_refresh_rate", 0))

	build_dir = args.build_dir.resolve()
	client_exe = build_dir / "DDNet.exe" if os.name == "nt" else build_dir / "DDNet"
	server_exe = args.server_exe.resolve() if args.server_exe else build_dir / ("DDNet-Server.exe" if os.name == "nt" else "DDNet-Server")
	for exe in (client_exe, server_exe):
		if not exe.is_file():
			raise SystemExit(f"构建产物不存在：{exe}")

	run_id = hashlib.sha1(f"{time.time()}-{os.getpid()}".encode()).hexdigest()[:8]
	out_dir = (args.output_dir or REPO_ROOT / "tmp" / "runtime-diagnostics" / f"run-{run_id}").resolve()
	out_dir.mkdir(parents=True, exist_ok=True)
	tmp_dir = out_dir / "work"
	tmp_dir.mkdir(parents=True, exist_ok=True)
	if list((tmp_dir / "tmp").glob("qm_smoothness_*.csv")):
		parser.error("输出目录已有探针 CSV，请换用新目录")

	demo_src = args.demo
	if args.demo_fixture and demo_src is None:
		demo_src = REPO_ROOT / "qmclient_scripts" / "integration" / "fixtures" / "pumpl_stress.demo"
	if demo_src is not None and not demo_src.is_file():
		raise SystemExit(f"demo 不存在：{demo_src}")

	renderdoc_cmd = _find_renderdoccmd() if args.renderdoc else None
	if args.renderdoc and not renderdoc_cmd:
		raise SystemExit("--renderdoc 需要 renderdoccmd（scoop install renderdoc），未找到")

	runner = ddnet_integration.TestRunner(
		ddnet=str(client_exe),
		ddnet_server=str(server_exe),
		ddnet_mastersrv=None,
		repo_dir=str(REPO_ROOT),
		dir=str(build_dir),
		valgrind_memcheck=False,
		keep_tmpdirs=True,
		timeout_multiplier=1.0,
	)
	env = ddnet_integration.TestEnvironment(runner, "runtime-diagnostics", str(tmp_dir), timeout=600)
	capture_file = ""
	capture_error = ""
	phases: list[dict] = []  # [{label, at(epoch)}] 采样期动作的时间边界，供按相位切分帧行
	capture = None
	server = client = None
	try:
		server_commands = [f"sv_map {args.map}", "sv_port 0"]
		if args.dummies:
			server_commands += ["sv_max_clients 128", f"dbg_dummies {args.dummies}"]
		server = server_inputs.launch(env, server_commands, tmp_dir) if args.server_inputs else env.server(server_commands)
		startup = [
			"gfx_backend Vulkan",
			"gfx_fullscreen 0",
			"qm_perf " + settings.get("qm_perf", "1"),
			"qm_perf_auto_record " + settings.get("qm_perf_auto_record", "1"),
		]
		if args.motion_run:
			startup += ["cl_show_welcome 0", "qm_steam_auto_launch 0", "qm_websocket_url disabled"]
		startup += [s.replace("=", " ", 1) for s in args.set if not s.startswith(("qm_perf=", "qm_perf_auto_record="))]
		startup += [f"{k} {v}" for k, v in settings.items() if k not in explicit]
		client = env.client(startup)
		if not args.server_inputs:
			server.wait_for_startup(timeout=30)
		client.wait_for_startup(timeout=30)
		if demo_src is not None:
			# demo 播放自带内嵌地图快照，不连服务器（服务端仅作占位）。拷贝进客户端工作区再 play。
			demo_dst = tmp_dir / "demos" / demo_src.name
			demo_dst.parent.mkdir(parents=True, exist_ok=True)
			shutil.copyfile(demo_src, demo_dst)
			client.command(f'play "demos/{demo_src.name}"')
		else:
			host = "127.0.0.1" if args.server_inputs else "localhost"
			client.command(f"connect {host}:{server.port}")
			server.wait_for_log_prefix("server: player has entered the game", timeout=30)
		if args.dummies:
			server.command("status")
			# 调试假人按倒序占槽。只认本次 status 返回的在线记录，避免把配置请求当作场景已生效。
			online = set()
			def crowd_ready(log):
				match = re.search(r"^server: id=\d+ .* name='Debug dummy (\d+)' client=", log.line)
				if match:
					online.add(int(match.group(1)))
				return len(online) == args.dummies
			server.wait_for_log(crowd_ready, description="debug dummies in server status", timeout=10)
		if args.particles:
			# 服务端已进服时客户端可能仍在接收首个快照。
			deadline = time.monotonic() + 15
			while True:
				client.command(f"qm_test_particles {args.particles}")
				event = client.wait_for_log(lambda log: log.line.startswith("qm/test: particles="), "particle injection", timeout=5)
				if event.line == f"qm/test: particles={args.particles} requested={args.particles}":
					break
				if not event.line.startswith("qm/test: particles=0 ") or time.monotonic() >= deadline:
					raise RuntimeError(f"粒子注入不完整 {event.line}")
				time.sleep(.05)
		if args.motion_run:
			client.command("dummy_connect")
			server.wait_for_log_prefix("server: player has entered the game", timeout=15)
			_switch_back_to_main(client)
			client.command("cl_dummy_copy_moves 1")
			if args.motion_hook:
				client.command("bind k +hook")
		if any(args.server_rx):
			_configure_receive(server, args.server_rx)
		if tool:
			capture = presentmon.Capture(tool, client.process.pid, out_dir, args.warmup + args.duration)
		if args.motion_run or args.foreground:
			deadline = time.monotonic() + 5
			while not (hwnd := Process.focus_client(client.process.pid)):
				if client.process.poll() is not None or time.monotonic() >= deadline:
					raise RuntimeError("本轮客户端无法获得前台，停止本次采样")
				time.sleep(.1)
		if args.warmup or capture:
			time.sleep(max(args.warmup, 1.0 if capture else 0))
		if capture:
			capture.check()
		process_start = _process_sample(client.process.pid)
		start, hz = presentmon.counter()
		focused = _foreground(client.process.pid)
		if (args.motion_run or args.foreground) and not focused:
			raise RuntimeError("预热后客户端不在前台")
		if args.motion_run:
			_move(client, hwnd, args.duration, phases, args.motion_mouse, args.motion_hook)
		else:
			_sample(client, server, demo_src is None, args.duration, args.inject_chat, args.zoom_cycle, phases)
		end, _ = presentmon.counter()
		process_end = _process_sample(client.process.pid)
		focused_end = _foreground(client.process.pid)
		if (args.motion_run or args.foreground) and not focused_end:
			raise RuntimeError("采样结束时客户端不在前台")
		if args.renderdoc:
			capture_file, capture_error = _renderdoc_capture_second_client(
				renderdoc_cmd, client_exe, build_dir, server.port, out_dir
			)
	finally:
		try:
			if client and client.process.poll() is None:
				client.exit()
				client.wait_for_exit(timeout=15)
			if server and server.process.poll() is None:
				server.exit()
				if args.server_inputs:
					# 服务端只在正常关服时一次性写盘，不能让 kill_all 中断写入。
					server.wait_for_exit(timeout=15)
		finally:
			env.kill_all()
			if capture:
				capture.finish()

	# qm_perf 阶段行写到客户端自己的日志文件，不进 stdout/stderr（见 perf_logging.h），
	# 路径从客户端日志首行得知或直接扫 dumps/QmClient_Perf/ 取最新一份。
	perf_logs = sorted(tmp_dir.glob("dumps/QmClient_Perf/*.log"), key=lambda x: x.stat().st_mtime)
	perf_log_path = perf_logs[-1] if perf_logs else None
	perf_lines: list[str] = []
	if perf_log_path is not None:
		perf_lines = perf_log_path.read_text(encoding="utf-8", errors="replace").splitlines()
		shutil.copyfile(perf_log_path, out_dir / perf_log_path.name)
	rows = _frame_rows(perf_lines)
	(out_dir / "client.stderr.log").write_text("\n".join(client.full_stderr), encoding="utf-8")
	(out_dir / "client.stdout.log").write_text("\n".join(client.full_stdout), encoding="utf-8")
	log = "\n".join(client.full_stdout + client.full_stderr)
	physical = re.findall(r"physical=(\d+x\d+)", log)
	refresh = re.findall(r"physical=\d+x\d+ refresh=(\d+)", log)
	rates = int(refresh[-1]) if refresh and int(refresh[-1]) else refresh_hint
	probe = list((tmp_dir / "tmp").glob("qm_smoothness_*.csv"))
	commit = subprocess.run(["git", "rev-parse", "HEAD"], cwd=REPO_ROOT, text=True, capture_output=True).stdout.strip() if shutil.which("git") else None
	report = {
		"run_id": run_id,
		"process": {"start": process_start, "end": process_end},
		"condition": {
			"client_exe": str(client_exe),
			"client_sha256": hashlib.sha256(client_exe.read_bytes()).hexdigest(),
			"server_sha256": hashlib.sha256(server_exe.read_bytes()).hexdigest(),
			"demo_sha256": hashlib.sha256(demo_src.read_bytes()).hexdigest() if demo_src else None,
			"dummies": args.dummies, "particles": args.particles, "inject_chat": args.inject_chat, "zoom_cycle": args.zoom_cycle,
			"client_mtime": time.strftime("%Y-%m-%dT%H:%M:%S", time.localtime(client_exe.stat().st_mtime)),
			"map": args.map, "duration_s": args.duration, "backend": settings.get("gfx_backend", "Vulkan"),
			"commit": commit, "pid": client.process.pid, "physical": physical[-1] if physical else None,
			"refresh_hz": rates or None, "start_qpc": start, "end_qpc": end, "counter_hz": hz,
			"foreground_start": focused, "foreground_end": focused_end, "motion_run": args.motion_run,
			"motion_mouse": args.motion_mouse, "motion_hook": args.motion_hook, "server_rx": args.server_rx,
			"server_inputs": args.server_inputs,
			"warmup_s": (max(args.warmup, 1.0) if capture else args.warmup), "settings": settings,
			"swapchain": [line for line in log.splitlines() if "swapchain present:" in line],
			"mode": "demo" if demo_src is not None else "connect", "demo": str(demo_src) if demo_src is not None else "",
			"set": list(args.set),
			"window": "gfx_fullscreen " + settings.get("gfx_fullscreen", "0"), "qm_perf_threshold": "production default (20-400ms clamp, see perf_logging.h)",
		},
		"frames": summarize_frames(rows),
		"phases": phases,
		"frames_by_phase": _rows_by_phase(rows, phases),
		"perf_log": perf_log_path.name if perf_log_path is not None else "",
		"renderdoc": {"requested": args.renderdoc, "capture_file": capture_file if Path(capture_file).is_file() else "", "error": capture_error},
	}
	if capture or probe:
		if rates <= 0:
			raise RuntimeError("无法确定刷新率，请传 --set gfx_screen_refresh_rate=实际刷新率")
		if len(probe) > 1:
			raise RuntimeError("同一目录有多份探针数据，请使用新输出目录")
		frames = motion_consistency.read_frames(probe[0]) if probe else []
		events, chains = presentmon.read_csv(capture.csv, client.process.pid) if capture else ([], {})
		if frames and frames[0]["counter_hz"] != hz:
			raise RuntimeError("客户端计时器与 QPC 频率不同，不能匹配")
		analysis = motion_consistency.analyze(frames, events, start, end, hz, rates, target_speed=10 if args.motion_run else None)
		if args.motion_run and frames:
			if analysis["steady"]["unfocused"]:
				raise RuntimeError("客户端未在全部移动采样帧中持有 SDL 焦点")
			analysis["steady"]["posted"] = motion_consistency.posted_responses(frames, phases, start, end, hz)
		if probe:
			deliveries = probe[0].with_name(probe[0].name.replace("qm_smoothness_", "qm_deliveries_"))
			if deliveries.is_file():
				analysis["steady"]["deliveries"] = motion_consistency.delivery_stats(deliveries, frames, start, end, hz)
				report["deliveries_csv"] = str(deliveries.relative_to(out_dir))
			if args.server_inputs:
				path = tmp_dir / server_inputs.FILENAME
				if not path.is_file() or not deliveries.is_file() or not frames or frames[0]["frame"] != 1:
					raise RuntimeError("核对服务端输入需要本轮完整的服务端、客户端发包及帧记录")
				analysis["server_inputs"] = server_inputs.analyze(path, deliveries, frames, start, end, hz)
				report["server_inputs_csv"] = str(path.relative_to(out_dir))
		analysis["swapchains"] = chains
		if capture:
			analysis["presentmon_warnings"] = presentmon.warnings(capture.log)
			if analysis["presentmon_warnings"]:
				print(f"PresentMon 有采集提示，请核对 {capture.log}", file=sys.stderr)
			if frames and not analysis["steady"].get("matching", {}).get("join_accepted"):
				print("Present 与渲染帧匹配率不足 99%，本轮只报告独立时间线", file=sys.stderr)
		analysis["overwritten"] = int(frames[0]["frame"] - 1) if frames else None
		if capture and "presentmon" not in analysis["steady"]:
			raise RuntimeError("PresentMon 在采样窗口内没有目标进程的帧")
		(out_dir / "smoothness.json").write_text(json.dumps(analysis, indent=2, allow_nan=False), encoding="utf-8")
		report["smoothness"] = "smoothness.json"
		if probe:
			report["probe_csv"] = str(probe[0].relative_to(out_dir))
	if (settings.get("qm_motion_probe") == "1" or settings.get("qm_input_latency_probe") in ("1", "2")) and not probe:
		raise RuntimeError("客户端没有输出探针 CSV，请核对构建和正常退出日志")
	(out_dir / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
	print(json.dumps(report, ensure_ascii=False, indent=2))
	print(f"报告已写入: {out_dir / 'report.json'}")
	return 1 if (args.renderdoc and not report["renderdoc"]["capture_file"]) else 0


if __name__ == "__main__":
	raise SystemExit(main())
