"""按双端重复采样的中位数比较后端提交。只使用运行时探针的有效稳态窗口。"""

import argparse
import json
import statistics
from pathlib import Path


def measurement(condition, steady):
	count = steady["frames"]
	if not count or steady["unfocused"] not in (0, count):
		raise ValueError("采样窗口内焦点变化")
	expected = "4" if condition["mode"] == "demo" else "3"
	if steady["states"] != {expected: count}:
		raise ValueError("采样窗口包含其他场景")
	submissions = steady["backend_presents"]
	if steady["present_failures"] or abs(count - 1 - submissions["ms"]["n"]) > 2:
		raise ValueError("存在提交失败或采样缺口")
	if steady["render_span_s"] < .99 * condition["duration_s"]:
		raise ValueError("采样未覆盖完整稳态窗口")
	if not condition["physical"] or not condition["refresh_hz"] or not condition["client_sha256"]:
		raise ValueError("缺少实际分辨率、刷新率或二进制标识")
	if condition["mode"] == "demo" and not condition["demo_sha256"]:
		raise ValueError("回放缺少内容校验值")
	keys = ("mode", "backend", "window", "physical", "refresh_hz", "duration_s", "warmup_s",
	        "map", "demo_sha256", "server_sha256", "dummies", "inject_chat", "zoom_cycle",
	        "motion_run", "motion_mouse", "settings", "set")
	context = {key: condition[key] for key in keys}
	context["particles"] = condition.get("particles", 0)
	context["server_rx"] = condition.get("server_rx", [0, 0, 0, 0])
	context["server_inputs"] = condition.get("server_inputs", False)
	context["motion_hook"] = condition.get("motion_hook", False)
	context["focused"] = steady["unfocused"] == 0
	values = {**submissions["fps"], **{p + "_ms": submissions["ms"][p] for p in ("p50", "p95", "p99", "p99.9")}}
	return context, values


def compare(baseline, candidate):
	if not baseline or len(baseline) != len(candidate):
		raise ValueError("对照组需要相同的非零重复次数")
	context = None
	seen = set()
	result = {}
	first_ticks = []
	for label, group in (("baseline", baseline), ("candidate", candidate)):
		binaries = set()
		runs = []
		for path in group:
			report = json.loads((path / "report.json").read_text(encoding="utf-8"))
			if report["run_id"] in seen:
				raise ValueError(f"重复使用同一轮数据 {path}")
			seen.add(report["run_id"])
			condition = report["condition"]
			binaries.add(condition["client_sha256"])
			steady = json.loads((path / "smoothness.json").read_text(encoding="utf-8"))["steady"]
			current, values = measurement(condition, steady)
			if context is not None and current != context:
				keys = [k for k in current if current[k] != context[k]]
				raise ValueError(f"{path} 条件不一致 {keys}")
			context = current
			if condition["mode"] == "demo":
				first_ticks.append(steady["game_ticks"][0])
			runs.append({"path": str(path), "intervals": steady["backend_presents"]["ms"]["n"],
			             "ticks": steady.get("game_ticks"), "values": values})
		if len(binaries) != 1:
			raise ValueError(f"{label} 混用了客户端二进制")
		result[label] = {"binary": binaries.pop(), "runs": runs,
		                 "median": {k: statistics.median(r["values"][k] for r in runs) for k in runs[0]["values"]}}
	if first_ticks and max(first_ticks) - min(first_ticks) > 5:
		raise ValueError("回放开始偏差超过 5 tick")
	result["condition"] = context
	result["change_pct"] = {k: 100 * (v / result["baseline"]["median"][k] - 1)
	                        for k, v in result["candidate"]["median"].items()}
	return result


if __name__ == "__main__":
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--baseline", nargs="+", type=Path, required=True)
	parser.add_argument("--candidate", nargs="+", type=Path, required=True)
	args = parser.parse_args()
	print(json.dumps(compare(args.baseline, args.candidate), ensure_ascii=False, indent=2, allow_nan=False))
