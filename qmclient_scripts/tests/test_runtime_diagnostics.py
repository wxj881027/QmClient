import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "runtime_diagnostics"))
from run import _frame_rows, summarize_frames


class RuntimeDiagnosticsParseTest(unittest.TestCase):
	def test_frame_rows_match_json_and_plain_stage_lines(self):
		lines = [
			'2026 I perf/connect: {"stage":"video_modes_prewarm","duration_ms":395.336}',
			"stage=map_layer_prepare duration_ms=1.234 frame=42 session=7",
			"unrelated log line",
		]
		rows = _frame_rows(lines)
		self.assertEqual(len(rows), 2)
		summary = summarize_frames(rows)
		self.assertEqual(summary["numeric_samples"], 2)
		self.assertEqual(summary["by_stage"]["video_modes_prewarm"]["max_ms"], 395.336)
		self.assertEqual(summary["by_stage"]["map_layer_prepare"]["median_ms"], 1.234)

	def test_summarize_without_numeric_rows_is_honest(self):
		summary = summarize_frames(["nothing here"])
		self.assertEqual(summary["numeric_samples"], 0)
		self.assertNotIn("median_ms", summary)


if __name__ == "__main__":
	unittest.main()
