from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from qmclient_scripts import bump_version
from qmclient_scripts.versioning import parse_version, preview_tag_for_build, version_from_header


class BumpVersionTest(unittest.TestCase):
	def test_stable_and_preview_metadata_share_the_base_version(self) -> None:
		stable = parse_version("v3.3")
		preview = parse_version("v3.3-preview.2")
		self.assertEqual(stable.base, preview.base)
		self.assertEqual(stable.display, "3.3")
		self.assertEqual(preview.display, "3.3 Preview 2")
		self.assertEqual(preview.tag, "v3.3-preview.2")
		self.assertEqual(stable.bundle_version, "3.3.65535")
		self.assertEqual(preview.bundle_version, "3.3.2")
		self.assertEqual(stable.semver, "3.3.0")
		self.assertEqual(preview.semver, "3.3.0-preview.2")
		self.assertGreater(stable.sort_key, preview.sort_key)
		self.assertGreater(parse_version("3.10").sort_key, parse_version("3.9").sort_key)

	def test_rejects_old_version_shapes_and_invalid_preview_numbers(self) -> None:
		for version in ("3", "3.3.1", "3.3.0.1", "3.3-rc1", "nightly", "03.3", "3.03", "3.3-preview.0", "3.3-preview.01", "3.3-preview.-1", "3.3-preview.1junk"):
			with self.subTest(version=version), self.assertRaises(ValueError):
				parse_version(version)

	def test_android_version_order_preserves_preview_promotion_and_legacy_upgrade(self) -> None:
		versions = ("3.3-preview.1", "3.3-preview.2", "3.3", "3.4-preview.1", "3.4")
		codes = [parse_version(version).android_version_code for version in versions]
		self.assertEqual(codes, sorted(set(codes)))
		self.assertGreater(codes[0], 3_013_001)

	def test_android_version_bounds_prevent_collisions_and_overflow(self) -> None:
		for version in ("3.10000", "3.3-preview.9999", "21.0"):
			with self.subTest(version=version), self.assertRaises(ValueError):
				_ = parse_version(version).android_version_code

	def test_updates_legacy_header_and_preserves_encoding_and_line_endings(self) -> None:
		source = """\ufeff#ifndef GAME_VERSION_H
#define GAME_VERSION_H
// QmClient
#define QMCLIENT_STABLE_VERSION "3.2"
#define QMCLIENT_DEV_VERSION "3.13.1"
#if defined(QMCLIENT_STABLE_BUILD)
#define QMCLIENT_VERSION QMCLIENT_STABLE_VERSION
#else
#define QMCLIENT_VERSION QMCLIENT_DEV_VERSION
#endif
#define CLIENT_NAME "QmClient"
#define CLIENT_RELEASE_VERSION "V" QMCLIENT_VERSION

#endif
"""
		for newline in ("\n", "\r\n"):
			with self.subTest(newline=newline), tempfile.TemporaryDirectory() as directory:
				path = Path(directory) / "version.h"
				path.write_bytes(source.replace("\n", newline).encode("utf-8"))
				with mock.patch.object(bump_version, "VERSION_H_PATH", path):
					bump_version.update_version_h("3.3-preview.2")
					first = path.read_bytes()
					self.assertEqual(version_from_header(first.decode("utf-8")), parse_version("3.3-preview.2"))
					bump_version.update_version_h("3.3")
				result = path.read_bytes()
				self.assertTrue(result.startswith(b"\xef\xbb\xbf"))
				self.assertEqual(result.count(b"\n"), result.count(newline.encode()))
				self.assertEqual(version_from_header(result.decode("utf-8")), parse_version("3.3"))
				self.assertNotIn(b"QMCLIENT_DEV_VERSION", result)
				self.assertIn(b"#ifndef QMCLIENT_CANDIDATE_BUILD\n#define QMCLIENT_CANDIDATE_BUILD 0\n#endif", result.replace(newline.encode(), b"\n"))
				self.assertEqual(result.count(b"#define CLIENT_NAME"), 1)

	def test_syncs_harmony_metadata_with_preview_and_stable_versions(self) -> None:
		source = bump_version.VERSION_H_PATH.read_text(encoding="utf-8")
		with tempfile.TemporaryDirectory() as directory:
			root = Path(directory)
			header = root / "src/game/version.h"
			header.parent.mkdir(parents=True)
			header.write_text(source, encoding="utf-8")
			app = root / "src/harmonyos/qmclient/AppScope/app.json5"
			app.parent.mkdir(parents=True)
			app.write_text('{\n  "app": {\n    "vendor": "Old",\n    "versionCode": 1,\n    "versionName": "0.1.0",\n  }\n}\n', encoding="utf-8")
			label = root / "src/harmonyos/qmclient/AppScope/resources/base/element/string.json"
			label.parent.mkdir(parents=True)
			label.write_text('{\n  "string": [\n    {\n      "name": "app_name",\n      "value": "Old"\n    }\n  ]\n}\n', encoding="utf-8")
			package = root / "src/harmonyos/qmclient/entry/oh-package.json5"
			package.parent.mkdir(parents=True)
			package.write_text('{\n  "name": "entry",\n  "version": "0.1.0"\n}\n', encoding="utf-8")
			with mock.patch.object(bump_version, "VERSION_H_PATH", header):
				bump_version.update_version_h("4.0-preview.204")
				self.assertIn('"vendor": "QmClient"', app.read_text(encoding="utf-8"))
				self.assertIn('"versionCode": 400000204', app.read_text(encoding="utf-8"))
				self.assertIn('"versionName": "4.0-preview.204"', app.read_text(encoding="utf-8"))
				self.assertIn('"value": "QmClient Nightly"', label.read_text(encoding="utf-8"))
				self.assertIn('"version": "4.0.0-preview.204"', package.read_text(encoding="utf-8"))
				bump_version.update_version_h("4.0")
				self.assertIn('"versionCode": 400009999', app.read_text(encoding="utf-8"))
				self.assertIn('"versionName": "4.0"', app.read_text(encoding="utf-8"))
				self.assertIn('"value": "QmClient"', label.read_text(encoding="utf-8"))
				self.assertIn('"version": "4.0.0"', package.read_text(encoding="utf-8"))

	def test_dry_run_does_not_modify_header(self) -> None:
		with mock.patch.object(sys, "argv", ["bump_version.py", "--tag", "v3.3", "--dry-run"]), mock.patch.object(bump_version, "update_version_h") as update, contextlib.redirect_stdout(io.StringIO()):
			self.assertEqual(bump_version.main(), 0)
			update.assert_not_called()

	def test_tag_requires_canonical_lowercase_prefix(self) -> None:
		for tag in ("3.3", "V3.3"):
			with self.subTest(tag=tag), self.assertRaises(ValueError):
				bump_version.normalize_version(None, tag)

	def test_ci_build_number_selects_a_preview_tag(self) -> None:
		tags = [("v3.4-preview.1", "first"), ("v3.4-preview.2", "second")]
		self.assertEqual(preview_tag_for_build(parse_version("3.4"), "third", tags, 812), "v3.4-preview.812")

	def test_ci_rerun_on_the_same_commit_reuses_its_tag(self) -> None:
		tags = [("v3.4-preview.5", "older"), ("v3.4-preview.812", "head")]
		self.assertEqual(preview_tag_for_build(parse_version("3.4"), "head", tags, 813), "v3.4-preview.812")

	def test_ci_build_number_never_moves_behind_existing_previews(self) -> None:
		tags = [("v3.4-preview.900", "older"), ("v3.3-preview.950", "older")]
		self.assertEqual(preview_tag_for_build(parse_version("3.4"), "head", tags, 800), "v3.4-preview.901")

	def test_ci_build_number_must_be_positive(self) -> None:
		with self.assertRaises(ValueError):
			preview_tag_for_build(parse_version("3.4"), "head", [], 0)

	def test_ci_refuses_to_preview_an_already_released_base(self) -> None:
		tags = [("v3.4", "released"), ("v3.4-preview.5", "older")]
		with self.assertRaises(ValueError):
			preview_tag_for_build(parse_version("3.4"), "head", tags, 812)

	def test_ci_allows_nightly_while_the_base_tag_is_still_a_candidate(self) -> None:
		tags = [("v3.4", "candidate"), ("v3.4-preview.5", "older")]
		self.assertEqual(preview_tag_for_build(parse_version("3.4"), "head", tags, 812, True), "v3.4-preview.812")
		with self.assertRaises(ValueError):
			preview_tag_for_build(parse_version("3.4"), "head", tags, 812, False)


if __name__ == "__main__":
	unittest.main()
