import unittest

try:
	from qmclient_scripts.integration.e2e_qmclient import E2E_TESTS
except ModuleNotFoundError:
	from e2e_qmclient import E2E_TESTS  # type: ignore[no-redef]


class QmClientE2ERunnerTest(unittest.TestCase):
	def test_required_e2e_scenarios_are_registered(self):
		self.assertEqual(
			set(E2E_TESTS),
			{
				"assert_dialog_no_false_hang",
				"asset_loading_stall_reports_hang",
				"connection_failure_recovery",
				"console_settings_startup",
				"fatal_exception_exits_without_hang",
				"demo_browser_pre_epoch_date",
				"demo_recording",
				"online_replay_without_source",
				"hang_watchdog_reports_stall",
				"heap_exit_without_handler",
				"invalid_emoticons_atlas_loads_default",
				"invalid_hud_atlas_loads_default",
				"missing_language_preserves_previous_selection",
				"invalid_statistics_preserved",
				"perf_log_persistence",
				"qm_lifecycle_persistence",
				"recording_without_connection",
				"settings_language_round_trip",
				"shutdown_watchdog_exit_report",
				"slow_asset_loading_no_false_hang",
				"window_close_during_asset_loading",
				"startup_saved_favorites",
				"system_font_restore_no_false_hang",
				"vector_font_and_icon_resources",
				"legacy_icon_font_residual_ignored",
				"map_change_during_resource_preparation",
				"quit_with_predicted_laser_doors",
				"dummy_enters_once_per_load",
				"http_map_download_enters_game",
				"udp_map_save_recovery",
				"current_map_entity_background_during_loading",
				"menu_background_switch_shutdown",
				"menu_background_pending_switch_shutdown",
				"menu_background_failed_switch_shutdown",
			},
		)

	def test_registered_scenarios_are_callable(self):
		self.assertTrue(all(callable(scenario) for scenario in E2E_TESTS.values()))


if __name__ == "__main__":
	unittest.main()
