import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from qmclient_scripts.runtime_diagnostics import compare_runs, motion_consistency as motion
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


class PredictionCheckTest(unittest.TestCase):
	def test_posts_use_first_responding_frame_and_respect_missing_release_and_frame_gaps(self):
		rows = [frame(i, i) for i in range(10)]
		for i, row in enumerate(rows):
			row.update(direction=int(2 <= i < 6), qpi_lead_ticks=1, hook_state=int(i >= 7))
		posts = [{"label": label, "post_qpc": t, "posted_qpc": t + 1} for label, t in
		         (("D down", 15), ("K down", 21), ("K up", 36), ("D up", 51), ("K down", 64))]
		stats = motion.posted_responses(rows, posts, 0, 100, 1000)
		self.assertEqual([item["frame"] for item in stats["direction"]["events"]], [2, 6])
		self.assertEqual(stats["direction"]["events"][0]["to_present_ms"], 8)
		self.assertEqual(stats["direction"]["to_display_ms"]["n"], 0)
		self.assertEqual(stats["hook"]["posted"], 3)
		self.assertEqual(stats["hook"]["transitions"], 2)
		self.assertEqual([item["frame"] for item in stats["hook"]["events"]], [7])
		self.assertEqual(motion.posted_responses(rows[:2] + rows[3:], posts, 0, 100, 1000)["direction"]["to_present_ms"]["n"], 1)

	def test_visible_hook_can_lag_behind_the_predicted_head(self):
		rows = [frame(i, i) for i in range(8)]
		for i, row in enumerate(rows):
			row.update(direction=0, qpi_lead_ticks=.4, hook_state=int(2 <= i < 5), hook_drawn=int(3 <= i < 6))
		posts = [{"label": label, "post_qpc": at, "posted_qpc": at + 1}
		         for label, at in (("K down", 16), ("K up", 44))]
		result = motion.posted_responses(rows, posts, 0, 80, 1000)
		self.assertEqual([e["frame"] for e in result["hook"]["events"]], [2, 5])
		self.assertEqual([e["frame"] for e in result["hook_drawn"]["events"]], [3, 6])
		self.assertEqual(result["hook_drawn"]["events"][0]["hold_ms"], 28)
		self.assertNotIn("hold_ms", result["hook_drawn"]["events"][1])
		for row in rows:
			del row["hook_drawn"]
		self.assertNotIn("hook_drawn", motion.posted_responses(rows, posts, 0, 80, 1000))

	def test_loop_reports_only_complete_iterations_and_isolates_first_stall(self):
		row = frame(5, 0)
		row.update(input_end_ns=50_000, pump_start_ns=100_000, pump_end_ns=300_000,
		           game_update_end_ns=350_000, prediction_end_ns=500_000, update_end_ns=900_000,
		           render_real_ns=51_000_000)
		slow = dict(row, frame=7, render_real_ns=61_000_000, update_end_ns=10_900_000)
		report = motion.loop_times([row, slow, dict(row, input_end_ns=-1), dict(row, pump_end_ns=1)])
		self.assertEqual(report["total_ms"]["n"], 2)
		self.assertEqual(report["incomplete"], 2)
		self.assertEqual(report["slowest"]["frame"], 7)
		self.assertAlmostEqual(report["slowest"]["parts_ms"]["after_prediction"], 10.4)
		self.assertAlmostEqual(report["parts_ms"]["network"]["p50"], .2)

	def test_delivery_only_counts_actual_feedback_and_separates_connections(self):
		rows = [frame(1, 0), frame(3, 1)]
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "deliveries.csv"
			path.write_text(
				"slot,tick,sent_ns,direction,hook,jump,received_ns,margin_ms,left_ms\n"
				"0,6,5000000,-1,0,0,10000000,30,4\n"
				"0,7,10000000,0,0,0,-1,0,0\n"
				"1,7,11000000,1,0,0,16000000,25,14\n"
				"0,8,30000000,0,0,0,45000000,20,-2\n"
				"0,10,50000000,1,0,0,-1,0,0\n", encoding="utf-8")
			result = motion.delivery_stats(path, rows, 10, 50, 1000)
			self.assertEqual(result["0"]["sent"], 2)
			self.assertEqual(result["0"]["timing_replies"], 1)
			self.assertEqual(result["0"]["without_reply"], 1)
			self.assertEqual(result["0"]["late_replies"], 1)
			self.assertEqual(result["0"]["after_motion_change_ticks"], {1: 1})
			self.assertEqual(result["0"]["round_trip_ms"]["p50"], 15)
			self.assertEqual(result["1"]["left_ms"]["p50"], 14)
			self.assertEqual(result["1"]["after_motion_change_ticks"], {})

	def test_sparse_authority_and_unknown_freeze_are_not_zero_errors(self):
		rows = [frame(i, i) for i in range(8)]
		for row in rows:
			row.update(qpi_lead_ticks=.5, hook_state=0, regular_distance=-2, regular_hook_error=-1,
			           regular_freeze_error=-1, ahead_distance=-2, ahead_hook_error=-1, ahead_freeze_error=-1)
		rows[0].update(regular_distance=999, regular_hook_error=0)
		rows[1].update(regular_distance=5, regular_hook_error=1, regular_freeze_error=1, ahead_distance=-1)
		rows[2].update(regular_distance=0, regular_hook_error=0, ahead_distance=3, ahead_hook_error=0, hook_state=4)
		rows[3].update(regular_distance=-1)
		rows[4].update(qpi_lead_ticks=0)
		rows[5].update(qpi_lead_ticks=-1)
		rows[7].update(regular_distance=999)
		result = motion.analyze(rows, [], 10, 70, 1000, 100)["steady"]["prediction"]
		self.assertEqual(result["frames"], 5)
		self.assertEqual(result["advanced_frames"], 4)
		self.assertEqual(result["hook_states"], {0: 4, 4: 1})
		self.assertEqual(result["regular"]["recorded"], 3)
		self.assertEqual(result["regular"]["confirmed"], 2)
		self.assertEqual(result["regular"]["distance"]["p50"], 2.5)
		self.assertEqual(result["regular"]["hook"], {"known": 2, "mismatches": 1})
		self.assertEqual(result["regular"]["freeze"], {"known": 1, "mismatches": 1})
		self.assertEqual(result["ahead"]["confirmed"], 1)
		self.assertEqual(result["ahead"]["unconfirmed"], 1)
		self.assertEqual(result["ahead"]["freeze"]["known"], 0)

	def test_lead_dropouts_do_not_cross_missing_frames_or_player_changes(self):
		rows = [frame(i, 5 * i) for i in range(8)]
		for i, row in enumerate(rows):
			row.update(render_real_ns=i * 500_000, game_tick=20, pred_tick=20 + i % 2, qpi_lead_ticks=i % 2,
			           camera_x=6 * i if i < 2 else 6)
		rows[4].update(local_id=4)
		rows[6].update(frame=66)
		stats = motion.prediction_continuity(rows)
		self.assertEqual(stats["zero_lead_at_equal_tick"], 4)
		self.assertEqual(stats["lead_dropouts"], 1)
		self.assertEqual(stats["pairs_under_2ms"], 3)
		self.assertEqual(stats["player_steps_over_4"], 3)
		self.assertEqual(stats["camera_steps_over_4"], 1)
		for row in rows:
			row["qpi_lead_ticks"] = 0
		self.assertEqual(motion.prediction_continuity(rows)["lead_dropouts"], 0)

	def test_first_and_last_visible_preview_share_the_exact_same_authority_sample(self):
		rows = [frame(i, i) for i in range(3)]
		for change, row in enumerate(rows):
			row.update(qpi_lead_ticks=1, hook_state=0, ahead_distance=5 + change, ahead_hook_error=0,
			           ahead_freeze_error=-1, last_ahead_distance=1 - change, last_ahead_hook_error=0,
			           last_ahead_freeze_error=-1, preview_action_changed=change if change < 2 else -1)
		last = motion.prediction(rows)["last_ahead"]
		self.assertEqual(last["unchanged"]["pairs"], 1)
		self.assertEqual(last["changed"]["first_distance"]["p50"], 6)
		self.assertEqual(last["changed"]["last_distance"]["p50"], 0)
		self.assertEqual(last["unchanged"]["last_distance"]["p50"], 1)
		self.assertEqual(last["unconfirmed"], 1)

	def test_old_rows_do_not_fabricate_prediction_measurements(self):
		result = motion.analyze([frame(i, i) for i in range(6)], [], 1, 70, 1000, 100)
		self.assertNotIn("prediction", result["steady"])

	def test_hook_scenario_keeps_direction_events_and_releases_all_keys(self):
		from qmclient_scripts.runtime_diagnostics.run import _movement_events
		events = list(_movement_events(3.0, True))
		self.assertEqual([e for e in events if e[1] != ord("K")], list(_movement_events(3.0, False)))
		self.assertEqual(events, sorted(events))
		held = {}
		taps = []
		for when, key, down in events:
			if down:
				self.assertNotIn(key, held)
				held[key] = when
			else:
				duration = when - held.pop(key)
				if key == ord("K"):
					taps.append(duration)
		self.assertFalse(held)
		self.assertLess(min(taps), .02)
		self.assertGreater(max(taps), .25)


class InputEvidenceTest(unittest.TestCase):
	def test_short_presses_keep_late_observations_out_of_original_response_samples(self):
		rows = [frame(i, i) for i in range(17)]
		for i, row in enumerate(rows):
			row.update(direction=0, qpi_lead_ticks=1, hook_state=0, hook_drawn=int(i in (2, 5, 8, 14)))
		# 首次可见时刻依次为 20、50、80、无。最后一组恰好 20ms，不属于短按。
		posts = [{"label": label, "post_qpc": at, "posted_qpc": at + 1}
		         for down, up in ((16, 24), (46, 53), (76, 79), (106, 111), (136, 156))
		         for label, at in (("K down", down), ("K up", up))]
		result = motion.posted_responses(rows, posts, 0, 170, 1000)["hook_drawn"]
		self.assertEqual(result["short_presses"],
		                 {"paired": 4, "eligible": 4, "matched": 3, "render_before_release": 2, "present_before_release": 1})
		down = [e for e in result["events"] if e["label"] == "K down"]
		self.assertEqual([e["frame"] for e in down], [2, 5, 14])
		self.assertEqual([e["present_before_release"] for e in down], [True, False, True])
		rows[7]["focused"] = 0
		short = motion.posted_responses(rows, posts, 0, 170, 1000)["hook_drawn"]["short_presses"]
		self.assertEqual(short["paired"], 4)
		self.assertEqual(short["eligible"], 3)
		self.assertEqual(short["matched"], 2)

	def test_delivery_by_motion_uses_exact_window_and_send_order_for_both_connections(self):
		ns = 2 ** 55 + 1
		qpc = 2 ** 54 + 1
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "frames.csv"
			path.write_text(f"frame,render_real_ns,render_qpc,counter_hz\n1,{ns},{qpc},10000000\n", encoding="utf-8")
			rows = motion.read_frames(path)
			path = Path(folder) / "deliveries.csv"
			# 以窗口外的上一拍建立参照。回报顺序颠倒，缺失回报里的余量无意义。
			path.write_text(
				"slot,tick,sent_ns,direction,hook,jump,received_ns,margin_ms,left_ms\n"
				f"1,10,{ns+90},0,0,0,-1,0,0\n"
				f"0,10,{ns+99},0,0,0,-1,0,0\n"
				f"0,11,{ns+100},1,0,0,{ns+190},16,-6\n"
				f"1,11,{ns+100},0,0,1,-1,0,0\n"
				f"0,12,{ns+110},1,0,0,{ns+160},16,5\n"
				f"1,12,{ns+110},0,0,1,{ns+170},16,-1\n"
				f"0,13,{ns+140},1,1,0,-1,0,-9\n"
				f"0,15,{ns+160},1,1,0,{ns+220},16,-2\n"
				f"0,16,{ns+175},0,1,0,-1,0,0\n"
				f"0,16,{ns+190},0,1,0,{ns+250},16,0\n"
				f"0,17,{ns+200},0,1,0,-1,0,0\n"
				f"0,20,{ns+299},-1,1,0,-1,0,0\n"
				f"0,21,{ns+300},-1,1,0,-1,0,0\n", encoding="utf-8")
			stats = motion.delivery_stats(path, rows, qpc + 1, qpc + 3, 10_000_000)
		for totals in stats.values():
			for field in ("sent", "late_replies", "without_reply", "timing_replies"):
				self.assertEqual(sum(g[field] for g in totals["by_motion"].values()), totals[field])
		self.assertEqual(stats["0"]["sent"], 8)
		main = stats["0"]["by_motion"]
		self.assertEqual(main["motion_change"], {"sent": 3, "timing_replies": 1, "late_replies": 1, "without_reply": 2})
		self.assertEqual(main["next_tick"]["sent"], 1)
		self.assertEqual(main["regular"]["late_replies"], 1)
		self.assertEqual(main["same_tick"]["sent"], 2)
		self.assertEqual(main["unknown"]["sent"], 1)
		self.assertEqual(stats["1"]["by_motion"]["motion_change"]["without_reply"], 1)
		self.assertEqual(stats["1"]["by_motion"]["next_tick"]["late_replies"], 1)

	def test_delivery_does_not_infer_changes_from_rewound_ticks(self):
		with tempfile.TemporaryDirectory() as folder:
			path = Path(folder) / "deliveries.csv"
			path.write_text(
				"slot,tick,sent_ns,direction,hook,jump,received_ns,margin_ms,left_ms\n"
				"0,8,0,0,0,0,-1,0,0\n0,7,1,1,0,0,-1,0,0\n0,9,2,0,0,0,-1,0,0\n", encoding="utf-8")
			stats = motion.delivery_stats(path, [frame(0, 0)], 0, 1, 1000)["0"]
		self.assertEqual(stats["by_motion"]["unknown"]["sent"], 3)
		self.assertEqual(stats["by_motion"]["motion_change"]["sent"], 0)

	@staticmethod
	def step_rows(distance, catchup):
		return [
			dict(frame(1, 0), game_tick=98, pred_tick=101, regular_distance=distance, qpi_lead_ticks=1,
			     render_ns=0, render_real_ns=100_000),
			dict(frame(2, 1), game_tick=98, pred_tick=102, regular_distance=37, qpi_lead_ticks=1,
			     render_ns=1_000_000, render_real_ns=11_000_000 if catchup else 1_000_000),
			dict(frame(3, 9), game_tick=101, pred_tick=103, regular_distance=17, qpi_lead_ticks=1,
			     render_ns=11_400_000 if catchup else 1_400_000, render_real_ns=11_500_000 if catchup else 1_500_000),
		]

	def test_step_keeps_clock_and_exact_authority_tick_evidence_independent(self):
		for error, stalled, kind in ((4, False, "same_tick_error"), (0, True, "clock_catchup"),
		                             (7, True, "both"), (-1, False, "unknown"), (0, False, "unknown")):
			with self.subTest(kind=kind, error=error):
				stats = motion.prediction_continuity(self.step_rows(error, stalled))
				self.assertEqual(stats["player_steps_over_4"], 1)
				self.assertEqual(stats["player_steps_over_4_by_evidence"][kind], 1)
				step, = stats["player_step_events"]
				self.assertEqual(step["frame"], 3)
				self.assertEqual(step["regular_distance"], error if error >= 0 else None)
				self.assertEqual(step["render_gap_ms"], .5)

	def test_step_does_not_reuse_authority_across_broken_frame_chains(self):
		for change in ({"local_id": 7}, {"dummy": 1}, {"local_path": 1}, {"focused": 0}, {"frame": 0},
		               {"game_tick": 100}, {"pred_tick": 105}):
			with self.subTest(change=change):
				rows = self.step_rows(5, False)
				rows[0].update(change)
				stats = motion.prediction_continuity(rows)
				self.assertEqual(stats["player_steps_over_4_by_evidence"]["unknown"], 1)
				self.assertIsNone(stats["player_step_events"][0]["prediction_frame"])


class GpuTimingTest(unittest.TestCase):
	def test_delayed_completion_is_distinct_from_present_and_display(self):
		rows = [frame(i, i) for i in range(8)]
		for i, row in enumerate(rows):
			row.update(direction=int(i >= 2))
		rows[2].update(gpu_requested=1, gpu_submit_qpc=21, gpu_start_qpc=22, gpu_end_qpc=27,
		               gpu_duration_ns=5_000_000, gpu_calibration_deviation_ns=400, key_ns=19_000_000)
		report = motion.analyze(rows, [], 1, 80, 1000, 144)["steady"]
		self.assertEqual(report["gpu"]["frame_span_ms"]["mean"], 5)
		self.assertEqual(report["gpu"]["submit_to_start_ms"]["mean"], 1)
		self.assertEqual(report["key_ns"]["to_present_ms"]["mean"], 4)
		self.assertEqual(report["key_ns"]["to_gpu_end_ms"]["mean"], 8)
		self.assertEqual(report["key_ns"]["to_display_ms"]["n"], 0)
		posts = [{"label": "D down", "post_qpc": 15, "posted_qpc": 16}]
		item = motion.posted_responses(rows, posts, 1, 80, 1000)["direction"]["events"][0]
		self.assertEqual(item["to_gpu_end_ms"], 12)
		self.assertNotIn("to_display_ms", item)

	def test_unavailable_or_mismatched_clocks_are_counted_and_never_substituted(self):
		rows = [frame(i, i) for i in range(1, 7)]
		for row in rows:
			row.update(gpu_requested=1, gpu_submit_qpc=row["render_qpc"] + 1, gpu_duration_ns=1_000_000)
		rows[0]["gpu_duration_ns"] = 0
		rows[1].update(gpu_start_qpc=22, gpu_end_qpc=23, gpu_calibration_deviation_ns=100001)
		rows[2].update(gpu_start_qpc=32, gpu_end_qpc=42, gpu_calibration_deviation_ns=40)
		rows[3].update(gpu_start_qpc=42, gpu_end_qpc=43, gpu_calibration_deviation_ns=40, present_ok=0)
		rows[4].update(gpu_start_qpc=52, gpu_end_qpc=53, gpu_calibration_deviation_ns=40, gpu_submit_qpc=47)
		report = motion.gpu_timings(rows, 1000)
		self.assertEqual(report["missing"], 1)
		self.assertEqual(report["duration_only"], 5)
		self.assertEqual(report["frame_span_ms"]["n"], 5)
		self.assertEqual(report["render_to_end_ms"]["n"], 0)
		self.assertFalse(motion.correlated_gpu(frame(1, 0), 1000))

	def test_signed_wait_within_calibration_error_is_retained(self):
		row = dict(frame(1, 0), gpu_requested=1, gpu_submit_qpc=100, gpu_start_qpc=98, gpu_end_qpc=108,
		           gpu_duration_ns=1000, gpu_calibration_deviation_ns=300)
		report = motion.gpu_timings([row], 10_000_000)
		self.assertAlmostEqual(report["submit_to_start_ms"]["mean"], -0.0002)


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
	def test_lows_use_the_mean_of_the_slowest_intervals_rounded_up(self):
		result = pm.intervals(enumerate([1] * 999 + [5, 15]))
		self.assertAlmostEqual(result["fps"]["mean"], 1000 * 1001 / 1019)
		self.assertAlmostEqual(result["fps"]["low_1pct"], 1000 * 11 / 29)
		self.assertEqual(result["fps"]["low_0.1pct"], 100)
		self.assertEqual(pm.intervals(enumerate([None, 0, float("nan")]))["fps"], {})

	def test_present_intervals_use_backend_window_and_keep_gaps(self):
		rows = [frame(i, i) for i in range(1, 10)]
		rows[3]["present_ok"] = 0
		rows[5]["present_begin_qpc"] += 2
		del rows[6]
		steady = motion.analyze(rows, [], 21, 91, 1000, 100)["steady"]
		self.assertEqual(steady["present_failures"], 1)
		self.assertEqual(steady["states"], {3: 6})
		# 后端窗口包含帧 2 到 3，帧 5 到 6，不跨越失败的帧 4、缺失的帧 7 和结束边界。
		self.assertEqual(steady["backend_presents"]["ms"]["n"], 2)
		self.assertEqual(steady["backend_presents"]["ms"]["mean"], 11)
		self.assertEqual(steady["backend_presents"]["abs_delta_ms"]["n"], 0)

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


class ServerReceiveTest(unittest.TestCase):
	def test_delay_uses_receive_direction_and_confirms_the_actual_values(self):
		from qmclient_scripts.runtime_diagnostics.run import _configure_receive
		from unittest.mock import Mock, call
		server = Mock()
		_configure_receive(server, (21, 9, 4, 5))
		self.assertEqual(server.command.call_args_list, [
			call("sv_net_fake_rtt 42"), call("sv_net_fake_rtt"),
			call("sv_net_fake_jitter 9"), call("sv_net_fake_jitter"),
			call("sv_net_fake_loss 4"), call("sv_net_fake_loss"),
			call("sv_net_fake_reorder 5"), call("sv_net_fake_reorder"),
		])
		self.assertEqual(server.wait_for_log_exact.call_args_list,
		                 [call(f"config: Value: {value}", timeout=3) for value in (42, 9, 4, 5)])

	def test_out_of_range_network_settings_are_not_silently_clamped(self):
		from qmclient_scripts.runtime_diagnostics.run import _server_receive
		for values in ((-1, 0, 0, 0), (1001, 0, 0, 0), (20, 1001, 0, 0), (0, 0, 101, 0), (0, 0, 0, -1)):
			with self.subTest(values=values), self.assertRaises(ValueError):
				_server_receive(values)


class RunComparisonTest(unittest.TestCase):
	def setUp(self):
		tmp = tempfile.TemporaryDirectory()
		self.addCleanup(tmp.cleanup)
		self.root = Path(tmp.name)

	def sample(self, name, client, interval=10, first_tick=5, **changes):
		folder = self.root / name
		folder.mkdir()
		condition = dict(mode="demo", backend="Vulkan", window="window", physical="1920x1080", refresh_hz=144,
		                 duration_s=1, warmup_s=4, map="dm1", demo_sha256="demo", server_sha256="server",
		                 dummies=0, inject_chat=0, zoom_cycle=False, motion_run=False, motion_mouse=False,
		                 settings={}, set=[], client_sha256=client)
		condition.update(changes)
		rows = [frame(i, 0) for i in range(0, 1001, interval)]
		for row in rows:
			row.update(state=4, game_tick=first_tick + row["frame"] // 20)
			row["render_qpc"] /= 10
			row["present_begin_qpc"] /= 10
			row["present_end_qpc"] /= 10
		for i, row in enumerate(rows):
			row["frame"] = i + 1
		summary = motion.analyze(rows, [], 0, 1001, 1000, 144)
		(folder / "smoothness.json").write_text(json.dumps(summary), encoding="utf-8")
		(folder / "report.json").write_text(json.dumps(dict(run_id=name, condition=condition)), encoding="utf-8")
		return folder

	def test_repeats_use_run_medians_and_keep_raw_samples(self):
		a = [self.sample("a1", "a"), self.sample("a2", "a", 20)]
		b = [self.sample("b1", "b", 5), self.sample("b2", "b", 5)]
		comparison = compare_runs.compare(a, b)
		self.assertEqual(comparison["baseline"]["median"]["mean"], 75)
		self.assertEqual(comparison["candidate"]["median"]["mean"], 200)
		self.assertEqual(comparison["candidate"]["runs"][0]["intervals"], 200)
		self.assertAlmostEqual(comparison["change_pct"]["p99_ms"], -200 / 3)

	def test_mismatched_workloads_and_reused_samples_are_rejected(self):
		a = self.sample("a", "base")
		for other in (a, self.sample("b", "b", first_tick=12), self.sample("c", "b", physical="800x600"),
		              self.sample("d", "b", demo_sha256="another"), self.sample("e", "b", set=["gfx_vsync=1"]),
		              self.sample("f", "b", motion_hook=True), self.sample("g", "b", server_rx=[25, 0, 3, 1]),
		              self.sample("h", "b", server_inputs=True)):
			with self.subTest(other=other), self.assertRaises(ValueError):
				compare_runs.compare([a], [other])
