import unittest

from qmclient_scripts.coverage_report import parse_llvm_cov_export, summarize_totals


def _file_entry(name, lines_hit, lines_total, fn_hit, fn_total, region_hit, region_total, segments):
	return {
		"filename": name,
		"summary": {
			"lines": {"count": lines_total, "covered": lines_hit},
			"functions": {"count": fn_total, "covered": fn_hit},
			"regions": {"count": region_total, "covered": region_hit},
		},
		"segments": segments,
	}


class TestCoverageReportTest(unittest.TestCase):
	def test_parse_llvm_cov_export_ignores_non_production_paths(self):
		export = {
			"data": [
				{
					"files": [
						_file_entry("/repo/src/game/foo.cpp", 3, 4, 1, 2, 5, 8, _segments([1, 1, 1, 0])),
						_file_entry("/repo/src/test/foo_test.cpp", 1, 1, 1, 1, 1, 1, _segments([1])),
						_file_entry("/usr/include/vector", 9, 9, 9, 9, 9, 9, _segments([1] * 9)),
					],
					"totals": {"lines": {"count": 14, "covered": 13}},
				}
			]
		}
		files = parse_llvm_cov_export(export, "/repo")
		self.assertEqual([item["path"] for item in files], ["src/game/foo.cpp"])
		self.assertEqual(files[0]["uncovered_lines"], 1)

	def test_summarize_totals_reports_line_function_and_region(self):
		files = [
			{"path": "src/a.cpp", "lines": 4, "lines_covered": 3, "functions": 2, "functions_covered": 1,
			 "regions": 8, "regions_covered": 5, "uncovered_lines": 1},
			{"path": "src/b.cpp", "lines": 6, "lines_covered": 6, "functions": 1, "functions_covered": 1,
			 "regions": 2, "regions_covered": 2, "uncovered_lines": 0},
		]
		totals = summarize_totals(files)
		self.assertEqual(totals["lines"], {"count": 10, "covered": 9, "percent": 90.0})
		self.assertEqual(totals["functions"], {"count": 3, "covered": 2, "percent": 66.67})
		self.assertEqual(totals["regions"], {"count": 10, "covered": 7, "percent": 70.0})
		worst = summarize_totals(files, top=1)["worst_files"]
		self.assertEqual(worst[0]["path"], "src/a.cpp")

	def test_summarize_totals_handles_empty_scope(self):
		totals = summarize_totals([])
		self.assertEqual(totals["lines"], {"count": 0, "covered": 0, "percent": 0.0})
		self.assertEqual(totals["worst_files"], [])


def _segments(counts):
	# llvm-cov segment: [line, colStart, count, hasCount, isRegionEntry, isGapRegion]
	return [[line + 1, 1, count, True, True, False] for line, count in enumerate(counts)]


if __name__ == "__main__":
	unittest.main()
