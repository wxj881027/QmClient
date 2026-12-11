#!/usr/bin/env python3
"""Prepare the minimal Windows Setup payload from a built client directory."""

from __future__ import annotations

import argparse
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path, PurePosixPath

if not __package__:
	sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from qmclient_scripts.package_stdio import configure_stdio


DEFAULT_STORAGE_CFG = Path(__file__).resolve().parents[1] / "storage.cfg"
DEFAULT_LICENSE = Path(__file__).resolve().parents[1] / "license.txt"
FFMPEG_RUNTIME_RE = re.compile(r"^(avcodec|avformat|avutil|swresample|swscale)-.*[.]dll$", re.IGNORECASE)


def find_llvm_strip() -> Path | None:
	candidates = [
		os.environ.get("QM_LLVM_STRIP"),
		shutil.which("llvm-strip"),
		str(Path(os.environ.get("ProgramFiles", "C:/Program Files")) / "LLVM/bin/llvm-strip.exe"),
		str(Path(os.environ.get("ProgramW6432", "C:/Program Files")) / "LLVM/bin/llvm-strip.exe"),
	]
	for candidate in candidates:
		if candidate and Path(candidate).is_file():
			return Path(candidate)
	return None


def strip_ffmpeg_runtime(directory: Path, llvm_strip: Path | None = None) -> None:
	paths = sorted(path for path in directory.iterdir() if path.is_file() and FFMPEG_RUNTIME_RE.match(path.name))
	if not paths:
		return
	tool = Path(llvm_strip) if llvm_strip is not None else find_llvm_strip()
	if tool is None or not tool.is_file():
		if os.environ.get("CI"):
			raise ValueError("llvm-strip is required to strip bundled FFmpeg runtime DLLs")
		print("WARNING: llvm-strip was not found; bundled FFmpeg DLLs remain unstripped", flush=True)
		return
	for path in paths:
		subprocess.run([str(tool), "--strip-all", str(path)], check=True, capture_output=True, timeout=120)


def prepare(
	source: Path,
	data: Path,
	output: Path,
	steam_appid_file: Path | None = None,
	storage_cfg_file: Path | None = None,
	license_file: Path | None = None,
	llvm_strip: Path | None = None,
) -> None:
	source = source.resolve(strict=True)
	data = data.resolve(strict=True)
	output = output.resolve()
	# 默认取仓库模板，避免将构建目录里的个人存储配置装进发布包。
	storage_cfg_file = storage_cfg_file if storage_cfg_file is not None else DEFAULT_STORAGE_CFG
	if not storage_cfg_file.is_file():
		raise ValueError(f"missing storage.cfg file: {storage_cfg_file}")
	license_file = license_file if license_file is not None else DEFAULT_LICENSE
	if not license_file.is_file():
		raise ValueError(f"missing license file: {license_file}")
	cache = source / "CMakeCache.txt"
	if cache.is_file():
		options = dict(line.split("=", 1) for line in cache.read_text(encoding="utf-8").splitlines() if "=" in line and not line.startswith(("#", "//")))
		if any(options.get(f"{name}:BOOL", "OFF").upper() in {"ON", "TRUE", "YES", "1"} for name in ("QMCLIENT_PORTABLE", "QMCLIENT_TEST_STORAGE")):
			raise ValueError("Setup requires a normal client build; portable and isolated test builds cannot be installed")
	if not source.is_dir() or not data.is_dir():
		raise ValueError("source and data must be directories")
	temporary = output.with_name(f".{output.name}.tmp").resolve()
	# 输出允许位于构建目录内，但不能覆盖输入，也不能进入数据树造成递归复制。
	for destination in (output, temporary):
		if destination == source or destination in source.parents or destination == data or destination in data.parents or data in destination.parents:
			raise ValueError("output and temporary directory must not overwrite inputs or lie inside data")

	manifest = source / "qmclient-setup-runtime.txt"
	if not manifest.is_file():
		raise ValueError("missing CMake Setup runtime manifest; reconfigure the client build")
	names = manifest.read_text(encoding="utf-8").splitlines()
	# 清单只允许构建目录同级运行时文件，拒绝目录穿越和重复项。
	if not names or any(not name or "/" in name or "\\" in name or ":" in name or Path(name).suffix.casefold() not in {".exe", ".dll"} for name in names):
		raise ValueError("invalid Setup runtime manifest")
	if len({name.casefold() for name in names}) != len(names):
		raise ValueError("duplicate Setup runtime manifest entry")

	dll_manifest = source / "qmclient-setup-dlls.txt"
	if not dll_manifest.is_file():
		raise ValueError("missing CMake Setup runtime DLL manifest; reconfigure the client build")
	dll_names = dll_manifest.read_text(encoding="utf-8").splitlines()
	# 运行时 DLL 同样只接受构建目录同级文件名。这里不能用 glob：构建目录
	# 可能残留旧版本 DLL，按目录扫描会把已淘汰的运行时重新装进安装包。
	if not dll_names or any(not name or "/" in name or "\\" in name or ":" in name or Path(name).suffix.casefold() != ".dll" for name in dll_names):
		raise ValueError("invalid Setup runtime DLL manifest")
	if len({name.casefold() for name in dll_names}) != len(dll_names):
		raise ValueError("duplicate Setup runtime DLL manifest entry")
	tool_manifest = source / "qmclient-archive-tools.txt"
	if not tool_manifest.is_file():
		raise ValueError("missing CMake archive tool manifest; reconfigure the client build")
	tool_names = tool_manifest.read_text(encoding="utf-8").splitlines()
	if any(not name or "/" in name or "\\" in name or ":" in name or Path(name).suffix.casefold() != ".exe" for name in tool_names):
		raise ValueError("invalid archive tool manifest")
	if len({name.casefold() for name in tool_names}) != len(tool_names):
		raise ValueError("duplicate archive tool manifest entry")
	runtime_name_set = {name.casefold() for name in names}
	if runtime_name_set & {name.casefold() for name in tool_names}:
		raise ValueError("archive tool manifest duplicates a runtime executable")
	all_runtime_names = {name.casefold() for name in (*names, *dll_names)}
	if steam_appid_file is not None:
		required_windows_dlls = {"steam_api.dll", "vcruntime140.dll", "msvcp140.dll", "vcruntime140_1.dll"}
		missing_runtime = sorted(required_windows_dlls - all_runtime_names)
		if missing_runtime:
			raise ValueError(f"Setup payload is missing required Windows runtime DLLs: {', '.join(missing_runtime)}")

	generated_manifest = source / "qmclient-setup-generated.txt"
	if not generated_manifest.is_file():
		raise ValueError("missing CMake Setup generated asset manifest; reconfigure the client build")
	generated_files = generated_manifest.read_text(encoding="utf-8").splitlines()
	for name in generated_files:
		parts = PurePosixPath(name).parts
		# 构建生成的 shader 只能覆盖 data 下的资源，不能写入程序或配置路径。
		if len(parts) < 2 or parts[0] != "data" or any(part in {".", ".."} for part in name.split("/")) or "\\" in name or ":" in name:
			raise ValueError("invalid Setup generated asset manifest")
	if len({name.casefold() for name in generated_files}) != len(generated_files):
		raise ValueError("duplicate Setup generated asset manifest entry")

	# Steam 认账依赖 exe 旁的 steam_appid.txt（SteamAPI_Init 只在当前工作目录查找），
	# 此前安装载荷漏装该文件，导致安装版在非 Steam 位置启动时不显示运行状态、不计时长。
	if steam_appid_file is not None:
		if not steam_appid_file.is_file():
			raise ValueError(f"missing steam_appid file: {steam_appid_file}")
		try:
			appid = steam_appid_file.read_text(encoding="ascii").strip()
		except UnicodeDecodeError as error:
			raise ValueError("steam_appid file must contain an ASCII numeric App ID") from error
		if not appid.isdecimal():
			raise ValueError("steam_appid file must contain a numeric App ID")

	shutil.rmtree(temporary, ignore_errors=True)
	temporary.mkdir(parents=True)
	try:
		for name in names:
			path = source / name
			if not path.is_file():
				kind = "executable" if path.suffix.casefold() == ".exe" else "runtime DLL"
				raise ValueError(f"missing required {kind}: {name}")
			shutil.copy2(path, temporary / name)
		for name in tool_names:
			path = source / name
			if not path.is_file():
				raise ValueError(f"missing required tool executable: {name}")
			shutil.copy2(path, temporary / name)
		if steam_appid_file is not None:
			shutil.copy2(steam_appid_file, temporary / "steam_appid.txt")
		for name in dll_names:
			path = source / name
			if not path.is_file():
				raise ValueError(f"missing runtime DLL: {name}")
			shutil.copy2(path, temporary / name)
		shutil.copy2(license_file, temporary / "license.txt")
		shutil.copy2(storage_cfg_file, temporary / "storage.cfg")
		shutil.copytree(data, temporary / "data")
		for name in generated_files:
			path = source / name
			if not path.is_file():
				raise ValueError(f"missing required generated asset: {name}")
			destination = temporary / name
			destination.parent.mkdir(parents=True, exist_ok=True)
			shutil.copy2(path, destination)
		strip_ffmpeg_runtime(temporary, llvm_strip)
		shutil.rmtree(output, ignore_errors=True)
		temporary.replace(output)
	finally:
		shutil.rmtree(temporary, ignore_errors=True)


def main() -> int:
	configure_stdio()
	parser = argparse.ArgumentParser(description="Prepare the minimal QmClient Setup payload")
	parser.add_argument("--source", type=Path, required=True, help="build directory")
	parser.add_argument("--data", type=Path, required=True, help="repository data directory")
	parser.add_argument("--output", type=Path, required=True)
	parser.add_argument("--steam-appid-file", type=Path, default=None, help="steam_appid.txt copied to the payload root for Steam recognition")
	parser.add_argument("--license-file", type=Path, default=None, help="license.txt copied to the payload root")
	parser.add_argument("--llvm-strip", type=Path, default=None, help="llvm-strip used to strip bundled FFmpeg DLLs")
	args = parser.parse_args()
	prepare(args.source, args.data, args.output, steam_appid_file=args.steam_appid_file, license_file=args.license_file, llvm_strip=args.llvm_strip)
	print(f"已准备 Setup 载荷: {args.output}")
	return 0


if __name__ == "__main__":
	raise SystemExit(main())
