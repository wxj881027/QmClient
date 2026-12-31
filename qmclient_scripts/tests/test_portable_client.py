import contextlib
import io
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from qmclient_scripts.integration import portable_client as portable


class PortableBuild(unittest.TestCase):
	def setUp(self):
		workspace = tempfile.TemporaryDirectory()
		self.addCleanup(workspace.cleanup)
		self.root = Path(workspace.name)
		(self.root / "src").mkdir()
		self.header = self.root / "src/component.h"
		self.header.write_bytes(b"struct Component {};")
		self.builds = 0

	def build(self, on_compile):
		def run(command, **kwargs):
			if "--build" not in command:
				return subprocess.CompletedProcess(command, 0)
			self.builds += 1
			return subprocess.CompletedProcess(command, on_compile(self.builds))

		with patch.object(portable, "ROOT", self.root), patch.object(subprocess, "run", side_effect=run), contextlib.redirect_stdout(io.StringIO()):
			portable.build_stable(self.root, 4, self.root)

	def test_changed_header_requires_stable_rebuild_even_if_link_succeeds(self):
		def compile_once(attempt):
			if attempt == 1:
				self.header.write_bytes(b"struct Component { int x; };")
			return 0
		self.build(compile_once)
		self.assertEqual(self.builds, 2)

	def test_deleted_input_can_recover_from_failed_build(self):
		def compile_once(attempt):
			if attempt == 1:
				self.header.unlink()
				return 1
			return 0
		self.build(compile_once)
		self.assertEqual(self.builds, 2)

	def test_real_compile_error_is_reported_without_retry(self):
		with self.assertRaises(subprocess.CalledProcessError):
			self.build(lambda attempt: 1)
		self.assertEqual(self.builds, 1)

	def test_continuous_changes_cannot_report_success(self):
		def compile_once(attempt):
			self.header.write_bytes(b"x" * attempt)
			return 0
		with self.assertRaisesRegex(RuntimeError, "kept changing"):
			self.build(compile_once)
		self.assertEqual(self.builds, 4)

	def test_isolated_copy_excludes_existing_profile_and_custom_storage(self):
		build = self.root / "build"
		build.mkdir()
		(build / "data").mkdir()
		(build / "DDNet.exe").write_bytes(b"executable")
		(build / "profile").mkdir()
		original = build / "profile/player.cfg"
		original.write_bytes(b"personal settings")
		(build / "storage.cfg").write_bytes(b"add_path $USERDIR")

		def check(directory, logs, restore, screenshot):
			self.assertNotEqual(directory, build)
			self.assertEqual((directory / "DDNet.exe").read_bytes(), b"executable")
			self.assertEqual((directory / "storage.cfg").read_bytes(), portable.TEMPLATE.read_bytes())
			self.assertFalse((directory / "profile/player.cfg").exists())
			if restore:
				self.assertTrue((directory / "initialized").exists())
			else:
				(directory / "initialized").touch()

		with patch.object(portable, "boot", side_effect=check) as boot, contextlib.redirect_stdout(io.StringIO()):
			portable.verify(build, self.root, False)
		self.assertEqual(boot.call_count, 2)
		self.assertEqual(original.read_bytes(), b"personal settings")
		self.assertEqual((build / "storage.cfg").read_bytes(), b"add_path $USERDIR")
