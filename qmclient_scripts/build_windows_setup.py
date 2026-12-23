"""编译 Inno 安装内核和原生界面，生成单文件离线 QmClient-Setup.exe。"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import uuid

from package_stdio import configure_stdio

REPO_ROOT = Path(__file__).resolve().parents[1]
INSTALLER_SCRIPT = REPO_ROOT / "qmclient_scripts/installer/QmClient.iss"


def setup_identity(app_id: str | None) -> str:
	if app_id is None:
		match = re.search(r'#define SetupAppId "\{\{([0-9A-Fa-f-]+)\}"', INSTALLER_SCRIPT.read_text(encoding="utf-8"))
		if match is None:
			raise ValueError("missing default SetupAppId in QmClient.iss")
		app_id = match.group(1)
	return str(uuid.UUID(app_id)).upper()


def numeric_version(version: str) -> str:
	match = re.fullmatch(r"(\d+)\.(\d+)(?:-preview\.(\d+))?", version)
	if match is None:
		raise ValueError("version must be X.Y or X.Y-preview.N")
	major, minor, preview = (int(part or 0) for part in match.groups())
	if max(major, minor, preview) > 65535:
		raise ValueError("version components must fit Windows version resources")
	# 同版本预览必须低于正式版，正式版占第三段最大值。
	build = preview or 65535
	return f"{major},{minor},{build},0"


def find_iscc() -> str:
	compiler = shutil.which("iscc") or shutil.which("ISCC")
	if compiler:
		return compiler
	installed = Path(os.environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Inno Setup 6/ISCC.exe"
	if installed.is_file():
		return str(installed)
	raise ValueError("Inno Setup ISCC is required to build the installation engine")


def build_setup(source: Path, output: Path, native_build: Path, version: str, *, compiler: str | None = None, app_id: str | None = None, group_name: str | None = None, jobs: int = 6, output_name: str = "QmClient-Setup.exe") -> Path:
	numeric = numeric_version(version)
	identity = setup_identity(app_id)
	if group_name is None:
		# 开发安装测试使用独立 AppId 时同步隔离开始菜单组，避免覆盖真实安装。
		group_name = "QmClient" if app_id is None else f"QmClient-Test-{identity[:8]}"
	group_name = group_name.strip()
	if not group_name:
		raise ValueError("group_name must not be empty")
	if jobs < 1:
		raise ValueError("jobs must be positive")
	source = source.resolve(strict=True)
	if not source.is_dir() or not (source / "DDNet.exe").is_file():
		raise ValueError("source must contain the prepared normal-client setup payload")
	if not (source / "license.txt").is_file():
		raise ValueError("source must contain license.txt for the installer license page")
	# 安装版从任意位置启动时，SteamAPI_Init 依赖 exe 旁的 steam_appid.txt；
	# 在安装器构建入口强制校验，避免调用方漏传后悄悄产出无法被 Steam 识别的包。
	if not (source / "steam_appid.txt").is_file():
		raise ValueError("source must contain steam_appid.txt for Steam recognition")
	output = output.resolve()
	native_build = native_build.resolve()
	if native_build == output:
		raise ValueError("native build and final output must be separate directories")
	compiler = compiler or find_iscc()
	# ARM64 包只允许装到 ARM64 系统：否则 x64 机器能装上一个跑不起来的客户端。
	setup_arch = "arm64" if output_name.endswith("-arm64.exe") else "x64compatible"
	engine_output = native_build / "engine"
	engine_output.mkdir(parents=True, exist_ok=True)
	# 繁体中文系统用同一份简体文案，只把 LanguageID 改成 $0404 让自动检测命中；
	# 直接改简体文件会让简体系统匹配不上，所以在构建目录里生成副本。
	zh_cn = REPO_ROOT / "qmclient_scripts/installer/QmClient-zh_CN.isl"
	zh_tw = native_build / "QmClient-zh_TW.isl"
	zh_tw.write_text(re.sub(r"(?m)^LanguageID=\$0804\s*$", "LanguageID=$0404", zh_cn.read_text(encoding="utf-8")), encoding="utf-8")
	compiler_arguments = [
		compiler, f"/DSourceDir={source}", f"/DOutputDir={engine_output}", f"/DAppVersion={version}",
		f"/DSetupArch={setup_arch}",
		f"/DZhTwMessages={zh_tw}",
		"/DSetupAppId={{" + identity + "}",
		f"/DSetupAppIdGuid={identity}",
		f"/DSetupGroupName={group_name}",
	]
	compiler_arguments.append(str(INSTALLER_SCRIPT))
	result = subprocess.run(compiler_arguments, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, check=False)
	engine_log = native_build / "engine-compile.log"
	engine_log.write_bytes(result.stdout)
	if result.returncode or b"Warning:" in result.stdout:
		lines = result.stdout.decode("utf-8", errors="replace").splitlines()
		warnings = [line for line in lines[:-20] if "Warning:" in line][-20:]
		diagnostics = "\n".join(warnings + lines[-20:])
		raise RuntimeError(f"Setup engine compilation failed or emitted warnings; see {engine_log}\n{diagnostics}")
	engine = engine_output / "QmClient-Setup.exe"
	if not engine.is_file() or engine.stat().st_size == 0:
		raise RuntimeError("Setup compiler did not produce the installation engine")
	wrapper = str(REPO_ROOT / "qmclient_scripts/cmake-windows.cmd")
	commands = [
		[wrapper, "-G", "Ninja", "-S", str(REPO_ROOT / "src/qm/setup"), "-B", str(native_build), "-DCMAKE_BUILD_TYPE=Release",
		 f"-DQM_SETUP_ENGINE={engine}", f"-DQM_SETUP_VERSION={version}", f"-DQM_SETUP_NUMERIC_VERSION={numeric}", f"-DQM_SETUP_APP_ID={identity}"],
		[wrapper, "--build", str(native_build), "--target", "qmclient-setup", "-j", str(jobs)],
	]
	with (native_build / "native-build.log").open("wb") as log:
		for command in commands:
			result = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=False, cwd=REPO_ROOT)
			if result.returncode:
				raise RuntimeError(f"Native setup compilation failed; see {log.name}")
	native = native_build / "QmClient-Setup.exe"
	if not native.is_file() or native.stat().st_size == 0:
		raise RuntimeError("Native build did not produce QmClient-Setup.exe")
	output.mkdir(parents=True, exist_ok=True)
	final = output / output_name
	staged = output / (output_name + ".publishing")
	shutil.copyfile(native, staged)
	staged.replace(final)
	return final


def main() -> int:
	configure_stdio()
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--source", type=Path, required=True)
	parser.add_argument("--output", type=Path, required=True)
	parser.add_argument("--build-dir", type=Path, required=True)
	parser.add_argument("--version", required=True)
	parser.add_argument("--iscc")
	parser.add_argument("--app-id", help="isolated UUID for development installation tests")
	parser.add_argument("--group-name", help="Start Menu group name; defaults to QmClient, or QmClient-Test-<id> for an isolated app id")
	parser.add_argument("--jobs", type=int, default=6)
	parser.add_argument(
		"--output-name",
		default="QmClient-Setup.exe",
		help="final installer file name; ARM64 builds use QmClient-Setup-arm64.exe",
	)
	args = parser.parse_args()
	if not re.fullmatch(r"QmClient-Setup(?:-arm64)?\.exe", args.output_name):
		raise SystemExit("output name must be QmClient-Setup.exe or QmClient-Setup-arm64.exe")
	print(build_setup(args.source, args.output, args.build_dir, args.version, compiler=args.iscc, app_id=args.app_id, group_name=args.group_name, jobs=args.jobs, output_name=args.output_name))
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
