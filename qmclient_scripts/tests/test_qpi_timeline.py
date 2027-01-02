"""检查同机双客户端的离线对齐，不需要窗口或网络。"""
import math
import unittest

from qmclient_scripts.integration.e2e_qpi_interactions import actions
from qmclient_scripts.runtime_diagnostics.qpi_timeline import (
	FrameSample, Timeline, clock_steps, closing_progress, collision_ticks, compare_pair, filter_metrics, geometry,
	in_sample_window, physical_path, pull_trials, sample_ticks, source_change, sustained_pulls,
)


def event(ms, tick, *, owner=0, remote=False, direction=0, hook=0, jump=0, fire=0):
	return {
		"at_ns": (1000 + ms) * 1_000_000, "local_ns": ms * 1_000_000, "tick": tick,
		"owner": owner, "remote": remote, "x": 160, "y": 0,
		"direction": direction, "hook": hook, "jump": jump, "fire": fire,
	}


def frame(ms, *, drawn=False, frozen=True, target=-1):
	return {
		"render_real_ns": ms * 1_000_000, "present_ns": (ms + 2) * 1_000_000,
		"pred_tick": 28, "pred_intra": .25, "local_phase": -3.5, "other_phase": -1.5,
		"hook_drawn": drawn, "other_hooked": target, "local_frozen": frozen, "local_x": ms, "local_y": 0,
	}


class QpiClosingTest(unittest.TestCase):
	def setUp(self):
		# 一拍缩短 10 个单位。两帧相隔半拍，实际只走了四成。
		self.physics = {(tick, i): dict(x=0, y=(60 - (tick - 20) * 10) * i, vx=0, vy=0, hooked_slot=1 if i == 0 else -1)
		                for i in (0, 1) for tick in range(20, 24)}
		self.a = self.sample(1, 2, 20.8, 52)
		self.b = self.sample(2, 12, 21.2, 48)

	@staticmethod
	def sample(number, ms, tick, distance, *, known=True, offset=0):
		row = dict(frame(ms), frame=number, local_x=1, other_x=1, other_y=distance)
		return FrameSample(row, offset, (0, 0), tick, None, (True, False), known, tick, 1.)

	def query(self, end):
		return dict(closing_progress(self.physics, self.a, end))

	def test_correct_positions_can_advance_less_than_the_time_between_submissions(self):
		r = self.query(self.b)
		self.assertAlmostEqual(r["pull_known_closing_ratio"], .8)
		self.assertAlmostEqual(r["pull_present_error"], 1)
		self.assertAlmostEqual(self.query(self.sample(2, 12, 21.3, 47))["pull_known_closing_ratio"], 1)

	def test_unseen_inputs_and_negligible_motion_do_not_estimate_pull_strength(self):
		self.assertEqual(self.query(self.sample(2, 12, 21.2, 48, known=False)), {"pull_present_error": 1})
		for (tick, index), row in self.physics.items():
			row["y"] = 60 * index
		self.assertEqual(self.query(self.b), {"pull_present_error": 4})

	def test_separate_clocks_missing_endpoints_and_hook_changes_are_excluded(self):
		for end in (self.sample(3, 12, 21.2, 48), self.sample(2, 12, 21.2, 48, offset=.1),
		            self.sample(2, 2, 21.2, 48), self.sample(2, 24, 21.2, 48), self.sample(2, 9, 20.7, 48)):
			self.assertFalse(self.query(end))
		self.physics[22, 0]["hooked_slot"] = -1
		self.physics[22, 1]["hooked_slot"] = 0
		self.assertFalse(self.query(self.b))
		self.physics[22, 0]["hooked_slot"] = 1
		del self.physics[20, 1]
		self.assertFalse(self.query(self.b))


class QpiTimelineTest(unittest.TestCase):
	def test_dodge_before_duel_has_a_horizontal_hook_after_a_real_jump(self):
		events = actions("duel", 2, 54, dodge_ticks=4)
		self.assertEqual(events, sorted(events))
		self.assertTrue(all(command.endswith(" 0") for _, _, command in events))
		for start in (0, 3400):
			self.assertIn((start + 560, 1, "qm_test_tee_input -160 0 0 0 1 0"), events)
			self.assertIn((start + 640, 0, "qm_test_tee_input 160 0 0 1 0 0"), events)
			self.assertIn((start + 820, 0, "qm_test_tee_input 160 0 0 0 0 0"), events)

	def test_jump_preinput_revises_the_visible_hook_only_across_adjacent_frames(self):
		timeline = Timeline([event(17, 21, owner=1, remote=True, jump=1)], 0, None, [])
		timeline.frames = [
			dict(frame(13), frame=11, local_hooked=1, local_phase=1.25, other_phase=1.25, other_x=5, other_y=0),
			dict(frame(18), frame=12, local_hooked=-1, local_phase=1.5, other_phase=.5, other_x=5, other_y=-70),
		]
		jumps = [(21, 0, 0, 1), (23, 0, 0, 0)]
		self.assertEqual(timeline.jump_revisions(jumps), [{
			"jump": 21, "cancelled": True, "same_tick": True, "peer_step": -.75, "local_step": .25, "visual_step": 70,
		}])
		timeline.frames[1]["other_phase"] = 1.5
		self.assertEqual(timeline.jump_revisions(jumps)[0]["peer_step"], .25)
		timeline.frames[1]["frame"] = 14
		self.assertFalse(timeline.jump_revisions(jumps))

	def test_changing_direction_while_holding_jump_is_not_a_second_jump(self):
		samples = [event(12, 21, owner=1, remote=True, jump=1), event(17, 23, owner=1, remote=True, jump=1, direction=1)]
		timeline = Timeline(samples, 0, None, [])
		timeline.frames = [dict(frame(ms), frame=i, local_hooked=-1, other_x=0, other_y=0) for i, ms in enumerate((10, 15, 20))]
		self.assertEqual([x["jump"] for x in timeline.jump_revisions([(21, 0, 0, 1), (23, 1, 0, 1)])], [21])
		self.assertFalse(timeline.jump_revisions([(21, -1, 0, 1), (23, 1, 0, 1)]))

	def test_history_correction_can_sample_different_ticks_on_each_axis(self):
		physics = {(t, 1): dict(x=10 * t, y=8 * t, vx=0, vy=0) for t in range(22, 29)}
		row = dict(frame(80), other_phase=.25, other_x=241, other_y=212,
		           other_filter=1, other_phase_x=-3., other_phase_y=-.5, other_unfiltered_x=274, other_unfiltered_y=220)
		result = dict(filter_metrics(row, physics, 1, (272.5, 218, 0, 0)))
		self.assertEqual(result["filter_axis_distance"], 2.5)
		self.assertEqual(result["filter_history_lag"], 3.25)
		self.assertEqual(result["filter_history_error"], 1)
		self.assertEqual(result["filter_before_error"], 2.5)
		self.assertEqual(result["filter_after_error"], math.hypot(31.5, 6))
		self.assertEqual(result["filter_shift"], math.hypot(33, 8))

	def test_direction_filter_is_an_offset_from_the_pose_and_has_no_history_timestamp(self):
		row = dict(frame(41), other_filter=2, other_x=13, other_y=14, other_unfiltered_x=10, other_unfiltered_y=10)
		result = dict(filter_metrics(row, {}, 1, (13, 14)))
		self.assertEqual(result, {"filter_shift": 5, "filter_before_error": 5, "filter_after_error": 0})
		self.assertFalse(list(filter_metrics(frame(61), {}, 1, (0, 0))))

	def test_the_last_rescue_frame_can_be_several_prediction_ticks_after_the_end(self):
		row = dict(frame(40), pred_tick=118, local_phase=-6.25)
		self.assertTrue(in_sample_window(row, 100, 111))
		self.assertFalse(in_sample_window(row, 100, 110))
		# 不能用前一帧和后一帧间的跨度补出从未显示过的解冻拍。
		self.assertFalse(in_sample_window(dict(row, local_phase=-7.0), 111, 111))
		self.assertFalse(in_sample_window(dict(row, local_phase=-5.9), 111, 111))

	def test_already_previewed_motion_belongs_to_the_next_server_interval(self):
		row = dict(frame(40), pred_tick=109, local_phase=1.4)
		self.assertTrue(in_sample_window(row, 110, 110))
		self.assertFalse(in_sample_window(row, 109, 109))
		self.assertTrue(in_sample_window(dict(row, local_phase=1.0), 109, 109))

	def test_remote_rehook_can_arrive_between_two_frames(self):
		actions = [(10, 0, 1, 0), (18, 1, 1, 0), (22, 0, 0, 0), (23, 0, 1, 0)]
		remote = [event(40, 22, remote=True), event(41, 23, hook=1, remote=True)]
		timeline = Timeline(remote, 1, {"applied": actions}, [])
		timeline.frames = [
			dict(frame(38, target=1), pred_tick=22, other_hook_owner=0, other_phase=.3),
			dict(frame(45, target=1), pred_tick=23, other_hook_owner=0, other_phase=.3),
		]
		entry, = timeline.remote_breaks(actions)
		self.assertEqual(entry["preinput_gap_ms"], 1)
		self.assertFalse(entry["shown"])
		timeline.frames.insert(1, dict(frame(40), pred_tick=22, other_hook_owner=-1, other_phase=.7))
		entry, = timeline.remote_breaks(actions)
		self.assertTrue(entry["shown"])
		self.assertAlmostEqual(entry["free_sample"], 21.7)

	def test_remote_break_requires_an_actual_reattachment(self):
		actions = [(10, 0, 1, 0), (22, 0, 0, 0), (23, 0, 1, 0)]
		timeline = Timeline([event(10, 12, owner=1)], 1, {"applied": actions}, [])
		timeline.frames = [
			dict(frame(38, target=1), pred_tick=22, other_hook_owner=0, other_phase=.3),
			dict(frame(42), pred_tick=22, other_hook_owner=-1, other_phase=.6),
			dict(frame(48, target=-1), pred_tick=23, other_hook_owner=0, other_phase=.3),
		]
		entry, = timeline.remote_breaks(actions)
		self.assertIsNone(entry["preinput_gap_ms"])
		self.assertFalse(entry["shown"])

	def test_one_tick_rehook_checks_rendered_gap_between_two_actual_hooks(self):
		timeline = Timeline([event(10, 20, hook=1), event(40, 22), dict(event(60, 23, hook=1), x=-160)], 0, None, [])
		physics = {(t, 0): {"hook_state": state} for t, state in ((21, 5), (22, 0), (23, 4))}
		timeline.frames = [
			dict(frame(36, drawn=True), pred_tick=20, local_phase=1.9),
			dict(frame(43), pred_tick=21, local_phase=1.2),
			dict(frame(65, drawn=True), pred_tick=22, local_phase=1.5),
		]
		gap, = timeline.rehooks(physics)
		self.assertEqual(gap, {"release": 22, "server": True, "frames": 1, "shown": True,
		                       "available": True, "between": 1, "visible": True})
		timeline.frames[1]["hook_drawn"] = True
		gap, = timeline.rehooks(physics)
		self.assertFalse(gap["shown"])
		self.assertEqual(gap["frames"], 1)
		timeline.frames.pop(1)
		gap, = timeline.rehooks(physics)
		self.assertFalse(gap["shown"])
		self.assertEqual(gap["frames"], 0)

	def test_visible_cut_after_the_target_cannot_pass_the_exact_tick_check(self):
		timeline = Timeline([event(10, 20, hook=1), event(40, 22), event(60, 23, hook=1)], 0, None, [])
		states = {(t, 0): {"hook_state": state} for t, state in ((21, 5), (22, 0), (23, 4))}
		timeline.frames = [
			dict(frame(20, drawn=True), pred_tick=21, local_phase=.9),
			dict(frame(39, drawn=True), pred_tick=22, local_phase=.8),
			dict(frame(45), pred_tick=23, local_phase=.1),
			dict(frame(62, drawn=True), pred_tick=23, local_phase=.8),
		]
		gap, = timeline.rehooks(states, reverse=False)
		self.assertTrue(gap["visible"])
		self.assertFalse(gap["shown"])
		self.assertFalse(gap["available"])
		self.assertEqual((gap["frames"], gap["between"]), (0, 1))
		timeline.frames.pop(2)
		gap, = timeline.rehooks(states, reverse=False)
		self.assertFalse(gap["visible"])
		self.assertEqual(gap["between"], 0)

	def test_rehook_cannot_count_rope_drawn_before_the_second_press(self):
		keys = [event(10, 20, hook=1), event(40, 22), event(60, 23, hook=1), event(65, 24)]
		timeline = Timeline(keys, 0, None, [])
		states = {(t, 0): {"hook_state": state} for t, state in ((21, 5), (22, 0), (23, 4))}
		timeline.frames = [
			dict(frame(25, drawn=True), pred_tick=21, local_phase=.9),
			dict(frame(45), pred_tick=22, local_phase=.9),
			dict(frame(58, drawn=True), pred_tick=23, local_phase=.2),
			dict(frame(60), pred_tick=23, local_phase=.5),
			dict(frame(65, drawn=True), pred_tick=23, local_phase=.9),
		]
		gap, = timeline.rehooks(states, reverse=False)
		self.assertTrue(gap["available"])
		self.assertFalse(gap["visible"])
		self.assertFalse(gap["shown"])

	def test_early_key_released_without_actual_hook_is_not_a_rehook(self):
		timeline = Timeline([event(10, 20, hook=1), event(36, 21), dict(event(54, 22, hook=1), x=-160)], 0, None, [])
		states = {(t, 0): {"hook_state": state} for t, state in ((20, -1), (21, 0), (22, 4))}
		gap, = timeline.rehooks(states)
		self.assertFalse(gap["server"])
		timeline.local[-1]["tick"] += 1
		self.assertEqual(timeline.rehooks(states), [])

	def test_sustained_pull_counts_only_direction_changes_during_real_contact(self):
		physics = {(t, 0): {"hooked_slot": 1 if t in (3, 4, 5, 8, 9, 12) else -1} for t in range(2, 13)}
		players = [
			{"applied": [(2, -1, 1, 0), (3, -1, 1, 1), (4, 1, 1, 0), (6, 0, 0, 0), (7, 0, 1, 0)]},
			{"applied": [(3, 1, 0, 0), (5, 0, 0, 0), (8, -1, 0, 0)]},
		]
		self.assertEqual(sustained_pulls(physics, 2, 12, players), [
			{"grab": 3, "release": 6, "length": 3, "gap": None, "turns": [1, 2]},
			{"grab": 8, "release": 10, "length": 2, "gap": 2, "turns": [0, 1]},
		])

	def test_static_pull_requires_a_stationary_matching_control_without_collision(self):
		def endpoint(x, vx=0):
			return dict(x=x, y=40, vx=vx, vy=0, frozen=False, hooked_slot=-1)
		trial = [{"grab": 10, "release": 12, "turns": [0, 0]}]
		physics = {(t, i): endpoint(x) for t in range(5, 10) for i, x in enumerate((0, 100))}
		for t, v in ((10, 256), (11, 512)):
			physics[t, 0] = dict(endpoint(t - 9, v), hooked_slot=1)
			physics[t, 1] = endpoint(100 - 2 * (t - 9), -2 * v)
		pull, = pull_trials(physics, trial)
		self.assertEqual((pull["distance_start"], pull["closing"], pull["distance"]), (100, [3, 6], 6))
		for key, value in (("vx", 1), ("x", 101), ("frozen", True), ("hooked_slot", 0)):
			moved = {(6, 1): dict(endpoint(100), **{key: value})}
			with self.assertRaises(AssertionError):
				pull_trials(physics | moved, trial)
		with self.assertRaises(AssertionError):
			pull_trials(physics | {(11, 1): endpoint(38, -512)}, trial)

	def test_wait_only_until_the_peer_action_is_known_or_confirmed(self):
		timeline = Timeline([event(80, 24, remote=True, hook=1)], 1,
		                    {"applied": [(24, 0, 1, 0), (26, -1, 1, 0)]}, [])
		self.assertFalse(timeline.waiting(21, 23, 40_000_000))
		self.assertTrue(timeline.waiting(21, 24, 79_999_999))
		self.assertFalse(timeline.waiting(21, 25, 80_000_000))
		self.assertTrue(timeline.waiting(23, 26, 110_000_000))
		self.assertFalse(timeline.waiting(26, 29, 110_000_000))

	def test_disabled_client_receives_preinput_but_must_wait_for_the_snapshot(self):
		first = dict(event(70, 30, remote=True, hook=1), preinput=0)
		second = dict(event(90, 31, remote=True, fire=1), preinput=0)
		timeline = Timeline([first, second], 1, {"applied": [(30, 0, 1, 0)]}, [(31, 0)])
		self.assertTrue(timeline.waiting(29, 30, 100_000_000))
		self.assertTrue(timeline.waiting(30, 32, 100_000_000))
		self.assertFalse(timeline.waiting(31, 32, 100_000_000))
		self.assertEqual(len(timeline.received), 2)
		self.assertFalse(timeline.remote)

	def test_a_delayed_heartbeat_can_displace_an_already_announced_action(self):
		actions = {"applied": [(830, -1, 0, 0), (842, 1, 1, 0)]}
		timeline = Timeline([event(80, 841, remote=True, hook=1, direction=1)], 1, actions, [])
		self.assertFalse(timeline.waiting(840, 841, 70_000_000))
		self.assertTrue(timeline.waiting(840, 841, 80_000_000))
		self.assertFalse(timeline.waiting(841, 841, 81_000_000))
		self.assertTrue(timeline.waiting(841, 842, 81_000_000))
		self.assertEqual(list(timeline.mismatches), [841])

	def test_same_tick_with_wrong_direction_or_no_hammer_press_cannot_explain_motion(self):
		timeline = Timeline([event(80, 24, remote=True, direction=1), event(100, 25, remote=True, fire=2)],
		                    1, {"applied": [(24, -1, 0, 0), (25, 0, 0, 0)]}, [(25, 0)])
		self.assertTrue(timeline.waiting(23, 24, 110_000_000))
		self.assertTrue(timeline.waiting(24, 25, 110_000_000))
		self.assertFalse(timeline.waiting(25, 25, 110_000_000))

	def test_prediction_gaps_count_actual_rewind_independently_of_displacement(self):
		first = dict(frame(10), other_path=2, other_phase=.75, other_x=13, other_y=20)
		remote = dict(first, other_path=1, prev_game_tick=21, game_tick=23, intra=.5, other_x=16, other_y=16)
		resumed = dict(first, pred_tick=29, other_phase=.25, other_x=16, other_y=16)
		self.assertEqual(dict(source_change(first, remote)), {"to_snapshot_step": 5, "source_rewind": 5.75})
		self.assertEqual(dict(source_change(remote, resumed)), {"to_prediction_step": 0, "source_advance": 6.25})
		self.assertFalse(dict(source_change(first, resumed)))
		# 交接前最后一个历史采样比新快照更早。切回快照不一定代表时间倒退。
		first["other_phase"] = -5.2
		change = dict(source_change(first, remote))
		self.assertNotIn("source_rewind", change)
		self.assertAlmostEqual(change["source_advance"], .2)

	def test_compare_queued_strokes_separately_from_sent_edges(self):
		events = [event(0, -1), event(1, 20, hook=1), event(2, 21, hook=1, fire=1),
		          event(3, 22, hook=1, fire=1), event(5, 23)]
		timeline = Timeline(events, 0, None, [])
		self.assertFalse(timeline.sampled(21, 1_999_999))
		self.assertTrue(timeline.sampled(21, 2_000_000))
		self.assertTrue(timeline.sampled(19, 1_999_999))
		self.assertEqual(timeline.commands()[1], [21, 160, 0, 0, 1, 0, 1])
		self.assertEqual(len(timeline.commands()), 4)
		self.assertEqual(timeline.planned(), ([(20, 0, 1, 0), (23, 0, 0, 0)], [21]))

	def test_draw_after_key_up_cannot_be_assigned_to_a_later_hook(self):
		timeline = Timeline([event(5, 20, hook=1), event(10, 21), event(18, 22, hook=1)], 0, None, [])
		timeline.frames = [frame(1), frame(8), frame(11, drawn=True), frame(15), frame(21, drawn=True)]
		self.assertEqual(timeline.hook_latencies(), {"hook_on_ms": [5], "hook_off_ms": [7]})

	def test_direction_matches_only_the_first_change_after_each_new_stroke(self):
		timeline = Timeline([event(5, 20, direction=1), event(9, 21, direction=1, hook=1),
		                     event(13, 22, direction=-1), event(18, 23)], 0, None, [])
		timeline.frames = [dict(frame(t), direction=d) for t, d in
		                   ((1, 0), (10, 1), (11, 1), (15, -1), (19, -1), (22, 0))]
		self.assertEqual(timeline.direction_latencies(), {"direction_on_ms": [7, 4], "direction_off_ms": [6]})
		# 方向被覆盖后才出现的旧动作无法匹配到原来的按键。
		timeline.frames[1]["direction"] = timeline.frames[2]["direction"] = 0
		self.assertEqual(timeline.direction_latencies(), {"direction_on_ms": [4], "direction_off_ms": [6]})

	def test_wake_requires_frozen_transition_and_uses_presentation_return_time(self):
		timeline = Timeline([event(5, 20, remote=True, hook=1), event(70, 24, remote=True, hook=1, fire=1),
		                     event(84, 25, remote=True)], 1, {"applied": []}, [(24, 0)])
		physics = {(tick, 0): {"at_ns": (1000 + ms) * 1_000_000} for tick, ms in [(21, 25), (24, 65), (25, 85)]}
		timeline.frames = [frame(1), frame(20, target=1), frame(76, frozen=False, target=1),
		                   frame(80, target=1), frame(90, frozen=False)]
		report = timeline.rescue(physics, 21, 24, 20, 25)
		self.assertEqual(report["grab_vs_server_ms"], -3)
		self.assertEqual(report["grab_step"], 19)
		self.assertEqual(report["grab_phase"], 4.5)
		self.assertEqual(report["wake_phase"], -.5)
		self.assertEqual(report["release_phase"], .5)
		self.assertEqual(report["wake_vs_server_ms"], 13)
		self.assertEqual(report["wake_vs_preinput_ms"], 8)
		self.assertEqual(report["release_vs_server_ms"], 7)
		self.assertEqual(report["refreeze_frames"], 1)
		self.assertEqual(report["reattach_frames"], 0)
		for row in timeline.frames:
			row["local_frozen"] = False
		self.assertNotIn("wake_vs_server_ms", timeline.rescue(physics, 21, 24, 20, 25))

	def test_wake_compares_the_displayed_swing_with_thaw_and_counts_a_replay_separately(self):
		timeline = Timeline([event(5, 20, remote=True, hook=1)], 1, None, [])
		physics = {(tick, 0): {"at_ns": (1000 + ms) * 1_000_000} for tick, ms in [(21, 25), (24, 65), (25, 85)]}
		rows = [frame(1), frame(20, target=1), frame(65, target=1, frozen=False),
		        frame(72, target=1, frozen=False), frame(82, target=1, frozen=False), frame(90, frozen=False)]
		timeline.frames = [dict(r, other_hammer_phase=v) for r, v in zip(rows, (1, 1, 1, .1, .2, .01), strict=True)]
		shown = timeline.rescue(physics, 21, 24, 20, 25)
		self.assertEqual(shown["swing_vs_wake_ms"], 7)
		self.assertEqual(shown["swing_rewinds"], 1)
		for r, v in zip(timeline.frames, (-1, 1, .1, .3, .3, .5), strict=True):
			r["other_hammer_phase"] = v
		shown = timeline.rescue(physics, 21, 24, 20, 25)
		self.assertEqual(shown["swing_vs_wake_ms"], 0)
		self.assertEqual(shown["swing_rewinds"], 0)
		for r in timeline.frames:
			r["other_hammer_phase"] = -1
		self.assertNotIn("swing_vs_wake_ms", timeline.rescue(physics, 21, 24, 20, 25))

	def test_duplicate_packets_do_not_prove_server_latency(self):
		timeline = Timeline([event(10, 20, hook=1), event(50, 22, fire=1)], 0, None, [])
		one = dict(event(10, 20, hook=1), slot=0, sent_ns=12_000_000, received_ns=16_000_000, left_ms=9, margin_ms=10)
		two = dict(one, tick=22, hook=0, fire=1, sent_ns=57_000_000)
		server = {(20, 0): {"at_ns": 1_030_000_000}, (22, 0): {"at_ns": 1_075_000_000}}
		result = timeline.delivery([one, one, two], [(20, 0, 1, 0)], [(22, 0)], server)
		self.assertEqual(result["sample_to_send_ms"], [7])
		self.assertEqual(result["sample_to_server_ms"], [25])
		self.assertEqual(result["send_to_server_ms"], [18])

	def test_queue_wait_and_transport_are_separate_from_the_physics_endpoint(self):
		timeline = Timeline([event(10, -1, hook=1)], 0, None, [])
		packet = dict(event(10, 20, hook=1), slot=0, sent_ns=12_000_000, received_ns=-1)
		server = {(20, 0): {"at_ns": 1_030_000_000}}
		edges = [(20, 0, 1, 0)]
		selected = {20: (1_022_000_000, 1_029_000_000)}
		result = timeline.delivery([packet], edges, [], server, selected)
		self.assertEqual(result["sample_to_server_ms"], [20])
		self.assertEqual(result["send_to_queue_ms"], [10])
		self.assertEqual(result["queue_to_dispatch_ms"], [7])
		self.assertEqual(result["dispatch_to_physics_ms"], [1])
		legacy = timeline.delivery([packet], edges, [], server, {20: (None, None)})
		self.assertEqual(legacy["sample_to_server_ms"], [20])
		self.assertEqual(legacy["send_to_queue_ms"], [])
		self.assertEqual(timeline.delivery([packet], edges, [], server, {})["sample_to_server_ms"], [])
		self.assertEqual(timeline.unmatched_ticks(), [20])

	def test_free_running_keys_require_a_unique_packet_before_the_next_input(self):
		events = [event(2, -1, hook=1), event(3, -1), event(12, -1, direction=1), event(20, -1)]
		timeline = Timeline(events, 0, None, [])
		packet = dict(event(4, 20, hook=1), slot=0, sent_ns=4_000_000, received_ns=-1)
		move = dict(packet, tick=21, direction=1, hook=0, sent_ns=17_000_000)
		rest = dict(packet, tick=22, hook=0, sent_ns=22_000_000)
		inputs = [(20, 0, 1, 0), (21, 1, 0, 0), (22, 0, 0, 0)]
		physics = {(t, 0): {"at_ns": (1040 + (t - 20) * 20) * 1_000_000} for t in (20, 21, 22)}
		samples = timeline.delivery([packet, move, rest, rest], inputs, [], physics)
		self.assertEqual(samples["sample_to_send_ms"], [5])
		self.assertEqual(samples["sample_to_server_ms"], [48])
		self.assertEqual(timeline.unmatched_ticks(), [20, 22])
		self.assertFalse(timeline.sampled(21, 11_999_999))
		self.assertTrue(timeline.sampled(21, 12_000_000))
		# 同样的动作若在下一次采集时发生重发，前次建立的配对就不能再用。
		timeline.delivery([packet, move, move, rest], inputs, [], physics)
		self.assertEqual(timeline.unmatched_ticks(), [20, 21])
		self.assertFalse(timeline.sampled(21, 25_000_000))
		self.assertTrue(timeline.sampled(22, 20_000_000))

	def test_first_frame_after_wake_distinguishes_key_response_from_motion_before_it(self):
		timeline = Timeline([event(5, 29, owner=1, direction=1), event(12, 39, owner=1), event(7, 26, remote=True)],
		                    1, {"applied": [(26, 0, 0, 0)]}, [])
		timeline.frames = [dict(frame(4), direction=0, local_x=13),
		                   dict(frame(6, frozen=False, target=1), direction=1, game_tick=23, local_x=16, local_phase=1.2, local_y=4),
		                   dict(frame(8), direction=1, local_x=17), dict(frame(14), direction=0)]
		physics = {(t, 1): dict(x=2 * t, y=0, vx=512, vy=0) for t in range(23, 30)}
		timeline.frames[0]["pred_intra"] = .05
		self.assertEqual(timeline.resume(physics, 26), {
			"step": 5, "advance": 4.7, "direction_ms": 3, "skipped_release": True, "attached": True,
			"release_known": False, "preinput_after_key_ms": 2,
			"motion_step": .4, "clock_step": 9, "correction_step": round(math.hypot(6.4, 4), 4),
		})
		timeline.frames[1]["game_tick"] = 26
		self.assertTrue(timeline.resume(physics, 26)["release_known"])
		self.assertIsNone(timeline.resume(physics, 29)["preinput_after_key_ms"])
		self.assertFalse(timeline.resume(physics, 29)["skipped_release"])
		timeline.frames[1]["direction"] = timeline.frames[2]["direction"] = 0
		self.assertIsNone(timeline.resume(physics, 26))

	def test_passive_recovery_needs_thaw_and_confirmed_future_physics_after_release(self):
		timeline = Timeline([event(0, -1, owner=1)], 1, {"applied": []}, [])
		def shown(t, frozen=False, lead=0, check=0):
			return dict(frame(t, frozen=frozen), pred_tick=t, qpi_lead_ticks=lead, last_ahead_distance=check,
			            pred_intra=.4, local_phase=.4 + lead, other_phase=0)
		timeline.frames = [shown(10, lead=1), shown(12, True, 1), shown(13), shown(15, lead=.5, check=-1)]
		self.assertEqual(timeline.recovery(12)["confirmed"], 0)
		timeline.frames += [shown(17, lead=.75), shown(18, lead=1)]
		self.assertEqual(timeline.recovery(12), dict(frames=4, max_lead=1, confirmed=2, first_confirmed=5, backwards=0))
		timeline.frames.append(shown(17))
		self.assertEqual(timeline.recovery(12)["backwards"], 1)

	def test_release_before_a_late_wake_is_recorded_separately(self):
		timeline = Timeline([event(0, -1, owner=1)], 1, {"applied": []}, [(24, 0)])
		physics = {(tick, 0): {"at_ns": (1000 + ms) * 1_000_000} for tick, ms in [(21, 25), (24, 65), (25, 85)]}
		timeline.frames = [frame(10), frame(30, target=1), frame(95), frame(100, frozen=False)]
		result = timeline.rescue(physics, 21, 24, 20, 25)
		self.assertTrue(result["release_before_wake"])
		self.assertEqual(result["release_vs_server_ms"], 12)
		self.assertEqual(result["wake_vs_server_ms"], 37)

class RescueTimelineTest(unittest.TestCase):
	def test_only_the_rescuer_swings_once_and_releases_on_the_planned_tick(self):
		for mode in ("rescue", "dummy"):
			for gap in (2, 3, 6, 12):
				with self.subTest(mode=mode, gap=gap):
					events = actions(mode, 1, 46, release_ticks=gap)
					times = [ms for ms, _, _ in events]
					self.assertEqual(times, sorted(set(times)))
					self.assertTrue(all(slot == 0 for _, slot, _ in events))
					keys = [(ms, *map(int, command.split()[-3:])) for ms, _, command in events]
					self.assertEqual([(ms, hook) for ms, hook, _, fire in keys if fire], [(920, 1)])
					self.assertTrue(all(hook for _, hook, _, _ in keys[:-1]))
					self.assertEqual(keys[-1], ((46 + gap) * 20, 0, 0, 0))


class ServerPathTest(unittest.TestCase):
	def test_contact_needs_an_unassisted_approach_and_change_in_relative_speed(self):
		a = dict(x=100, y=10, vx=120, hooked_slot=-1, hit=0)
		b = dict(a, x=130, vx=-100)
		physics = {(10, 0): a, (10, 1): b, (11, 0): dict(a, vx=-10), (11, 1): dict(b, vx=5)}
		self.assertEqual(collision_ticks(physics, 10, 11), {11})
		for t, slot, field, value in ((10, 1, "x", 135), (10, 0, "vx", -120), (11, 1, "vx", -300),
		                              (11, 1, "hooked_slot", 0), (10, 0, "hit", 1)):
			previous = physics[t, slot]
			different = dict(physics)
			different[t, slot] = {**previous, field: value}
			self.assertFalse(collision_ticks(different, 10, 11))

	def test_tick_origin_and_capture_time_do_not_change_physics_but_a_one_tick_impulse_does(self):
		state = dict(x=32, y=16, vx=-10, vy=0, hook_state=5, hooked_slot=1, hit=0, frozen=0)
		first = {(t, s): dict(state, at_ns=t) for t in (40, 41) for s in (0, 1)}
		second = {(t, s): dict(state, at_ns=t * 100) for t in (10, 11) for s in (0, 1)}
		self.assertEqual(physical_path(first, 2, 40, 41), physical_path(second, 2, 10, 11))
		second[11, 1]["vx"] += 1
		self.assertNotEqual(physical_path(first, 2, 40, 41), physical_path(second, 2, 10, 11))
		del second[11, 1]
		with self.assertRaises(KeyError):
			physical_path(second, 2, 10, 11)

class RenderSamplingTest(unittest.TestCase):
	def test_actual_subtick_and_freeze_history_override_the_nominal_lead(self):
		row = dict(pred_tick=53, pred_intra=.25, qpi_lead_ticks=.5, other_phase=1.125)
		self.assertEqual(sample_ticks(row), (52.25, 52.75, 53.125))
		self.assertEqual(sample_ticks(dict(row, local_phase=.875)), (52.25, 52.875, 53.125))
		self.assertEqual(sample_ticks(dict(row, local_phase=-1.25, other_phase=-1.25)), (52.25, 50.75, 50.75))

	def test_remote_snapshot_can_span_multiple_ticks_and_is_independent_of_local_prediction(self):
		row = dict(pred_tick=53, pred_intra=.25, local_phase=1.125, other_path=1, other_phase=-1,
		           prev_game_tick=41, game_tick=45, intra=.625)
		self.assertEqual(sample_ticks(row), (52.25, 53.125, 43.5))
		self.assertEqual(sample_ticks(dict(row, other_path=2)), (52.25, 53.125, 51))
		del row["prev_game_tick"]
		with self.assertRaises(ValueError):
			sample_ticks(row)

	def test_automatic_margin_jump_does_not_disappear_when_both_timeline_rates_match(self):
		a = dict(render_ns=0, render_real_ns=1_000_000, present_ns=2_000_000)
		b = dict(render_ns=7_000_000, render_real_ns=8_000_000, present_ns=12_000_000)
		self.assertEqual(dict(clock_steps(a, b, 1.1, 1.1)), dict(
			frame_ms=7, regular_step_error_ms=15, sample_step_error_ms=15, present_step_error_ms=12))
		self.assertEqual(dict(clock_steps(a, b, .35, .25)), dict(
			frame_ms=7, regular_step_error_ms=0, sample_step_error_ms=2, present_step_error_ms=5))

	def test_measured_tip_and_rope_do_not_assume_a_visible_hook_belongs_to_the_other_player(self):
		row = dict(local_id=0, other_id=1, local_x=5, local_y=3, other_x=10, other_y=9,
		           camera_x=8, camera_y=7, local_hooked=1, local_hook_owner=0, other_hook_owner=2,
		           local_rope_x=6, local_rope_y=3, local_tip_x=10, local_tip_y=7)
		self.assertEqual(dict(geometry(row, True)), dict(camera_error=5, rope_error=1, tip_error=2))
		row["local_hooked"] = -1
		self.assertNotIn("tip_error", dict(geometry(row, True)))

class PairTrajectoryTest(unittest.TestCase):
	def test_correct_individual_samples_can_still_display_the_wrong_separation(self):
		local = (50, 1, 3, 0)
		other = (90, 5, -10, 0)
		at_local_time = (80, 5, -15, 0)
		before = compare_pair(local, other, local, other, at_local_time)
		self.assertEqual(before.same_time, (10, 0, 5, 0))
		self.assertEqual(before.own_time, (0, 0))
		after = compare_pair(local, at_local_time, local, at_local_time, at_local_time)
		self.assertEqual(after.change(before), (10, 0))

	def test_rollback_and_phase_difference_may_cancel_in_the_total(self):
		local = (0, 0, 0, 0)
		remote = (10, 0, 4, 0)
		before = compare_pair(local, remote, local, local, remote)
		after = compare_pair(local, remote, local, remote, remote)
		self.assertEqual(after.change(before), (0, 10))

	def test_measured_response_uses_the_direction_of_the_actual_impulse(self):
		start = (0, 0, 0, 0)
		end = (2, 2, 3, 4)
		before = compare_pair(start, start, start, start, start)
		self.assertIsNone(before.response(before))
		for scale in (1, .5, -1):
			shown = (2, 2, 3 * scale, 4 * scale)
			after = compare_pair(start, shown, start, end, end)
			self.assertEqual(after.response(before), scale)
