#!/usr/bin/env python3
"""验证 Windows Setup 覆盖旧安装、清理旧随包文件及卸载保留用户文件。"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import subprocess
import sys
import time
import uuid
from pathlib import Path

from windows_setup_ui import assert_setup_completion_page, assert_setup_directory_page, assert_setup_launch_failure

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


def smoke_uninstall(install: Path, workspace: Path, preserved: dict[str, bytes]) -> None:
	uninstaller = install / "QmClient-Uninstaller.exe"
	run_process([str(uninstaller), "/SILENT", "/NORESTART"], env=uninstaller_environment(workspace))
	wait_for_removed(uninstaller)
	wait_for_removed(install / "unins000.exe")
	for name in ("DDNet.exe", "DDNet-Server.exe", "QmClient-Setup.ini"):
		if (install / name).exists():
			raise AssertionError(f"uninstaller left an installed file behind: {name}")
	for name, expected in preserved.items():
		if (install / name).read_bytes() != expected:
			raise AssertionError(f"uninstaller modified a user file: {name}")


def uninstaller_environment(workspace: Path) -> dict[str, str]:
	# 自绘卸载器会调用 Inno 引擎；把 TEMP 放到工作区，避免受限账户无法在系统临时目录创建引擎文件。
	environment = os.environ.copy()
	temp = workspace / "uninstall-temp"
	temp.mkdir(parents=True, exist_ok=True)
	environment["TEMP"] = str(temp)
	environment["TMP"] = str(temp)
	return environment


def file_digest(path: Path) -> str:
	with path.open("rb") as source:
		return hashlib.file_digest(source, "sha256").hexdigest()


def smoke_setup_fresh_storage_config(current: Path, payload: Path, workspace: Path) -> None:
	# 使用与升级场景相同的独立 SetupAppId，先卸载再继续后续场景。
	install = workspace / "fresh-installed"
	run_process([str(current), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/NOICONS", f"/DIR={install}", f"/LOG={workspace / 'fresh-install.log'}"])
	expected = (payload / "storage.cfg").read_bytes()
	if (install / "storage.cfg").read_bytes() != expected:
		raise AssertionError("fresh installation did not include the default storage.cfg")
	if not (install / "QmClient-Uninstaller.exe").is_file():
		raise AssertionError("fresh installation did not include the native uninstaller")
	smoke_uninstall(install, workspace, {"storage.cfg": expected})


def smoke_setup_upgrade(previous: Path, current: Path, payload: Path, workspace: Path) -> None:
	# 编译输入须使用独立 SetupAppId，不能修改正式安装的卸载登记。
	install = workspace / "installed"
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
		"qm-nmt-helper.exe",
		"qm-soda-helper.exe",
		"qm-music-helper.exe",
		"qm-nmt-hook64.dll",
		"qm-nmt-bootstrap.dll",
		"data/shader/vulkan/procedural_ring.vert.spv",
		"data/shader/vulkan/procedural_ring.frag.spv",
	):
		if required not in payload_hashes:
			raise AssertionError(f"Setup payload is missing required runtime file: {required}")
	(workspace / "payload-sha256.json").write_text(json.dumps(payload_hashes, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
	print(f"verifying {len(payload_hashes)} payload files, including {sum(name.endswith('.spv') for name in payload_hashes)} Vulkan shaders", flush=True)
	assert_setup_directory_page(current, install, override=True)
	print("PASS first-install directory page", flush=True)
	for executable, name in ((previous, "previous"), (current, "current")):
		if name == "current":
			assert_setup_directory_page(current, install, override=False)
			print("PASS upgrade directory page and previous path", flush=True)
			if not (install / "QmClient-Setup.ini").is_file():
				raise AssertionError("previous Setup did not create the installed marker")
			# 损坏旧载荷中的同名文件，证明每项都由本次 Setup 实际覆盖。
			for relative in payload_hashes:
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
		run_process([str(executable), "/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/NOICONS", f"/DIR={install}", f"/LOG={workspace / (name + '.log')}"])
		if name == "current":
			if (install / "DDNet.old").exists():
				raise AssertionError("successful upgrade left the legacy client backup")
			if (install / "settings.old").read_bytes() != b"preserve user backup":
				raise AssertionError("upgrade changed an unrelated .old file")
	assert_setup_completion_page(current, install)
	print("PASS completion page shows the installation result and completion actions", flush=True)
	for relative, expected_digest in payload_hashes.items():
		installed_path = install / relative
		if not installed_path.is_file():
			raise AssertionError(f"upgrade did not install {relative}")
		if relative == "storage.cfg":
			if installed_path.read_bytes() != user_storage:
				raise AssertionError("upgrade replaced the user storage configuration")
			continue
		if file_digest(installed_path) != expected_digest:
			raise AssertionError(f"upgrade did not replace {relative}")
	for relative in OBSOLETE_BUNDLED_FILES:
		if (install / relative).exists():
			raise AssertionError(f"obsolete bundled resource survived Setup upgrade: {relative}")
	if (install / "user-owned.txt").read_bytes() != b"preserve this file":
		raise AssertionError("upgrade changed a user-owned file")
	smoke_uninstall(install, workspace, {
		"storage.cfg": user_storage,
		"user-owned.txt": b"preserve this file",
		"settings.old": b"preserve user backup",
	})

	assert_setup_directory_page(current, workspace / "reinstalled", override=True)
	print("PASS reinstall directory page", flush=True)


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
	workspace.mkdir(parents=True)
	print(f"artifacts: {workspace}", flush=True)
	assert_setup_launch_failure(args.current.resolve(strict=True), workspace)
	print("PASS native setup launch failure cleans staging and hides the absent log", flush=True)
	smoke_setup_fresh_storage_config(args.current.resolve(strict=True), args.payload.resolve(strict=True), workspace)
	smoke_setup_upgrade(args.previous.resolve(strict=True), args.current.resolve(strict=True), args.payload.resolve(strict=True), workspace)
	print("Setup install, upgrade and uninstall: passed")
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
