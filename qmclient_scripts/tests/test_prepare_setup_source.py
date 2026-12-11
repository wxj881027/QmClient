from __future__ import annotations

import importlib.util
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

REPO_ROOT = Path(__file__).resolve().parents[2]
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
SPEC = importlib.util.spec_from_file_location("prepare_setup_source", REPO_ROOT / "qmclient_scripts/prepare_setup_source.py")
assert SPEC is not None and SPEC.loader is not None
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class PrepareSetupSourceTest(unittest.TestCase):
	def setUp(self) -> None:
		self.temp = tempfile.TemporaryDirectory(dir=REPO_ROOT / "tmp", prefix="setup-test-")
		self.addCleanup(self.temp.cleanup)
		self.root = Path(self.temp.name)
		self.source = self.root / "build"
		self.data = self.root / "data"
		self.source.mkdir()
		self.data.mkdir()
		(self.source / "DDNet.exe").write_bytes(b"client")
		(self.source / "DDNet-Server.exe").write_bytes(b"server")
		(self.source / "runtime.dll").write_bytes(b"runtime")
		for dll in ("steam_api.dll", "vcruntime140.dll", "msvcp140.dll", "vcruntime140_1.dll"):
			(self.source / dll).write_bytes(dll.encode())
		for helper in ("qm-nmt-helper.exe", "qm-soda-helper.exe", "qm-music-helper.exe"):
			(self.source / helper).write_bytes(helper.encode())
		(self.source / "map_extract.exe").write_bytes(b"tool")
		(self.source / "qmclient-setup-runtime.txt").write_text("DDNet.exe\nDDNet-Server.exe\nqm-nmt-helper.exe\nqm-soda-helper.exe\nqm-music-helper.exe\n", encoding="utf-8")
		(self.source / "qmclient-setup-dlls.txt").write_text("runtime.dll\nsteam_api.dll\nvcruntime140.dll\nmsvcp140.dll\nvcruntime140_1.dll\n", encoding="utf-8")
		(self.source / "qmclient-archive-tools.txt").write_text("map_extract.exe\n", encoding="utf-8")
		(self.source / "qmclient-setup-generated.txt").write_text("", encoding="utf-8")
		(self.data / "asset.txt").write_bytes(b"asset")
		self.steam_appid = self.root / "steam_appid.txt"
		self.steam_appid.write_bytes(b"412220\n")
		self.output = self.source / "setup-source"

	def test_copies_only_release_payload_and_replaces_previous_output(self) -> None:
		(self.source / "testrunner.exe").write_bytes(b"test")
		self.output.mkdir()
		(self.output / "obsolete.txt").write_bytes(b"old")
		MODULE.prepare(self.source, self.data, self.output, steam_appid_file=self.steam_appid)
		files = {p.relative_to(self.output).as_posix() for p in self.output.rglob("*") if p.is_file()}
		self.assertEqual(files, {
			"DDNet.exe",
			"DDNet-Server.exe",
			"runtime.dll",
			"steam_api.dll",
			"vcruntime140.dll",
			"msvcp140.dll",
			"vcruntime140_1.dll",
			"data/asset.txt",
			"qm-nmt-helper.exe",
			"qm-soda-helper.exe",
			"qm-music-helper.exe",
			"map_extract.exe",
			"steam_appid.txt",
			"license.txt",
			"storage.cfg",
		})
		self.assertEqual((self.output / "steam_appid.txt").read_bytes(), b"412220\n")
		self.assertEqual((self.output / "license.txt").read_bytes(), MODULE.DEFAULT_LICENSE.read_bytes())
		self.assertEqual((self.output / "data/asset.txt").read_bytes(), b"asset")
		for helper in ("qm-nmt-helper.exe", "qm-soda-helper.exe", "qm-music-helper.exe"):
			self.assertEqual((self.output / helper).read_bytes(), helper.encode())
		self.assertEqual((self.source / "testrunner.exe").read_bytes(), b"test")
		MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "DDNet.exe").read_bytes(), b"client")

	def test_storage_config_uses_repository_template_instead_of_local_build_config(self) -> None:
		(self.source / "storage.cfg").write_text("add_path private-player-profile\n", encoding="utf-8")
		MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "storage.cfg").read_bytes(), MODULE.DEFAULT_STORAGE_CFG.read_bytes())

	def test_explicit_storage_template_is_copied_verbatim(self) -> None:
		template = self.root / "custom-storage.cfg"
		template.write_bytes(b"# custom template\r\nadd_path $USERDIR\r\nadd_path $DATADIR\r\n")
		MODULE.prepare(self.source, self.data, self.output, storage_cfg_file=template)
		self.assertEqual((self.output / "storage.cfg").read_bytes(), template.read_bytes())

	def test_missing_storage_template_preserves_previous_payload(self) -> None:
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing storage.cfg"):
			MODULE.prepare(self.source, self.data, self.output, storage_cfg_file=self.root / "missing.cfg")
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_missing_license_preserves_previous_payload(self) -> None:
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing license file"):
			MODULE.prepare(self.source, self.data, self.output, license_file=self.root / "missing-license.txt")
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_windows_steam_payload_requires_runtime_dlls(self) -> None:
		(self.source / "vcruntime140_1.dll").unlink()
		(self.source / "qmclient-setup-dlls.txt").write_text("runtime.dll\nsteam_api.dll\nvcruntime140.dll\nmsvcp140.dll\n", encoding="utf-8")
		with self.assertRaisesRegex(ValueError, "vcruntime140_1.dll"):
			MODULE.prepare(self.source, self.data, self.output, steam_appid_file=self.steam_appid)

	def test_setup_payload_strips_bundled_ffmpeg_runtime(self) -> None:
		ffmpeg_names = ("avcodec-63.dll", "avformat-63.dll")
		for name in ffmpeg_names:
			(self.source / name).write_bytes(b"unstripped")
		with (self.source / "qmclient-setup-dlls.txt").open("a", encoding="utf-8") as manifest:
			for name in ffmpeg_names:
				manifest.write(f"{name}\n")
		llvm_strip = self.root / "llvm-strip.exe"
		llvm_strip.write_bytes(b"fake")
		with mock.patch.object(MODULE.subprocess, "run") as runner:
			MODULE.prepare(self.source, self.data, self.output, llvm_strip=llvm_strip)
		stripped = [Path(call.args[0][-1]).name for call in runner.call_args_list]
		self.assertEqual(stripped, list(ffmpeg_names))
		for call in runner.call_args_list:
			self.assertEqual(call.args[0][:2], [str(llvm_strip), "--strip-all"])

	def test_steam_appid_file_is_optional_and_defaults_to_absent(self) -> None:
		MODULE.prepare(self.source, self.data, self.output)
		self.assertFalse((self.output / "steam_appid.txt").exists())

	def test_missing_steam_appid_file_preserves_previous_payload(self) -> None:
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing steam_appid file"):
			MODULE.prepare(self.source, self.data, self.output, steam_appid_file=self.root / "nope.txt")
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_invalid_steam_appid_content_preserves_previous_payload(self) -> None:
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		for content in (b"", b"abc\n", b"412220 412220\n", b"412220\x00"):
			with self.subTest(content=content):
				self.steam_appid.write_bytes(content)
				with self.assertRaisesRegex(ValueError, "steam_appid file"):
					MODULE.prepare(self.source, self.data, self.output, steam_appid_file=self.steam_appid)
				self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_portable_or_test_build_preserves_existing_setup_payload(self) -> None:
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		for option in ("QMCLIENT_PORTABLE", "QMCLIENT_TEST_STORAGE"):
			with self.subTest(option=option):
				(self.source / "CMakeCache.txt").write_text(f"{option}:BOOL=ON\n", encoding="utf-8")
				with self.assertRaisesRegex(ValueError, "normal client build"):
					MODULE.prepare(self.source, self.data, self.output)
				self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_missing_executable_preserves_previous_payload(self) -> None:
		(self.source / "DDNet-Server.exe").unlink()
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing required executable"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_missing_media_helper_preserves_previous_payload(self) -> None:
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		for helper in ("qm-nmt-helper.exe", "qm-soda-helper.exe", "qm-music-helper.exe"):
			with self.subTest(helper=helper):
				path = self.source / helper
				content = path.read_bytes()
				path.unlink()
				try:
					with self.assertRaisesRegex(ValueError, "missing required executable"):
						MODULE.prepare(self.source, self.data, self.output)
					self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")
				finally:
					path.write_bytes(content)

	def test_setup_copies_declared_tools_without_copying_unlisted_programs(self) -> None:
		(self.source / "qm-client-updater.exe").write_bytes(b"updater")
		(self.source / "map_convert.exe").write_bytes(b"tool")
		with (self.source / "qmclient-setup-runtime.txt").open("a", encoding="utf-8") as manifest:
			manifest.write("qm-client-updater.exe\n")
		MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "qm-client-updater.exe").read_bytes(), b"updater")
		self.assertEqual((self.output / "map_extract.exe").read_bytes(), b"tool")
		self.assertFalse((self.output / "map_convert.exe").exists())

	def test_missing_tool_manifest_preserves_previous_payload(self) -> None:
		(self.source / "qmclient-archive-tools.txt").unlink()
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "archive tool manifest"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_missing_tool_executable_preserves_previous_payload(self) -> None:
		(self.source / "map_extract.exe").unlink()
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing required tool executable"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_tool_manifest_rejects_directory_traversal_and_non_executables(self) -> None:
		for content in ("../map_extract.exe\n", "C:/map_extract.exe\n", "map_extract.dll\n", "map_extract.exe\nMAP_EXTRACT.exe\n"):
			with self.subTest(content=content):
				(self.source / "qmclient-archive-tools.txt").write_text(content, encoding="utf-8")
				with self.assertRaisesRegex(ValueError, "archive tool manifest"):
					MODULE.prepare(self.source, self.data, self.output)

	def test_disabled_helper_is_not_required_when_absent_from_runtime_manifest(self) -> None:
		helper = "qm-nmt-helper.exe"
		(self.source / helper).unlink()
		manifest = self.source / "qmclient-setup-runtime.txt"
		manifest.write_text(manifest.read_text(encoding="utf-8").replace(f"{helper}\n", ""), encoding="utf-8")
		MODULE.prepare(self.source, self.data, self.output)
		self.assertFalse((self.output / helper).exists())
		self.assertEqual((self.output / "qm-soda-helper.exe").read_bytes(), b"qm-soda-helper.exe")

	def test_missing_manifest_preserves_previous_payload(self) -> None:
		(self.source / "qmclient-setup-runtime.txt").unlink()
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing CMake Setup runtime manifest"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_invalid_manifest_preserves_previous_payload_and_external_file(self) -> None:
		outside = self.root / "outside.exe"
		outside.write_bytes(b"external")
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		for content in ("", "../outside.exe\n", "..\\outside.exe\n", "C:/outside.exe\n", "data/asset.txt\n", "DDNet.exe\n\n", "DDNet.exe\nddnet.exe\n"):
			with self.subTest(content=content):
				(self.source / "qmclient-setup-runtime.txt").write_text(content, encoding="utf-8")
				with self.assertRaisesRegex(ValueError, "Setup runtime manifest"):
					MODULE.prepare(self.source, self.data, self.output)
				self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")
				self.assertEqual(outside.read_bytes(), b"external")

	def test_missing_manifest_runtime_dll_preserves_previous_payload(self) -> None:
		with (self.source / "qmclient-setup-runtime.txt").open("a", encoding="utf-8") as manifest:
			manifest.write("qm-nmt-hook64.dll\n")
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing required runtime DLL"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_generated_shader_uses_built_binary_instead_of_stale_repository_data(self) -> None:
		name = "data/shader/vulkan/procedural_ring.frag.spv"
		built = self.source / name
		built.parent.mkdir(parents=True)
		built.write_bytes(b"compiled-shader")
		stale = self.data / "shader/vulkan/procedural_ring.frag.spv"
		stale.parent.mkdir(parents=True)
		stale.write_bytes(b"stale-shader")
		(self.source / "qmclient-setup-generated.txt").write_text(name, encoding="utf-8")
		MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / name).read_bytes(), b"compiled-shader")
		self.assertEqual(stale.read_bytes(), b"stale-shader")

	def test_missing_generated_shader_preserves_previous_payload(self) -> None:
		(self.source / "qmclient-setup-generated.txt").write_text("data/shader/vulkan/procedural_ring.frag.spv", encoding="utf-8")
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing required generated asset"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_missing_generated_manifest_preserves_previous_payload(self) -> None:
		(self.source / "qmclient-setup-generated.txt").unlink()
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing CMake Setup generated asset manifest"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_invalid_generated_manifest_preserves_previous_payload(self) -> None:
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		for content in ("../outside.spv", "data/../../outside.spv", "data/./shader.spv", "data\\shader.spv", "/data/shader.spv", "data/C:/shader.spv", "DDNet.exe", "data/shader.spv\ndata/SHADER.spv"):
			with self.subTest(content=content):
				(self.source / "qmclient-setup-generated.txt").write_text(content, encoding="utf-8")
				with self.assertRaisesRegex(ValueError, "Setup generated asset manifest"):
					MODULE.prepare(self.source, self.data, self.output)
				self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_missing_runtime_dll_preserves_previous_payload(self) -> None:
		(self.source / "runtime.dll").unlink()
		self.output.mkdir()
		(self.output / "previous.txt").write_bytes(b"old")
		with self.assertRaisesRegex(ValueError, "missing runtime DLL"):
			MODULE.prepare(self.source, self.data, self.output)
		self.assertEqual((self.output / "previous.txt").read_bytes(), b"old")

	def test_stale_build_dlls_are_not_packaged(self) -> None:
		(self.source / "SDL2.dll").write_bytes(b"stale")
		MODULE.prepare(self.source, self.data, self.output)
		self.assertIn("runtime.dll", {path.name for path in self.output.iterdir()})
		self.assertNotIn("SDL2.dll", {path.name for path in self.output.iterdir()})

	def test_dll_manifest_rejects_directory_traversal(self) -> None:
		for content in ("../runtime.dll\n", "C:/runtime.dll\n", "runtime.exe\n", "runtime.dll\nRUNTIME.dll\n"):
			with self.subTest(content=content):
				(self.source / "qmclient-setup-dlls.txt").write_text(content, encoding="utf-8")
				with self.assertRaisesRegex(ValueError, "Setup runtime DLL manifest"):
					MODULE.prepare(self.source, self.data, self.output)

	def test_installer_deletes_obsolete_runtime_dlls(self) -> None:
		installer = (REPO_ROOT / "qmclient_scripts/installer/QmClient.iss").read_text(encoding="utf-8")
		install_delete = installer.split("[InstallDelete]", 1)[1].split("[", 1)[0]
		for name in ("SDL2.dll", "avcodec-61.dll", "avformat-61.dll", "avutil-59.dll", "swresample-5.dll", "swscale-8.dll", "dbgcore.dll", "dbghelp.dll", "symsrv.dll"):
			self.assertIn(f'Name: "{{app}}\\{name}"', install_delete)

	def test_installer_has_license_publisher_and_optional_component_tasks(self) -> None:
		installer = (REPO_ROOT / "qmclient_scripts/installer/QmClient.iss").read_text(encoding="utf-8")
		setup = installer.split("[Setup]", 1)[1].split("[Languages]", 1)[0]
		self.assertIn("LicenseFile={#SourceDir}\\license.txt", setup)
		self.assertIn("AppPublisher=QmClient", setup)
		self.assertIn("AppSupportURL=", setup)
		self.assertIn("AppUpdatesURL=", setup)
		self.assertIn("AppCopyright=", setup)
		self.assertIn("MinVersion=10.0", setup)
		tasks = installer.split("[Tasks]", 1)[1].split("[", 1)[0]
		task_lines = {line.split('Name: "', 1)[1].split('"', 1)[0]: line for line in tasks.splitlines() if 'Name: "' in line}
		self.assertIn("desktopicon", task_lines)
		self.assertIn("mediahooks", task_lines)
		self.assertIn("tools", task_lines)
		self.assertNotIn("unchecked", task_lines["mediahooks"])
		self.assertIn("unchecked", task_lines["tools"])
		files = installer.split("[Files]", 1)[1].split("[", 1)[0]
		wildcard = next(line for line in files.splitlines() if line.startswith('Source: "{#SourceDir}\\*"'))
		for name in (*MEDIA_HOOK_FILES, *TOOL_FILES):
			self.assertIn(f"\\{name}", wildcard)
		for name in MEDIA_HOOK_FILES:
			self.assertIn(f'Source: "{{#SourceDir}}\\{name}"; DestDir: "{{app}}"; Flags: ignoreversion; Tasks: mediahooks', files)
		for name in TOOL_FILES:
			self.assertIn(f'Source: "{{#SourceDir}}\\{name}"; DestDir: "{{app}}"; Flags: ignoreversion; Tasks: tools', files)
		install_delete = installer.split("[InstallDelete]", 1)[1].split("[", 1)[0]
		for name in MEDIA_HOOK_FILES:
			self.assertIn(f'Type: files; Name: "{{app}}\\{name}"; Tasks: not mediahooks', install_delete)
		for name in TOOL_FILES:
			self.assertIn(f'Type: files; Name: "{{app}}\\{name}"; Tasks: not tools', install_delete)
		self.assertIn('Source: "{#SourceDir}\\storage.cfg"; DestDir: "{app}"; Flags: onlyifdoesntexist uninsneveruninstall', files)
		uninstall_delete = installer.split("[UninstallDelete]", 1)[1].split("[", 1)[0]
		self.assertNotIn("storage.cfg", uninstall_delete)

	def test_installer_registers_the_native_uninstaller(self) -> None:
		installer = (REPO_ROOT / "qmclient_scripts/installer/QmClient.iss").read_text(encoding="utf-8")
		files = installer.split("[Files]", 1)[1].split("[", 1)[0]
		self.assertIn("QmClient-Uninstaller.exe", files)
		self.assertIn("uninsneveruninstall", files)
		self.assertIn('ValueName: "UninstallString"', installer)
		self.assertIn('QmClient-Uninstaller.exe""', installer)

	def test_temporary_directory_cannot_replace_source(self) -> None:
		source = self.root / ".payload.tmp"
		self.source.rename(source)
		with self.assertRaises(ValueError):
			MODULE.prepare(source, self.data, self.root / "payload")
		self.assertEqual((source / "DDNet.exe").read_bytes(), b"client")

	def test_output_inside_data_is_rejected_before_creating_temporary_directory(self) -> None:
		with self.assertRaises(ValueError):
			MODULE.prepare(self.source, self.data, self.data / "payload")
		self.assertEqual(list(self.data.iterdir()), [self.data / "asset.txt"])

	def test_output_cannot_replace_input_or_ancestor(self) -> None:
		for output in (self.source, self.data, self.root):
			with self.subTest(output=output), self.assertRaises(ValueError):
				MODULE.prepare(self.source, self.data, output)
		self.assertEqual((self.source / "DDNet.exe").read_bytes(), b"client")

	def test_cli_prepares_unicode_payload_with_legacy_console_encoding(self) -> None:
		font = self.data / "fonts/霞鹜文楷/文楷.ttf"
		font.parent.mkdir(parents=True)
		font.write_bytes(b"font-bytes")
		for encoding in ("cp1252", "ascii", "utf-8"):
			with self.subTest(encoding=encoding), io.BytesIO() as output_bytes, io.BytesIO() as error_bytes:
				with io.TextIOWrapper(output_bytes, encoding=encoding) as stdout, io.TextIOWrapper(error_bytes, encoding=encoding) as stderr:
					output = self.source / f"安装载荷-{encoding}"
					args = ["prepare_setup_source.py", "--source", str(self.source), "--data", str(self.data), "--output", str(output)]
					with mock.patch.object(sys, "argv", args), mock.patch.object(sys, "stdout", stdout), mock.patch.object(sys, "stderr", stderr):
						self.assertEqual(MODULE.main(), 0)
						self.assertEqual(sys.stdout.encoding, "utf-8")
						self.assertEqual(sys.stderr.encoding, "utf-8")
					stdout.flush()
					self.assertIn(str(output), output_bytes.getvalue().decode("utf-8"))
					self.assertEqual((output / "data/fonts/霞鹜文楷/文楷.ttf").read_bytes(), b"font-bytes")


if __name__ == "__main__":
	unittest.main()
