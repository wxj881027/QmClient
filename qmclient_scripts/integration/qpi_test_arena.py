"""QPI 隔离桌面、回环服、进程和逐拍采样工具。"""
from __future__ import annotations

import csv
import ctypes as ct
import math
import os
import socket
import subprocess
import time
import uuid
from contextlib import ExitStack, contextmanager
from ctypes import wintypes as win
from pathlib import Path

from qmclient_scripts.integration.e2e_map_loading import _EMPTY_NAME, _write_map_datafile
from qmclient_scripts.integration.e2e_windows_background import WAIT_TIMEOUT, ProcessInfo, StartupInfo, Windows, require
from qmclient_scripts.runtime_diagnostics import server_inputs

ROOT = Path(__file__).resolve().parents[2]


def write_tiles(path: Path, width: int, height: int, tiles: bytearray) -> None:
	_write_map_datafile(path, [
		(0, 0, [1]),
		(4, 0, [3, 0, 0, 100, 100, 0, 1, 0, 0, 0, 0, 0, *_EMPTY_NAME]),
		(5, 0, [0, 2, 0, 3, width, height, 1, 255, 255, 255, 255, -1, 0, -1, 0, *_EMPTY_NAME, -1, -1, -1, -1, -1]),
	], [bytes(tiles)])


class LocalProcess:
	def __init__(self, api: Windows, info: ProcessInfo, root: Path, pipe: str, server: bool):
		self.api = api
		self.info = info
		self.root = root
		self.path = rf"\\.\pipe\{pipe}"
		self.pipe = None
		self.server = server

	def until(self, check, description, timeout=15):
		until = time.monotonic() + timeout
		while time.monotonic() < until:
			if self.api.wait(self.info.process, 0) != WAIT_TIMEOUT:
				raise RuntimeError(f"{self.root.name} 在等待 {description} 时退出")
			result = check()
			if result:
				return result
			time.sleep(.02)
		raise TimeoutError(f"{self.root.name} 等待 {description} 超时")

	def log(self) -> str:
		try:
			return (self.root / "game.log").read_text(encoding="utf-8", errors="replace")
		except FileNotFoundError:
			return ""

	def expect(self, text: str, count=1, timeout=15) -> None:
		self.until(lambda: self.log().count(text) >= count, text, timeout)

	def command(self, value: str) -> None:
		def connect():
			try:
				self.pipe = open(self.path, "w", buffering=1, encoding="utf-8")
				return True
			except FileNotFoundError:
				return False

		if self.pipe is None:
			self.until(connect, "命令管道", 10)
		self.pipe.write(value + "\n")

	def set_value(self, key: str, value: int) -> None:
		text = f"config: Value: {value}\n"
		count = self.log().count(text)
		self.command(f"{key} {value}")
		self.command(key)
		self.expect(text, count + 1, 5)

	def close(self, success: bool) -> None:
		api, process = self.api, self.info
		try:
			if api.wait(process.process, 0) == WAIT_TIMEOUT:
				if self.pipe is not None or (success and "fifo: Created named pipe" in self.log()):
					try:
						self.command("shutdown" if self.server else "quit")
					except OSError:
						if success:
							raise
				if api.wait(process.process, 12000 if self.pipe else 200) == WAIT_TIMEOUT and success:
					raise TimeoutError(f"{self.root} 退出超时")
			code = win.DWORD()
			require(api.exit_code(process.process, ct.byref(code)))
			if code.value and success:
				raise RuntimeError(f"{self.root} 退出码 {code.value:#x}")
		finally:
			try:
				if self.pipe:
					try:
						self.pipe.close()
					except OSError:
						if success:
							raise
			finally:
				if api.wait(process.process, 0) == WAIT_TIMEOUT:
					api.terminate(process.process, 2)
					api.wait(process.process, 3000)
				api.close(process.thread)
				api.close(process.process)


@contextmanager
def launch(api: Windows, name: str, binary: Path, root: Path, args: list[str], server=False):
	# 官方列表在代理失败时可能直连重试。把列表源也限定在本次测试占用、未监听的回环地址，避免网络任务扰动帧间隔。
	with socket.socket() as reserved:
		reserved.bind(("127.0.0.1", 0))
		origin = f"http://127.0.0.1:{reserved.getsockname()[1]}"
		with _launch(api, name, binary, root, args, server, origin) as process:
			yield process


@contextmanager
def _launch(api: Windows, name: str, binary: Path, root: Path, args: list[str], server: bool, origin: str):
	root.mkdir(exist_ok=True)
	pipe = "qm_interaction_" + uuid.uuid4().hex
	env = {key: value for key, value in os.environ.items() if not key.upper().startswith("QMCLIENT_TEST_")}
	env["QMCLIENT_TEST_HIDE_DIALOG"] = "1"
	env.update(HTTP_PROXY=origin, HTTPS_PROXY=origin, ALL_PROXY=origin, NO_PROXY="127.0.0.1,localhost")
	if server:
		env[server_inputs.ENV_KEY] = root.as_posix()
		env["QMCLIENT_TEST_SERVER_FLIGHT"] = "1"
		(root / "storage.cfg").write_text(f"add_path .\nadd_path {binary.parent / 'data'}\n", encoding="utf-8")
	else:
		env["QMCLIENT_TEST_STORAGE_ROOT"] = str(root)
		env["QMCLIENT_TEST_SERVERLIST_ORIGIN"] = origin
	env_block = ct.create_unicode_buffer("".join(f"{key}={env[key]}\0" for key in sorted(env, key=str.upper)) + "\0")
	command = ct.create_unicode_buffer(subprocess.list2cmdline([
		str(binary), *args, "logfile game.log", ("sv_input_fifo " if server else "cl_input_fifo ") + pipe,
	]))
	startup, info = StartupInfo(), ProcessInfo()
	startup.cb, startup.lpDesktop = ct.sizeof(startup), name
	flags = subprocess.CREATE_NO_WINDOW | 0x400
	require(api.launch(str(binary), command, None, None, False, flags, env_block, str(root), ct.byref(startup), ct.byref(info)))
	process = LocalProcess(api, info, root, pipe, server)
	success = False
	try:
		yield process
		success = True
	finally:
		process.close(success)


@contextmanager
def arena(build: Path, root: Path, write_map):
	api = Windows()
	name = "QmInteraction_" + uuid.uuid4().hex
	with ExitStack() as scope:
		desktop = require(api.create_desktop(name, None, None, 0, 0x01 | 0x02 | 0x04 | 0x40 | 0x80, None))
		scope.callback(api.close_desktop, desktop)
		write_map(root / "server/maps/QmInteraction.map")
		server = scope.enter_context(launch(api, name, build / "DDNet-Server.exe", root / "server", [
			"sv_register 0", "bindaddr 127.0.0.1", "sv_ipv4only 1", "sv_port 0", "sv_sixup 0", "sv_map QmInteraction",
			"sv_port_file local-port", "sv_max_clients 4", "sv_dnsbl 0",
		], True))
		server.expect("qm/server-inputs: enabled")

		def get_port():
			path = server.root / "local-port"
			if path.is_file():
				value = path.read_text(encoding="utf-8").strip()
				if value.isdecimal() and 1 <= int(value) <= 65535:
					return int(value)
			return None

		port = server.until(get_port, "本地监听端口")
		yield scope, api, name, desktop, server, port


def rows(path: Path, complete=False):
	with path.open(encoding="utf-8-sig", newline="") as stream:
		values = list(csv.reader(stream))
	if len(values) < (3 if complete else 2):
		raise ValueError(f"{path} 缺少数据")
	if complete:
		trailer = values.pop()
		if trailer != ["end", str(len(values) - 1)]:
			raise ValueError(f"{path} 记录不完整，无法比较")
	names = values[0]
	if len(set(names)) != len(names):
		raise ValueError(f"{path} 表头重名")
	result = [{k: float(v) for k, v in zip(names, row, strict=True)} for row in values[1:]]
	if any(not math.isfinite(value) for row in result for value in row.values()):
		raise ValueError(f"{path} 存在非有限值")
	return result


def distribution(samples):
	values = sorted(samples)
	if not values:
		return {"n": 0}
	result = {"n": len(values)}
	for name, p in (("p50", .5), ("p95", .95), ("p99", .99), ("max", 1)):
		result[name] = round(values[math.ceil(len(values) * p) - 1], 5)
	return result


def isolated_build(directory: Path) -> Path:
	build = directory.resolve(strict=True)
	cache = (build / "CMakeCache.txt").read_text(encoding="utf-8").splitlines()
	if not build.is_relative_to(ROOT) or "QMCLIENT_TEST_STORAGE:BOOL=ON" not in cache or "QMCLIENT_PORTABLE:BOOL=OFF" not in cache:
		raise ValueError("需要当前工作树下开启 QMCLIENT_TEST_STORAGE 的非便携测试构建")
	source, = (Path(line.partition("=")[2]).resolve() for line in cache if line.startswith("CMAKE_HOME_DIRECTORY:INTERNAL="))
	if source != ROOT or any((build / exe).resolve(strict=True).parent != build for exe in ("DDNet.exe", "DDNet-Server.exe")):
		raise ValueError("客户端和服务器必须属于当前工作树的同一测试构建")
	tmp = ROOT / "tmp"
	tmp.mkdir(exist_ok=True)
	if tmp.resolve() != tmp:
		raise ValueError("不能把测试目录重定向到工作树外")
	return build
