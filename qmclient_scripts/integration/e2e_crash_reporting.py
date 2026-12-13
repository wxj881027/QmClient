"""Windows 结构化异常报告与退出的真实进程回归。"""

from __future__ import annotations

import ctypes
import sys
from collections.abc import Iterator
from contextlib import contextmanager
from ctypes import wintypes
from unittest import SkipTest

try:
	from qmclient_scripts.integration.process_harness import Process, ProcessEnvironment
except ModuleNotFoundError:
	from process_harness import Process, ProcessEnvironment  # type: ignore[no-redef]


def _require_windows_crashdump(env: ProcessEnvironment) -> None:
	if sys.platform != "win32":
		raise SkipTest("structured exception reporting requires Windows")
	if "EXCEPTION_HANDLING:BOOL=OFF" in (env.build_dir / "CMakeCache.txt").read_text(encoding="utf-8"):
		raise SkipTest("structured exception reporting is disabled in this build")


@contextmanager
def _wait_for_monitor(client: Process) -> Iterator[None]:
	"""在客户端仍存活时持有对应监视器句柄，等它结束后再检查文件。"""
	prefix = "crashdump: exit monitor started (pid="
	line = client.wait_for(lambda value: value.startswith(prefix), "exit monitor", 10)
	pid = int(line.removeprefix(prefix).removesuffix(")"))
	kernel = ctypes.WinDLL("kernel32", use_last_error=True)
	kernel.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
	kernel.OpenProcess.restype = wintypes.HANDLE
	kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
	kernel.GetExitCodeProcess.argtypes = [wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD)]
	kernel.CloseHandle.argtypes = [wintypes.HANDLE]
	handle = kernel.OpenProcess(0x101000, False, pid)  # SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION
	if not handle:
		raise ctypes.WinError(ctypes.get_last_error())
	try:
		if kernel.WaitForSingleObject(handle, 0) != 258:
			raise AssertionError("monitor exited before the client")
		yield
		if kernel.WaitForSingleObject(handle, 10000) != 0:
			raise TimeoutError("exit monitor did not finish")
		status = wintypes.DWORD()
		if not kernel.GetExitCodeProcess(handle, ctypes.byref(status)) or status.value != 0:
			raise AssertionError(f"exit monitor failed: {status.value}")
	finally:
		kernel.CloseHandle(handle)


def scenario_heap_exit_without_handler(env: ProcessEnvironment) -> None:
	"""录制期间用堆损坏退出码直接结束客户端，验证补报和下一次启动的配置读取。"""
	_require_windows_crashdump(env)
	hidden = {"QMCLIENT_TEST_HIDE_DIALOG": "1"}
	env.start_server()
	client = env.start_client(["qm_steam_auto_launch 0", "cl_auto_demo_record 1", "cl_auto_race_record 0", "cl_replays 1"], env=hidden)
	client.wait_for(lambda line: "Recording to '" in line and "replay_tmp_" in line, "replay recording", 15)
	client.command("say qm_exit_recorders_active")
	client.wait_for(lambda line: line.startswith("chat/all:") and "qm_exit_recorders_active" in line, "round trip after recording started", 10)
	with _wait_for_monitor(client):
		client.terminate_with_status(0xC0000374)
	client.stop()
	dump_dir = env.path("dumps", "QmClient_Crash")
	reports = list(dump_dir.glob("*_fatal_report.txt"))
	if len(reports) != 1:
		raise AssertionError(f"expected one fallback report: {reports}")
	content = reports[0].read_text(encoding="utf-8")
	for field in ("Report type: fatal-crash", "Exit code: 0xC0000374 (STATUS_HEAP_CORRUPTION)", "Main thread phase:", "Recorders: manual=0 auto=1 race=0 replay=1", "Game version:"):
		if field not in content:
			raise AssertionError(f"missing {field!r} in fallback report: {content}")
	if list(dump_dir.glob("*_fatal_dump.dmp")):
		raise AssertionError("an exit-only report must not synthesize a minidump")

	# 禁止测试弹窗时，启用启动提示会走到拉起失败日志。默认关闭则只提示文件位置。
	for enabled, expected in ((0, "pending crash report kept on disk"), (1, "failed to launch pending report")):
		client = env.start_client(["qm_steam_auto_launch 0", f"qm_crash_report_on_startup {enabled}"], connect=False, env=hidden)
		client.wait_for(lambda line: line.startswith(f"crash_reporter: {expected}"), "pending crash report policy", 10)
		with _wait_for_monitor(client):
			client.command("quit")
			if client.wait_for_exit(15) != 0:
				raise AssertionError("normal client shutdown failed")
		client.stop()
	if list(dump_dir.glob("*_fatal_report.txt")) != reports or reports[0].read_text(encoding="utf-8") != content or list(dump_dir.glob("*_exit_report.txt")):
		raise AssertionError("normal exits must preserve the previous report")


def scenario_shutdown_watchdog_exit_report(env: ProcessEnvironment) -> None:
	"""真实清理超时保持退出码 0，单独记录看门狗强制退出。"""
	_require_windows_crashdump(env)
	client = env.start_client(
		["qm_steam_auto_launch 0", "--qm-test-shutdown-cleanup-stall"],
		connect=False,
		env={"QMCLIENT_TEST_HIDE_DIALOG": "1"},
	)
	with _wait_for_monitor(client):
		client.command("quit")
		client.wait_for(lambda line: "qm test final cleanup stalled" in line, "injected cleanup stall", 10)
		if client.wait_for_exit(18) != 0:
			raise AssertionError("shutdown watchdog changed the normal exit status")
	dump_dir = env.path("dumps", "QmClient_Crash")
	reports = list(dump_dir.glob("*_exit_report.txt"))
	if len(reports) != 1 or list(dump_dir.glob("*_fatal_report.txt")):
		raise AssertionError(f"expected only a forced exit report: {reports}")
	content = reports[0].read_text(encoding="utf-8")
	if "Shutdown watchdog timed out" not in content or "Main thread phase: shutdown" not in content:
		raise AssertionError(f"shutdown evidence missing: {content}")


def scenario_fatal_exception_exits_without_hang(env: ProcessEnvironment) -> None:
	"""真实 Windows 异常写完本地报告与转储后退出，不再卡在在线符号处理中。"""
	_require_windows_crashdump(env)
	env.start_client(
		["qm_steam_auto_launch 0", "--qm-test-main-thread-exception"],
		connect=False,
		env={"QMCLIENT_TEST_HIDE_DIALOG": "1"},
		startup_timeout=None,
	)
	env.client.wait_for(lambda line: line == "test/crashdump: raising_noncontinuable_access_violation", "injected structured exception", 30)
	code = env.client.wait_for_exit(30)
	if code == 0:
		raise AssertionError("fatal exception unexpectedly exited successfully")
	dump_dir = env.path("dumps", "QmClient_Crash")
	reports = list(dump_dir.glob("*_fatal_report.txt"))
	if len(reports) != 1:
		raise AssertionError(f"expected one local fatal report: {reports}")
	content = reports[0].read_text(encoding="utf-8", errors="replace")
	if "0xC0000005" not in content or "Fallback minidump written: yes" not in content:
		raise AssertionError(f"original exception or minidump result missing: {content}")
	if not reports[0].with_name(reports[0].name + ".confirmed").is_file():
		raise AssertionError("unhandled exception filter did not confirm the fatal report")
	dumps = list(dump_dir.glob("*_fatal_dump.dmp"))
	if len(dumps) != 1:
		raise AssertionError(f"expected one fatal minidump: {dumps}")
	with dumps[0].open("rb") as dump:
		if dump.read(4) != b"MDMP":
			raise AssertionError("fatal dump is not a minidump")
	hangs = list(dump_dir.glob("*hang_report_*.txt")) + list(dump_dir.glob("*hang_dump_*.dmp"))
	if hangs:
		raise AssertionError(f"fatal exception also produced a hang report: {hangs}")
