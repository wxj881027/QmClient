"""桌面缓存只跟随提交中的构建输入变化。"""

from __future__ import annotations

import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch

from qmclient_scripts.gate.tools.desktop_cache import build_revision


class DesktopCacheTest(unittest.TestCase):
	def setUp(self):
		directory = TemporaryDirectory()
		self.addCleanup(directory.cleanup)
		self.root = Path(directory.name)
		env = {key: value for key, value in os.environ.items() if not key.startswith("GIT_")}
		env.update(GIT_CONFIG_GLOBAL=os.devnull, GIT_CONFIG_NOSYSTEM="1")
		isolated = patch.dict(os.environ, env, clear=True)
		isolated.start()
		self.addCleanup(isolated.stop)
		self.git("init", "--quiet")
		self.commit_file("src/game/client.cpp", "int version = 1;\n")

	def git(self, *args: str):
		return subprocess.run(
			["git", "-c", "user.name=Test", "-c", "user.email=test@example.invalid", *args],
			cwd=self.root,
			check=True,
			capture_output=True,
			text=True,
			timeout=10,
		).stdout.strip()

	def commit_file(self, path: str, contents: str):
		file = self.root / path
		file.parent.mkdir(parents=True, exist_ok=True)
		file.write_text(contents, encoding="utf-8")
		self.git("add", "--", path)
		self.git("commit", "-qm", "fixture")

	def test_readme_update_does_not_rebuild_desktop(self):
		before = build_revision(self.root)
		self.commit_file("README.md", "downloads")
		self.assertEqual(build_revision(self.root), before)

	def test_changes_outside_sparse_checkout_refresh_cache(self):
		self.commit_file("qmclient_scripts/gate/tools/example.py", "pass")
		before = build_revision(self.root)
		self.commit_file("src/test/unit/render_test.cpp", "int draw();")
		after = build_revision(self.root)
		self.assertNotEqual(after, before)
		self.git("sparse-checkout", "set", "--cone", "qmclient_scripts/gate/tools")
		self.assertFalse((self.root / "src").exists())
		self.assertEqual(build_revision(self.root), after)

	def test_submodule_revision_refreshes_cache_without_checkout(self):
		for _ in range(2):
			before = build_revision(self.root)
			commit = self.git("rev-parse", "HEAD")
			self.git("update-index", "--add", "--cacheinfo", f"160000,{commit},ddnet-libs")
			self.git("commit", "-qm", "update gitlink")
			self.assertNotEqual(build_revision(self.root), before)

	def test_toolchain_and_generated_inputs_refresh_cache(self):
		for path in ("cmake/flags.cmake", "datasrc/compile.py", ".github/workflows/build.yml", "Cargo.lock"):
			with self.subTest(path=path):
				before = build_revision(self.root)
				self.commit_file(path, "changed")
				self.assertNotEqual(build_revision(self.root), before)

	def test_reverted_source_reuses_original_cache(self):
		before = build_revision(self.root)
		self.commit_file("src/game/client.cpp", "int version = 2;\n")
		self.assertNotEqual(build_revision(self.root), before)
		self.commit_file("src/game/client.cpp", "int version = 1;\n")
		self.assertEqual(build_revision(self.root), before)
