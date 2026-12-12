import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "runtime_diagnostics"))
from run import _frame_rows, _rows_by_phase, summarize_frames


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

	def test_rows_by_phase_buckets_by_zoom_state(self):
		from datetime import datetime

		t0 = datetime(2026, 12, 12, 20, 0, 0).timestamp()
		phases = [
			{"label": "start", "at": t0},
			{"label": "chat_say_0", "at": t0 + 10},
			{"label": "zoom 0", "at": t0 + 20},
			{"label": "zoom 20", "at": t0 + 40},
			{"label": "end", "at": t0 + 50},
		]
		rows = [
			'2026-12-12 20:00:05 I perf/x: {"stage":"s","duration_ms":1.0}',
			'2026-12-12 20:00:25 I perf/x: {"stage":"s","duration_ms":2.0}',
			'2026-12-12 20:00:45 I perf/x: {"stage":"s","duration_ms":3.0}',
			'no timestamp duration_ms=9.9',
		]
		out = _rows_by_phase(rows, phases)
		self.assertEqual(out["zoom 10 (initial)"]["numeric_samples"], 1)
		self.assertEqual(out["zoom 0"]["numeric_samples"], 1)
		self.assertEqual(out["zoom 20"]["numeric_samples"], 1)
		self.assertEqual(out["unmatched_timestamp"]["numeric_samples"], 1)

	def test_summarize_without_numeric_rows_is_honest(self):
		summary = summarize_frames(["nothing here"])
		self.assertEqual(summary["numeric_samples"], 0)
		self.assertNotIn("median_ms", summary)


if __name__ == "__main__":
	unittest.main()
