#!/usr/bin/env python3
"""构建 Windows 便携客户端，确认编译期间输入稳定，并在独立目录实测启动和设置恢复。"""

from __future__ import annotations

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

if __package__:
	from .process_harness import Process
else:
	from process_harness import Process

ROOT = Path(__file__).resolve().parents[2]
TEMPLATE = ROOT / "qmclient_scripts/portable/storage.cfg"


def input_state(root: Path) -> dict[Path, tuple[int, int]]:
	# Ninja 在一轮开始时解析依赖，编译中途修改公共头可能使不同对象使用不同的类布局。
	files = [root / name for name in ("CMakeLists.txt", "Cargo.toml", "Cargo.lock")]
	for name in ("src", "cmake", "datasrc", "scripts", "data/shader"):
		for folder, _, names in os.walk(root / name):
			files.extend(Path(folder) / name for name in names if not name.endswith(".pyc"))
	state = {}
	for path in files:
		try:
			info = path.stat()
		except FileNotFoundError:
			continue
		state[path] = (info.st_mtime_ns, info.st_size)
	return state


def build_stable(directory: Path, jobs: int, logs: Path) -> None:
	command = [str(ROOT / "qmclient_scripts/cmake-windows.cmd"), "--build", str(directory), "--target", "game-client", "-j", str(jobs)]
	for attempt in range(1, 5):
		before = input_state(ROOT)
		log = logs / f"build-{attempt}.log"
		print(f"Building game-client ({attempt}/4), log {log}", flush=True)
		with log.open("wb") as output:
			result = subprocess.run(command, cwd=ROOT, stdout=output, stderr=subprocess.STDOUT)
		after = input_state(ROOT)
		subprocess.run([sys.executable, str(ROOT / "qmclient_scripts/build_summary.py"), "--log", str(log)], cwd=ROOT, check=False)
		if before == after:
			result.check_returncode()
			return
		changed = {p for p in before.keys() | after.keys() if before.get(p) != after.get(p)}
		print(f"{len(changed)} inputs changed during compilation, including {min(changed)}. Rechecking dependencies.", flush=True)
	raise RuntimeError("Build inputs kept changing. The resulting executable may mix incompatible objects.")


def digest(path: Path) -> str:
	with path.open("rb") as stream:
		checksum = hashlib.sha256()
		for chunk in iter(lambda: stream.read(1024 * 1024), b""):
			checksum.update(chunk)
		return checksum.hexdigest()


def boot(directory: Path, logs: Path, restore: bool, screenshot: bool) -> None:
	args = [str(directory / "DDNet.exe"), "gfx_fullscreen 0", "gfx_screen_width 960", "gfx_screen_height 540",
		"cl_show_welcome 0", "qm_steam_auto_launch 0", "qm_websocket_url disabled", "cl_save_settings 1"]
	env = {"QMCLIENT_TEST_STORAGE_ROOT": "", "APPDATA": str(directory / "appdata"), "LOCALAPPDATA": str(directory / "local")}
	client = Process("client", args, directory, fifo_command="cl_input_fifo", pipe_prefix=f"qmboot_{logs.name}_", env=env)
	try:
		print(client.wait_for(lambda line: line.startswith("client: version"), "client startup", 60), flush=True)
		client.command("echo qm_profile_ready")
		client.wait_for(lambda line: "qm_profile_ready" in line, "responsive console", 15)
		if restore:
			client.command("player_name")
			client.wait_for(lambda line: "QmPortableTest" in line, "restored player name", 10)
		else:
			client.command("player_name QmPortableTest")
			client.command("qm_qpi 1")
		if screenshot:
			print(client.take_screenshot("portable"), flush=True)
		client.command("quit")
		if client.wait_for_exit(20) != 0:
			raise RuntimeError("Portable client did not exit normally")
	finally:
		client.stop()
		(logs / ("restore.log" if restore else "startup.log")).write_text("\n".join(client._lines), encoding="utf-8")
	settings = (directory / "profile/qmclient/settings.cfg").read_text(encoding="utf-8-sig")
	if "QmPortableTest" not in settings or "qm_qpi 1" not in settings.splitlines():
		raise RuntimeError("Portable client did not preserve the test settings")


def verify(build: Path, logs: Path, screenshot: bool) -> None:
	# 不复制玩家的 profile、启动脚本或自定义存储路径，避免验证写入真实用户目录。
	exe = build / "DDNet.exe"
	expected = digest(exe)
	with tempfile.TemporaryDirectory(prefix="client-", dir=logs) as tmp:
		directory = Path(tmp)
		shutil.copy2(exe, directory)
		for pattern in ("*.dll", "qm-*-helper.exe"):
			for file in build.glob(pattern):
				shutil.copy2(file, directory)
		shutil.copytree(build / "data", directory / "data")
		shutil.copy2(TEMPLATE, directory / "storage.cfg")
		if digest(directory / exe.name) != expected:
			raise RuntimeError("Executable changed during copy")
		boot(directory, logs, False, screenshot)
		boot(directory, logs, True, False)
		for path in (directory / "profile/screenshots").glob("*.png"):
			shutil.copy2(path, logs)
	if digest(exe) != expected:
		raise RuntimeError("Executable changed during verification")
	print(f"Portable startup, settings, restart and shutdown passed. SHA256 {expected}")


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("build_dir", type=Path)
	parser.add_argument("--jobs", type=int, default=4)
	parser.add_argument("--verify-only", action="store_true")
	parser.add_argument("--screenshot", action="store_true")
	args = parser.parse_args()
	build = args.build_dir.resolve(strict=True)
	cache = (build / "CMakeCache.txt").read_text(encoding="utf-8").splitlines()
	if "QMCLIENT_PORTABLE:BOOL=ON" not in cache or "QMCLIENT_TEST_STORAGE:BOOL=OFF" not in cache:
		parser.error("Expected a portable build with test storage disabled")
	if not build.is_relative_to(ROOT) or args.jobs < 1:
		parser.error("Expected a workspace build and positive job count")
	(ROOT / "tmp").mkdir(exist_ok=True)
	logs = Path(tempfile.mkdtemp(prefix="portable-", dir=ROOT / "tmp"))
	print(f"Logs {logs}", flush=True)
	if not args.verify_only:
		build_stable(build, args.jobs, logs)
		if not (build / "storage.cfg").exists():
			with (build / "storage.cfg").open("xb") as output:
				output.write(TEMPLATE.read_bytes())
	verify(build, logs, args.screenshot)
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
