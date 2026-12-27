import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from qmclient_scripts.runtime_diagnostics import motion_consistency as motion
from qmclient_scripts.runtime_diagnostics import presentmon as pm


def frame(i, x):
	return {
		"frame": i, "render_ns": i * 10_000_000, "render_real_ns": i * 10_000_000,
		"render_qpc": i * 10, "counter_hz": 1000, "state": 3, "dummy": 0, "focused": 1,
		"input": 1, "motion": 1, "present_begin_qpc": i * 10 + 1, "present_end_qpc": i * 10 + 3,
		"present_ns": i * 10_000_000 + 3_000_000, "present_ok": 1, "key_ns": 0, "mouse_read_ns": 0,
		"local_id": 0, "local_path": 2, "local_x": x, "local_y": 0, "local_ground": 1, "local_vx": 10, "local_vy": 0,
		"other_id": -1, "other_ground": 0, "origin_x": 0, "origin_y": 0, "scale_x": 2, "scale_y": 2,
		"camera_x": 0, "camera_y": 0,
	}


def event(t, latency="1", interval="10"):
	return {"TimeInQPC": str(t), "MsUntilDisplayed": latency, "MsBetweenPresents": "10",
	        "MsBetweenDisplayChange": interval, "FrameType": "Application"}


class MotionConsistencyTest(unittest.TestCase):
	def test_population_cv_and_undefined_motion(self):
		self.assertEqual(motion.cv([1, 3]), .5)
		self.assertIsNone(motion.cv([]))
		self.assertIsNone(motion.cv([1]))
		self.assertIsNone(motion.cv([0, 0]))

	def test_display_time_changes_motion_cv_on_the_same_frames(self):
		rows = [frame(1, 0), frame(2, 5), frame(3, 10)]
		events = [event(12), event(22), event(32, "11", "20")]
		rows[1]["key_ns"] = 19_000_000
		steady = motion.analyze(rows, events, 10, 50, 1000, 100, min_ms=0)["steady"]
		screen = steady["local"]["screen"]
		self.assertAlmostEqual(screen["display_cv"], 1 / 3)
		self.assertEqual(screen["render_cv_matched"], 0)
		self.assertAlmostEqual(screen["difference"], 1 / 3)
		self.assertEqual(steady["key_ns"]["to_present_ms"]["p50"], 4)
		self.assertEqual(steady["key_ns"]["to_display_ms"]["p50"], 4)

	def test_locked_camera_keeps_screen_stationary_and_scrolling_scene_measurable(self):
		rows = [frame(i, i * 5) for i in range(8)]
		for row in rows:
			row["camera_x"] = row["origin_x"] = row["local_x"]
		result = motion.motion(rows, "local")
		self.assertIsNone(result["screen"]["render_cv_all"])
		self.assertEqual(result["relative_step_world"]["p99"], 0)
		self.assertEqual(result["scene"]["render_cv_all"], 0)
		self.assertIsNone(result["scene"]["display_cv"])

	def test_velocity_filter_does_not_hide_position_jitter(self):
		rows = [frame(1, 0), frame(2, 1), frame(3, 4)]
		self.assertAlmostEqual(motion.motion(rows, "local", min_ms=0)["screen"]["render_cv_all"], .5)
		rows[1]["local_vx"] = 9.5
		self.assertEqual(motion.motion(rows, "local", min_ms=0)["render_pairs"], 0)

	def test_cannot_bridge_missing_or_foreign_player_frames(self):
		for key, value in (("local_id", 1), ("local_path", 1), ("focused", 0), ("local_ground", 0), ("frame", 10)):
			with self.subTest(key=key):
				rows = [frame(i, i) for i in range(3)]
				rows[1][key] = value
				self.assertEqual(motion.motion(rows, "local", min_ms=0)["render_pairs"], 0)

	def test_dropped_frame_is_skipped_but_unmatched_display_breaks_pairs(self):
		rows = [frame(i, i) for i in range(1, 6)]
		events = [event(12), event(22, "NA"), event(32), event(40), event(52)]
		motion.match_displays(rows, events)
		self.assertEqual(motion.motion(rows, "local")["display_pairs"], 1)

	def test_ambiguous_present_does_not_produce_display_latency(self):
		row = frame(1, 10)
		row["key_ns"] = 1
		result = motion.analyze([row], [event(11), event(12)], 1, 20, 1000, 100)["steady"]
		self.assertEqual(result["matching"]["matched_presents"], 0)
		self.assertEqual(result["key_ns"]["to_display_ms"]["n"], 0)
		self.assertEqual(result["key_ns"]["to_present_ms"]["n"], 1)


	def test_sparse_driver_overlap_does_not_infer_an_input_display_time(self):
		rows = [frame(i, i) for i in range(1, 7)]
		rows[0]["mouse_read_ns"] = 9_000_000
		result = motion.analyze(rows, [event(12), event(22)], 1, 70, 1000, 100)["steady"]
		self.assertFalse(result["matching"]["join_accepted"])
		self.assertEqual(result["mouse_read_ns"]["to_display_ms"]["n"], 0)
		self.assertEqual(result["local"]["display_pairs"], 0)
		self.assertEqual(result["local"]["render_pairs"], 5)

	def test_grounded_snapshot_uses_speed_with_half_gravity_step(self):
		rows = [frame(i, i) for i in range(7)]
		for i, row in enumerate(rows):
			row.update(other_ground=1, other_id=3, other_path=1, other_vx=10, other_vy=.5 * (i % 2),
			           other_x=i, other_y=0)
		self.assertEqual(motion.motion(rows, "other", target_speed=10)["render_pairs"], 6)
		for row in rows:
			row["other_path"] = 2
		self.assertEqual(motion.motion(rows, "other", target_speed=10)["render_pairs"], 0)


class DisplayTimingTest(unittest.TestCase):
	def test_strict_thresholds_timestamps_and_differences(self):
		result = pm.intervals([(i, ms) for i, ms in enumerate([8, 16, 33, 34])])
		self.assertEqual(result["over_ms"], {"8": 3, "16": 2, "33": 1})
		self.assertEqual([s["at_s"] for s in result["spikes"]], [1, 2, 3])
		self.assertEqual(result["abs_delta_ms"]["p50"], 8)

	def test_no_blending_startup_with_steady_or_missing_metrics_with_zero(self):
		result = motion.analyze([], [event(10, "1", "40"), event(80, "1", "20")], 50, 100, 1000, 100)
		self.assertEqual(result["warmup"]["presentmon"]["display"]["over_ms"]["33"], 1)
		steady = result["steady"]["presentmon"]
		self.assertEqual(steady["display"]["over_ms"]["33"], 0)
		self.assertEqual(steady["nearest_period_error_ms"]["p50"], 0)
		self.assertIsNone(steady["explicit_repeats"])
		self.assertEqual(steady["input_to_photon_ms"]["n"], 0)

	def test_explicit_repeat_and_missing_display_are_distinct(self):
		rows = [event(12), event(22, "NA"), dict(event(32), FrameType="Repeated")]
		result = pm.summarize(rows, 1, 1000, 100)
		self.assertEqual(result["not_displayed"], 1)
		self.assertEqual(result["explicit_repeats"], 1)
		self.assertEqual(result["display"]["ms"]["n"], 2)

	def test_missing_tool_has_install_hint(self):
		with patch.object(pm.shutil, "which", return_value=None):
			with self.assertRaisesRegex(FileNotFoundError, "--presentmon-exe"):
				pm.executable()

	def test_capture_filters_pid_and_fails_if_process_exits_without_csv(self):
		with tempfile.TemporaryDirectory() as folder, patch.object(pm.subprocess, "Popen") as popen:
			capture = pm.Capture("tool", 333, Path(folder), 10)
			args = popen.call_args.args[0]
			self.assertEqual(args[args.index("--process_id") + 1], "333")
			self.assertIn("--qpc_time", args)
			self.assertIn("--track_frame_type", args)
			popen.return_value.wait.return_value = 0
			with self.assertRaises(RuntimeError):
				capture.finish()

	def test_real_csv_layout_selects_target_pid_and_dominant_chain(self):
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "p.csv"
			path.write_text("ProcessID,SwapChainAddress,TimeInQPC,MsUntilDisplayed,MsBetweenPresents,MsBetweenDisplayChange\n"
			                "3,A,10,1,5,10\n4,B,11,2,5,10\n3,B,15,NA,5,NA\n3,A,20,2,5,10\n", encoding="utf-8")
			rows, chains = pm.read_csv(path, 3)
			self.assertEqual(chains, {"A": 2, "B": 1})
			self.assertEqual([r["TimeInQPC"] for r in rows], ["10", "20"])
			with self.assertRaises(ValueError):
				pm.read_csv(path)
