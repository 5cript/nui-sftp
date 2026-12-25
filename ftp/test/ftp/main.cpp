#include <utility/death_test_core_dumps.hpp>
#include <utility/process_temporary_directory.hpp>
#include "test_command.hpp"
#include "test_character_set.hpp"
#include "test_control_connection.hpp"
#include "test_control_connection_tls.hpp"
#include "test_data_connection.hpp"
#include "test_download.hpp"
#include "test_upload.hpp"
#include "test_listing_transfer.hpp"
#include "test_metadata.hpp"
#include "test_features.hpp"
#include "test_ftp_connection.hpp"
#include "test_listing.hpp"
#include "test_listing_time_offset.hpp"
#include "test_login.hpp"
#include "test_login_conformance.hpp"
#include "test_pool.hpp"
#include "test_pool_conformance.hpp"
#include "test_fault_conformance.hpp"
#include "test_engine.hpp"
#include "test_ftp_file_system.hpp"
#include "test_ftp_file_stream.hpp"
#include "test_ftp_async_transfers.hpp"
#include "test_file_system_conformance.hpp"
#include "test_delivery_ring.hpp"
#include "test_supply_ring.hpp"
#include "test_system_authorities.hpp"
#include "test_transfer_conformance.hpp"
#include "test_metadata_conformance.hpp"
#include "test_printable.hpp"
#include "test_proxy_connect.hpp"
#include "test_proxy_data_connection.hpp"
#include "test_read_after_write_stream.hpp"
#include "test_reply_code.hpp"
#include "test_reply_error.hpp"
#include "test_reply_framer.hpp"
#include "test_reply_parsers.hpp"
#include "test_resolver.hpp"
#include "test_scripted_ftp_server.hpp"
#include "test_server_profiles.hpp"
#include "test_server_smoke.hpp"
#include "test_socket_options.hpp"
#include "test_tls.hpp"
#include "test_tls_record_trail.hpp"
#include "test_tree_responder.hpp"
#include "test_virtual_machine.hpp"
#include "test_without_throwing.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <string>
#include <string_view>
#include <vector>

std::filesystem::path programDirectory;
/** @brief The temporary directory of this process alone, so tests running in parallel share no files. */
std::filesystem::path temporaryRoot;

/**
 * @brief Says at the end why tests were skipped and whether the run tested anything. GoogleTest lists the skipped names
 *        alone, and a run that tested nothing ends like one that passed.
 */
class RunSummary : public ::testing::EmptyTestEventListener
{
  public:
    /**
     * @param nothingMatched Set when the run had no test, a run that only lists the tests does not count.
     */
    explicit RunSummary(bool& nothingMatched)
        : nothingMatched_{nothingMatched}
    {}

    void OnTestPartResult(::testing::TestPartResult const& result) override
    {
        if (result.skipped())
            ++reasons_[result.message()];
    }

    void OnTestEnd(::testing::TestInfo const& test) override
    {
        if (!std::string_view{test.test_suite_name()}.starts_with("Conformance/"))
            return;
        ++againstServers_;
        if (test.result()->Skipped())
            ++skippedAgainstServers_;
    }

    void OnTestProgramEnd(::testing::UnitTest const& unitTest) override
    {
        // The first test that matches is always one of the first shard, the others may have none.
        char const* const shard = std::getenv("GTEST_SHARD_INDEX");
        const auto isFirstShard = shard == nullptr || std::string_view{shard} == "0";
        nothingMatched_ = isFirstShard && unitTest.test_to_run_count() == 0;
        if (nothingMatched_)
            std::cout << "\nNOTHING WAS TESTED, no test matches the filter. The names of the conformance tests depend "
                         "on NUI_SFTP_FTP_TEST_SERVERS\n";
        if (againstServers_ > 0 && skippedAgainstServers_ == againstServers_)
            std::cout << "\nNO SERVER WAS TESTED, every test against one was skipped\n";
        for (auto const& [reason, count] : reasons_)
            std::cout << "Skipped " << count << ": " << reason << '\n';
        std::cout.flush();
    }

  private:
    bool& nothingMatched_;
    int againstServers_{0};
    int skippedAgainstServers_{0};
    std::map<std::string, int> reasons_{};
};

int main(int argc, char** argv)
{
    programDirectory = std::filesystem::path{argv[0]}.parent_path();
    const Utility::ProcessTemporaryDirectory processTemporary{programDirectory / "temp"};
    temporaryRoot = processTemporary.path();

    // What ctest runs was decided by the configure, not by the shell of the build that asks for the tests.
    const std::vector<std::string_view> given{argv + 1, argv + argc};
    if (std::ranges::find(given, "--configured-servers") != given.end())
        FileTransferProtocol::Test::useConfiguredServers();

    // GoogleTest removes its flags from the arguments it gets. ThreadSanitizer finds the environment it hands
    // llvm-symbolizer behind the end of the original ones, which stay untouched for it.
    std::vector<char*> arguments{argv, argv + argc + 1};
    ::testing::InitGoogleTest(&argc, arguments.data());
    bool nothingMatched{false};
    // GoogleTest owns it.
    ::testing::UnitTest::GetInstance()->listeners().Append(new RunSummary{nothingMatched});
    Utility::disableCoreDumpsInDeathTestChild();
    ::testing::FLAGS_gtest_death_test_style = "threadsafe";
    const auto result = RUN_ALL_TESTS();
    return result == 0 && nothingMatched ? 1 : result;
}
