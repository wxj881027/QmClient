#!/usr/bin/env python3
"""用隔离存档直接打开首次启动欢迎页，供人工验收或自动截图。

默认保持客户端打开：窗口里先经过语言确认，再进入首次启动欢迎页。
传 `--capture` 时自动完成一次语言确认、保存欢迎页截图到 `tmp/first-launch-preview/` 并退出。
"""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import errno
import os
from pathlib import Path
import shutil
import sys
import time

REPO_ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(REPO_ROOT / "qmclient_scripts" / "integration"))
from process_harness import EXE_SUFFIX, Process  # noqa: E402


def find_client_window(pid: int, timeout: float = 15.0) -> int:
	if os.name != "nt":
		return 0
	user32 = ctypes.windll.user32
	deadline = time.monotonic() + timeout
	while time.monotonic() < deadline:
		windows: list[int] = []
		enum_proc = ctypes.WINFUNCTYPE(ctypes.c_bool, wintypes.HWND, wintypes.LPARAM)

		def visit(window: int, _: int) -> bool:
			owner = wintypes.DWORD()
			user32.GetWindowThreadProcessId(window, ctypes.byref(owner))
			if owner.value == pid and user32.IsWindowVisible(window) and not user32.GetWindow(window, 4):
				windows.append(window)
			return True

		user32.EnumWindows(enum_proc(visit), 0)
		if windows:
			return windows[0]
		time.sleep(0.05)
	return 0


def send_enter(window: int) -> None:
	if os.name != "nt" or not window:
		return
	user32 = ctypes.windll.user32
	scan = user32.MapVirtualKeyW(0x0D, 0)
	user32.PostMessageW(window, 0x0100, 0x0D, 1 | (scan << 16))
	time.sleep(0.08)
	user32.PostMessageW(window, 0x0101, 0x0D, 1 | (scan << 16) | (1 << 30) | (1 << 31))


def wait_for_main_loop(client: Process, timeout: float = 30.0) -> None:
	"""Windows 命名管道在客户端主循环开始前可能拒绝连接，重试到命令真正被处理为止。"""
	deadline = time.monotonic() + timeout
	while True:
		try:
			client.command("echo qm_first_launch_ready")
			break
		except OSError as error:
			if error.errno != errno.EINVAL or time.monotonic() >= deadline:
				raise
			time.sleep(0.1)
	client.wait_for(lambda line: "qm_first_launch_ready" in line, "客户端主循环", timeout)


def newest_screenshot(profile: Path, offset: int) -> Path:
	deadline = time.monotonic() + 15.0
	while time.monotonic() < deadline:
		shots = sorted((profile / "screenshots").glob("screenshot*.png"), key=lambda path: path.stat().st_mtime)
		if len(shots) > offset:
			return shots[-1]
		time.sleep(0.05)
	raise TimeoutError("未等到客户端落盘截图")


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--build-dir", type=Path, default=REPO_ROOT / "cmake-build-fast")
	parser.add_argument("--width", type=int, default=1280)
	parser.add_argument("--height", type=int, default=720)
	parser.add_argument("--language", default="languages/simplified_chinese.txt")
	parser.add_argument("--capture", action="store_true", help="自动确认语言、保存欢迎页截图并退出")
	args = parser.parse_args()

	build_dir = args.build_dir if args.build_dir.is_absolute() else (REPO_ROOT / args.build_dir)
	binary = build_dir / f"DDNet{EXE_SUFFIX}"
	if not binary.is_file():
		parser.error(f"客户端不存在: {binary}；先构建 game-client")
	data_dir = build_dir / "data"
	if not data_dir.is_dir():
		data_dir = REPO_ROOT / "data"

	preview_root = REPO_ROOT / "tmp" / "first-launch-preview"
	workspace = preview_root / "session"
	shutil.rmtree(workspace, ignore_errors=True)
	profile = workspace / "profile"
	profile.mkdir(parents=True)
	(workspace / "storage.cfg").write_text(f"add_path {profile.as_posix()}\nadd_path {data_dir.as_posix()}\n", encoding="utf-8")

	arguments = [
		str(binary),
		"gfx_fullscreen 0",
		f"gfx_screen_width {args.width}",
		f"gfx_screen_height {args.height}",
		"cl_show_welcome 1",
		"cl_save_settings 0",
		"cl_skip_start_menu 0",
		"qm_steam_auto_launch 0",
		"stdout_output_level 1",
	]
	if args.language:
		arguments.append(f'cl_languagefile "{args.language}"')
	client = Process("client", arguments, workspace, fifo_command="cl_input_fifo", pipe_prefix="qm_first_launch_")
	try:
		client.wait_for(lambda line: line.startswith("client: version"), "客户端启动", 30)
		wait_for_main_loop(client)
		window = find_client_window(client._process.pid)
		client.focus_window()
		time.sleep(1.0)
		send_enter(window)
		time.sleep(1.2)
		if not args.capture:
			print(f"已进入首次启动欢迎页；存档隔离在 {profile}")
			print("关闭客户端窗口即可结束预览。")
			while client.is_alive():
				time.sleep(0.5)
			return 0

		language_count = len(list((profile / "screenshots").glob("screenshot*.png")))
		client.take_screenshot("first_launch", timeout=20)
		shot = newest_screenshot(profile, language_count)
		output = preview_root / f"first_launch_{args.width}x{args.height}.png"
		shutil.copy2(shot, output)
		print(f"截图已保存: {output}")
		client.command("quit")
		if client.wait_for_exit(20) != 0:
			raise RuntimeError("客户端未正常退出")
		return 0
	finally:
		client.stop()
		(workspace / "client.log").write_text("\n".join(client._lines) + "\n", encoding="utf-8")


if __name__ == "__main__":
	raise SystemExit(main())
