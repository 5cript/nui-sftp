#pragma once

#include <character_set/converter.hpp>
#include <ftp/support/file_system_harness.hpp>
#include <ftp/support/scripted_ftp_server.hpp>
#include <ftp/support/tree_responder.hpp>
#include <paths/remote_path.hpp>
#include <remote_io/remote_file_system.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace FileTransferProtocol::Test
{
    /**
     * @brief A session whose server names its files in a legacy character set, seen through the file system.
     */
    class LegacyCharacterSetTests : public ::testing::Test
    {
      protected:
        static constexpr std::size_t servedConnections = 4u;

        void serve(SharedData::CharacterSet characterSet, std::vector<ServedEntry> root)
        {
            tree_ = std::make_shared<ServedTree>(std::move(root));
            auto started = ScriptedFtpServer::start();
            ASSERT_TRUE(started) << started.error();
            server_ = std::move(started).value();
            for (std::size_t connection = 0u; connection < servedConnections; ++connection)
                server_->addConnection(serving(tree_));
            auto names = CharacterSets::Converter::create(characterSet);
            ASSERT_TRUE(names) << names.error();
            auto connected = FileSystemHarness::connect(
                {.host = server_->address(), .port = server_->port(), .names = *std::move(names)}
            );
            ASSERT_TRUE(connected) << connected.error();
            harness_ = std::move(connected).value();
        }

        void TearDown() override
        {
            harness_.reset();
            if (!server_)
                return;
            EXPECT_TRUE(server_->waitUntilDisconnected());
            for (auto const& failure : server_->failures())
                ADD_FAILURE() << failure;
        }

        template <typename OperationT>
        RemoteIo::OperationResult<OperationT> later(OperationT operation)
        {
            auto result = harness_->fileSystem()->later(std::move(operation));
            if (result.wait_for(std::chrono::seconds{30}) != std::future_status::ready)
                throw std::runtime_error{"The operation did not end"};
            return result.get();
        }

        static Paths::RemotePath remotePath(std::string_view path)
        {
            return Paths::RemotePath::make(path).value();
        }

        std::shared_ptr<ServedTree> tree_{};
        std::unique_ptr<ScriptedFtpServer> server_{};
        std::unique_ptr<FileSystemHarness> harness_{};
    };

    TEST_F(LegacyCharacterSetTests, ListedNamesAreReadableAndLeadBackToTheirFiles)
    {
        serve(
            SharedData::CharacterSet::Windows1251,
            {servedDirectory("\xCF\xE0\xEF\xEA\xE0", {servedFile("\xEC\xFF.txt", "content")})}
        );
        const auto root = later(RemoteIo::ListDirectory{.path = remotePath("/")});
        ASSERT_TRUE(root) << root.error().toString();
        ASSERT_EQ(root->size(), 1u);
        EXPECT_EQ(root->front().name, "Папка");
        EXPECT_TRUE(root->front().nameIsValidUtf8);

        const auto listed = later(RemoteIo::ListDirectory{.path = remotePath("/Папка")});
        ASSERT_TRUE(listed) << listed.error().toString();
        ASSERT_EQ(listed->size(), 1u);
        EXPECT_EQ(listed->front().name, "мя.txt");

        const auto read = later(RemoteIo::ReadFile{.path = remotePath("/Папка/мя.txt")});
        ASSERT_TRUE(read) << read.error().toString();
        EXPECT_EQ(*read, "content");
    }

    TEST_F(LegacyCharacterSetTests, ChangesUseTheBytesOfTheServer)
    {
        serve(SharedData::CharacterSet::ShiftJis, {servedFile("\x95\x5C", "content")});
        const auto made = later(RemoteIo::CreateNewDirectory{.path = remotePath("/日本")});
        ASSERT_TRUE(made) << made.error().toString();
        EXPECT_TRUE(tree_->exists("/\x93\xFA\x96\x7B"));

        const auto renamed =
            later(RemoteIo::Rename{.source = remotePath("/表"), .destination = remotePath("/日本/ポ")});
        ASSERT_TRUE(renamed) << renamed.error().toString();
        EXPECT_EQ(tree_->contentOf("/\x93\xFA\x96\x7B/\x83\x7C"), "content");

        const auto removed = later(RemoteIo::RemoveFile{.path = remotePath("/日本/ポ")});
        ASSERT_TRUE(removed) << removed.error().toString();
        EXPECT_FALSE(tree_->exists("/\x93\xFA\x96\x7B/\x83\x7C"));
    }

    TEST_F(LegacyCharacterSetTests, ANameTheCharacterSetLacksIsNeverSent)
    {
        serve(SharedData::CharacterSet::Windows1252, {servedFile("a.txt", "content")});
        const auto made = later(RemoteIo::CreateNewDirectory{.path = remotePath("/名前")});
        ASSERT_FALSE(made);
        EXPECT_NE(made.error().toString().find("character set"), std::string::npos) << made.error().toString();
        const auto renamed =
            later(RemoteIo::Rename{.source = remotePath("/a.txt"), .destination = remotePath("/名前")});
        ASSERT_FALSE(renamed);
        EXPECT_NE(renamed.error().toString().find("character set"), std::string::npos) << renamed.error().toString();
        for (std::size_t connection = 0u; connection < servedConnections; ++connection)
        {
            for (auto const& command : server_->commands(connection))
                EXPECT_FALSE(command.starts_with("MKD") || command.starts_with("RNFR")) << command;
        }
        // The session goes on.
        EXPECT_TRUE(later(RemoteIo::ListDirectory{.path = remotePath("/")}));
    }

    TEST_F(LegacyCharacterSetTests, ANameThatIsNotInTheCharacterSetIsShownAsUnusable)
    {
        serve(SharedData::CharacterSet::Windows1252, {servedFile("a\x81", ""), servedFile("\xFC", "")});
        const auto listed = later(RemoteIo::ListDirectory{.path = remotePath("/")});
        ASSERT_TRUE(listed) << listed.error().toString();
        ASSERT_EQ(listed->size(), 2u);
        const auto unusable = std::ranges::find(*listed, false, &RemoteIo::FileInformation::nameIsValidUtf8);
        ASSERT_NE(unusable, listed->end());
        EXPECT_EQ(unusable->name, "a\xEF\xBF\xBD");
        EXPECT_EQ(std::ranges::count(*listed, std::string{"ü"}, &RemoteIo::FileInformation::name), 1);
    }

    TEST_F(LegacyCharacterSetTests, TheServerIsNotAskedForUtf8)
    {
        serve(SharedData::CharacterSet::Windows1252, {});
        const auto commands = server_->commands(0u);
        EXPECT_TRUE(std::ranges::contains(commands, std::string{"FEAT"}));
        EXPECT_FALSE(std::ranges::contains(commands, std::string{"OPTS UTF8 ON"}));
    }
}
