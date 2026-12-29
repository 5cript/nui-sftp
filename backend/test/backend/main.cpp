#include <utility/death_test_core_dumps.hpp>
#include <utility/process_temporary_directory.hpp>
#include "nui_env.hpp"

#include "test_download_operation.hpp"
#include "test_upload_operation.hpp"
#include "test_scan_operation.hpp"
#include "test_local_delete_guard.hpp"
#include "test_local_delete_operation.hpp"
#include "test_local_copy_operation.hpp"
#include "test_lookalike_key.hpp"
#include "test_local_removal.hpp"
#include "test_document_store.hpp"
#include "test_document_backups.hpp"
#include "test_local_operation_queue.hpp"
#include "test_shared_destinations.hpp"
#include "test_path_claims.hpp"
#include "test_stopped_transfers.hpp"
#include "test_workspace.hpp"
#include "test_written_files.hpp"
#include "test_remote_copy_operation.hpp"
#include "test_remote_copy_queueing.hpp"
#include "test_remote_delete_guard.hpp"
#include "test_local_scan_operation.hpp"
#include "test_bulk_download_operation.hpp"
#include "test_bulk_upload_operation.hpp"
#include "test_parallel_budget.hpp"
#include "test_transfer_path.hpp"
#include "test_transfer_rate.hpp"
#include "test_operation_base.hpp"
#include "test_archive_download_operation.hpp"
#include "test_archive_upload_operation.hpp"
#include "test_file_tracking.hpp"
#include "test_instance_bookkeeping.hpp"
#include "test_shell_integration.hpp"
#include "test_pseudo_terminal.hpp"
#include "test_ui_options.hpp"
#include "test_file_grid_view_mode.hpp"
#include "test_editor_options.hpp"
#include "test_legacy_migration.hpp"
#include "test_unknown_config_entries.hpp"
#include "test_ftp_session_options.hpp"
#include "test_proxy_options.hpp"
#include "test_reference_resolution.hpp"
#include "test_terminal_renderer_migration.hpp"
#include "test_strict_host_key_check_migration.hpp"
#include "test_session_layouts.hpp"
#include "test_ssh_user_selection.hpp"
#include "test_environment.hpp"
#include "test_termios.hpp"
#include "test_fork_pool.hpp"
#include "test_file_change_filter.hpp"
#include "test_local_watch.hpp"
#include "test_disk_place.hpp"
#include "test_settled_changes.hpp"
#include "test_tracking_state.hpp"
#include "test_tracker.hpp"
#include "test_tracker_documents.hpp"
#include "test_remote_documents.hpp"
#include "test_document_backup_rpc.hpp"
#include "test_batching_remote.hpp"
#include "test_conflict_list.hpp"
#include "test_failure_list.hpp"
#include "test_watch_progress_meter.hpp"
#include "test_bulk_entry_progress.hpp"
#include "test_failure_reason.hpp"
#include "test_local_file_problem.hpp"
#include "test_password_request.hpp"
#include "test_certificate_trust.hpp"
#include "test_sync_session.hpp"
#include "test_dropped_entry.hpp"
#include "test_transfer_failures.hpp"
#include "test_unsafe_fast_mode.hpp"
#include "test_unsafe_fast_without_exclusive_create.hpp"
#include "test_upload_checks.hpp"
#include "test_ftp_upload_checks.hpp"
#include "test_protocol_transfers.hpp"
#include "test_protocol_tree_operations.hpp"
#include "test_content_upload.hpp"
#include "test_protocol_sync_checks.hpp"
#include "test_compared_state_check.hpp"
#include "test_operation_queue.hpp"
#include "test_operation_queue_batches.hpp"
#include "test_unfinished_operations.hpp"
#include "test_connection_waits.hpp"
#include "test_existence_check.hpp"
#include "test_opener_risk.hpp"
#include "test_process.hpp"
#include "test_program_options.hpp"
#include "test_app_close.hpp"
#include "test_cancels_at_close.hpp"
#include "test_connection_cuts.hpp"
#include "test_rpc_helper.hpp"
#include "test_rpc_answers.hpp"
#include "test_file_system_answers.hpp"
#include "test_ftp_delete_through_links.hpp"
#include "test_ftp_hostile_listings.hpp"
#include "test_ftp_downloads.hpp"
#include "test_ftp_engine_context.hpp"
#include "test_ftp_connect.hpp"
#include "test_session_manager_passwords.hpp"
#include "test_declined_password_connects.hpp"
#include "test_session_manager_host_keys.hpp"
#include "test_rpc_path_parameters.hpp"
#include "test_logger.hpp"
#include "test_log_files.hpp"

#include <log/log.hpp>

#include <gtest/gtest.h>

#include <filesystem>

std::filesystem::path programDirectory;
/** @brief The temporary directory of this process alone, so tests running in parallel share no files. */
std::filesystem::path temporaryRoot;

int main(int argc, char** argv)
{
    Log::setLevel(Log::Level::Off);

    // Absolute path required: TemporaryDirectoryInstance::addWatch joins
    // instanceDir with the passed path when it isn't absolute, so a relative
    // instanceDir (from a relative programDirectory) doubles the path.
    programDirectory = std::filesystem::weakly_canonical(std::filesystem::path{argv[0]}.parent_path());

    const Utility::ProcessTemporaryDirectory processTemporary{programDirectory / "temp"};
    temporaryRoot = processTemporary.path();

    ::testing::InitGoogleTest(&argc, argv);
    Utility::disableCoreDumpsInDeathTestChild();
    // The death tests start threads, so their child has to be a process of its own from the start.
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    ::testing::AddGlobalTestEnvironment(new Test::NuiEnvGuard{});
    return RUN_ALL_TESTS();
}