#pragma once

#include <backend/documents/document_store.hpp>
#include <backend/documents/document_store_rpc.hpp>
#include <paths/native.hpp>
#include <utility/extended_length_path.hpp>
#include <utility/temporary_directory.hpp>

#include <nui/base64/base64.hpp>
#include <gtest/gtest.h>

#ifndef _WIN32
#    include <sys/stat.h>
#    include <unistd.h>
#endif

#include <chrono>
#include <expected>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    class DocumentStoreTests : public ::testing::Test
    {
      protected:
        using DocumentOpenFailure = SharedData::DocumentOpenFailure;
        using DocumentReadOnlyReason = SharedData::DocumentReadOnlyReason;
        using DocumentSaveFailure = SharedData::DocumentSaveFailure;

        static constexpr std::uintmax_t sizeLimit = 16u;

        std::filesystem::path write(std::string const& name, std::string const& bytes) const
        {
            const auto path = root_.path() / name;
            std::ofstream{Utility::extendedLengthPath(path), std::ios::binary} << bytes;
            return path;
        }

        static std::string read(std::filesystem::path const& path)
        {
            std::ifstream stream{Utility::extendedLengthPath(path), std::ios::binary};
            return {std::istreambuf_iterator<char>{stream}, {}};
        }

        static Paths::LocalPath local(std::filesystem::path const& path)
        {
            return Paths::LocalPath::make(path).value();
        }

        /**
         * @brief Removes every write bit, which sets the read-only attribute on Windows.
         */
        static void removeWriteAccess(std::filesystem::path const& path)
        {
            using enum std::filesystem::perms;
            std::filesystem::permissions(
                path, owner_write | group_write | others_write, std::filesystem::perm_options::remove
            );
        }

        std::size_t entriesInRoot() const
        {
            return static_cast<std::size_t>(
                std::distance(std::filesystem::directory_iterator{root_.path()}, std::filesystem::directory_iterator{})
            );
        }

        /**
         * @brief A store whose @p call -th look at a file, counted from 1, runs @p action first.
         */
        static Documents::DocumentStore storeActingOnStat(std::size_t call, std::function<void()> action)
        {
            return Documents::DocumentStore{
                sizeLimit,
                [calls = std::make_shared<std::size_t>(0u),
                    call,
                    action = std::move(action)](std::filesystem::path const& path)
                {
                    if (++*calls == call)
                        action();
                    return Documents::statLocalFile(path);
                }
            };
        }

        Utility::TemporaryDirectory root_{temporaryRoot, true};
        Documents::DocumentStore store_{sizeLimit};
    };

    TEST_F(DocumentStoreTests, OpensFilesUpToTheSizeLimit)
    {
        const auto atLimit = store_.openLocal(local(write("limit.txt", std::string(sizeLimit, 'a'))));
        ASSERT_TRUE(atLimit.has_value());
        EXPECT_EQ(atLimit->bytes, std::string(sizeLimit, 'a'));
        EXPECT_FALSE(atLimit->readOnly.has_value());

        const std::string binary{"\0\r\n\xFF", 4u};
        const auto small = store_.openLocal(local(write("small.bin", binary)));
        ASSERT_TRUE(small.has_value());
        EXPECT_EQ(small->bytes, binary);
        EXPECT_NE(small->id, atLimit->id);

        const auto over = store_.openLocal(local(write("over.txt", std::string(sizeLimit + 1u, 'a'))));
        ASSERT_FALSE(over.has_value());
        EXPECT_EQ(over.error().failure, DocumentOpenFailure::TooLarge);
        EXPECT_EQ(over.error().size, sizeLimit + 1u);
    }

    TEST_F(DocumentStoreTests, AChangedSizeLimitDecidesTheNextOpen)
    {
        const auto path = local(write("eight.txt", std::string(8u, 'a')));
        store_.sizeLimit(7u);
        const auto over = store_.openLocal(path);
        ASSERT_FALSE(over.has_value());
        EXPECT_EQ(over.error().failure, DocumentOpenFailure::TooLarge);

        store_.sizeLimit(8u);
        EXPECT_TRUE(store_.openLocal(path).has_value());
    }

    TEST_F(DocumentStoreTests, AnOpenMayAskForALowerSizeLimitButNotAHigherOne)
    {
        const auto eight = local(write("eight.txt", std::string(8u, 'a')));
        const auto over = local(write("over.txt", std::string(sizeLimit + 1u, 'a')));

        const auto lower = store_.openLocal(eight, 7u);
        ASSERT_FALSE(lower.has_value());
        EXPECT_EQ(lower.error().failure, DocumentOpenFailure::TooLarge);
        EXPECT_EQ(lower.error().size, 8u);
        EXPECT_TRUE(store_.openLocal(eight, 8u).has_value());
        EXPECT_EQ(store_.openLocal(over, sizeLimit * 2u).error().failure, DocumentOpenFailure::TooLarge);
    }

    TEST_F(DocumentStoreTests, RefusesMissingFilesAndDirectories)
    {
        const auto missing = store_.openLocal(local(root_.path() / "missing.txt"));
        ASSERT_FALSE(missing.has_value());
        EXPECT_EQ(missing.error().failure, DocumentOpenFailure::NotFound);

        std::filesystem::create_directory(root_.path() / "directory");
        const auto directory = store_.openLocal(local(root_.path() / "directory"));
        ASSERT_FALSE(directory.has_value());
        EXPECT_EQ(directory.error().failure, DocumentOpenFailure::NotAFile);
    }

    TEST_F(DocumentStoreTests, SavesThroughATemporaryFileAndKeepsThePermissions)
    {
        const auto path = write("file.txt", "before");
#ifndef _WIN32
        using enum std::filesystem::perms;
        const auto permissions = owner_read | owner_write | group_read;
        std::filesystem::permissions(path, permissions);
#endif
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
#ifndef _WIN32
        struct ::stat before{};
        ASSERT_EQ(::stat(path.c_str(), &before), 0);
#endif

        ASSERT_TRUE(store_.save(opened->id, "after").has_value());
        EXPECT_EQ(read(path), "after");
        EXPECT_NE(
            std::filesystem::status(path).permissions() & std::filesystem::perms::owner_write,
            std::filesystem::perms::none
        );
        EXPECT_EQ(entriesInRoot(), 1u) << "no temporary file is left";
#ifndef _WIN32
        EXPECT_EQ(std::filesystem::status(path).permissions(), permissions);
        struct ::stat after{};
        ASSERT_EQ(::stat(path.c_str(), &after), 0);
        EXPECT_NE(after.st_ino, before.st_ino) << "a new file took the place of the old one";
#endif

        ASSERT_TRUE(store_.save(opened->id, "after a second time").has_value()) << "the saved state is the new one";
        EXPECT_EQ(read(path), "after a second time");
    }

    TEST_F(DocumentStoreTests, RefusesASaveAfterTheFileChanged)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());

        write("file.txt", "longer elsewhere");
        const auto longer = store_.save(opened->id, "mine");
        ASSERT_FALSE(longer.has_value());
        EXPECT_EQ(longer.error().failure, DocumentSaveFailure::Conflict);
        EXPECT_EQ(read(path), "longer elsewhere");

        const auto reopened = store_.openLocal(local(path));
        ASSERT_TRUE(reopened.has_value());
        write("file.txt", "same size elsewh");
        std::filesystem::last_write_time(path, std::filesystem::last_write_time(path) + std::chrono::seconds{1});
        const auto sameSize = store_.save(reopened->id, "mine");
        ASSERT_FALSE(sameSize.has_value());
        EXPECT_EQ(sameSize.error().failure, DocumentSaveFailure::Conflict);
        EXPECT_EQ(read(path), "same size elsewh");
    }

    // Calls of the stat: 1 opens, 2 checks before the write, 3 checks before the rename.
    TEST_F(DocumentStoreTests, RefusesASaveAfterAChangeDuringTheWrite)
    {
        const auto path = write("file.txt", "before");
        auto store = storeActingOnStat(
            3u,
            [&path]()
            {
                std::ofstream{path, std::ios::binary} << "written elsewhere";
            }
        );
        const auto opened = store.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());

        const auto saved = store.save(opened->id, "after");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::Conflict);
        EXPECT_EQ(read(path), "written elsewhere");
        EXPECT_EQ(entriesInRoot(), 1u) << "no temporary file is left";
    }

    TEST_F(DocumentStoreTests, OverwriteWritesOverAChangeMadeElsewhere)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        write("file.txt", "changed elsewhere");

        const auto saved = store_.save(opened->id, "mine", Documents::SaveCheck::Overwrite);
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_EQ(read(path), "mine");
        EXPECT_TRUE(store_.save(opened->id, "mine again").has_value()) << "the overwritten file is the expected one";
        EXPECT_EQ(read(path), "mine again");
    }

    // Calls of the stat: 1 opens, 2 looks before the write, 3 checks before the rename.
    TEST_F(DocumentStoreTests, OverwriteRefusesAChangeDuringTheWrite)
    {
        const auto path = write("file.txt", "before");
        auto store = storeActingOnStat(
            3u,
            [&path]()
            {
                std::ofstream{path, std::ios::binary} << "written elsewhere";
            }
        );
        const auto opened = store.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());

        const auto saved = store.save(opened->id, "after", Documents::SaveCheck::Overwrite);
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::Conflict);
        EXPECT_EQ(read(path), "written elsewhere");
        EXPECT_EQ(entriesInRoot(), 1u) << "no temporary file is left";
    }

    TEST_F(DocumentStoreTests, OverwriteRefusesAFileWriteProtectedSinceItOpened)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        removeWriteAccess(path);

        const auto saved = store_.save(opened->id, "after", Documents::SaveCheck::Overwrite);
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::ReadOnly);
        EXPECT_EQ(read(path), "before");
    }

    TEST_F(DocumentStoreTests, AnAdoptedReloadIsWhatTheNextSaveChecksAgainst)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        write("file.txt", "changed outside");

        const auto reloaded = store_.reload(opened->id);
        ASSERT_TRUE(reloaded.has_value()) << reloaded.error().message;
        EXPECT_EQ(reloaded->bytes, "changed outside");
        EXPECT_TRUE(store_.adoptReload(opened->id, reloaded->revision));
        EXPECT_TRUE(store_.save(opened->id, "mine").has_value());
        EXPECT_EQ(read(path), "mine");

        write("file.txt", "changed again");
        const auto again = store_.save(opened->id, "mine again");
        ASSERT_FALSE(again.has_value());
        EXPECT_EQ(again.error().failure, DocumentSaveFailure::Conflict);
    }

    TEST_F(DocumentStoreTests, AReloadNotAdoptedLeavesTheCheckAsItWas)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        write("file.txt", "changed outside");

        const auto first = store_.reload(opened->id);
        const auto second = store_.reload(opened->id);
        ASSERT_TRUE(first.has_value());
        ASSERT_TRUE(second.has_value());
        const auto saved = store_.save(opened->id, "mine");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::Conflict);
        EXPECT_FALSE(store_.adoptReload(opened->id, "unknown"));
        EXPECT_FALSE(store_.adoptReload(opened->id, first->revision)) << "a later reload came in between";

        EXPECT_TRUE(store_.save(opened->id, "mine", Documents::SaveCheck::Overwrite).has_value());
        EXPECT_FALSE(store_.adoptReload(opened->id, second->revision)) << "a save came in between";
        EXPECT_TRUE(store_.save(opened->id, "mine again").has_value());
    }

    TEST_F(DocumentStoreTests, AReadOnlyDocumentStaysReadOnlyAfterAReload)
    {
        const auto path = write("file.txt", "before");
        removeWriteAccess(path);
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        ASSERT_TRUE(opened->readOnly.has_value());

        const auto reloaded = store_.reload(opened->id);
        ASSERT_TRUE(reloaded.has_value());
        EXPECT_TRUE(store_.adoptReload(opened->id, reloaded->revision));
        const auto saved = store_.save(opened->id, "after");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::ReadOnly);
    }

    TEST_F(DocumentStoreTests, AReloadIsRefusedLikeAnOpen)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());

        write("file.txt", std::string(sizeLimit + 1u, 'a'));
        const auto tooLarge = store_.reload(opened->id);
        ASSERT_FALSE(tooLarge.has_value());
        EXPECT_EQ(tooLarge.error().failure, DocumentOpenFailure::TooLarge);
        EXPECT_EQ(tooLarge.error().size, sizeLimit + 1u);

        std::filesystem::remove(path);
        const auto missing = store_.reload(opened->id);
        ASSERT_FALSE(missing.has_value());
        EXPECT_EQ(missing.error().failure, DocumentOpenFailure::NotFound);

        store_.close(opened->id);
        const auto unknown = store_.reload(opened->id);
        ASSERT_FALSE(unknown.has_value());
        EXPECT_EQ(unknown.error().failure, DocumentOpenFailure::UnknownDocument);
    }

#ifndef _WIN32
    TEST_F(DocumentStoreTests, TheNewContentIsTheOwnersAloneUntilItReplacesTheFile)
    {
        const auto path = write("file.txt", "before");
        using enum std::filesystem::perms;
        std::filesystem::permissions(path, owner_read | owner_write | group_read | others_read);
        std::vector<std::filesystem::perms> temporaryPermissions{};
        auto store = storeActingOnStat(
            3u,
            [this, &path, &temporaryPermissions]()
            {
                for (auto const& entry : std::filesystem::directory_iterator{root_.path()})
                {
                    if (entry.path() != path)
                        temporaryPermissions.push_back(entry.symlink_status().permissions());
                }
            }
        );
        const auto opened = store.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());

        ASSERT_TRUE(store.save(opened->id, "after").has_value());
        ASSERT_EQ(temporaryPermissions.size(), 1u);
        EXPECT_EQ(temporaryPermissions.front(), owner_read | owner_write);
        EXPECT_EQ(std::filesystem::status(path).permissions(), owner_read | owner_write | group_read | others_read);
    }
#endif

    TEST_F(DocumentStoreTests, SavesFilesWithLongNames)
    {
        const auto path = write(std::string(246u, 'a') + ".txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());

        const auto saved = store_.save(opened->id, "after");
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_EQ(read(path), "after");
    }

    TEST_F(DocumentStoreTests, RefusesASaveOfAVanishedFile)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        std::filesystem::remove(path);

        const auto saved = store_.save(opened->id, "after");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::Vanished);
        EXPECT_FALSE(std::filesystem::exists(path));
    }

    TEST_F(DocumentStoreTests, WritesTheTargetOfALink)
    {
        const auto target = write("target.txt", "before");
        std::error_code error{};
        std::filesystem::create_symlink(target, root_.path() / "link.txt", error);
        if (error)
            GTEST_SKIP() << "no links here: " << error.message();
        const auto opened = store_.openLocal(local(root_.path() / "link.txt"));
        ASSERT_TRUE(opened.has_value());

        ASSERT_TRUE(store_.save(opened->id, "after").has_value());
        EXPECT_EQ(read(target), "after");
        EXPECT_TRUE(std::filesystem::is_symlink(root_.path() / "link.txt"));
    }

    TEST_F(DocumentStoreTests, WriteProtectedFilesOpenReadOnly)
    {
        const auto path = write("file.txt", "before");
        removeWriteAccess(path);
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        EXPECT_EQ(opened->readOnly, DocumentReadOnlyReason::WriteProtected);

        const auto saved = store_.save(opened->id, "after");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::ReadOnly);
        EXPECT_EQ(read(path), "before");
    }

    TEST_F(DocumentStoreTests, FilesOfAnotherUserOpenReadOnly)
    {
        Documents::DocumentStore store{
            sizeLimit,
            [](std::filesystem::path const& path)
            {
                return Documents::statLocalFile(path).transform(
                    [](Documents::LocalFileFacts facts)
                    {
                        facts.ownedByAnotherUser = true;
                        return facts;
                    }
                );
            }
        };
        const auto path = write("file.txt", "before");
        const auto opened = store.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        EXPECT_EQ(opened->readOnly, DocumentReadOnlyReason::OwnedByAnotherUser);

        const auto saved = store.save(opened->id, "after");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::ReadOnly);
        EXPECT_EQ(read(path), "before");
    }

    TEST_F(DocumentStoreTests, RefusesASaveOfAFileWriteProtectedSinceItOpened)
    {
        const auto path = write("file.txt", "before");
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        ASSERT_FALSE(opened->readOnly.has_value());
        removeWriteAccess(path);

        const auto saved = store_.save(opened->id, "after");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::ReadOnly);
        EXPECT_EQ(read(path), "before");
    }

#ifndef _WIN32
    TEST_F(DocumentStoreTests, AFolderWithoutWriteAccessFailsTheSave)
    {
        if (::geteuid() == 0)
            GTEST_SKIP() << "root writes into any folder";
        std::filesystem::create_directory(root_.path() / "folder");
        const auto path = root_.path() / "folder" / "file.txt";
        std::ofstream{path} << "before";
        const auto opened = store_.openLocal(local(path));
        ASSERT_TRUE(opened.has_value());
        std::filesystem::permissions(
            root_.path() / "folder", std::filesystem::perms::owner_write, std::filesystem::perm_options::remove
        );

        const auto saved = store_.save(opened->id, "after");
        std::filesystem::permissions(
            root_.path() / "folder", std::filesystem::perms::owner_write, std::filesystem::perm_options::add
        );
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::WriteFailed);
        EXPECT_FALSE(saved.error().message.empty());
        EXPECT_EQ(read(path), "before");
    }
#endif

    TEST_F(DocumentStoreTests, SaveAsWritesANewFileAndSavesGoThereFromThenOn)
    {
        const auto old = write("notes", "before");
        const auto opened = store_.openLocal(local(old));
        ASSERT_TRUE(opened.has_value());
        const auto path = root_.path() / "deploy.sh";

        const auto saved = store_.saveAs(opened->id, local(path), "#!/bin/sh\n");
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_EQ(read(path), "#!/bin/sh\n");
        EXPECT_EQ(read(old), "before");
        EXPECT_EQ(entriesInRoot(), 2u) << "no temporary file is left";
#ifndef _WIN32
        const auto mask = ::umask(0);
        ::umask(mask);
        const auto usual = static_cast<std::filesystem::perms>(0666 & ~mask);
        EXPECT_EQ(std::filesystem::status(path).permissions(), usual) << "the permissions of a new file";
#endif

        write("notes", "changed elsewhere");
        ASSERT_TRUE(store_.save(opened->id, "echo hi\n").has_value()) << "the old file is no longer checked";
        EXPECT_EQ(read(path), "echo hi\n");
        EXPECT_EQ(read(old), "changed elsewhere");
        write("deploy.sh", "changed there");
        const auto conflict = store_.save(opened->id, "mine");
        ASSERT_FALSE(conflict.has_value());
        EXPECT_EQ(conflict.error().failure, DocumentSaveFailure::Conflict) << "the new file is checked";
    }

    TEST_F(DocumentStoreTests, SaveAsReplacesAnExistingFileOnlyWhenAsked)
    {
        const auto old = write("notes", "before");
        const auto path = write("deploy.sh", "other");
#ifndef _WIN32
        using enum std::filesystem::perms;
        std::filesystem::permissions(path, owner_all | group_read | group_exec);
#endif
        const auto opened = store_.openLocal(local(old));
        ASSERT_TRUE(opened.has_value());

        const auto refused = store_.saveAs(opened->id, local(path), "mine");
        ASSERT_FALSE(refused.has_value());
        EXPECT_EQ(refused.error().failure, DocumentSaveFailure::TargetExists);
        EXPECT_EQ(read(path), "other");
        ASSERT_TRUE(store_.save(opened->id, "still notes").has_value()) << "the document stays where it was";
        EXPECT_EQ(read(old), "still notes");

        const auto replaced = store_.saveAs(opened->id, local(path), "mine", Documents::ExistingFile::Replace);
        ASSERT_TRUE(replaced.has_value()) << replaced.error().message;
        EXPECT_EQ(read(path), "mine");
#ifndef _WIN32
        EXPECT_EQ(std::filesystem::status(path).permissions(), owner_all | group_read | group_exec)
            << "a replaced file keeps its permissions";
#endif
        EXPECT_EQ(entriesInRoot(), 2u);
    }

    TEST_F(DocumentStoreTests, SaveAsRefusesFoldersAndReadOnlyFiles)
    {
        const auto opened = store_.openLocal(local(write("notes", "before")));
        ASSERT_TRUE(opened.has_value());
        std::filesystem::create_directory(root_.path() / "folder");
        const auto protectedFile = write("protected.txt", "protected");
        removeWriteAccess(protectedFile);

        const auto folder =
            store_.saveAs(opened->id, local(root_.path() / "folder"), "mine", Documents::ExistingFile::Replace);
        ASSERT_FALSE(folder.has_value());
        EXPECT_EQ(folder.error().failure, DocumentSaveFailure::NotAFile);
        const auto readOnly = store_.saveAs(opened->id, local(protectedFile), "mine", Documents::ExistingFile::Replace);
        ASSERT_FALSE(readOnly.has_value());
        EXPECT_EQ(readOnly.error().failure, DocumentSaveFailure::ReadOnly);
        EXPECT_EQ(read(protectedFile), "protected");

        const auto missingFolder = store_.saveAs(opened->id, local(root_.path() / "missing" / "file.txt"), "mine");
        ASSERT_FALSE(missingFolder.has_value());
        EXPECT_EQ(missingFolder.error().failure, DocumentSaveFailure::WriteFailed);
        EXPECT_FALSE(missingFolder.error().message.empty());

        const auto unknown = store_.saveAs(Ids::makeDocumentId("unknown"), local(root_.path() / "new.txt"), "mine");
        ASSERT_FALSE(unknown.has_value());
        EXPECT_EQ(unknown.error().failure, DocumentSaveFailure::UnknownDocument);
        EXPECT_EQ(entriesInRoot(), 3u) << "no file was made";
    }

#ifndef _WIN32
    TEST_F(DocumentStoreTests, SaveAsOntoALinkWithoutTargetMakesTheTarget)
    {
        const auto opened = store_.openLocal(local(write("notes", "before")));
        ASSERT_TRUE(opened.has_value());
        const auto link = root_.path() / "deploy";
        const auto target = root_.path() / "deploy.sh";
        std::filesystem::create_symlink(target, link);

        for (const auto existing : {Documents::ExistingFile::Refuse, Documents::ExistingFile::Replace})
        {
            std::filesystem::remove(target);
            const auto saved = store_.saveAs(opened->id, local(link), "mine", existing);
            ASSERT_TRUE(saved.has_value()) << saved.error().message;
            EXPECT_TRUE(std::filesystem::is_symlink(link));
            EXPECT_EQ(read(target), "mine");
        }
    }
#endif

    TEST_F(DocumentStoreTests, AReadOnlyDocumentIsEditableAfterSaveAs)
    {
        const auto old = write("notes", "before");
        removeWriteAccess(old);
        const auto opened = store_.openLocal(local(old));
        ASSERT_TRUE(opened.has_value());
        ASSERT_TRUE(opened->readOnly.has_value());
        const auto path = root_.path() / "copy.txt";

        ASSERT_TRUE(store_.saveAs(opened->id, local(path), "copy").has_value());
        const auto saved = store_.save(opened->id, "edited copy");
        ASSERT_TRUE(saved.has_value()) << saved.error().message;
        EXPECT_EQ(read(path), "edited copy");
        EXPECT_EQ(read(old), "before");
    }

    // Calls of the stat: 1 opens, 2 looks at the new path, 3 checks before the write, 4 before the rename.
    TEST_F(DocumentStoreTests, AFailedSaveAsKeepsTheDocumentAndWhatOthersWroteToTheNewFile)
    {
        const auto old = write("notes", "before");
        const auto path = root_.path() / "deploy.sh";
        auto store = storeActingOnStat(
            4u,
            [&path]()
            {
                std::ofstream{path, std::ios::binary} << "written elsewhere";
            }
        );
        const auto opened = store.openLocal(local(old));
        ASSERT_TRUE(opened.has_value());

        const auto saved = store.saveAs(opened->id, local(path), "mine");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::Conflict);
        EXPECT_EQ(read(path), "written elsewhere");
        EXPECT_EQ(entriesInRoot(), 2u) << "no temporary file is left";
        ASSERT_TRUE(store.save(opened->id, "still notes").has_value());
        EXPECT_EQ(read(old), "still notes");
    }

    // Calls of the stat: 1 opens, 2 looks at the new path, 3 checks before the write.
    TEST_F(DocumentStoreTests, AFailedSaveAsRemovesTheNewFileItMade)
    {
        const auto old = write("notes", "before");
        const auto path = root_.path() / "deploy.sh";
        Documents::DocumentStore store{
            sizeLimit,
            [calls = std::make_shared<std::size_t>(0u)](
                std::filesystem::path const& path
            ) -> std::expected<Documents::LocalFileFacts, std::error_code>
            {
                if (++*calls == 3u)
                    return std::unexpected(std::make_error_code(std::errc::io_error));
                return Documents::statLocalFile(path);
            }
        };
        const auto opened = store.openLocal(local(old));
        ASSERT_TRUE(opened.has_value());

        const auto saved = store.saveAs(opened->id, local(path), "mine");
        ASSERT_FALSE(saved.has_value());
        EXPECT_EQ(saved.error().failure, DocumentSaveFailure::WriteFailed);
        EXPECT_FALSE(std::filesystem::exists(path));
        EXPECT_EQ(entriesInRoot(), 1u);
    }

    TEST_F(DocumentStoreTests, ClosedAndResetDocumentsAreUnknown)
    {
        const auto first = store_.openLocal(local(write("first.txt", "first")));
        const auto second = store_.openLocal(local(write("second.txt", "second")));
        ASSERT_TRUE(first.has_value());
        ASSERT_TRUE(second.has_value());

        EXPECT_TRUE(store_.close(first->id));
        EXPECT_FALSE(store_.close(first->id));
        const auto closed = store_.save(first->id, "after");
        ASSERT_FALSE(closed.has_value());
        EXPECT_EQ(closed.error().failure, DocumentSaveFailure::UnknownDocument);

        store_.reset();
        const auto reset = store_.save(second->id, "after");
        ASSERT_FALSE(reset.has_value());
        EXPECT_EQ(reset.error().failure, DocumentSaveFailure::UnknownDocument);
        EXPECT_EQ(read(root_.path() / "second.txt"), "second");
    }

    TEST_F(DocumentStoreTests, AnswersCarryTheBytesAsBase64)
    {
        const std::string binary{"\0\r\n\xFF", 4u};
        const auto path = write("file.bin", binary);
        const auto opened = Documents::answerOpen(store_, {{"path", Paths::nativeToUtf8(path)}});
        ASSERT_TRUE(opened.at("success").get<bool>()) << opened.dump();
        EXPECT_EQ(Nui::base64Decode(opened.at("data").get<std::string>()), binary);
        EXPECT_TRUE(opened.at("readOnly").is_null());

        const auto saved = Documents::answerSave(
            store_, {{"documentId", opened.at("documentId")}, {"data", Nui::base64Encode(std::string{"\xFE\0", 2u})}}
        );
        EXPECT_EQ(saved, (nlohmann::json{{"success", true}}));
        EXPECT_EQ(read(path), std::string("\xFE\0", 2u));
    }

    TEST_F(DocumentStoreTests, AnswersReloadAndOverwrite)
    {
        const auto path = write("file.txt", "before");
        const auto opened = Documents::answerOpen(store_, {{"path", Paths::nativeToUtf8(path)}});
        ASSERT_TRUE(opened.at("success").get<bool>()) << opened.dump();
        write("file.txt", "elsewhere");
        const auto data = Nui::base64Encode(std::string{"mine"});

        const auto conflict = Documents::answerSave(store_, {{"documentId", opened.at("documentId")}, {"data", data}});
        EXPECT_EQ(conflict.at("failure"), "Conflict");
        const auto overwritten = Documents::answerSave(
            store_, {{"documentId", opened.at("documentId")}, {"data", data}, {"overwrite", true}}
        );
        EXPECT_EQ(overwritten, (nlohmann::json{{"success", true}}));
        EXPECT_EQ(read(path), "mine");

        write("file.txt", "again elsewhere");
        const auto reloaded = Documents::answerReload(store_, {{"documentId", opened.at("documentId")}});
        ASSERT_TRUE(reloaded.at("success").get<bool>()) << reloaded.dump();
        EXPECT_EQ(Nui::base64Decode(reloaded.at("data").get<std::string>()), "again elsewhere");
        const auto adopted = Documents::answerAdoptReload(
            store_, {{"documentId", opened.at("documentId")}, {"revision", reloaded.at("revision")}}
        );
        EXPECT_EQ(adopted, (nlohmann::json{{"success", true}}));
        EXPECT_EQ(
            Documents::answerSave(store_, {{"documentId", opened.at("documentId")}, {"data", data}}),
            (nlohmann::json{{"success", true}})
        );
    }

    TEST_F(DocumentStoreTests, AnswersSaveAsWithReplace)
    {
        const auto opened = Documents::answerOpen(store_, {{"path", Paths::nativeToUtf8(write("notes", "before"))}});
        ASSERT_TRUE(opened.at("success").get<bool>()) << opened.dump();
        const auto path = write("deploy.sh", "other");
        const auto parameters = nlohmann::json{
            {"documentId", opened.at("documentId")},
            {"path", Paths::nativeToUtf8(path)},
            {"data", Nui::base64Encode(std::string{"mine"})},
        };

        const auto refused = Documents::answerSaveAs(store_, parameters);
        EXPECT_FALSE(refused.at("success").get<bool>());
        EXPECT_EQ(refused.at("failure"), "TargetExists");
        auto replace = parameters;
        replace["replace"] = true;
        EXPECT_EQ(Documents::answerSaveAs(store_, replace), (nlohmann::json{{"success", true}}));
        EXPECT_EQ(read(path), "mine");

        auto relative = parameters;
        relative["path"] = "relative/path";
        const auto notAPath = Documents::answerSaveAs(store_, relative);
        EXPECT_FALSE(notAPath.contains("success"));
        EXPECT_FALSE(notAPath.at("error").get<std::string>().empty());
    }

    TEST_F(DocumentStoreTests, FailedAnswersNameTheFailure)
    {
        const auto path = write("over.txt", std::string(sizeLimit + 1u, 'a'));
        const auto tooLarge = Documents::answerOpen(store_, {{"path", Paths::nativeToUtf8(path)}});
        EXPECT_FALSE(tooLarge.at("success").get<bool>());
        EXPECT_EQ(tooLarge.at("failure"), "TooLarge");
        EXPECT_EQ(tooLarge.at("size"), sizeLimit + 1u);

        const auto unknown = Documents::answerSave(store_, {{"documentId", "unknown"}, {"data", ""}});
        EXPECT_FALSE(unknown.at("success").get<bool>());
        EXPECT_EQ(unknown.at("failure"), "UnknownDocument");
        EXPECT_FALSE(unknown.at("error").get<std::string>().empty());

        const auto reloadUnknown = Documents::answerReload(store_, {{"documentId", "unknown"}});
        EXPECT_FALSE(reloadUnknown.at("success").get<bool>());
        EXPECT_EQ(reloadUnknown.at("failure"), "UnknownDocument");

        const auto notAPath = Documents::answerOpen(store_, {{"path", "relative/path"}});
        EXPECT_FALSE(notAPath.contains("success"));
        EXPECT_FALSE(notAPath.at("error").get<std::string>().empty());
        EXPECT_THROW(
            Documents::answerSave(store_, {{"documentId", "unknown"}, {"data", "not base64!"}}), std::invalid_argument
        );
    }
}
