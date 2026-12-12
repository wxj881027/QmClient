import unittest

from qmclient_scripts.build_summary import summarize_lines


class BuildSummaryTest(unittest.TestCase):
	def test_errors_warnings_kept_progress_folded_and_pointer_present(self):
		lines = [
			"[1/638] Building CXX object foo.cpp.obj",
			"注意: 包含文件:  C:\\MSVC\\include\\vector",
			"E:\\src\\foo.cpp(42,5): error C2065: 'x': 未声明的标识符",
			"E:\\src\\foo.cpp(7,1): warning C4244: conversion",
			"[100/638] Linking CXX executable testrunner.exe",
			"FAILED: CMakeFiles/testrunner.dir/build.make",
			"ninja: build stopped: subcommand failed.",
		]
		summary = summarize_lines(lines, "tmp/build.log")
		self.assertIn("# 构建日志摘要 — 原文 7 行: tmp/build.log", summary)
		self.assertIn("错误 3 条", summary)
		self.assertIn("error C2065", summary)
		self.assertIn("warning C4244", summary)
		self.assertIn("FAILED:", summary)
		self.assertIn("例行行 2 行已折叠", summary)
		self.assertIn("完整原文: tmp/build.log", summary)
		self.assertNotIn("包含文件:  C:", summary)

	def test_test_names_containing_error_are_not_errors(self):
		lines = [
			"[       OK ] Foo.ErrorHandlingWorks (0 ms)",
			"[       OK ] PackerBoundary.ResetRestoresWritingAfterCapacityError (0 ms)",
			"Test Passed.",
			"[  FAILED  ] Real.Failure (3 ms)",
		]
		summary = summarize_lines(lines, "tmp/test.log")
		self.assertIn("错误 1 条", summary)
		self.assertIn("[  FAILED  ] Real.Failure", summary)
		self.assertNotIn("ErrorHandlingWorks", summary)
		self.assertNotIn("Test Passed.", summary)

	def test_clean_log_reports_no_errors(self):
		summary = summarize_lines(["[1/2] Building CXX object a.obj", "Linking done"], "tmp/ok.log")
		self.assertIn("未发现 error/warning/FAILED 行", summary)
		self.assertIn("完整原文: tmp/ok.log", summary)


if __name__ == "__main__":
	unittest.main()
