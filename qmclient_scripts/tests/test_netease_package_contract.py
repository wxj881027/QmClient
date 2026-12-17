#!/usr/bin/env python3
"""检查音乐组件的打包清单和网易云 Hook DLL 对宿主运行库的依赖。"""

from pathlib import Path
import subprocess
import unittest


REPO_ROOT = Path(__file__).resolve().parents[2]


class NeteasePackageContractTest(unittest.TestCase):
    def test_netease_runtime_targets_are_packaged(self) -> None:
        cmake_source = (REPO_ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
        package_start = cmake_source.index("set(CPACK_TARGETS)")
        package_end = cmake_source.index("set(CPACK_DIRS", package_start)
        package_targets = cmake_source[package_start:package_end]

        for target in (
            "qm-nmt-helper",
            "qm-nmt-hook64",
            "qm-nmt-bootstrap",
            "qm-soda-helper",
            "qm-music-helper",
        ):
            with self.subTest(target=target):
                self.assertIn(target, package_targets)

    def test_hook_does_not_import_host_mutex_operations(self) -> None:
        # 在 MSVC 开发者命令行中从构建产物目录运行。直接检查导入表，避免加载 DLL 或启动播放器。
        hook = Path.cwd() / "qm-nmt-hook64.dll"
        if not hook.is_file():
            self.skipTest("请从包含 qm-nmt-hook64.dll 的构建目录运行")

        result = subprocess.run(
            ["dumpbin.exe", "/nologo", "/imports", str(hook)],
            check=True, capture_output=True, timeout=30,
        )
        imports = set(result.stdout.split())
        self.assertIn(b"AcquireSRWLockExclusive", imports)
        self.assertIn(b"ReleaseSRWLockExclusive", imports)
        forbidden = {b"_Mtx_lock", b"_Mtx_trylock", b"_Mtx_timedlock", b"_Mtx_unlock"}
        self.assertSetEqual(imports & forbidden, set())


if __name__ == "__main__":
    unittest.main()
