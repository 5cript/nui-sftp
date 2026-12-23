#pragma once

#include <backend/documents/document_backups.hpp>
#include <utility/temporary_directory.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class DocumentBackupsTests : public ::testing::Test
    {
      protected:
        static Documents::DocumentBackups::Facts factsFor(std::string_view remotePath)
        {
            return {
                .server =
                    SharedData::DocumentBackupServer{
                        .protocol = SharedData::DocumentBackupProtocol::Ftp,
                        .host = "example.org",
                        .port = 2121,
                        .user = "deployer",
                        .fileNameCharacterSet = SharedData::CharacterSet::Windows1251,
                    },
                .path = Paths::RemotePath::make(remotePath).value(),
                .mode = "RawText",
                .expected = SharedData::DocumentBackupExpectation{
                    .file =
                        SharedData::DocumentBackupServerFile{
                            .mtime = 0xFFFF'FFFF'0000'0001u,
                            .size = 42u,
                            .mtimePrecision = SharedData::TimePrecision::Minute,
                        },
                    .recreateWhenGone = true,
                },
            };
        }

        static std::string contentOf(std::filesystem::path const& path)
        {
            std::ifstream stream{path, std::ios::binary};
            return {std::istreambuf_iterator<char>{stream}, {}};
        }

        Utility::TemporaryDirectory directory_{temporaryRoot, true};
        std::filesystem::path root_{directory_.path() / "document-backups"};
        Documents::DocumentBackups backups_{root_};
    };

    TEST_F(DocumentBackupsTests, AKeptBackupIsListedWithItsFactsAndReadsBackItsBytes)
    {
        const std::string bytes{"line one\r\nline two\0three", 24u};
        const auto kept = backups_.keep(factsFor("/etc/deploy.sh"), bytes);
        ASSERT_TRUE(kept.has_value());

        const auto listed = backups_.list();
        ASSERT_EQ(listed.size(), 1u);
        const auto& backup = listed.front();
        EXPECT_EQ(backup.id, kept->id);
        EXPECT_EQ(backup.server, factsFor("/").server);
        EXPECT_EQ(backup.path.value(), "/etc/deploy.sh");
        EXPECT_EQ(backup.mode, "RawText");
        EXPECT_EQ(backup.sizeBytes, bytes.size());
        EXPECT_GT(backup.keptAt, 0u);
        ASSERT_TRUE(backup.expected.has_value());
        ASSERT_TRUE(backup.expected->file.has_value());
        EXPECT_EQ(backup.expected->file->mtime, 0xFFFF'FFFF'0000'0001u);
        EXPECT_EQ(backup.expected->file->size, 42u);
        EXPECT_EQ(backup.expected->file->mtimePrecision, SharedData::TimePrecision::Minute);
        EXPECT_TRUE(backup.expected->recreateWhenGone);
        EXPECT_EQ(backups_.read(backup), bytes);
    }

    TEST_F(DocumentBackupsTests, TheBytesAreInAFileOfItsOwnNameWhateverTheRemoteName)
    {
        for (const auto* remote :
             {"/srv/app/settings.yaml", "/srv/Backup.json", "/srv/backup.json", "/srv/a:b", "/srv/CON", "/srv/trailing.",
              "/srv/\xc3\xbcml\xc3\xa4ut \xe2\x98\x83.txt"})
        {
            const auto kept = backups_.keep(factsFor(remote), remote);
            ASSERT_TRUE(kept.has_value()) << remote;
            EXPECT_EQ(kept->content.native().filename(), "content") << remote;
            EXPECT_EQ(contentOf(kept->content.native()), remote);
            ASSERT_EQ(backups_.read(*kept), std::string{remote});
            ASSERT_TRUE(backups_.find(kept->id).has_value()) << remote;
            EXPECT_EQ(backups_.find(kept->id)->path.value(), remote);

            std::vector<std::filesystem::path> names{};
            for (auto const& entry : std::filesystem::directory_iterator{kept->content.native().parent_path()})
                names.push_back(entry.path().filename());
            std::ranges::sort(names);
            EXPECT_EQ(names, (std::vector<std::filesystem::path>{"backup.json", "content"})) << remote;
        }
    }

    TEST_F(DocumentBackupsTests, ARemovedBackupIsGoneAndRemovingItAgainSucceeds)
    {
        const auto kept = backups_.keep(factsFor("/etc/deploy.sh"), "bytes");
        ASSERT_TRUE(kept.has_value());

        EXPECT_TRUE(backups_.remove(kept->id).has_value());
        EXPECT_TRUE(backups_.list().empty());
        EXPECT_FALSE(backups_.find(kept->id).has_value());
        EXPECT_FALSE(std::filesystem::exists(kept->content.native()));
        EXPECT_TRUE(backups_.remove(kept->id).has_value());
    }

    TEST_F(DocumentBackupsTests, FindTakesOnlyTheIdsOfBackups)
    {
        const auto kept = backups_.keep(factsFor("/etc/deploy.sh"), "bytes");
        ASSERT_TRUE(kept.has_value());

        EXPECT_EQ(backups_.find(kept->id)->path.value(), "/etc/deploy.sh");
        EXPECT_FALSE(backups_.find(Ids::makeDocumentBackupId("..")).has_value());
        EXPECT_FALSE(backups_.find(Ids::makeDocumentBackupId("../document-backups")).has_value());
        EXPECT_FALSE(backups_.find(Ids::makeDocumentBackupId(".partial-x")).has_value());
        EXPECT_FALSE(backups_.find(Ids::makeDocumentBackupId("")).has_value());
        EXPECT_FALSE(backups_.remove(Ids::makeDocumentBackupId("..")).has_value());
        EXPECT_TRUE(std::filesystem::exists(kept->content.native()));
    }

    TEST_F(DocumentBackupsTests, DirectoriesWithoutReadableFactsAreLeftOut)
    {
        ASSERT_TRUE(backups_.keep(factsFor("/etc/deploy.sh"), "bytes").has_value());
        std::filesystem::create_directories(root_ / ".partial-unfinished");
        std::filesystem::create_directories(root_ / "broken");
        std::ofstream{root_ / "broken" / "backup.json"} << "{not json";
        std::filesystem::create_directories(root_ / "empty");

        EXPECT_EQ(backups_.list().size(), 1u);
    }

    TEST_F(DocumentBackupsTests, ABackupOfAVersionWithoutCharacterSetsIsListed)
    {
        const auto kept = backups_.keep(factsFor("/etc/deploy.sh"), "bytes");
        ASSERT_TRUE(kept.has_value());
        const auto file = kept->content.native().parent_path() / "backup.json";
        auto json = nlohmann::json::parse(contentOf(file));
        ASSERT_EQ(json.at("server").erase("fileNameCharacterSet"), 1u);
        std::ofstream{file, std::ios::binary} << json.dump();

        const auto listed = backups_.list();
        ASSERT_EQ(listed.size(), 1u);
        EXPECT_FALSE(listed.front().server.fileNameCharacterSet.has_value());
    }

    TEST_F(DocumentBackupsTests, NoRootListsNothing)
    {
        EXPECT_TRUE(backups_.list().empty());
        EXPECT_FALSE(std::filesystem::exists(root_));
    }

#ifndef _WIN32
    TEST_F(DocumentBackupsTests, OnlyTheOwnerCanReadTheBackups)
    {
        const auto kept = backups_.keep(factsFor("/etc/deploy.sh"), "secret");
        ASSERT_TRUE(kept.has_value());

        const auto others = std::filesystem::perms::group_all | std::filesystem::perms::others_all;
        EXPECT_EQ(std::filesystem::status(root_).permissions() & others, std::filesystem::perms::none);
        EXPECT_EQ(
            std::filesystem::status(kept->content.native().parent_path()).permissions() & others,
            std::filesystem::perms::none
        );
        EXPECT_EQ(std::filesystem::status(kept->content.native()).permissions() & others, std::filesystem::perms::none);
    }
#endif
}
