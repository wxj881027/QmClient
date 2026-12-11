# 请抬头享受阳光｜日子很好 我很我---------致咩子
#!/usr/bin/env python3
import os
import re
import sys


INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]([^">]+)[">]')
SOURCE_EXTENSIONS = {
	".c",
	".cc",
	".cpp",
	".cxx",
	".h",
	".hh",
	".hpp",
	".ipp",
	".m",
	".mm",
}
GENERATED_DIRECTORIES = {os.path.normpath("src/harmonyos/qmclient/entry/build")}


def iter_source_files(directory):
	for root, directories, files in os.walk(directory):
		directories[:] = [name for name in directories if os.path.normpath(os.path.join(root, name)) not in GENERATED_DIRECTORIES]
		for file in files:
			if os.path.splitext(file)[1].lower() in SOURCE_EXTENSIONS:
				yield os.path.join(root, file)


def included_headers(path):
	with open(path, "r", encoding="utf-8", errors="ignore") as f:
		for line in f:
			match = INCLUDE_RE.match(line)
			if match:
				yield os.path.basename(match.group(1))


def find_unused_header_files(directory):
	header_files = set()
	used_files = set()

	source_files = list(iter_source_files(directory))
	header_files.update(os.path.basename(path) for path in source_files if path.endswith(".h"))

	for path in source_files:
		for header in included_headers(path):
			if header in header_files:
				used_files.add(header)

	used_files.add("pch.h")

	return header_files - used_files


def main():
	directory = "src"
	unused_headers = find_unused_header_files(directory)

	if unused_headers:
		for header in sorted(unused_headers):
			print(f"Error: Header file '{header}' is unused.")
		return 1

	print("Success: No header files are unused.")
	return 0


if __name__ == "__main__":
	sys.exit(main())
