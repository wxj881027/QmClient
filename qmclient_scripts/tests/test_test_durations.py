import unittest
from pathlib import Path

from qmclient_scripts.test_durations import parse_gtest_json, summarize_durations


def _testcase(suite, name, seconds_str, status="RUN", result="COMPLETED"):
	# 真实 gtest JSON：time 是 "0.25s" 形式字符串，suite 列表叫 testsuite。
	return {
		"name": name,
		"file": f"src/test/{suite}.cpp",
		"line": 42,
		"status": status,
		"result": result,
		"timestamp": "2026-01-01T00:00:00Z",
		"time": seconds_str,
		"classname": suite,
	}


class TestDurationsTest(unittest.TestCase):
	def test_parse_gtest_json_extracts_suite_test_and_milliseconds(self):
		export = {
			"tests": 3,
			"failures": 1,
			"testsuites": [
				{
					"name": "SuiteA",
					"tests": 2,
					"testsuite": [_testcase("SuiteA", "Slow", "0.25s"), _testcase("SuiteA", "Fast", "0.002s")],
				},
				{
					"name": "SuiteB",
					"tests": 1,
					"testsuite": [_testcase("SuiteB", "Broken", "0.01s", result="FAILED")],
				},
			],
		}
		records = parse_gtest_json(export, "testrunner")
		self.assertEqual(len(records), 3)
		slow = records[0]
		self.assertEqual(slow["binary"], "testrunner")
		self.assertEqual(slow["suite"], "SuiteA")
		self.assertEqual(slow["test"], "Slow")
		self.assertAlmostEqual(slow["time_ms"], 250.0)
		self.assertEqual(slow["file"], "src/test/SuiteA.cpp")
		self.assertEqual(records[2]["result"], "FAILED")

	def test_summarize_totals_and_slowest(self):
		records = [
			{"binary": "b", "suite": "A", "test": "Slow", "time_ms": 250.0, "status": "COMPLETED", "result": "COMPLETED"},
			{"binary": "b", "suite": "A", "test": "Fast", "time_ms": 2.0, "status": "COMPLETED", "result": "COMPLETED"},
			{"binary": "b", "suite": "B", "test": "Mid", "time_ms": 100.0, "status": "COMPLETED", "result": "COMPLETED"},
		]
		summary = summarize_durations(records, binaries=["b"], top=2)
		self.assertEqual(summary["tests"], 3)
		self.assertEqual(summary["total_time_ms"], 352.0)
		self.assertEqual([item["test"] for item in summary["slowest"]], ["Slow", "Mid"])
		suite_a = next(item for item in summary["suites"] if item["suite"] == "A")
		self.assertEqual(suite_a["tests"], 2)
		self.assertEqual(suite_a["total_time_ms"], 252.0)
		self.assertEqual(suite_a["max_time_ms"], 250.0)

	def test_summarize_handles_no_records(self):
		summary = summarize_durations([], binaries=[])
		self.assertEqual(summary["tests"], 0)
		self.assertEqual(summary["total_time_ms"], 0.0)
		self.assertEqual(summary["slowest"], [])


class TestCMakeWiringTest(unittest.TestCase):
	def test_testrunner_registered_with_ctest_and_shard_passthrough(self):
		cmake = Path(__file__).resolve().parents[2] / "CMakeLists.txt"
		text = cmake.read_text(encoding="utf-8-sig")
		self.assertIn("add_test(NAME testrunner COMMAND $<TARGET_FILE:${TARGET_TESTRUNNER}>)\n", text)
		# run_cxx_tests 脚本必须把分片/时长输出环境变量透传给每个测试二进制。
		self.assertIn("GTEST_SHARD_INDEX", text)
		self.assertIn("GTEST_TOTAL_SHARDS", text)
		self.assertIn("QM_GTEST_DURATION_DIR", text)
		self.assertIn("GTEST_OUTPUT", text)
		# 并行覆盖入口：逐二进制注册的 CTest 集上并行调度。
		self.assertIn("run_cxx_tests_parallel", text)
		# 纯构建入口：Release CI 构建腿只编译不运行，运行交给分片 job。
		self.assertIn("build_cxx_test_binaries", text)


if __name__ == "__main__":
	unittest.main()
