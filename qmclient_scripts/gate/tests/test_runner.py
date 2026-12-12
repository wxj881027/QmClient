from __future__ import annotations

import io
import os
from pathlib import Path
import sys
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from lib import runner


class GateRunnerResourceTest(unittest.TestCase):
	def test_local_default_respects_six_job_budget(self):
		with mock.patch.dict(os.environ, {}, clear=True), mock.patch.object(os, "cpu_count", return_value=32):
			self.assertEqual(runner.resolve_parallel_jobs(), "6")

	def test_small_machine_does_not_exceed_available_cpus(self):
		with mock.patch.dict(os.environ, {}, clear=True), mock.patch.object(os, "cpu_count", return_value=2):
			self.assertEqual(runner.resolve_parallel_jobs(), "2")

	def test_ci_uses_available_cpus(self):
		with mock.patch.dict(os.environ, {"CI": "true"}, clear=True), mock.patch.object(os, "cpu_count", return_value=16):
			self.assertEqual(runner.resolve_parallel_jobs(), "16")

	def test_explicit_share_overrides_local_or_ci_default(self):
		with mock.patch.dict(os.environ, {"CI": "true", "QM_GATE_BUILD_JOBS": "3"}, clear=True), mock.patch.object(os, "cpu_count", return_value=16):
			self.assertEqual(runner.resolve_parallel_jobs(), "3")

	def test_invalid_share_is_rejected(self):
		for value in ("", "0", "-1", "abc"):
			with self.subTest(value=value), mock.patch.dict(os.environ, {"QM_GATE_BUILD_JOBS": value}, clear=True):
				with self.assertRaisesRegex(ValueError, "QM_GATE_BUILD_JOBS"):
					runner.resolve_parallel_jobs()


class GateRunnerConsoleTest(unittest.TestCase):
	def test_gbk_console_keeps_command_result_with_unencodable_output(self):
		for returncode in (0, 7):
			with self.subTest(returncode=returncode):
				raw = io.BytesIO()
				console = io.TextIOWrapper(raw, encoding="gbk", errors="strict")
				with mock.patch.object(sys, "stdout", console):
					code, output = runner.run([
						sys.executable,
						"-c",
						f"import sys; sys.stdout.buffer.write(b'diagnostic: ' + bytes([255,10])); sys.exit({returncode})",
					])
					console.flush()
				self.assertEqual(code, returncode)
				self.assertIn("diagnostic: \ufffd", output)
				self.assertIn(b"diagnostic: ?", raw.getvalue())

	def test_unicode_string_console_preserves_full_output(self):
		console = io.StringIO()
		with mock.patch.object(sys, "stdout", console):
			code, output = runner.run([
				sys.executable,
				"-c",
				"import sys; sys.stdout.buffer.write(b'diagnostic: ' + bytes([255,10]))",
			])
		self.assertEqual(code, 0)
		self.assertEqual(output, "diagnostic: \ufffd")
		self.assertIn("diagnostic: \ufffd", console.getvalue())


class GateRunnerOutputTruncationTest(unittest.TestCase):
	def _run_noisy(self, tmpdir, exit_code=0):
		out_dir = Path(tmpdir) / "gate-output"
		env = {"QM_GATE_OUTPUT_LIMIT": "2000", "QM_GATE_OUTPUT_DIR": str(out_dir)}
		console = io.StringIO()
		code = "import sys; [print(f'LINE-{i:04d}') for i in range(5000)]; sys.exit(%d)" % exit_code
		with mock.patch.dict(os.environ, env), mock.patch.object(sys, "stdout", console):
			result_code, output = runner.run([sys.executable, "-c", code], title="noisy")
		return result_code, output, console.getvalue(), out_dir

	def test_raw_output_returns_untruncated_text_for_structured_parsing(self):
		import json
		with __import__("tempfile").TemporaryDirectory() as tmpdir:
			out_dir = Path(tmpdir) / "gate-output"
			env = {"QM_GATE_OUTPUT_LIMIT": "2000", "QM_GATE_OUTPUT_DIR": str(out_dir)}
			console = io.StringIO()
			code = "import json; print(json.dumps({'items': list(range(2000))}))"
			with mock.patch.dict(os.environ, env), mock.patch.object(sys, "stdout", console):
				result_code, output = runner.run([sys.executable, "-c", code], title="json", raw_output=True)
			self.assertEqual(result_code, 0)
			self.assertEqual(json.loads(output), {"items": list(range(2000))})
			self.assertIn("gate output truncated", console.getvalue())

	def test_large_output_truncated_everywhere_but_full_log_on_disk(self):
		with __import__("tempfile").TemporaryDirectory() as tmpdir:
			result_code, output, console_text, out_dir = self._run_noisy(tmpdir)
			self.assertEqual(result_code, 0)
			self.assertLess(len(console_text), 6000)
			self.assertIn("gate output truncated", console_text)
			self.assertLess(len(output), 6000)
			logs = list(out_dir.glob("*.log"))
			self.assertEqual(len(logs), 1)
			full = logs[0].read_text(encoding="utf-8")
			self.assertIn("LINE-0000", full)
			self.assertIn("LINE-4999", full)
			self.assertNotIn("LINE-2500", output)
			self.assertIn("LINE-4999", output)
			self.assertIn(logs[0].as_posix(), output)

	def test_failed_large_output_return_is_bounded_and_points_to_log(self):
		with __import__("tempfile").TemporaryDirectory() as tmpdir:
			result_code, output, console_text, out_dir = self._run_noisy(tmpdir, exit_code=3)
			self.assertEqual(result_code, 3)
			self.assertIn("noisy 失败", output)
			self.assertLess(len(output), 6000)
			logs = list(out_dir.glob("*.log"))
			self.assertEqual(len(logs), 1)
			self.assertIn("LINE-4999", logs[0].read_text(encoding="utf-8"))

	def test_small_output_untouched_and_no_log_file(self):
		with __import__("tempfile").TemporaryDirectory() as tmpdir:
			out_dir = Path(tmpdir) / "gate-output"
			console = io.StringIO()
			with mock.patch.dict(os.environ, {"QM_GATE_OUTPUT_DIR": str(out_dir)}), mock.patch.object(sys, "stdout", console):
				code, output = runner.run([sys.executable, "-c", "print('hello')"])
			self.assertEqual(code, 0)
			self.assertEqual(output, "hello")
			self.assertFalse(out_dir.exists())


class GateReportSummaryPointerTest(unittest.TestCase):
	def test_summary_preview_keeps_log_pointer(self):
		from lib.report import ResultCollector

		results = ResultCollector()
		detail = "失败输出很长\n" + "x" * 500 + "\n[gate output truncated: showing first/last part; 完整输出已保存至: tmp/gate-output/x.log]"
		results.add("FAIL", "示例检查", detail)
		console = io.StringIO()
		with mock.patch.object(sys, "stdout", console):
			results.write_summary()
		text = console.getvalue()
		self.assertIn("tmp/gate-output/x.log", text)
		self.assertLess(len(text), 3000)


if __name__ == "__main__":
	unittest.main()
