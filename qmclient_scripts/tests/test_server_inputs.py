import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock

from qmclient_scripts.runtime_diagnostics import server_inputs


class ServerInputTest(unittest.TestCase):
	def setUp(self):
		work = tempfile.TemporaryDirectory()
		self.addCleanup(work.cleanup)
		self.work = Path(work.name)
		self.server = self.work / server_inputs.FILENAME
		self.sent = self.work / "packets.csv"

	def analyze(self, events, packets, footer=None):
		# 分身和主号可以有相同的目标拍和输入槽。两个连接的队列相互独立。
		rows = [
			"join,0,870,-1,-1,-1,0,0,0",
			"join,1,874,-1,-1,-1,0,0,0",
			"queue,1,875,0,876,876,0,0,1",
			"dispatch,1,876,0,-1,-1,0,0,1",
			"character,1,876,-1,-1,-1,0,0,1",
			*events,
		]
		if footer is None:
			footer = f"end,{len(rows)},0\n"
		self.server.write_text("event,slot,tick,index,requested,scheduled,direction,hook,jump\n"
		                       + "\n".join(rows) + "\n" + footer, encoding="utf-8")
		self.sent.write_text("slot,tick,sent_ns,direction,hook,jump,received_ns,margin_ms,left_ms\n"
		                     "1,876,3000000,0,0,1,4000000,11,1\n"
		                     + "\n".join(packets) + "\n", encoding="utf-8")
		frames = [{"render_qpc": 501, "render_real_ns": 4000000}]
		return server_inputs.analyze(self.server, self.sent, frames, 500, 510, 1000)

	def test_ring_wrap_uses_actual_slot_even_when_earlier_arrival_wanted_same_tick(self):
		result = self.analyze([
			"queue,0,875,199,875,876,-1,0,0",
			"queue,0,875,0,876,876,0,1,0",
			"dispatch,0,876,0,-1,-1,0,1,0",
			"character,0,876,-1,-1,-1,0,1,0",
			"dispatch,0,877,-1,-1,-1,0,0,0",
			"character,0,877,-1,-1,-1,0,1,0",
		], ["0,875,3000000,-1,0,0,5000000,12,-2", "0,876,4500000,0,1,0,-1,0,0"])
		main = result["0"]
		self.assertEqual(main["steady_sends"]["matched"], 2)
		self.assertEqual(main["steady_sends"]["character"], 1)
		self.assertEqual(main["steady_sends"]["without_reply_but_queued"], 1)
		self.assertEqual(main["steady_sends"]["negative_and_retargeted"], 1)
		self.assertEqual(main["connection"]["character_without_new_input"], 1)
		self.assertEqual(main["exceptions"][0]["status"], "not_selected")
		conflict, = main["connection"]["conflicts"]
		self.assertTrue(conflict["different_motion"])
		self.assertEqual(conflict["selected_line"], conflict["candidates"][1]["line"])
		self.assertEqual(conflict["candidates"][1]["character_tick"], 876)
		self.assertEqual(result["1"]["steady_sends"]["character"], 1)
		self.assertFalse(result["1"]["connection"]["conflicts"])
		# 环形队列回绕后，服务器选中了按时到达的那份输入。
		main, _ = server_inputs.action_outcomes(self.server)
		self.assertEqual(main["conflicts"], [876])
		self.assertFalse(main["displaced"])

	def test_prior_late_packet_can_take_the_slot_of_an_on_time_press(self):
		self.analyze([
			"queue,0,875,2,875,876,-1,0,0",
			"queue,0,875,3,876,876,1,1,0",
			"dispatch,0,876,2,-1,-1,-1,0,0",
			"character,0,876,-1,-1,-1,-1,0,0",
			"queue,0,876,4,877,877,1,1,0",
			"dispatch,0,877,4,-1,-1,1,1,0",
			"character,0,877,-1,-1,-1,1,1,0",
		], ["0,875,3000000,-1,0,0,5000000,11,0", "0,876,4500000,1,1,0,6000000,11,19"])
		main, other = server_inputs.action_outcomes(self.server)
		self.assertEqual(main["applied"], [(876, -1, 0, 0), (877, 1, 1, 0)])
		self.assertEqual(main["retargeted"], [(875, 876)])
		self.assertEqual(main["conflicts"], [876])
		self.assertEqual(main["displaced"], [876])
		self.assertFalse(other["displaced"])

	def test_character_edges_use_actual_timing_without_repeating_a_held_button(self):
		self.analyze([
			"queue,0,875,1,874,876,0,1,0",
			"dispatch,0,876,1,-1,-1,0,1,0",
			"character,0,876,-1,-1,-1,0,1,0",
			"dispatch,0,877,-1,-1,-1,0,0,0",
			"character,0,877,-1,-1,-1,0,1,0",
			"dispatch,0,878,-1,-1,-1,0,0,0",
			"character,0,878,-1,-1,-1,0,0,0",
		], ["0,874,3000000,0,1,0,-1,0,0"])
		self.assertEqual(server_inputs.character_edges(self.server, 0), [(876, 0, 1, 0), (878, 0, 0, 0)])
		self.assertEqual(server_inputs.character_edges(self.server, 1), [(876, 0, 0, 1)])
		with self.assertRaises(ValueError):
			server_inputs.character_edges(self.server, -1)

	def test_an_unrelated_wall_hook_keeps_its_own_connection(self):
		events = ["event,slot,tick,index,requested,scheduled,direction,hook,jump"]
		for slot, hook in enumerate([1, 0, 1]):
			events.extend([
				f"join,{slot},100,-1,-1,-1,0,0,0",
				f"queue,{slot},101,1,102,102,0,{hook},0",
				f"dispatch,{slot},102,1,-1,-1,0,{hook},0",
				f"character,{slot},102,-1,-1,-1,0,{hook},0",
			])
		events.append("end,12,0")
		self.server.write_text("\n".join(events) + "\n", encoding="utf-8")
		with self.assertRaises(ValueError):
			server_inputs.action_outcomes(self.server)
		info = server_inputs.action_outcomes(self.server, connections=3)
		self.assertEqual([i["applied"] for i in info], [[(102, 0, 1, 0)], [], [(102, 0, 1, 0)]])
		self.assertFalse(any(i["conflicts"] for i in info))

	def test_only_the_selected_input_proves_its_queue_time(self):
		events = [
			"event,slot,tick,index,requested,scheduled,direction,hook,jump,at_ns",
			"join,0,101,-1,-1,-1,0,0,0,10",
			"queue,0,102,2,102,103,1,0,0,20",
			"queue,0,102,3,103,103,1,0,0,25",
			"dispatch,0,103,2,-1,-1,1,0,0,32",
			"character,0,103,-1,-1,-1,1,0,0,33",
			"queue,0,103,4,104,104,0,1,0,51",
			"dispatch,0,104,4,-1,-1,0,1,0,62",
			"character,0,104,-1,-1,-1,0,1,0,63",
			"end,8,0",
		]
		self.server.write_text("\n".join(events), encoding="utf-8")
		outcome, = server_inputs.action_outcomes(self.server, connections=1)
		self.assertEqual(outcome["applied"], [(103, 1, 0, 0), (104, 0, 1, 0)])
		self.assertEqual(outcome["selected"], {104: (51, 62)})
		events[7] = events[7].replace(",62", ",47")
		self.server.write_text("\n".join(events), encoding="utf-8")
		with self.assertRaises(ValueError):
			server_inputs.action_outcomes(self.server, connections=1)

	def test_solo_requires_one_complete_connection_and_cannot_hide_a_missing_peer(self):
		self.server.write_text(
			"event,slot,tick,index,requested,scheduled,direction,hook,jump\n"
			"join,0,100,-1,-1,-1,0,0,0\n"
			"queue,0,102,1,104,104,1,1,0\n"
			"dispatch,0,104,1,-1,-1,1,1,0\n"
			"character,0,104,-1,-1,-1,1,1,0\n"
			"end,4,0\n", encoding="utf-8")
		self.assertEqual(server_inputs.character_edges(self.server, 0, connections=1), [(104, 1, 1, 0)])
		with self.assertRaises(ValueError):
			server_inputs.character_edges(self.server, 1, connections=1)
		with self.assertRaises(ValueError):
			server_inputs.character_edges(self.server, 0)

	def test_same_motion_conflict_and_negative_reply_do_not_imply_retargeting(self):
		main = self.analyze([
			"queue,0,875,10,876,876,1,0,0",
			"queue,0,875,11,874,876,1,0,0",
			"dispatch,0,876,10,-1,-1,1,0,0",
			"character,0,876,-1,-1,-1,1,0,0",
		], ["0,874,3100000,1,0,0,-1,0,0", "0,876,4000000,1,0,0,9000000,12,-1"])["0"]
		self.assertEqual(main["steady_sends"]["negative_reply"], 1)
		self.assertEqual(main["steady_sends"]["negative_and_retargeted"], 0)
		self.assertFalse(main["connection"]["conflicts"][0]["different_motion"])
		self.assertEqual(main["exceptions"][0]["requested"], 874)
		self.assertIsNone(main["exceptions"][0]["left_ms"])

	def test_no_false_identity_for_duplicate_tick_or_nonmatching_action(self):
		main = self.analyze([
			"queue,0,874,3,875,875,1,0,0",
			"dispatch,0,875,3,-1,-1,1,0,0",
			"queue,0,875,4,876,876,0,0,0",
			"dispatch,0,876,4,-1,-1,0,0,0",
			"queue,0,876,5,877,877,-1,0,1",
			"dispatch,0,877,5,-1,-1,-1,0,1",
		], [
			"0,875,2999999,1,0,0,-1,0,0",
			"0,875,3000000,1,0,0,4100000,12,0",
			"0,876,5000000,0,0,0,-1,0,0",
			"0,877,5100000,-1,0,0,-1,0,0",
			"0,878,12999999,-1,0,0,-1,0,0",
			"0,879,13000000,-1,0,0,-1,0,0",
		])["0"]
		stats = main["steady_sends"]
		self.assertEqual(stats["sent"], 4)
		self.assertEqual(stats["ambiguous_tick"], 1)
		self.assertEqual(stats["matched"], 1)
		self.assertEqual(stats["different_motion"], 1)
		self.assertEqual(stats["no_queue_match"], 1)
		self.assertEqual(stats["character"], 0)
		self.assertNotIn("character_tick", main["exceptions"][0])

	def test_overwrite_is_separate_from_competing_slots_and_shutdown(self):
		main = self.analyze([
			"queue,0,875,9,880,880,1,0,0",
			"queue,0,875,9,874,876,0,1,0",
			"dispatch,0,876,9,-1,-1,0,1,0",
			"character,0,876,-1,-1,-1,0,1,0",
			"queue,0,876,10,881,881,0,0,0",
		], ["0,874,3000000,0,1,0,-1,0,0", "0,880,3200000,1,0,0,-1,0,0", "0,881,4000000,0,0,0,-1,0,0"])["0"]
		self.assertFalse(main["connection"]["conflicts"])
		self.assertEqual(main["steady_sends"]["overwritten"], 1)
		self.assertEqual(main["steady_sends"]["pending"], 1)
		actual = main["exceptions"][0]
		self.assertEqual((actual["requested"], actual["scheduled"], actual["character_tick"]), (874, 876, 876))
		self.assertEqual(main["connection"]["overwritten"][0]["overwritten_by"], actual["line"])

	def test_incomplete_or_inconsistent_evidence_fails_closed(self):
		events = ["queue,0,875,8,876,876,1,0,0", "dispatch,0,876,8,-1,-1,1,0,0"]
		for footer in ("", "end,7,2\n", "end,6,0\n", "end,7,0\nextra\n"):
			with self.subTest(footer=footer), self.assertRaises(ValueError):
				self.analyze(events, ["0,876,3000000,1,0,0,-1,0,0"], footer)
		for event in ("dispatch,0,876,6,-1,-1,1,0,0", "dispatch,0,876,8,-1,-1,0,0,0",
		              "character,0,876,-1,-1,-1,1,0,0", "join,2,878,-1,-1,-1,0,0,0"):
			with self.subTest(event=event), self.assertRaises(ValueError):
				self.analyze([events[0], event], ["0,876,3000000,1,0,0,-1,0,0"])

	def test_capture_directory_only_reaches_one_loopback_server(self):
		options = {"existing": "keep"}
		env = SimpleNamespace(runner=SimpleNamespace(extra_env_vars=options))
		server = Mock()

		def spawn(commands):
			self.assertEqual(options[server_inputs.ENV_KEY], self.work.resolve().as_posix())
			self.assertEqual(commands, ["sv_port 0", "bindaddr 127.0.0.1", "sv_ipv4only 1"])
			return server

		env.server = spawn
		self.assertIs(server_inputs.launch(env, ["sv_port 0"], self.work), server)
		self.assertEqual(options, {"existing": "keep"})
		server.wait_for_log_exact.assert_called_once_with("qm/server-inputs: enabled", timeout=5)
		env.server = Mock(side_effect=OSError)
		with self.assertRaises(OSError):
			server_inputs.launch(env, [], self.work)
		self.assertEqual(options, {"existing": "keep"})
		self.server.write_text("previous", encoding="utf-8")
		with self.assertRaises(ValueError):
			server_inputs.launch(env, [], self.work)
		self.assertEqual(self.server.read_text(encoding="utf-8"), "previous")
