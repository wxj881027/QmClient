#!/usr/bin/env python3
"""用隔离的 DDNet 服务端和玩家客户端检查 HH 陪练的入服、认领与释放。"""

import argparse
from pathlib import Path

try:
	from qmclient_scripts.integration.process_build import prepare_process_build
	from qmclient_scripts.integration.process_harness import EXE_SUFFIX, Process, ProcessEnvironment
except ModuleNotFoundError:
	from process_build import prepare_process_build
	from process_harness import EXE_SUFFIX, Process, ProcessEnvironment


def smoke(build_dir: Path) -> None:
	env = ProcessEnvironment(build_dir, temp_prefix="hh_bot_smoke_")
	bot = None
	try:
		build = prepare_process_build(env.build_dir, ("qm-hh-bot",))
		env.path("autoexec_server.cfg").write_text("sv_map ctf1\nsv_spamprotection 0\n", encoding="utf-8")
		port = env.start_server()
		env.connect_client(["player_name HH_Trainee"])
		bot = Process(
			"hh_bot",
			[str(build / f"qm-hh-bot{EXE_SUFFIX}"), f"127.0.0.1:{port}", str(build / "data/maps/ctf1.map")],
			env.temp_dir,
			env={"QM_HH_PASSWORD": ""},
		)
		bot.wait_for(lambda line: "qm-hh-bot: ready, client " in line, "bot received its first snapshot", 15)
		env.client.command("say !hh")
		bot.wait_for(lambda line: "qm-hh-bot: claimed by client " in line, "player claimed bot", 10)
		env.server.wait_for(lambda line: "HH 已配对" in line, "server received bot reply", 10)
		env.client.command("say !stop")
		bot.wait_for(lambda line: "qm-hh-bot: stopped by client " in line, "player released bot", 10)
		if not all(process.is_alive() for process in (env.server, env.client, bot)):
			raise AssertionError("a practice process exited unexpectedly")
	finally:
		if bot is not None:
			bot.stop()
		env.close()


if __name__ == "__main__":
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("build_dir", type=Path)
	smoke(parser.parse_args().build_dir)
