"""验证回环测试链路的延迟区间、计时器释放及双向实收记录。"""
import csv
import socket
import tempfile
import threading
import unittest
from pathlib import Path
from unittest import mock

from qmclient_scripts.integration.qpi_test_link import LinkProfile, delayed_link, link_timer, queue_times


class QpiLinkTest(unittest.TestCase):
	def test_changing_delay_only_affects_the_requested_route_and_interval(self):
		profile = LinkProfile("route")
		self.assertEqual(profile.extra_ms(1, 5_000_000_000), 0)
		profile.start_ns = 31_000_000_000

		def delays(ms):
			return [profile.extra_ms(slot, profile.start_ns + ms * 1_000_000) for slot in (0, 1)]

		self.assertEqual(delays(3199), [0, 0])
		self.assertEqual(delays(3200), [0, 40])
		self.assertEqual(delays(8000), [0, 0])
		profile.name = "step"
		self.assertEqual(delays(7999), [20, 15])
		profile.name = "burst"
		self.assertEqual(delays(-1290), [0, 0])
		self.assertEqual(delays(119), [10, 16])
		self.assertEqual(delays(120), [0, 0])
		self.assertEqual(delays(1290), [10, 16])

	def test_timer_request_is_paired_on_normal_and_exceptional_shutdown(self):
		with mock.patch("ctypes.WinDLL", create=True) as library:
			api = library.return_value
			api.timeBeginPeriod.return_value = api.timeEndPeriod.return_value = 0
			with link_timer(False):
				library.assert_not_called()
			with link_timer(True):
				api.timeEndPeriod.assert_not_called()
			with self.assertRaisesRegex(RuntimeError, "中断"), link_timer(True):
				raise RuntimeError("中断")
			self.assertEqual(api.method_calls, [mock.call.timeBeginPeriod(1), mock.call.timeEndPeriod(1)] * 2)
			api.timeBeginPeriod.return_value = 1
			with self.assertRaises(OSError), link_timer(True):
				self.fail("申请失败不应继续")
			self.assertEqual(api.timeEndPeriod.call_count, 2)

	def test_route_change_can_be_limited_to_one_direction(self):
		for profile, expected in (("uplink", [0, 40]), ("downlink", [40, 0]), ("route", [40, 40])):
			link = LinkProfile(profile, start_ns=0)
			self.assertEqual([link.extra_ms(1, 4_000_000_000, tx) for tx in (False, True)], expected)
			for tx in (False, True):
				self.assertEqual(link.extra_ms(0, 4_000_000_000, tx), 0)
				self.assertEqual(link.extra_ms(1, 8_000_000_000, tx), 0)

	def test_scheduled_delay_and_actual_queue_wait_are_separate(self):
		def row(direction, entry, due, actual):
			return dict(to_server=direction, entry_ns=entry * 1_000_000, due_ns=due * 1_000_000, sent_ns=actual * 1_000_000)
		data = [row(0, 1, 3, 5), row(1, 10, 20, 23), row(0, 30, 46, 46)]
		result = dict(queue_times(data, 10_000_000, 30_000_000))
		self.assertEqual(result, dict(uplink_ms=[13], uplink_overshoot_ms=[3], downlink_ms=[16], downlink_overshoot_ms=[0]))
		with self.assertRaises(ValueError):
			dict(queue_times(data, 0, 5_000_000))
		data.append(row(1, 29, 25, 48))
		with self.assertRaises(ValueError):
			dict(queue_times(data, 0, 30_000_000))

	def test_link_starts_at_the_first_key_even_if_the_server_reschedules_it(self):
		def packet(direction, entry, actual):
			return dict(to_server=direction, entry_ns=entry * 1_000_000, due_ns=(entry + 20) * 1_000_000, sent_ns=actual * 1_000_000)

		data = [packet(1, 2, 25), packet(1, 40, 94), packet(0, 58, 79), packet(1, 86, 107), packet(1, 124, 145)]
		idle = dict(at_ns=0, direction=0, hook=0, jump=0, fire=0, remote=0)
		early = dict(idle, remote=1, direction=1)
		hook = dict(idle, at_ns=39_000_000, hook=1)
		times = dict(queue_times(data, 62_000_000, 120_000_000, [[idle, early], [idle, hook]]))
		self.assertEqual(times["uplink_overshoot_ms"], [34, 1])
		self.assertEqual(times["downlink_ms"], [21])

	def test_an_earlier_deadline_can_arrive_while_the_sender_is_waiting(self):
		sender_waiting = threading.Event()
		third_received = threading.Event()
		advance = threading.Event()
		profile = LinkProfile()

		def pause(_):
			sender_waiting.set()
			if not third_received.wait(2):
				raise TimeoutError("等待转发时没有继续收包")
			advance.set()

		# 收到标记包后，前两包一定都已排队。时钟一次推进到三个截止点之后。
		waits = iter((40, 0, 70))

		def latency(*args):
			delay = next(waits)
			if delay == 70:
				third_received.set()
			return delay

		profile.extra_ms = latency
		with tempfile.TemporaryDirectory() as root, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client:
			server.bind(("127.0.0.1", 0))
			server.settimeout(2)
			log = Path(root) / "link.csv"
			with mock.patch("qmclient_scripts.integration.qpi_test_link.time") as clock:
				clock.monotonic_ns.side_effect = lambda: 100_000_000 if advance.is_set() else 0
				clock.sleep.side_effect = pause
				with delayed_link(server.getsockname()[1], 1, 0, 0, profile, log) as port:
					client.sendto(b"late", ("127.0.0.1", port))
					self.assertTrue(sender_waiting.wait(2))
					client.sendto(b"early", ("127.0.0.1", port))
					client.sendto(b"marker", ("127.0.0.1", port))
					self.assertEqual(server.recvfrom(64)[0], b"early")
					self.assertEqual(server.recvfrom(64)[0], b"late")
					self.assertEqual(server.recvfrom(64)[0], b"marker")
			with log.open(encoding="utf-8", newline="") as stream:
				first, second, marker, end = csv.DictReader(stream)
			self.assertEqual([first["serial"], second["serial"], marker["serial"], end["serial"]], ["2", "1", "3", "end"])

	def test_only_forwarded_packets_are_measured_on_the_isolated_link(self):
		with tempfile.TemporaryDirectory() as root, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as server, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client:
			server.bind(("127.0.0.1", 0))
			server.settimeout(2)
			client.settimeout(2)
			path = Path(root) / "link.csv"
			with delayed_link(server.getsockname()[1], 4, 0, 0, LinkProfile(), path) as port:
				client.sendto(b"input", ("127.0.0.1", port))
				data, source = server.recvfrom(64)
				self.assertEqual(data, b"input")
				server.sendto(b"snapshot", source)
				self.assertEqual(client.recvfrom(64)[0], b"snapshot")
			with path.open(encoding="utf-8", newline="") as stream:
				tx, rx, end = csv.DictReader(stream)
			self.assertEqual((tx["to_server"], rx["to_server"], end["serial"], end["to_server"]), ("1", "0", "end", "2"))
			for r in tx, rx:
				self.assertEqual(int(r["due_ns"]) - int(r["entry_ns"]), 4_000_000)
				self.assertGreaterEqual(int(r["sent_ns"]), int(r["due_ns"]))
