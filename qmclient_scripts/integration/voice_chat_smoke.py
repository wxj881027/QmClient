#!/usr/bin/env python3
"""使用本地语音中继和 SDL 虚拟声卡检查静音入房、掉线恢复及默认接收自动开麦语音。"""

from __future__ import annotations

import argparse
import array
import math
from pathlib import Path
import re
import struct
import threading
import time

from websockets.exceptions import ConnectionClosed
from websockets.sync.server import serve

try:
	from qmclient_scripts.integration.process_harness import ProcessEnvironment
except ModuleNotFoundError:
	from process_harness import ProcessEnvironment


def smoke_voice_reconnect(build_dir: Path) -> None:
	env = ProcessEnvironment(build_dir, temp_prefix="voice_smoke_")
	audio_out = env.path("output.raw")
	audio_in = env.path("input.raw")
	# 单声道 440 Hz 正弦波。正常游戏声音关闭，唯一可听来源是服务端转发的 Opus 帧。
	samples = array.array("h", (int(12000 * math.sin(2 * math.pi * i / 100)) for i in range(100)))
	audio_in.write_bytes(samples.tobytes() * 441 * 45)
	header = struct.Struct("<4sBBHIIBHHff")
	rejoined = threading.Event()
	errors: list[str] = []
	rooms: list[tuple[int, int, int]] = []

	def relay(socket) -> None:
		try:
			deadline = time.monotonic() + 45
			pings = 0
			while time.monotonic() < deadline:
				message = socket.recv(timeout=8)
				if not isinstance(message, bytes):
					raise AssertionError("语音连接收到非二进制消息")
				magic, version, kind, size, context, token, flags, sender, seq, x, y = header.unpack_from(message)
				if magic != b"RV01" or context == 0 or size != len(message) - header.size:
					raise AssertionError("语音包头或长度错误")
				if kind == 2:
					pings += 1
					if pings == 1:
						rooms.append((version, context, token))
					socket.send(header.pack(magic, version, 3, 0, context, token, flags, sender, seq, x, y))
					if len(rooms) == 1 and pings == 2:
						socket.close(1001, "voice reconnect")
						return
					if len(rooms) == 2:
						if rooms[0] != rooms[1]:
							raise AssertionError("重连后未回到原房间")
						rejoined.set()
				elif kind == 1:
					if not rejoined.is_set() or not flags & 1 or not size:
						raise AssertionError("静音阶段发包或自动开麦标记缺失")
					# 保留实际编码的负载，模拟同房间的另一位玩家发言。
					peer = 1 if sender == 0 else 0
					socket.send(header.pack(magic, version, kind, size, context, token, flags, peer, seq, x, y) + message[header.size:])
			raise TimeoutError("语音场景超时")
		except ConnectionClosed:
			return
		except Exception as error:
			errors.append(str(error))
			rejoined.set()

	client = None
	try:
		env.start_server()
		with serve(relay, "127.0.0.1", 0, compression=None, close_timeout=2) as server:
			thread = threading.Thread(target=server.serve_forever, daemon=True)
			thread.start()
			try:
				port = server.socket.getsockname()[1]
				client = env.start_client([
					"cl_show_welcome 0", "qm_steam_auto_launch 0", "qm_websocket_url disabled",
					"gfx_screen_width 800", "gfx_screen_height 600", "gfx_refresh_rate 60",
					"snd_enable 0", "qm_voice_audio_backend disk", "qm_voice_enable 1",
					"qm_voice_mic_mute 1", "qm_voice_vad_enable 1", "qm_voice_debug 1",
					"qm_voice_ignore_distance 1", f"qm_voice_server ws://127.0.0.1:{port}/ws/voice",
				], env={
					"SDL_AUDIO_DRIVER": "disk", "SDL_AUDIO_DISK_INPUT_FILE": str(audio_in),
					"SDL_AUDIO_DISK_OUTPUT_FILE": str(audio_out), "QMCLIENT_TEST_HIDE_DIALOG": "1",
				}, startup_timeout=45)
				client.wait_for(lambda line: bool(re.search(r"voice: state .*ping=\d+ socket=1 online=1 out=1 cap=0 .*mute=1", line)), "闭麦状态下收到心跳响应", 30)
				if not rejoined.wait(timeout=20):
					raise TimeoutError("语音断线后没有重新入房")
				if errors:
					raise AssertionError(errors)
				client.command("qm_voice_mic_mute 0")
				# 首包就可能触发一次统计，等到持续收包后再退出，避免依赖播放队列的瞬时长度。
				client.wait_for(lambda line: bool(re.search(r"voice: rx packets=[1-9]\d+", line)), "默认允许播放另一位玩家的自动开麦语音", 15)
				client.command("quit")
				if client.wait_for_exit(15) != 0:
					raise AssertionError("客户端退出失败")
			finally:
				server.shutdown()
				thread.join(timeout=5)
		if errors or len(rooms) != 2:
			raise AssertionError(f"语音中继异常，连接次数 {len(rooms)}，错误 {errors}")
		# 文件由 SDL 独占写入，等客户端退出后检查真实播放数据。
		if not any(audio_out.read_bytes()):
			raise AssertionError("收到语音包但虚拟扬声器只有静音")
		print(f"voice_reconnect: passed, artifacts={env.temp_dir}", flush=True)
	finally:
		if client:
			env.path("client.log").write_text("\n".join(client._lines), encoding="utf-8")
		env.close(keep_temp=True)


if __name__ == "__main__":
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("build_dir", type=Path)
	smoke_voice_reconnect(parser.parse_args().build_dir)
