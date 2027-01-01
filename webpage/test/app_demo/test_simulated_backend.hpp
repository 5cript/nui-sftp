#pragma once

#include <frontend/app_demo/demo_data.hpp>
#include <frontend/app_demo/simulated_backend.hpp>

#include <nui/base64/base64.hpp>

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace NuiSftpPage::AppDemo::Test
{
    using namespace std::chrono_literals;

    class SimulatedBackendTest : public ::testing::Test
    {
      protected:
        static constexpr std::int64_t now = 1'798'800'000;

        std::vector<std::pair<std::string, nlohmann::json>> events_{};
        std::vector<Milestone> milestones_{};
        std::vector<std::string> unknownCalls_{};
        SimulatedBackend backend_{{
            .clock =
                []()
            {
                return now;
            },
            .emit =
                [this](std::string const& name, nlohmann::json const& payload)
            {
                events_.emplace_back(name, payload);
            },
            .reached =
                [this](Milestone milestone)
            {
                milestones_.push_back(milestone);
            },
            .unknownCall =
                [this](std::string const& name)
            {
                unknownCalls_.push_back(name);
            },
            .languages = "{}",
            .version = "1.0.0",
        }};
        std::string sessionId_{};
        std::string channelId_{};

        /** @brief Calls like the app does and waits for the answer. */
        nlohmann::json ask(std::string const& name, std::vector<nlohmann::json> arguments = {})
        {
            const auto responseName = "temp_1_" + name;
            arguments.insert(arguments.begin(), responseName);
            events_.clear();
            backend_.call(name, arguments);
            constexpr int attempts = 40;
            for (int attempt = 0; attempt != attempts && !hasEvent(responseName); ++attempt)
                backend_.advance(50ms);
            return hasEvent(responseName) ? event(responseName) : nlohmann::json("no answer");
        }

        bool hasEvent(std::string const& end) const
        {
            return std::ranges::any_of(
                events_,
                [&end](auto const& sent)
                {
                    return sent.first.ends_with(end);
                }
            );
        }

        /** @brief The payload of the last event whose name ends like this. */
        nlohmann::json event(std::string const& end) const
        {
            nlohmann::json found{};
            for (auto const& [name, payload] : events_)
            {
                if (name.ends_with(end))
                    found = payload;
            }
            return found;
        }

        void connect()
        {
            const auto engine = persistentState(true).at("sessions").at(demoSession).at("engine");
            sessionId_ = ask("SessionManager::connect", {{{"workspaceId", "w"}, {"engineOptions", engine}}}).at("id");
            channelId_ = ask(file("Channel::create"), {{{"fileMode", true}}}).at("id");
        }

        std::string file(std::string const& call) const
        {
            return "Session::" + sessionId_ + "::" + call;
        }

        std::vector<std::string> remoteNames(std::string const& path)
        {
            std::vector<std::string> names{};
            for (auto const& entry : ask(file("sftp::listDirectory"), {channelId_, path}).at("entries"))
                names.push_back(entry.at("name"));
            return names;
        }

        void runFor(std::chrono::milliseconds duration)
        {
            for (auto passed = 0ms; passed < duration; passed += 50ms)
                backend_.advance(50ms);
        }
    };

    using ::testing::Contains;
    using ::testing::Not;

    TEST_F(SimulatedBackendTest, OnlyTheDemoServerConnects)
    {
        connect();
        EXPECT_THAT(milestones_, Contains(Milestone::Connected));
        EXPECT_THAT(remoteNames(remoteWebsite), Contains("index.html"));
    }

    TEST_F(SimulatedBackendTest, ASessionEnds)
    {
        connect();
        EXPECT_TRUE(ask("SessionManager::disconnect", {{{"sessionId", sessionId_}}}).at("success"));
        EXPECT_THAT(unknownCalls_, ::testing::IsEmpty());
        EXPECT_TRUE(ask(file("sftp::listDirectory"), {channelId_, remoteWebsite}).contains("error"));
    }

    TEST_F(SimulatedBackendTest, AnotherServerShowsItsHostKeyAndEndsInAnError)
    {
        events_.clear();
        backend_.call(
            "SessionManager::connect",
            {"temp_7_SessionManager::connect", {{"engineOptions", {{"host", "staging.example.com"}, {"port", 22}}}}}
        );
        runFor(1s);
        const auto question = event("HostKeyPrompter::prompt");
        EXPECT_EQ(question.at("problem"), "unknown");
        EXPECT_FALSE(hasEvent("temp_7_SessionManager::connect"));
        backend_.call("HostKeyPrompter::promptDone", {question.at("promptId"), "always"});
        EXPECT_TRUE(event("temp_7_SessionManager::connect").contains("error"));
    }

    TEST_F(SimulatedBackendTest, AnUploadReportsProgressAndArrives)
    {
        connect();
        ask(file("sftp::addUpload"),
            {channelId_,
                "op",
                "/home/demo/website/photos.zip",
                "/var/www/website/photos.zip",
                false,
                true,
                true,
                false,
                0});
        EXPECT_EQ(event("onOperationAdded").at("type"), "Upload");
        runFor(2s);
        const auto progress = event("onUploadProgress");
        EXPECT_GT(progress.at("current").at("_u64_lo"), 20'000'000u);
        EXPECT_EQ(progress.at("max").at("_u64_lo"), 90'596'966u);
        EXPECT_THAT(milestones_, Not(Contains(Milestone::UploadedFile)));
        runFor(4s);
        EXPECT_EQ(event("onOperationCompleted").at("reason"), "Completed");
        EXPECT_THAT(milestones_, Contains(Milestone::UploadedFile));
        EXPECT_THAT(remoteNames(remoteWebsite), Contains("photos.zip"));
    }

    TEST_F(SimulatedBackendTest, ACanceledUploadLeavesNothing)
    {
        connect();
        ask(file("sftp::addUpload"),
            {channelId_,
                "op",
                "/home/demo/website/photos.zip",
                "/var/www/website/photos.zip",
                false,
                true,
                true,
                false,
                0});
        runFor(1s);
        ask("OperationQueue::" + sessionId_ + "::cancel", {"op", false});
        EXPECT_EQ(event("onOperationCompleted").at("reason"), "Canceled");
        EXPECT_THAT(remoteNames(remoteWebsite), Not(Contains("photos.zip")));
    }

    TEST_F(SimulatedBackendTest, ACanceledUploadThatKeepsItsPartialFileGoesOn)
    {
        connect();
        ask(file("sftp::addUpload"),
            {channelId_,
                "op",
                "/home/demo/website/photos.zip",
                "/var/www/website/photos.zip",
                false,
                true,
                true,
                false,
                0});
        EXPECT_EQ(event("onOperationAdded").at("canKeepPartialFiles"), true);
        runFor(2s);
        ask("OperationQueue::" + sessionId_ + "::cancel", {"op", true});
        EXPECT_EQ(event("onOperationCompleted").at("unfinished"), "Kept");
        runFor(2s);
        EXPECT_THAT(remoteNames(remoteWebsite), Not(Contains("photos.zip")));

        ask(file("sftp::continueKept"), {channelId_, "op"});
        EXPECT_EQ(event("onOperationAdded").at("operationId"), "op");
        // Half of it had arrived before.
        runFor(3s);
        EXPECT_THAT(remoteNames(remoteWebsite), Contains("photos.zip"));
    }

    TEST_F(SimulatedBackendTest, ADiscardedUploadDoesNotGoOn)
    {
        connect();
        ask(file("sftp::addUpload"),
            {channelId_, "op", "/home/demo/website/photos.zip", "/var/www/new.zip", false, true, true, false, 0});
        ask("OperationQueue::" + sessionId_ + "::cancelAll", {"Kept"});
        ask(file("sftp::discardKept"), {channelId_, nlohmann::json::array({"op"})});
        EXPECT_EQ(event("onUnfinishedOperations").at("operations").at(0).at("state"), "None");
        EXPECT_TRUE(ask(file("sftp::continueKept"), {channelId_, "op"}).contains("error"));
    }

    TEST_F(SimulatedBackendTest, APausedQueueDoesNotGoOn)
    {
        connect();
        ask("OperationQueue::" + sessionId_ + "::pauseUnpause", {true});
        ask(file("sftp::addUpload"),
            {channelId_, "op", "/home/demo/website/about.html", "/var/www/new.html", false, false, true, false, 0});
        runFor(2s);
        EXPECT_FALSE(hasEvent("onOperationCompleted"));
    }

    TEST_F(SimulatedBackendTest, AFolderIsCopiedOnTheServer)
    {
        connect();
        const nlohmann::json request{
            {"move", false},
            {"entries",
                nlohmann::json::array(
                    {{{"source", "/var/www/website/images"},
                        {"destination", "/var/www/website/backups/images"},
                        {"isDirectory", true},
                        {"mayOverwrite", false}}}
                )},
        };
        ask(file("sftp::addCopy"), {channelId_, "op", request});
        runFor(10s);
        EXPECT_EQ(event("onOperationCompleted").at("reason"), "Completed");
        EXPECT_THAT(milestones_, Contains(Milestone::CopiedOnServer));
        EXPECT_THAT(remoteNames("/var/www/website/backups/images"), Contains("hero.jpg"));
        EXPECT_THAT(remoteNames(remoteWebsite), Contains("images"));
    }

    TEST_F(SimulatedBackendTest, FoldersAreComparedAndSynchronized)
    {
        connect();
        ask(file("sftp::openSyncSession"),
            {channelId_, "sync", "remote-scan", "local-scan", remoteWebsite, "/home/demo/website", true, true, false});
        runFor(1s);
        EXPECT_TRUE(hasEvent("onSyncScanPhaseDone"));
        const nlohmann::json options{
            {"direction", "Both"},
            {"actionUpload", true},
            {"actionDownload", true},
            {"actionDelete", false},
            {"recursive", true},
            {"ignoreHidden", false},
            {"localCaseInsensitive", false},
            {"remoteCaseInsensitive", false},
        };
        const nlohmann::json nothingLoaded{
            {"uploads", nlohmann::json::array()},
            {"downloads", nlohmann::json::array()},
            {"deletes", nlohmann::json::array()},
        };
        const auto snapshot = ask(file("sftp::recomputeSyncDiff"), {"sync", options, nothingLoaded});
        std::vector<std::string> uploads{};
        for (auto const& node : snapshot.at("uploads").at(0).at("children"))
            uploads.push_back(node.at("relKey"));
        EXPECT_THAT(uploads, Contains("index.html"));
        EXPECT_THAT(uploads, Contains("photos.zip"));
        EXPECT_THAT(uploads, Not(Contains("about.html")));
        EXPECT_THAT(milestones_, Contains(Milestone::ComparedFolders));

        const auto result = ask(
            file("sftp::executeSyncSelection"),
            {channelId_,
                {{"syncSessionId", "sync"},
                    {"generation", snapshot.at("summary").at("generation")},
                    {"section", "Upload"},
                    {"relKeys", {"index.html"}},
                    {"mode", "Queued"},
                    {"uploadId", "u"},
                    {"downloadId", "d"},
                    {"remoteDeleteId", "r"},
                    {"localDeleteId", "l"}}}
        );
        EXPECT_THAT(result.at("uploads"), Contains("index.html"));
        runFor(2s);
        EXPECT_EQ(event("onOperationCompleted").at("reason"), "Completed");
    }

    TEST_F(SimulatedBackendTest, ADocumentIsOpenedAndSaved)
    {
        connect();
        const auto opened =
            ask("DocumentStore::openRemote", {{{"sessionId", sessionId_}, {"path", "/var/www/website/robots.txt"}}});
        EXPECT_TRUE(Nui::base64Decode(opened.at("data").get<std::string>()).starts_with("User-agent"));
        EXPECT_THAT(milestones_, Contains(Milestone::OpenedDocument));
        const auto saved = ask(
            "DocumentStore::save",
            {{{"documentId", opened.at("documentId")}, {"data", Nui::base64Encode("changed")}, {"overwrite", false}}}
        );
        EXPECT_EQ(saved.at("success"), true);
        const auto again =
            ask("DocumentStore::openRemote", {{{"sessionId", sessionId_}, {"path", "/var/www/website/robots.txt"}}});
        EXPECT_EQ(Nui::base64Decode(again.at("data").get<std::string>()), "changed");
    }

    TEST_F(SimulatedBackendTest, TheTerminalAnswers)
    {
        connect();
        const auto terminal = ask(file("Channel::create"), {{{"fileMode", false}}}).at("id").get<std::string>();
        ask(file("Channel::startReading"), {terminal});
        EXPECT_TRUE(hasEvent("sshTerminalStdout_" + terminal));
        ask(file("Channel::write"), {terminal, Nui::base64Encode("whoami\r")});
        EXPECT_THAT(
            Nui::base64Decode(event("sshTerminalStdout_" + terminal).at("data").get<std::string>()),
            ::testing::HasSubstr("demo\r\n")
        );
        EXPECT_THAT(milestones_, Contains(Milestone::RanCommand));
    }

    TEST_F(SimulatedBackendTest, CallsThatAreNotSimulatedGetAnHonestAnswer)
    {
        const auto answer = ask("Something::new", {1, 2});
        EXPECT_EQ(answer.at("success"), false);
        EXPECT_THAT(unknownCalls_, Contains("Something::new"));
    }

    TEST_F(SimulatedBackendTest, TimersFireInTheirInterval)
    {
        const auto id = ask("Nui::setInterval", {200}).get<int>();
        runFor(1s);
        const auto name = "Nui::timerCall_" + std::to_string(id);
        EXPECT_GE(std::ranges::count(events_, name, &std::pair<std::string, nlohmann::json>::first), 4);
        backend_.call("Nui::removeTimer", {id});
        events_.clear();
        runFor(1s);
        EXPECT_FALSE(hasEvent(name));
    }

    TEST_F(SimulatedBackendTest, CommandsAreKeptInTheHistory)
    {
        const nlohmann::json command{{"host", "demo@example.com"}, {"command", "whoami"}};
        ask("CommandStore::recordExecution", {command});
        EXPECT_EQ(ask("CommandStore::recordExecution", {command}).at("entry").at("runs"), 2);
        EXPECT_EQ(ask("CommandStore::listHistory", {{{"sort", "recent"}}}).at("entries").at(0).at("command"), "whoami");
    }
}
