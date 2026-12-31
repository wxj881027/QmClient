"""按 Git 树标识桌面编译输入，供每日预热判断是否需要更新。"""

from __future__ import annotations

import hashlib
from pathlib import Path
import subprocess


# 取目录的树对象和 ddnet-libs 的 gitlink，浅克隆、稀疏检出时也不必下载依赖。
BUILD_INPUTS = (
	".cargo",
	".github/actions",
	".github/workflows/build.yml",
	".gitmodules",
	"CMakeLists.txt",
	"Cargo.lock",
	"Cargo.toml",
	"cmake",
	"data/shader",
	"datasrc",
	"ddnet-libs",
	"other",
	"qmclient_scripts",
	"scripts",
	"src",
	"vendor",
)


def build_revision(root: Path) -> str:
	tree = subprocess.check_output(
		["git", "ls-tree", "-z", "HEAD", "--", *BUILD_INPUTS],
		cwd=root,
		timeout=30,
	)
	if not tree:
		raise RuntimeError("未找到桌面构建输入，无法标识编译缓存")
	return hashlib.sha256(tree).hexdigest()


if __name__ == "__main__":
	print(f"revision={build_revision(Path(__file__).resolve().parents[3])}")
