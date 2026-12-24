#pragma once

#include <backend/sftp/delete_operation.hpp>
#include <backend/sftp/scan_operation.hpp>
#include <ftp/support/tree_responder.hpp>
#include "ftp_served_tree_tests.hpp"
#include "operation_runs.hpp"
#include "real_server_tests.hpp"

#include <fmt/format.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <memory>
#include <ranges>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Test
{
    using FileTransferProtocol::Test::servedDirectory;
    using FileTransferProtocol::Test::servedFile;
    using FileTransferProtocol::Test::servedLink;

    /**
     * @brief Recursive deletes on a server that lists links to directories as directories, like IIS.
     */
    class FtpDeleteThroughLinksTests : public FtpServedTreeTests
    {
      protected:
        using ServedSystem = FileTransferProtocol::Test::ServedSystem;

        /**
         * @brief Serves /tree with @p links in it, and the directory /outside they may lead to.
         */
        void serveTreeWith(std::vector<ServedEntry> links, ServedSystem system = ServedSystem::Windows)
        {
            std::vector<ServedEntry> children{
                servedFile("a.txt", "alpha"),
                servedDirectory("sub", {servedFile("b.txt", "beta")}),
                servedDirectory("empty", {}),
            };
            for (auto& link : links)
                children.push_back(std::move(link));
            serve(
                {
                    servedDirectory("outside", {servedFile("keep.txt", "keep")}),
                    servedDirectory("tree", std::move(children)),
                },
                {.system = system}
            );
        }

        std::unique_ptr<DeleteOperation> recursiveDeleteOf(std::string const& path) const
        {
            auto operation = std::make_unique<DeleteOperation>(
                fileSystem(), DeleteOperation::DeleteOperationOptions{.remotePath = remote(path), .recursive = true}
            );
            operation->addScanRoot(
                std::make_unique<ScanOperation>(
                    fileSystem(), ScanOperation::ScanOperationOptions{.remotePath = remote(path)}
                )
            );
            return operation;
        }

        /**
         * @brief A delete of exactly @p paths, a directory before its content, as a sync lists them.
         */
        std::unique_ptr<DeleteOperation> deleteOf(std::vector<std::string> const& paths) const
        {
            auto operation = std::make_unique<DeleteOperation>(
                fileSystem(), DeleteOperation::DeleteOperationOptions{.recursive = true}
            );
            std::vector<DeleteOperation::Target> targets{};
            for (auto const& path : paths)
                targets.push_back({.path = remote(path)});
            operation->setTargets(std::move(targets));
            return operation;
        }

        static std::vector<std::string> failedPathsOf(DeleteOperation const& operation)
        {
            return operation.getFailed() | std::views::keys | std::ranges::to<std::vector>();
        }

        /**
         * @brief How often the client sent @p verb, over all connections.
         */
        std::size_t sentCount(std::string_view verb) const
        {
            std::size_t count{0u};
            for (std::size_t connection = 0u; connection < servedConnections; ++connection)
            {
                count += static_cast<std::size_t>(std::ranges::count_if(
                    server_->commands(connection),
                    [verb](std::string const& command)
                    {
                        return command == verb || command.starts_with(fmt::format("{} ", verb));
                    }
                ));
            }
            return count;
        }
    };

    TEST_F(FtpDeleteThroughLinksTests, ARecursiveDeleteRemovesALinkAndKeepsItsTarget)
    {
        serveTreeWith({servedLink("link", "/outside")});
        const auto operation = recursiveDeleteOf("/tree");

        const auto result = runToEnd(*operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation->getFailed().empty());
        EXPECT_FALSE(tree_->exists("/tree"));
        EXPECT_EQ(tree_->contentOf("/outside/keep.txt"), "keep");
    }

    TEST_F(FtpDeleteThroughLinksTests, ALinkThatMayNotBeRemovedFailsAndKeepsItsTarget)
    {
        auto link = servedLink("link", "/outside");
        link.removalDenied = true;
        serveTreeWith({std::move(link)});
        const auto operation = recursiveDeleteOf("/tree");

        const auto result = runToEnd(*operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(failedPathsOf(*operation), (std::vector<std::string>{"/tree/link", "/tree"}));
        EXPECT_FALSE(tree_->exists("/tree/sub"));
        EXPECT_EQ(tree_->contentOf("/outside/keep.txt"), "keep");
    }

    TEST_F(FtpDeleteThroughLinksTests, ALinkToItsOwnDirectoryDoesNotEndTheDelete)
    {
        serveTreeWith({servedLink("loop", "/tree")});
        const auto operation = recursiveDeleteOf("/tree");

        const auto result = runToEnd(*operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation->getFailed().empty());
        EXPECT_FALSE(tree_->exists("/tree"));
    }

    TEST_F(FtpDeleteThroughLinksTests, ARecursiveDeleteOfALinkItselfKeepsItsTarget)
    {
        serveTreeWith({servedLink("link", "/outside")});
        const auto operation = recursiveDeleteOf("/tree/link");

        const auto result = runToEnd(*operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation->getFailed().empty());
        EXPECT_FALSE(tree_->exists("/tree/link"));
        EXPECT_TRUE(tree_->exists("/tree/a.txt"));
        EXPECT_EQ(tree_->contentOf("/outside/keep.txt"), "keep");
    }

    TEST_F(FtpDeleteThroughLinksTests, AServerThatListsLinksAsLinksIsAskedToRemoveNoDirectoryBeforeItsContent)
    {
        serveTreeWith({servedLink("link", "/outside")}, ServedSystem::Unix);
        const auto operation = recursiveDeleteOf("/tree");

        const auto result = runToEnd(*operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_TRUE(operation->getFailed().empty());
        EXPECT_FALSE(tree_->exists("/tree"));
        EXPECT_EQ(tree_->contentOf("/outside/keep.txt"), "keep");
        EXPECT_EQ(sentCount("SYST"), 1u);
        EXPECT_EQ(sentCount("RMD"), 3u) << "tree, sub and empty, once each";
    }

    TEST_F(FtpDeleteThroughLinksTests, ListedTargetsBelowALinkGoWithTheLinkAndKeepItsTarget)
    {
        serveTreeWith({servedLink("link", "/outside")});
        const auto operation = deleteOf({"/tree", "/tree/link", "/tree/link/keep.txt", "/tree/sub", "/tree/sub/b.txt"});

        const auto result = runToEnd(*operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_FALSE(tree_->exists("/tree/link"));
        EXPECT_FALSE(tree_->exists("/tree/sub"));
        EXPECT_EQ(tree_->contentOf("/outside/keep.txt"), "keep");
        EXPECT_EQ(failedPathsOf(*operation), (std::vector<std::string>{"/tree"})) << "a.txt was not listed";
    }

    TEST_F(FtpDeleteThroughLinksTests, ListedTargetsBelowALinkThatMayNotBeRemovedFailWithIt)
    {
        auto link = servedLink("link", "/outside");
        link.removalDenied = true;
        serveTreeWith({std::move(link)});
        const auto operation = deleteOf({"/tree/link", "/tree/link/keep.txt", "/tree/a.txt"});

        const auto result = runToEnd(*operation, operationLimit);

        ASSERT_TRUE(result.has_value()) << result.error().toString();
        EXPECT_EQ(failedPathsOf(*operation), (std::vector<std::string>{"/tree/link/keep.txt", "/tree/link"}));
        EXPECT_FALSE(tree_->exists("/tree/a.txt"));
        EXPECT_EQ(tree_->contentOf("/outside/keep.txt"), "keep");
    }
}
