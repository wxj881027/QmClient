#!/usr/bin/env python3
"""验证 Windows Setup 覆盖旧安装、清理旧随包文件及卸载保留用户文件。"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import uuid
from pathlib import Path

from windows_setup_ui import assert_setup_completion_page, assert_setup_directory_page, assert_setup_launch_failure, assert_setup_task_defaults

REPO_ROOT = Path(__file__).resolve().parents[2]
OBSOLETE_BUNDLED_FILES = (
	"data/qmclient/font_catalog.json",
	"data/qmclient/chat_emojis/agree.png",
	"data/qmclient/chat_emojis/angry.png",
	"data/qmclient/chat_emojis/awkward.png",
	"data/qmclient/chat_emojis/cute.png",
	"data/qmclient/chat_emojis/dead.png",
	"data/qmclient/chat_emojis/hehe.png",
	"data/qmclient/chat_emojis/insult.png",
	"data/qmclient/chat_emojis/kneel.png",
	"data/qmclient/chat_emojis/love.png",
	"data/qmclient/chat_emojis/no.png",
	"data/qmclient/chat_emojis/oppose.png",
	"data/qmclient/chat_emojis/question.png",
	"data/qmclient/chat_emojis/shocked.png",
	"data/qmclient/chat_emojis/smell.png",
	"data/qmclient/chat_emojis/support.png",
	"data/qmclient/chat_emojis/surrender.png",
	"data/qmclient/friendlinks/ddnet.png",
	"data/qmclient/friendlinks/ddrace.png",
	"data/qmclient/friendlinks/ddstats.png",
	"data/qmclient/friendlinks/qmclient.png",
	"data/qmclient/friendlinks/shengyan.png",
	"data/qmclient/friendlinks/teedata.png",
	"data/audio/qm_festive_haoyunlai.mp3",
	"data/qmclient/icons/qm_icons_regular_msdf.json",
	"data/qmclient/icons/qm_icons_regular_msdf.png",
	"data/qmclient/icons/qm_icons_bold_msdf.json",
	"data/qmclient/icons/qm_icons_bold_msdf.png",
	"data/qmclient/icons/qm_icons_light_msdf.json",
	"data/qmclient/icons/qm_icons_light_msdf.png",
	"data/qmclient/icons/qm_icons_fill_msdf.json",
	"data/qmclient/icons/qm_icons_fill_msdf.png",
	"data/shader/textured_msdf.frag",
	"data/shader/textured_msdf.vert",
	"data/shader/vulkan/textured_msdf.frag",
	"data/shader/vulkan/textured_msdf.vert",
	"data/shader/vulkan/textured_msdf.frag.spv",
	"data/shader/vulkan/textured_msdf.vert.spv",
	"data/fonts/霞鹜文楷/LXGWWenKai-Regular.ttf",
	"data/fonts/Phosphor/Phosphor-Duotone.ttf",
	"data/qmclient/icons/qm_icons_duotone_msdf.json",
	"data/qmclient/icons/qm_icons_duotone_msdf.png",
)
MEDIA_HOOK_FILES = (
	"qm-nmt-helper.exe",
	"qm-nmt-hook64.dll",
	"qm-nmt-bootstrap.dll",
	"qm-soda-helper.exe",
	"qm-music-helper.exe",
)
TOOL_FILES = (
	"config_retrieve.exe",
	"config_store.exe",
	"demo_extract_chat.exe",
	"dilate.exe",
	"map_convert_07.exe",
	"map_diff.exe",
	"map_extract.exe",
	"map_find_env.exe",
	"map_generator.exe",
	"map_optimize.exe",
	"map_replace_area.exe",
	"map_replace_image.exe",
	"map_resave.exe",
	"map_test.exe",
	"stun.exe",
	"twping.exe",
	"unicode_confusables.exe",
	"uuid.exe",
)


def run_process(arguments: list[str], env: dict[str, str] | None = None) -> None:
	completed = subprocess.run(arguments, check=False, timeout=180, env=env)
	if completed.returncode != 0:
		raise RuntimeError(f"installer exited with {completed.returncode}: {arguments[0]}")


def wait_for_removed(path: Path, timeout: float = 30.0) -> None:
	deadline = time.monotonic() + timeout
	while time.monotonic() < deadline:
		if not path.exists():
			return
		time.sleep(0.1)
	raise AssertionError(f"uninstaller left an installed file behind: {path}")


def host_temp_root(workspace: Path) -> Path:
	# 仓库内可执行文件在部分受限/沙箱环境会以低完整性运行，无法写 HKCU 和
	# 开始菜单。安装器、安装目录和 TEMP 都必须放到仓库外，才能覆盖真实用户路径。
	candidates = [os.environ.get("TEMP"), os.environ.get("TMP")]
	local = os.environ.get("LOCALAPPDATA")
	if local:
		candidates.append(str(Path(local) / "Temp"))
	candidates.append(tempfile.gettempdir())
	candidates.append(str(Path(os.environ.get("SystemDrive", "C:")) / "Windows" / "Temp"))
	for candidate in candidates:
		if not candidate:
			continue
		root = (Path(candidate) / "QmClient-Setup-Tests" / f"{workspace.name}-{uuid.uuid4().hex[:8]}").resolve()
		if root == REPO_ROOT or REPO_ROOT in root.parents:
			continue
		try:
			root.mkdir(parents=True, exist_ok=True)
		except OSError:
			continue
		return root
	raise RuntimeError("no writable temporary directory outside the repository")


def stage_setup(setup: Path, root: Path, name: str) -> Path:
	setup = setup.resolve(strict=True)
	staged = root / name
	staged.parent.mkdir(parents=True, exist_ok=True)
	shutil.copy2(setup, staged)
	if staged.stat().st_size != setup.stat().st_size:
		raise RuntimeError(f"failed to stage Setup executable: {setup}")
	return staged


def smoke_uninstall(install: Path, preserved: dict[str, bytes], temp_root: Path) -> None:
	uninstaller = install / "QmClient-Uninstaller.exe"
	run_process([str(uninstaller), "/SILENT", "/NORESTART"], env=uninstaller_environment(temp_root))
	wait_for_removed(uninstaller)
	wait_for_removed(install / "unins000.exe")
	for name in ("DDNet.exe", "DDNet-Server.exe", "QmClient-Setup.ini"):
		if (install / name).exists():
			raise AssertionError(f"uninstaller left an installed file behind: {name}")
	for name, expected in preserved.items():
		if (install / name).read_bytes() != expected:
			raise AssertionError(f"uninstaller modified a user file: {name}")


def uninstaller_environment(temp_root: Path) -> dict[str, str]:
	# 自绘卸载器会调用 Inno 引擎，临时目录必须与安装目录一样位于仓库外。
	environment = os.environ.copy()
	temp = temp_root / "uninstall-temp"
	temp.mkdir(parents=True, exist_ok=True)
	environment["TEMP"] = str(temp)
	environment["TMP"] = str(temp)
	return environment


def setup_environment(temp_root: Path) -> dict[str, str]:
	# 原生 Setup 会把 Inno 内核解压到 TEMP；该目录同样必须在仓库外。
	environment = os.environ.copy()
	temp = temp_root / "setup-temp"
	temp.mkdir(parents=True, exist_ok=True)
	environment["TEMP"] = str(temp)
	environment["TMP"] = str(temp)
	return environment


def file_digest(path: Path) -> str:
	with path.open("rb") as source:
		return hashlib.file_digest(source, "sha256").hexdigest()


def smoke_setup_fresh_storage_config(current: Path, payload: Path, workspace: Path, temp_root: Path) -> None:
	# 使用与升级场景相同的独立 SetupAppId，先卸载再继续后续场景。
	install = temp_root / "fresh-installed"
	run_process([str(current), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/NOICONS", f"/DIR={install}", f"/LOG={workspace / 'fresh-install.log'}"], env=setup_environment(temp_root))
	expected = (payload / "storage.cfg").read_bytes()
	if (install / "storage.cfg").read_bytes() != expected:
		raise AssertionError("fresh installation did not include the default storage.cfg")
	if not (install / "QmClient-Uninstaller.exe").is_file():
		raise AssertionError("fresh installation did not include the native uninstaller")
	for name in MEDIA_HOOK_FILES:
		if not (install / name).is_file():
			raise AssertionError(f"fresh installation did not include the default media component: {name}")
	for name in TOOL_FILES:
		if (install / name).exists():
			raise AssertionError(f"fresh installation included an unselected command-line tool: {name}")
	smoke_uninstall(install, {"storage.cfg": expected}, temp_root)


def smoke_setup_upgrade(previous: Path, current: Path, payload: Path, workspace: Path, temp_root: Path) -> None:
	# 编译输入须使用独立 SetupAppId，不能修改正式安装的卸载登记。
	install = temp_root / "installed"
	user_storage = b"# user-owned storage configuration\nadd_path user-profile\nadd_path $DATADIR\n"
	# 在执行安装前固定完整载荷清单；同一清单用于覆盖升级与卸载验证。
	payload_hashes = {path.relative_to(payload).as_posix(): file_digest(path) for path in sorted(payload.rglob("*")) if path.is_file()}
	if not payload_hashes:
		raise AssertionError("Setup payload contains no files")
	for required in (
		"storage.cfg",
		"DDNet.exe",
		"DDNet-Server.exe",
		"QmClient-Uninstaller.exe",
		"data/shader/vulkan/procedural_ring.vert.spv",
		"data/shader/vulkan/procedural_ring.frag.spv",
	):
		if required not in payload_hashes:
			raise AssertionError(f"Setup payload is missing required runtime file: {required}")
	for required in MEDIA_HOOK_FILES:
		if required not in payload_hashes:
			raise AssertionError(f"Setup payload is missing default media component: {required}")
	for required in TOOL_FILES:
		if required not in payload_hashes:
			raise AssertionError(f"Setup payload is missing optional command-line tool: {required}")
	# 默认安装包含音乐联动组件，不包含 tools 任务里的命令行工具。
	installed_hashes = {name: value for name, value in payload_hashes.items() if name not in TOOL_FILES}
	(workspace / "payload-sha256.json").write_text(json.dumps(payload_hashes, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
	print(f"verifying {len(installed_hashes)} default-installed files from {len(payload_hashes)} payload files, including {sum(name.endswith('.spv') for name in installed_hashes)} Vulkan shaders", flush=True)
	assert_setup_directory_page(current, install, override=True)
	print("PASS first-install directory page", flush=True)
	for executable, name in ((previous, "previous"), (current, "current")):
		if name == "current":
			assert_setup_directory_page(current, install, override=False)
			print("PASS upgrade directory page and previous path", flush=True)
			if not (install / "QmClient-Setup.ini").is_file():
				raise AssertionError("previous Setup did not create the installed marker")
			# 损坏旧载荷中的同名文件，证明每项都由本次 Setup 实际覆盖。
			for relative in installed_hashes:
				old_path = install / relative
				if relative != "storage.cfg" and old_path.is_file():
					old_path.write_bytes(b"old payload file to replace")
			for relative in OBSOLETE_BUNDLED_FILES:
				old_resource = install / relative
				old_resource.parent.mkdir(parents=True, exist_ok=True)
				old_resource.write_bytes(b"obsolete bundled resource")
			(install / "storage.cfg").write_bytes(user_storage)
			(install / "user-owned.txt").write_bytes(b"preserve this file")
			(install / "DDNet.old").write_bytes(b"legacy client backup")
			(install / "settings.old").write_bytes(b"preserve user backup")
			old_asset = install / "data/qmclient/gui_logo.png"
			old_asset.write_bytes(b"old asset to replace")
		task_argument = ["/TASKS=mediahooks"] if name == "current" else []
		run_process([str(executable), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/NOICONS", *task_argument, f"/DIR={install}", f"/LOG={workspace / (name + '.log')}"], env=setup_environment(temp_root))
		if name == "current":
			if (install / "DDNet.old").exists():
				raise AssertionError("successful upgrade left the legacy client backup")
			if (install / "settings.old").read_bytes() != b"preserve user backup":
				raise AssertionError("upgrade changed an unrelated .old file")
	assert_setup_completion_page(current, install)
	print("PASS completion page shows the installation result and completion actions", flush=True)
	for relative, expected_digest in installed_hashes.items():
		installed_path = install / relative
		if not installed_path.is_file():
			raise AssertionError(f"upgrade did not install {relative}")
		if relative == "storage.cfg":
			if installed_path.read_bytes() != user_storage:
				raise AssertionError("upgrade replaced the user storage configuration")
			continue
		if file_digest(installed_path) != expected_digest:
			raise AssertionError(f"upgrade did not replace {relative}")
	for relative in TOOL_FILES:
		if (install / relative).exists():
			raise AssertionError(f"upgrade kept an unselected command-line tool: {relative}")
	for relative in OBSOLETE_BUNDLED_FILES:
		if (install / relative).exists():
			raise AssertionError(f"obsolete bundled resource survived Setup upgrade: {relative}")
	if (install / "user-owned.txt").read_bytes() != b"preserve this file":
		raise AssertionError("upgrade changed a user-owned file")
	smoke_uninstall(install, {
		"storage.cfg": user_storage,
		"user-owned.txt": b"preserve this file",
		"settings.old": b"preserve user backup",
	}, temp_root)

	assert_setup_directory_page(current, temp_root / "reinstalled", override=True)
	print("PASS reinstall directory page", flush=True)


def smoke_setup_with_tools(current: Path, payload: Path, workspace: Path, temp_root: Path) -> None:
	install = temp_root / "installed-tools"
	payload_hashes = {path.relative_to(payload).as_posix(): file_digest(path) for path in sorted(payload.rglob("*")) if path.is_file()}
	run_process([
		str(current), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/NOICONS",
		"/TASKS=mediahooks,tools", f"/DIR={install}", f"/LOG={workspace / 'tools-install.log'}",
	], env=setup_environment(temp_root))
	for relative, expected_digest in payload_hashes.items():
		installed_path = install / relative
		if not installed_path.is_file():
			raise AssertionError(f"tools installation did not include {relative}")
		if relative != "storage.cfg" and file_digest(installed_path) != expected_digest:
			raise AssertionError(f"tools installation did not match payload: {relative}")
	smoke_uninstall(install, {"storage.cfg": (payload / "storage.cfg").read_bytes()}, temp_root)
	print(f"PASS full payload installation with tools ({len(payload_hashes)} files)", flush=True)


def main() -> int:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--previous", type=Path, required=True)
	parser.add_argument("--current", type=Path, required=True)
	parser.add_argument("--payload", type=Path, required=True)
	parser.add_argument("--workspace", type=Path, help="workspace-local isolated test output directory")
	args = parser.parse_args()
	if sys.platform != "win32":
		parser.error("Windows is required")
	workspace = args.workspace.resolve() if args.workspace else REPO_ROOT / "tmp" / f"setup-upgrade-{uuid.uuid4().hex}"
	if REPO_ROOT not in workspace.parents:
		parser.error("--workspace must be inside the current repository")
	workspace.mkdir(parents=True, exist_ok=True)
	temp_root = host_temp_root(workspace)
	current = stage_setup(args.current, temp_root, "current-QmClient-Setup.exe")
	previous = stage_setup(args.previous, temp_root, "previous-QmClient-Setup.exe")
	print(f"artifacts: {workspace}", flush=True)
	print(f"host test root: {temp_root}", flush=True)
	assert_setup_launch_failure(current, temp_root)
	print("PASS native setup launch failure cleans staging and hides the absent log", flush=True)
	assert_setup_task_defaults(current, temp_root / "task-defaults")
	print("PASS media hooks checked and command-line tools unchecked by default", flush=True)
	smoke_setup_fresh_storage_config(current, args.payload.resolve(strict=True), workspace, temp_root)
	smoke_setup_upgrade(previous, current, args.payload.resolve(strict=True), workspace, temp_root)
	smoke_setup_with_tools(current, args.payload.resolve(strict=True), workspace, temp_root)
	print("Setup install, upgrade and uninstall: passed")
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
