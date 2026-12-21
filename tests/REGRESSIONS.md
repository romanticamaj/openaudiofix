# Regressions

Every bug that reached a person, and the test that keeps it fixed. A new bug adds a line here.

| Bug | Test |
|---|---|
| Spoken "oh, oh, oh" with pauses taken for music and removed | `tests/test_speech.py::test_voiced_calls_with_pauses_are_a_voice_even_if_the_vad_never_hears_them` |
| A long sound the voice model heard once taken for music | `tests/test_speech.py::test_a_long_sound_the_vad_heard_even_once_is_not_music` |
| Quiet residue after denoising hid how voiced a stretch is | `tests/test_speech.py::test_voiced_calls_with_pauses_are_a_voice_even_if_the_vad_never_hears_them` |
| Web export labels all said `removed` | `tests/test_speech_module.py::test_web_export_labels_name_what_was_removed_like_the_command_line` |
| Playhead did not land on the click (snapped to a fix box's centre) | `web/src/components/Timeline.test.tsx`, `web/e2e/main.spec.ts` (playback) |
| Overview click went to the window's centre, not the click | `web/src/components/project/Minimap.test.tsx`, `web/e2e/main.spec.ts` (playback) |
| Overview window pulled back by playback | `web/e2e/main.spec.ts` (playback) |
| Nothing tested real playback through source switches and seeks | `web/e2e/main.spec.ts` (playback) |
| Output format choice shown when there was nothing to decide | `web/src/components/project/ExportDialog.test.tsx` |
| Export choice in two places acted as one radio group | `web/src/pages/ProjectPage.test.tsx` (export window) |
| Float vs same bit depth: only float cancels in a null test | `tests/test_io.py::test_null_test_against_the_original_float_cancels_and_same_depth_does_not` |
| Esc in the folder picker closed the export window too | `web/src/components/project/ExportDialog.test.tsx` |
| Browser test left behind when the export window changed | `tests/check_all.py` runs it every time |
| Tests could export into the real Documents folder | `tests/server/test_settings_api.py`, `web/e2e/main.spec.ts` |
| No time left shown while a GPU step reports no progress | `web/src/progress.test.ts`, `tests/server/test_api.py::test_a_busy_project_carries_step_speeds_so_the_time_left_shows_from_the_start` |
| Re-processing could keep showing the old waveform | `web/src/components/Timeline.test.tsx`, `tests/server/test_api.py::test_every_run_has_a_new_rev_so_no_cache_can_serve_the_old_result` |
| Work data followed the folder the server was started from | `tests/server/test_settings_api.py::test_apply_location_prefers_the_environment_then_the_saved_choice` |
| Work folder inside the system temp folder went unnoticed | `tests/server/test_settings_api.py::test_settings_warn_about_folders_inside_the_system_temp_folder` |
| Restart from Settings had to pick up the new folder | `tests/server/test_launcher.py::test_restart_from_settings_comes_back_on_the_folder_saved_for_the_next_start` |
| Export scrubbing rewrote a test's example path and broke the public test suite | `tests/test_export_public.py::test_export_changes_no_source_file` |
| `requires-python` allowed versions the pinned numpy has no wheels for | `tests/test_export_public.py::test_python_range_stops_where_the_pinned_numpy_has_wheels` |
| GPU image build failed: pip 24.0 in the base image rejects `--progress-bar raw` | `tests/test_gpu_install.py::test_pip_commands_ask_for_raw_progress_only_where_pip_has_it` |
| Glitch module test compared computed samples bit-exactly and failed intermittently on macOS arm64 (last-bit differences, max 5.1e-15) | `tests/test_glitch_module.py::test_glitch_repair_equals_algorithm_and_only_touches_fix_regions` |
| Stream pickers shared one radio group name, so two on a page (multitrack group) unchecked each other | `web/src/components/StreamPicker.test.tsx` (two pickers on one page) |
| Browser test deleted the first listed project, which was another test file's multitrack group on the shared server | `web/e2e/main.spec.ts` (deletes its own row), `web/e2e/multitrack.spec.ts` |
| GPU install progress froze in the sidebar after leaving the Modules page and nothing said when it finished (live state lived only in that page's SSE) | `web/src/components/shell/GpuWatcher.test.tsx` |
| Nothing on screen said several tracks could be uploaded; uploads jumped straight to a page with no per-file progress or "done" | `web/src/pages/NewProjectPage.test.tsx`, `tests/server/test_groups.py` (put together), `web/e2e/multitrack.spec.ts` |
| Dropdown (select) popups could turn white with light text: the select was transparent and the native list took its colours | `web/e2e/main.spec.ts` (selects opaque, options themed) |
| The sidebar listed each track of a multitrack project as its own recent project (and counted tracks as projects) | `web/src/components/shell/shell.test.tsx` (one entry per multitrack project) |
| Background repair hung for good on a long file inside the GPU worker: the model input was FLOAT WAV, which pydub (in ClearVoice) reads through an ffmpeg pipe | `tests/test_denoise_module.py::test_model_input_is_read_without_ffmpeg_and_keeps_its_level` |
| A hung job looked the same as a slow one: whole-file steps report no %, and the heartbeat comes from a thread | `tests/server/test_db.py::test_last_activity_moves_with_work_not_with_the_heartbeat`, `web/src/progress.test.ts` (step health), `web/src/components/ProgressView.test.tsx` |
| A 63-minute track ran out of memory in background repair instead of working in parts | `tests/test_denoise_module.py` (parts, seams, free memory, back-off, silent parts) |
| The listening toolbar was not understandable: "Difference" did not say it is the removed sound, and two unlabelled selects (Stage, Whole chain) each governed a different button | `web/src/components/project/Workspace.test.tsx` (buttons, step row, caption) |
| Web test "a GPU state from the panel is broadcast to the sidebar" failed now and then: it sent the event before the panel's effect had opened its stream | `web/src/pages/ModulesPage.test.tsx` (waits for the stream) |
| A denoise test assumed full 300 s parts; on a machine with less free memory (CI macOS) parts start smaller | `tests/test_denoise_module.py` (`mod` fixture fixes the free memory) |
| Cleaning a compound speech chain made re-export fail after restart | `tests/test_speech_module.py::test_speech_cleanup_reexport_after_restart` |
| Float export can round PCM32 and overload could be hidden by zero gain | `tests/test_io.py::test_float_keeps_overload_but_may_round_untouched_pcm32`, `OutputChoice.test.tsx`, `ExportDialog.test.tsx` |
| UI suggested Glitch ran before Declip | `useModuleChoice.test.tsx`, `ModulesPage.test.tsx`, `ProjectPage.test.tsx` |
| Nav skipped early fixes and ignored list filters, and independently scaled differences were called removals | `transport.test.ts`, `ProjectPage.test.tsx`, `Workspace.test.tsx` |
| Playback below the first screen in narrow layouts | `web/e2e/main.spec.ts` (320–1440 px) |
| Polling storage while another track reset its cache could raise FileNotFoundError | `tests/server/test_storage.py::test_size_during_output_reset` |
| Difference switch stalled while a short preview re-opened a range request | `Workspace.test.tsx` (short comparisons), `web/e2e/main.spec.ts` (time moves) |
| Narrow export destination text was compressed into a few characters per line | `web/e2e/main.spec.ts` (Traditional Chinese export at 320 px) |
| Reprocessing could discard the last complete version on error, cancellation, or a single failing track | `tests/server/test_versions.py` |
| Re-running counted the source and retained results as reclaimable space | `test_archives_survive_disk_rejection_cancellation_failure_restart_and_restore` |
| A per-edit override must propagate into downstream audio and complementary speech labels | `test_review_preserves_exact_channel_rebuilds_later_steps_and_matches_deliverables`, `test_keep_speech_gap_including_fades_preserves_other_labels_and_complement` |
| Loop playback near file edges and in long clean gaps, and priority jumps | `transport.test.ts`, `web/e2e/main.spec.ts` |
| Mapping only the new video's selected audio metadata cleared languages on the other streams | `tests/server/test_delivery.py::test_replace_selected_audio_preserves_packets_timestamps_languages_and_rotation` (MP4, MOV) |
| The project list omitted trial storage and walked project directories twice | `test_project_list_accounts_for_trial_storage_once`, `test_project_usage_only_visits_each_directory_once` |
| A float32 intermediate changed the least significant PCM24 bit between mix preview and download | `test_sync_mix_preview_and_mixdown_restart_roundtrip` |
| A 760px desktop viewport showed 8–13 extra pixels on trial and mixer screens | `web/e2e/advanced.spec.ts` checks six widths including the sidebar breakpoint |
| Cancel in the gap between finishing the mix ZIP and committing the job left hidden files | `test_mix_cancel_after_last_progress_does_not_leave_hidden_exports` |
| Group disk usage excluded hidden mixed stems | `test_sync_mix_preview_and_mixdown_restart_roundtrip` |
| Glitch failed on low-rate recordings with a click when the ensemble high band reached Nyquist | `test_glitch_low_sample_rate_click_has_finite_output_and_keeps_surroundings` (8, 11.025, 12, 16 kHz), `test_waveforms_show_true_input_peaks_even_with_opposite_stereo_phase` |
| Millisecond subsampling skipped a narrow slate in long recordings | `test_lone_sample_between_millisecond_boundaries_can_anchor_a_long_recording` |
| A busy or invalid trial request could retain the source array and prevent deletion on Windows | `test_invalid_or_busy_trial_releases_parent_before_windows_delete` (before cyclic GC) |
| Rejected mix requests kept source files mapped during later group deletion on Windows | `test_rejected_mix_requests_do_not_lock_sources_on_windows` |
| Oversized JSON integers caused an overflow while validating a preset | `test_large_integer_in_preset_is_a_validation_error` |
| Restoring a saved repair renewed the review token but did not re-enable its matching mix | `test_processed_mix_overload_and_stale_version_guard` |
| Overlapping fade margins could skip a second plosive or sibilant | `test_adjacent_bursts_share_fade_space_without_skipping_the_second_edit` |
| A rounded timestamp could read 0:60.0 just before a minute | `web/src/format.test.ts` (including hour rollover) |
| First launch ignored the browser's preferred supported language | `web/src/i18n/i18n.test.ts` |
| Starting the app and a worker together could both add the same database column | `tests/server/test_db.py::test_simultaneous_startup_migrates_a_legacy_database_once` |
| Initial WAL setup could return a transient lock before the busy timeout | `tests/server/test_db.py::test_simultaneous_first_wal_setup_retries_only_a_transient_lock` |
| A failed folder copy looked like a completed save, with no distinction between listening files and deliverables | `web/src/components/project/ExportDialog.test.tsx` |
| Partial disk errors dropped already saved paths. Concurrent saves shared a predictable .part name | `test_save_error_reports_already_saved_files_and_keeps_downloads` (single and group), `test_concurrent_exports_do_not_replace_other_files_or_an_existing_part` |
| Phone and tablet scans showed two Cancel buttons and put disabled controls before the status and recommendation | `web/src/pages/ProjectPage.test.tsx` (three stacked states), `web/e2e/example.spec.ts` |
| The hum detector missed stable overtones masked by a voice and mistook two independently drifting notes for mains interference | `test_hum_under_real_speech_finds_a_masked_harmonic_without_treating_speech` and `test_two_independent_sustained_notes_near_a_mains_pair_do_not_phase_lock` |
| The CLI described deferred speech analysis as clean and printed two signs on negative difference gain. Short or low-rate clips appeared to pass unsupported checks | `test_scan_reports_unavailable_checks_and_noise_floor_without_calling_them_clean`, `test_hum_has_one_diff_gain_sign_and_no_promise_outside_whole_track`, `useModuleChoice.test.tsx` and `GroupPage.test.tsx` |
| A full-track hum pass still promised local byte preservation | `tests/server/test_voice_workflow.py`, `OutputChoice.test.tsx` and the CLI hum test |
| CLI output paths could alias inputs, presets or other speech outputs | `test_cli_refuses_an_output_hard_linked_to_the_input`, `test_preset_is_also_protected_from_output_aliases` and both `test_speech_refuses_*` in `tests/test_speech.py` |
| Revealing an edit in a short list scrolled the mobile player off screen after a resize or keyboard jump | `FixList.test.tsx` (hidden and visible, virtual and plain) and the 320 px keyboard jump in `web/e2e/main.spec.ts` |
| The mixer briefly displayed the previous offset after applying sync and rounded manual decimals during entry | `GroupPage.test.tsx` (manual offset through save) and `web/e2e/advanced.spec.ts` (read back offset and drift in the downloaded manifest) |
| A rejected or stalled play request gave no explanation. On a 320 px viewport the error could scroll out of view while the player stayed fixed | `transport.test.ts` (device failure, rejection and delayed start), `web/e2e/example.spec.ts` (invalid media, visible error and real retry) |
| Importing more files hid the active recording in the sidebar. A late response could undo a rename on screen | `shell.test.tsx` (active recording, parent group and delayed inventory) and `web/e2e/main.spec.ts` (rename with other workflows running) |
| Simultaneous spectrograms could return HTTP 500 on Windows when another request was reading the same PNG | `tests/server/test_api.py` (two concurrent renders, eviction during read and out-of-space cleanup) |
| A late inventory poll could put a deleted recording and its old disk usage back in the project table | `ProjectsPage.test.tsx` (resolve a stale poll after deletion), `web/e2e/main.spec.ts` (DELETE response, GET 404 and the updated UI) |
| Stopping an embedded server on Windows left SQLite handles open on Python 3.11 and 3.12, including after a failed startup | `tests/server/test_api.py` (retain handles across shutdown, move the store and restart twice, simulate a startup failure), `tests/check_install.py` (real Uvicorn in the wheel) |
| A GPU self-test finishing after shutdown could spawn a new worker that nobody owned | `tests/server/test_gpu_manager.py` (pause a real manager at its simulated self-test, shut down and release it) |
| A preset with trailing data, excessive JSON nesting or embedded NUL could be parsed as a valid prefix, or accept a deeply nested payload | `native/tests/PresetTests.cpp` checks input boundaries, UTF-8, parser depth, escaped names and unchanged settings on rejection. |
| Incomplete or malformed host state could change live parameters or replace a saved comparison | `native/tests/PresetTests.cpp` rejects partial, duplicate, invalid, fractional and out-of-range state before applying it, then checks A/B session recall and original single-slot state. |
| A source edit could point to the wrong position or version on an aligned mix timeline | `tests/server/test_mix_markers.py`, `web/src/pages/GroupPage.test.tsx` and `web/e2e/advanced.spec.ts` check origin, rate, drift, review marks, saved versions and CSV downloads alongside the unmodified ZIP. |
| Rounding the two notch filter states independently could sustain tiny residuals during digital silence | `testHumSilence` in `native/dsp/VoiceProcessorTests.cpp` checks that the tail decays naturally to exact zero at four sample rates, without a reset. |
| Importing a second preset with the same name left no way to rename the incoming settings | `web/src/components/project/Presets.test.tsx` and `web/e2e/advanced.spec.ts` verify renaming, cancellation, a second collision during retry, the 100-code-point limit, preserving both sets of values and explicit application. |
| The VST3 host and screenshot tool misread paths outside ASCII | `afix_editor_unicode` writes to a directory with Chinese characters and a space. Both tools use Windows wide arguments or explicit UTF-8 decoding. |
| A host following the reported two-second tail could truncate the decaying notch response | `afix_host_smoke` stops 50 and 60 Hz tones and measures the actual VST3 signal at the reported end, requiring a peak at or below −120 dBFS. |
