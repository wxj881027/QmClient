#!/usr/bin/env python3
"""在独立的 Windows 桌面上，让真实的隔离版客户端等待后台帧，检查系统的未响应标志。"""

from __future__ import annotations

import argparse
import ctypes as ct
from ctypes import wintypes as win
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
import uuid

ROOT = Path(__file__).resolve().parents[2]
WAIT_TIMEOUT = 258


class StartupInfo(ct.Structure):
	_fields_ = [
		("cb", win.DWORD), ("lpReserved", win.LPWSTR), ("lpDesktop", win.LPWSTR), ("lpTitle", win.LPWSTR),
		("dwX", win.DWORD), ("dwY", win.DWORD), ("dwXSize", win.DWORD), ("dwYSize", win.DWORD),
		("dwXCountChars", win.DWORD), ("dwYCountChars", win.DWORD), ("dwFillAttribute", win.DWORD),
		("dwFlags", win.DWORD), ("wShowWindow", win.WORD), ("cbReserved2", win.WORD),
		("lpReserved2", ct.c_void_p), ("hStdInput", win.HANDLE), ("hStdOutput", win.HANDLE), ("hStdError", win.HANDLE),
	]


class ProcessInfo(ct.Structure):
	_fields_ = [("process", win.HANDLE), ("thread", win.HANDLE), ("pid", win.DWORD), ("tid", win.DWORD)]


def require(result):
	if not result:
		raise ct.WinError(ct.get_last_error())
	return result


class Windows:
	def __init__(self):
		def bind(lib, name, result, *args):
			fn = getattr(lib, name)
			fn.restype = result
			fn.argtypes = args
			return fn

		user = ct.WinDLL("user32", use_last_error=True)
		kernel = ct.WinDLL("kernel32", use_last_error=True)
		self.callback = ct.WINFUNCTYPE(win.BOOL, win.HWND, win.LPARAM)
		self.create_desktop = bind(user, "CreateDesktopW", win.HANDLE, win.LPCWSTR, win.LPCWSTR, ct.c_void_p, win.DWORD, win.DWORD, ct.c_void_p)
		self.close_desktop = bind(user, "CloseDesktop", win.BOOL, win.HANDLE)
		self.enumerate = bind(user, "EnumDesktopWindows", win.BOOL, win.HANDLE, self.callback, win.LPARAM)
		self.owner = bind(user, "GetWindowThreadProcessId", win.DWORD, win.HWND, ct.POINTER(win.DWORD))
		self.class_name = bind(user, "GetClassNameW", ct.c_int, win.HWND, win.LPWSTR, ct.c_int)
		self.visible = bind(user, "IsWindowVisible", win.BOOL, win.HWND)
		self.hung = bind(user, "IsHungAppWindow", win.BOOL, win.HWND)
		self.post = bind(user, "PostMessageW", win.BOOL, win.HWND, win.UINT, win.WPARAM, win.LPARAM)
		self.launch = bind(kernel, "CreateProcessW", win.BOOL, win.LPCWSTR, win.LPWSTR, ct.c_void_p, ct.c_void_p,
			win.BOOL, win.DWORD, ct.c_void_p, win.LPCWSTR, ct.POINTER(StartupInfo), ct.POINTER(ProcessInfo))
		self.wait = bind(kernel, "WaitForSingleObject", win.DWORD, win.HANDLE, win.DWORD)
		self.close = bind(kernel, "CloseHandle", win.BOOL, win.HANDLE)
		self.exit_code = bind(kernel, "GetExitCodeProcess", win.BOOL, win.HANDLE, ct.POINTER(win.DWORD))
		self.terminate = bind(kernel, "TerminateProcess", win.BOOL, win.HANDLE, win.UINT)

	def game_window(self, desktop, process):
		windows = []

		@self.callback
		def visit(handle, _):
			pid = win.DWORD()
			tid = self.owner(handle, ct.byref(pid))
			if pid.value == process.pid and tid == process.tid and self.visible(handle):
				name = ct.create_unicode_buffer(80)
				self.class_name(handle, name, len(name))
				if name.value == "SDL_app":
					windows.append(handle)
			return True

		# 在创建首个窗口前，EnumDesktopWindows 可能返回假且不设置错误。
		ct.set_last_error(0)
		if not self.enumerate(desktop, visit, 0) and ct.get_last_error():
			raise ct.WinError(ct.get_last_error())
		return next(iter(windows), None)


def background_frames(root: Path, rate: int) -> list[int]:
	frames = []
	for path in (root / "dumps" / "QmClient_Perf").glob("qm_perf_*.log"):
		for line in path.read_text(encoding="utf-8").splitlines():
			if " I perf/tick: " not in line:
				continue
			row = json.loads(line.partition(" I perf/tick: ")[2])
			if row.get("event") == "slow_frame_diag" and row.get("window_active") == 0 and row.get("inactive_throttle") == 1 and row.get("render_limit") == rate:
				frames.append(row["frame"])
	return frames


def scenario(exe: Path, root: Path, rate: int, seconds: int, backend: str) -> None:
	api = Windows()
	# 不切换输入桌面，不移动鼠标，不给测试以外的进程发窗口消息。
	name = "QmBackground_" + uuid.uuid4().hex
	desktop_access = 0x01 | 0x02 | 0x04 | 0x40 | 0x80  # 读、建窗、菜单、枚举、写，无切换权限
	desktop = require(api.create_desktop(name, None, None, 0, desktop_access, None))
	process = ProcessInfo()
	samples = []
	try:
		startup = StartupInfo()
		startup.cb = ct.sizeof(startup)
		startup.lpDesktop = name
		env = dict(os.environ, QMCLIENT_TEST_STORAGE_ROOT=str(root), QMCLIENT_TEST_HIDE_DIALOG="1")
		env_block = ct.create_unicode_buffer("".join(f"{key}={env[key]}\0" for key in sorted(env, key=str.upper)) + "\0")
		args = [str(exe), "cl_show_welcome 0", "qm_steam_auto_launch 0", "qm_websocket_url disabled",
			"gfx_fullscreen 0", "gfx_screen_width 640", "gfx_screen_height 480", f"gfx_backend {backend}", "qm_graphics_mode -1", "gfx_vsync 0",
			"cl_save_settings 0", "cl_refresh_rate 60", "qm_background_refresh_mode 1", f"cl_refresh_rate_inactive {rate}",
			"snd_enable 0", "qm_perf 1", "qm_perf_auto_record 1", "logfile game.log"]
		command = ct.create_unicode_buffer(subprocess.list2cmdline(args))
		flags = subprocess.CREATE_NO_WINDOW | 0x00000400  # CREATE_UNICODE_ENVIRONMENT
		require(api.launch(str(exe), command, None, None, False, flags, env_block, str(root), ct.byref(startup), ct.byref(process)))
		deadline = time.monotonic() + 40
		log = root / "game.log"
		while time.monotonic() < deadline and api.wait(process.process, 100) == WAIT_TIMEOUT:
			window = api.game_window(desktop, process)
			if window and log.is_file() and " I client: version " in log.read_text(encoding="utf-8", errors="replace"):
				break
		else:
			raise AssertionError(f"未观察到隔离窗口完成启动，见 {root}")
		contexts = [line.partition(" I gfx: Created ")[2].split()[0] for line in log.read_text(encoding="utf-8", errors="replace").splitlines() if " I gfx: Created " in line and line.endswith(" context")]
		if not contexts or contexts[-1] != backend:
			raise AssertionError(f"请求 {backend}，实际创建的图形上下文为 {contexts}")
		# 采样时不发 WM_NULL 等探活消息。它们恰好会让出错的版本恢复响应。
		start = time.monotonic()
		while time.monotonic() - start < seconds:
			if api.wait(process.process, 100) != WAIT_TIMEOUT or api.game_window(desktop, process) != window:
				raise AssertionError(f"测试期间客户端退出或窗口消失，见 {root}")
			samples.append((time.monotonic() - start, bool(api.hung(window))))
		require(api.post(window, 0x0010, 0, 0))  # WM_CLOSE
		if api.wait(process.process, 12000) != 0:
			raise TimeoutError("后台窗口未处理关闭通知")
		code = win.DWORD()
		require(api.exit_code(process.process, ct.byref(code)))
		if code.value:
			raise AssertionError(f"客户端退出码 {code.value:#x}")
	finally:
		if process.process:
			if api.wait(process.process, 0) == WAIT_TIMEOUT:
				api.terminate(process.process, 2)
				api.wait(process.process, 3000)
			api.close(process.thread)
			api.close(process.process)
		api.close_desktop(desktop)

	(root / "responsiveness.json").write_text(json.dumps(samples), encoding="utf-8")
	frames = background_frames(root, rate)
	bad = [t for t, hung in samples if hung]
	print(f"{backend} 后台 {rate} Hz，记录 {len(frames)} 帧，未响应 {len(bad)}/{len(samples)}，目录 {root}")
	if len(frames) < 3 or max(frames) - min(frames) < 2:
		raise AssertionError("缺少持续失焦且开启后台限帧的证据")
	if bad:
		raise AssertionError(f"后台运行至 {bad[0]:.2f} 秒后 Windows 判断窗口未响应")


def main() -> None:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("build_dir", type=Path, help="以 QMCLIENT_TEST_STORAGE=ON 构建的目录")
	parser.add_argument("--backend", choices=("Vulkan", "OpenGL"), default="Vulkan")
	parser.add_argument("--rate", type=int, choices=(1, 24), default=24)
	parser.add_argument("--seconds", type=int, choices=range(10, 121), metavar="10..120", default=15)
	args = parser.parse_args()
	if os.name != "nt":
		parser.error("仅支持 Windows")
	exe = (args.build_dir / "DDNet.exe").resolve(strict=True)
	tmp = ROOT / "tmp"
	tmp.mkdir(exist_ok=True)
	root = Path(tempfile.mkdtemp(prefix="qm-background-", dir=tmp))
	scenario(exe, root, args.rate, args.seconds, args.backend)


if __name__ == "__main__":
	main()
