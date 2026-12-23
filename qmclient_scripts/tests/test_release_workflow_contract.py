from __future__ import annotations

import unittest
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[2]


class ReleaseWorkflowContractTest(unittest.TestCase):
	def test_release_stages_signed_assets_before_publishing_the_selected_channel(self) -> None:
		# GitHub 的上传顺序与发布标志属于 CI 接线合同，本地签名单测无法观察。
		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
		prepare_step = workflow.index("Prepare Windows update signing environment")
		signing_step = workflow.index("Sign Windows automatic update assets")
		release_step = workflow.index("Stage all platform assets in a draft release")
		publish_step = workflow.index("Verify every uploaded asset and publish")
		self.assertLess(prepare_step, signing_step)
		self.assertLess(signing_step, release_step)
		self.assertLess(release_step, publish_step)
		self.assertNotIn(
			"secrets.QM_UPDATE_ED25519_PRIVATE_KEY",
			workflow[prepare_step:signing_step],
		)
		self.assertIn(
			"secrets.QM_UPDATE_ED25519_PRIVATE_KEY",
			workflow[signing_step:release_step],
		)
		self.assertIn("--normalize-package", workflow[signing_step:release_step])
		draft_step = workflow[release_step:publish_step]
		self.assertIn("draft: true", draft_step)
		# 预发布是两条流：nightly 由 `-preview.` tag 后缀决定，人工候选版由输入显式标记；
		# 两者都收敛到 env.PRERELEASE，只有正式发布才落到 releases/latest。
		self.assertIn("env:\n  RELEASE_TAG:", workflow)
		self.assertIn("PRERELEASE: ${{ inputs.prerelease == true || contains(", workflow)
		self.assertIn("prerelease: ${{ env.PRERELEASE }}", draft_step)
		self.assertIn("make_latest: false", draft_step)
		for asset in (
			"QmClient-windows.7z",
			"QmClient-windows.7z.sig",
			"QmClient-windows-7z-update.json",
			"QmClient-windows-7z-update.json.sig",
			"QmClient-windows-portable.7z",
			"QmClient-windows-portable.7z.sig",
			"QmClient-windows-portable-7z-update.json",
			"QmClient-windows-portable-7z-update.json.sig",
			"QmClient-Setup.exe",
			"QmClient-Setup.exe.sig",
			"QmClient-windows-setup-update.json",
			"QmClient-windows-setup-update.json.sig",
			"QmClient-Setup-arm64.exe",
			"QmClient-Setup-arm64.exe.sig",
			"QmClient-windows-setup-arm64-update.json",
			"QmClient-windows-setup-arm64-update.json.sig",
			"QmClient-ubuntu-24.04.tar.xz",
			"QmClient-macOS.dmg",
			"QmClient-harmonyos-unsigned.hap",
			"QmClient-android.apk",
			"QmClient-android-arm64-v8a.apk",
			"QmClient-android-armeabi-v7a.apk",
			"QmClient-android.aab",
		):
			self.assertIn(f"release-assets/{asset}", draft_step)
		self.assertIn("--draft=false --prerelease --latest=false", workflow[publish_step:])
		self.assertIn("--draft=false --prerelease=false --latest", workflow[publish_step:])

	def test_release_notes_title_and_baseline_contract(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
		notes_step = workflow[workflow.index("Generate release notes") : workflow.index("Show release notes")]
		self.assertIn('--commit "$SHORT_SHA"', notes_step)
		self.assertNotIn("releases/latest", notes_step)
		self.assertNotIn("--previous-tag", notes_step)
		self.assertIn("name: QmClient ${{ env.RELEASE_TAG }}", workflow)
		self.assertNotIn("(${{ env.SHORT_SHA }})", workflow)

	def test_release_workflow_includes_harmonyos_hap(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
		self.assertIn("  build_harmonyos:", workflow)
		self.assertIn("  package_harmonyos:", workflow)
		self.assertNotIn("uses: ./.github/workflows/harmonyos.yml", workflow)
		self.assertIn("QmClient-harmonyos-unsigned.hap", workflow)

	def test_candidate_builds_are_marked_before_cmake_configure(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
		configure_step = workflow.index("      - name: Configure")
		build_step = workflow.index("      - name: Build client")
		configure = workflow[configure_step:build_step]
		self.assertIn('if [[ "$PRERELEASE" == "true" && "$RELEASE_TAG" != *-preview.* ]]', configure)
		self.assertIn("ARGS+=(-DQMCLIENT_CANDIDATE_BUILD=ON)", configure)
		cmake = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
		self.assertIn('option(QMCLIENT_CANDIDATE_BUILD "Mark this build as a manual preview candidate using a formal X.Y version" OFF)', cmake)
		self.assertIn("target_compile_definitions(game-client PRIVATE QMCLIENT_CANDIDATE_BUILD=1)", cmake)

	def test_candidate_version_is_validated_before_the_build_matrix(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/candidate.yml").read_text(encoding="utf-8")
		validate = workflow.index("  validate:")
		release = workflow.index("  release:")
		self.assertLess(validate, release)
		self.assertIn("needs: validate", workflow[release:])
		self.assertIn('re.fullmatch(r"(0|[1-9][0-9]*)\\.(0|[1-9][0-9]*)", value)', workflow[validate:release])
		self.assertIn("without v or -preview.N", workflow[validate:release])

	def test_nightly_compares_only_against_previous_nightly_releases(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/nightly.yml").read_text(encoding="utf-8")
		self.assertIn('(.tagName | contains("-preview."))', workflow)
		self.assertIn("--base-tag-is-prerelease", workflow)
		self.assertNotIn('|| echo unknown', workflow)

	def test_tag_release_uses_a_production_android_key(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")

		self.assertIn("QM_ANDROID_KEYSTORE_BASE64", workflow)
		self.assertIn("Required Android release secret", workflow)
		self.assertIn("ANDROID_PACKAGE_NAME: com.qmclient.client", workflow)

	def test_android_release_strips_native_libraries_and_uploads_symbols(self) -> None:
		gradle = (REPO_ROOT / "scripts/android/files/build.gradle").read_text(encoding="utf-8")
		self.assertNotIn("doNotStrip", gradle)
		self.assertIn("universalApk true", gradle)
		self.assertIn("include 'armeabi-v7a', 'arm64-v8a', 'x86', 'x86_64'", gradle)

		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
		self.assertIn("name: android-symbols", workflow)
		self.assertIn("QmClient-android-arm64-v8a.apk", workflow)
		self.assertIn("QmClient-android-armeabi-v7a.apk", workflow)

		script = (REPO_ROOT / "qmclient_scripts/android/cmake_android.sh").read_text(encoding="utf-8")
		self.assertIn("-DSERVER=OFF", script)
		self.assertIn("symbols/$2/libDDNet.so", script)
		self.assertNotIn("libDDNet-Server.so", script)
		# 发布包必须显式剥离：Gradle 找不到 NDK 的 strip 工具时只会告警并原样打包。
		self.assertIn("llvm-strip", script)
		self.assertIn("--strip-unneeded", script)

	def test_tag_release_verifies_the_macos_dmg(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")

		self.assertIn("  pull_request:", workflow)
		self.assertIn("Verify macOS DMG contents", workflow)
		self.assertIn("qmclient_scripts/verify_macos_dmg.sh", workflow)

	def test_android_versions_are_derived_from_qmclient_version(self) -> None:
		script = (REPO_ROOT / "qmclient_scripts/android/cmake_android.sh").read_text(encoding="utf-8")

		self.assertIn("QMCLIENT_VERSION=", script)
		self.assertIn("QMCLIENT_VERSION_CODE", script)
		self.assertNotIn("DDNET_VERSION_NUMBER", script)
		self.assertNotIn("GAME_RELEASE_VERSION_INTERNAL", script)

	def test_portable_zip_is_written_with_utf8_names(self) -> None:
		# `cmake -E tar --format=zip` 按宿主代码页写归档名，Windows 上会把
		# `霞鹜新致宋.ttf` 写成 `?????.ttf`；便携包必须改用 UTF-8 写入器。
		cmake = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")

		self.assertIn("qmclient_scripts/zip_pack.py", cmake)
		self.assertNotIn("tar c ../${CPACK_PACKAGE_FILE_NAME}.${ext} --format=zip", cmake)

	def test_windows_package_verification_rejects_lossy_names(self) -> None:
		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")

		self.assertIn("qmclient_scripts/verify_windows_package.py", workflow)
		self.assertIn("--tools-manifest build/qmclient-archive-tools.txt", workflow)
		self.assertIn("--setup-source $setupSource", workflow)
		# 该步骤会打印非 ASCII 文件名，而 Windows 运行器的 stdout 是 cp1252：
		# 没有显式 UTF-8 输出时会以 UnicodeEncodeError 让构建失败。
		step = workflow.index("Verify Windows update package contents")
		self.assertIn("PYTHONIOENCODING: utf-8", workflow[step : step + 400])

	def test_legacy_delta_updater_requires_explicit_deployment_paths(self) -> None:
		script = (REPO_ROOT / "qmclient_scripts/update.zsh").read_text(encoding="utf-8")

		self.assertIn("QM_UPDATE_SCRIPTS_DIR", script)
		self.assertIn("QM_UPDATE_OUTPUT_DIR", script)
		self.assertIn("wxj881027/QmClient", script)
		self.assertNotIn("sjrc6/TaterClient-ddnet", script)

	def test_release_packages_strip_bundled_native_symbols(self) -> None:
		# 预编译运行库自带的符号表/调试段不应进入发布包；Windows 的打包链默认不 strip。
		cmake = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
		self.assertIn("LLVM_STRIP_EXECUTABLE", cmake)
		self.assertIn("--strip-all", cmake)
		self.assertIn("STRIP_PREBUILT_FILE_COMMANDS", cmake)
		self.assertIn("strip -x", cmake)
		self.assertIn("chmod -R u+w", cmake)
		self.assertIn("SDL3.framework/Versions/A/Headers", cmake)
		strip_at = cmake.index("${DMG_STRIP_COMMANDS}")
		self.assertLess(strip_at, cmake.index("${DMG_SDL3_FRAMEWORK_SIGN_COMMANDS}", strip_at))

		workflow = (REPO_ROOT / ".github/workflows/build.yml").read_text(encoding="utf-8")
		self.assertIn('strip -x "${APP}/${IOS_APP_NAME}"', workflow)


if __name__ == "__main__":
	unittest.main()
