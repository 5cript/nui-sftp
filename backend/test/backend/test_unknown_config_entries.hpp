#pragma once

#include "test_environment.hpp"
#include "error_log_capture.hpp"

#include <persistence/state/state.hpp>
#include <persistence/state_holder.hpp>
#include <persistence/unknown_enum_values.hpp>
#include <shared_data/shared_data.hpp>
#include <constants/persistence.hpp>

#include <nlohmann/json.hpp>
#include <gtest/gtest.h>
#include <nui/backend/filesystem/special_paths.hpp>
#include <fmt/format.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <variant>
#include <vector>

extern std::filesystem::path temporaryRoot;

namespace Test
{
    namespace
    {
        nlohmann::json sshServer(nlohmann::json engine)
        {
            return nlohmann::json{{"type", "ssh"}, {"engine", std::move(engine)}};
        }

        nlohmann::json webdavServer()
        {
            return nlohmann::json{
                {"type", "webdav"},
                {"icon", "folder"},
                {"engine", {{"host", "dav.example.com"}, {"tls", true}, {"davOptions", {{"$ref", "default"}}}}},
            };
        }

        nlohmann::json ftpServer(std::string const& tlsMode)
        {
            return nlohmann::json{
                {"type", "ftp"},
                {"engine", {{"host", "ftp.example.com"}, {"port", 2121}, {"tlsMode", tlsMode}}},
            };
        }

        struct EnumWithoutHandler
        {
            SharedData::DarkLightMode mode{SharedData::DarkLightMode::System};
        };
        BOOST_DESCRIBE_STRUCT(EnumWithoutHandler, (), (mode))

        std::vector<std::string> describedUnknownValues(Persistence::State const& state)
        {
            std::vector<std::string> described{};
            for (auto const& unknown : Persistence::collectUnknownEnumValues(state))
                described.push_back(
                    fmt::format("{} = {}", Persistence::jsonPointerOf(unknown).to_string(), unknown.value)
                );
            return described;
        }

        std::vector<std::string> unreadNames(Persistence::State const& state)
        {
            std::vector<std::string> names{};
            for (auto const& [name, session] : state.unreadSessions)
                names.push_back(name);
            return names;
        }

        std::vector<Persistence::LoadWarning>
        warningsOfKind(Persistence::LoadWarnings const& warnings, Persistence::LoadWarningKind kind)
        {
            std::vector<Persistence::LoadWarning> matching{};
            for (auto const& warning : warnings)
            {
                if (warning.kind == kind)
                    matching.push_back(warning);
            }
            return matching;
        }
    }

    TEST(UnknownConfigEntriesTests, EngineTypeNamesAreReadExactly)
    {
        EXPECT_EQ(Persistence::terminalEngineTypeFromName("ssh"), Persistence::TerminalEngineType::ssh);
        EXPECT_EQ(Persistence::terminalEngineTypeFromName("shell"), Persistence::TerminalEngineType::shell);
        EXPECT_EQ(Persistence::terminalEngineTypeFromName("ftp"), Persistence::TerminalEngineType::ftp);
        EXPECT_FALSE(Persistence::terminalEngineTypeFromName("webdav").has_value());
        EXPECT_FALSE(Persistence::terminalEngineTypeFromName("SSH").has_value());
        EXPECT_FALSE(Persistence::terminalEngineTypeFromName("").has_value());
    }

    TEST(UnknownConfigEntriesTests, EveryEngineTypeOfThisVersionIsRead)
    {
        auto sessions = nlohmann::json::object();
        boost::mp11::mp_for_each<boost::describe::describe_enumerators<Persistence::TerminalEngineType>>(
            [&sessions](auto descriptor)
            {
                sessions[descriptor.name] = {{"type", descriptor.name}, {"engine", nlohmann::json::object()}};
            }
        );

        const auto state = nlohmann::json{{"sessions", sessions}}.get<Persistence::State>();

        EXPECT_TRUE(state.unreadSessions.empty());
        ASSERT_EQ(state.sessions.size(), sessions.size());
        for (auto const& [name, session] : state.sessions)
        {
            EXPECT_EQ(Persistence::terminalEngineTypeFromName(name), session.type) << name;
            EXPECT_FALSE(std::holds_alternative<std::monostate>(session.engine)) << name;
        }
    }

    TEST(UnknownConfigEntriesTests, SessionsOfUnknownTypesAreSetAsideAndWrittenBack)
    {
        const auto before = nlohmann::json{
            {"sessions",
                {
                    {"server", sshServer({{"host", "example.com"}})},
                    {"files", webdavServer()},
                    {"broken", {{"engine", {{"host", "nowhere"}}}}},
                }},
        };

        const auto state = before.get<Persistence::State>();

        EXPECT_EQ(unreadNames(state), (std::vector<std::string>{"broken", "files"}));
        EXPECT_EQ(state.sessions.size(), 1u);
        EXPECT_TRUE(state.sessions.contains("server"));
        const auto written = nlohmann::json(state);
        EXPECT_EQ(written["sessions"]["files"], before["sessions"]["files"]);
        EXPECT_EQ(written["sessions"]["broken"], before["sessions"]["broken"]);
        EXPECT_EQ(written["sessions"]["server"]["engine"]["host"], "example.com");
    }

    TEST(UnknownConfigEntriesTests, UnreadSessionsSurviveTheWayThroughTheFrontend)
    {
        const auto backendState = nlohmann::json{
            {"sessions", {{"server", sshServer({{"host", "example.com"}})}, {"files", webdavServer()}}}
        }.get<Persistence::State>();

        auto frontendState = Persistence::State{};
        nlohmann::json::parse(nlohmann::json(backendState).dump()).get_to(frontendState);
        frontendState.sessions.at("server").icon = "changed";
        frontendState.sessions["added"] = Persistence::SessionOptions::create("terminal");
        const auto saved = nlohmann::json::parse(nlohmann::json(frontendState).dump()).get<Persistence::State>();

        const auto written = nlohmann::json(saved);
        EXPECT_EQ(written["sessions"]["files"], webdavServer());
        EXPECT_EQ(written["sessions"]["server"]["icon"], "changed");
        EXPECT_TRUE(written["sessions"].contains("added"));
    }

    TEST(UnknownConfigEntriesTests, ReadingReplacesTheUnreadSessionsOfAnEarlierRead)
    {
        auto state = nlohmann::json{{"sessions", {{"files", webdavServer()}}}}.get<Persistence::State>();

        nlohmann::json{{"sessions", {{"server", sshServer({{"host", "example.com"}})}}}}.get_to(state);

        EXPECT_TRUE(state.unreadSessions.empty());
        EXPECT_FALSE(nlohmann::json(state)["sessions"].contains("files"));
    }

    TEST(UnknownConfigEntriesTests, AConfigOfThisVersionKeepsNothingUnread)
    {
        const auto before = nlohmann::json(Persistence::State{});

        const auto state = before.get<Persistence::State>();

        EXPECT_TRUE(state.unreadSessions.empty());
        EXPECT_EQ(nlohmann::json(state), before);
    }

    TEST(UnknownConfigEntriesTests, AnUnknownEnumValueResetsOnlyThatMember)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["uiOptions"]["darkLightMode"] = "Dim";
        before["uiOptions"]["fileGridPageSize"] = 42;
        before["uiOptions"]["theme"] = "custom";

        const auto state = before.get<Persistence::State>();

        EXPECT_EQ(state.uiOptions.darkLightMode, SharedData::DarkLightMode::System);
        EXPECT_EQ(state.uiOptions.fileGridPageSize, 42);
        EXPECT_EQ(state.uiOptions.theme, "custom");
        EXPECT_EQ(describedUnknownValues(state), (std::vector<std::string>{R"(/uiOptions/darkLightMode = "Dim")"}));
    }

    TEST(UnknownConfigEntriesTests, AnUnknownOptionalEnumValueIsEmptied)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["uiOptions"]["reducedMotion"] = "Sometimes";
        before["uiOptions"]["fileGridTileSize"] = "Large";

        const auto state = before.get<Persistence::State>();

        EXPECT_FALSE(state.uiOptions.reducedMotion.has_value());
        EXPECT_EQ(state.uiOptions.fileGridTileSize, SharedData::FileGridTileSize::Large);
        EXPECT_EQ(
            describedUnknownValues(state), (std::vector<std::string>{R"(/uiOptions/reducedMotion = "Sometimes")"})
        );
    }

    TEST(UnknownConfigEntriesTests, AnEnumValueOfAnotherJsonTypeIsUnknownToo)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["uiOptions"]["darkLightMode"] = 2;

        const auto state = before.get<Persistence::State>();

        EXPECT_EQ(state.uiOptions.darkLightMode, SharedData::DarkLightMode::System);
        EXPECT_EQ(describedUnknownValues(state), (std::vector<std::string>{"/uiOptions/darkLightMode = 2"}));
    }

    TEST(UnknownConfigEntriesTests, UnknownEnumValuesInsideSessionsAreFoundByTheirPath)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["sessions"]["files/2"] = ftpServer("Quantum");
        before["sessions"]["files/2"]["historyOptions"] = {{"captureMode", "everything"}};
        before["sessions"]["kept"] = ftpServer("Implicit");

        const auto state = before.get<Persistence::State>();

        auto const& reset = std::get<Persistence::FtpSessionOptions>(state.sessions.at("files/2").engine);
        EXPECT_EQ(reset.tlsMode, Persistence::FtpTlsMode::Explicit);
        EXPECT_EQ(reset.host, "ftp.example.com");
        EXPECT_EQ(reset.port, 2121);
        EXPECT_FALSE(state.sessions.at("files/2").historyOptions->captureMode.has_value());
        auto const& kept = std::get<Persistence::FtpSessionOptions>(state.sessions.at("kept").engine);
        EXPECT_EQ(kept.tlsMode, Persistence::FtpTlsMode::Implicit);
        EXPECT_EQ(
            describedUnknownValues(state),
            (std::vector<std::string>{
                R"(/sessions/files~12/engine/tlsMode = "Quantum")",
                R"(/sessions/files~12/historyOptions/captureMode = "everything")",
            })
        );
    }

    TEST(UnknownConfigEntriesTests, UnknownEnumValuesBelowStructsThatRecordNoneAreFound)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["sftpOptions"]["default"]["downloadOptions"] = {{"symlinkHandling", "Sideways"}};
        before["sshOptions"]["default"] = {{"logVerbosity", "Loud"}};
        before["ftpOptions"]["default"] = {{"extendedPassive", "Sometimes"}};
        before["lastDirectConnect"] = {
            {"host", "example.com"}, {"sftpOptions", {{"uploadOptions", {{"symlinkHandling", "Up"}}}}}
        };

        const auto state = before.get<Persistence::State>();

        EXPECT_FALSE(state.sftpOptions.at("default").downloadOptions->symlinkHandling.has_value());
        EXPECT_EQ(
            describedUnknownValues(state),
            (std::vector<std::string>{
                R"(/sshOptions/default/logVerbosity = "Loud")",
                R"(/sftpOptions/default/downloadOptions/symlinkHandling = "Sideways")",
                R"(/ftpOptions/default/extendedPassive = "Sometimes")",
                R"(/lastDirectConnect/sftpOptions/uploadOptions/symlinkHandling = "Up")",
            })
        );
    }

    TEST(UnknownConfigEntriesTests, EnumNamesStayCaseInsensitive)
    {
        auto before = nlohmann::json(Persistence::State{});
        before["uiOptions"]["darkLightMode"] = "light";

        const auto state = before.get<Persistence::State>();

        EXPECT_EQ(state.uiOptions.darkLightMode, SharedData::DarkLightMode::Light);
        EXPECT_TRUE(describedUnknownValues(state).empty());
    }

    TEST(UnknownConfigEntriesTests, TypesWithoutTheHandlerStillRefuseUnknownEnumValues)
    {
        EnumWithoutHandler read{};
        EXPECT_THROW(SharedData::from_json(nlohmann::json{{"mode", "Dim"}}, read), std::invalid_argument);
    }

#ifndef _WIN32
    TEST(UnknownConfigEntriesTests, StateHolderKeepsUnreadSessionsAndWarnsOnce)
    {
        const auto configHome = temporaryRoot / "unknown_config_entries";
        const ScopedVariable configHomeVariable{"XDG_CONFIG_HOME", configHome.string()};
        const auto path = Nui::resolvePath(Constants::persistencePath);
        std::filesystem::create_directories(path.parent_path());
        {
            std::ofstream writer{path, std::ios_base::binary};
            writer << nlohmann::json{
                {"sessions", {{"files", webdavServer()}, {"server", sshServer({{"host", "example.com"}})}}},
            }.dump(4);
        }

        Persistence::StateHolder holder{};
        const auto load = [&holder]()
        {
            std::optional<std::string> loadError{"not loaded"};
            Persistence::LoadWarnings warnings{};
            holder.load(
                [&loadError, &warnings](
                    std::optional<std::string> const& error,
                    Persistence::StateHolder&,
                    Persistence::LoadWarnings const& loaded
                )
                {
                    loadError = error;
                    warnings = loaded;
                }
            );
            EXPECT_FALSE(loadError.has_value()) << *loadError;
            holder.clearWarnings();
            return warningsOfKind(warnings, Persistence::LoadWarningKind::SessionsKeptUnread);
        };

        const auto firstWarnings = load();
        ASSERT_EQ(firstWarnings.size(), 1u);
        EXPECT_EQ(firstWarnings.front().arguments, (std::vector<std::string>{"- files"}));
        EXPECT_EQ(holder.stateCache().sessions.size(), 1u);
        EXPECT_TRUE(holder.stateCache().sessions.contains("server"));
        EXPECT_TRUE(load().empty());

        holder.stateCache().sessions["server"].icon = "changed";
        std::optional<std::string> saveError{"not saved"};
        holder.save(
            [&saveError](std::optional<std::string> const& error)
            {
                saveError = error;
            }
        );
        ASSERT_FALSE(saveError.has_value()) << *saveError;

        std::ifstream reader{path, std::ios_base::binary};
        const auto written = nlohmann::json::parse(reader);
        EXPECT_EQ(written["sessions"]["files"], webdavServer());
        EXPECT_EQ(written["sessions"]["server"]["icon"], "changed");
    }

    namespace
    {
        struct LoadedTwice
        {
            Persistence::LoadWarnings firstWarnings;
            Persistence::LoadWarnings secondWarnings;
            nlohmann::json written;
        };

        /**
         * @brief Loads @p config with a StateHolder of its own config home, reads the file the load wrote, then
         *        loads again.
         */
        LoadedTwice loadTwice(std::string const& configHomeName, nlohmann::json const& config)
        {
            const ScopedVariable configHomeVariable{"XDG_CONFIG_HOME", (temporaryRoot / configHomeName).string()};
            const auto path = Nui::resolvePath(Constants::persistencePath);
            std::filesystem::create_directories(path.parent_path());
            {
                std::ofstream writer{path, std::ios_base::binary};
                writer << config.dump(4);
            }

            Persistence::StateHolder holder{};
            const auto load = [&holder]()
            {
                std::optional<std::string> loadError{"not loaded"};
                Persistence::LoadWarnings warnings{};
                holder.load(
                    [&loadError, &warnings](
                        std::optional<std::string> const& error,
                        Persistence::StateHolder&,
                        Persistence::LoadWarnings const& loaded
                    )
                    {
                        loadError = error;
                        warnings = loaded;
                    }
                );
                EXPECT_FALSE(loadError.has_value()) << *loadError;
                holder.clearWarnings();
                return warnings;
            };

            LoadedTwice loaded{.firstWarnings = load(), .secondWarnings = {}, .written = {}};
            std::ifstream reader{path, std::ios_base::binary};
            loaded.written = nlohmann::json::parse(reader);
            loaded.secondWarnings = load();
            return loaded;
        }
    }

    TEST(UnknownConfigEntriesTests, StateHolderResetsUnknownEnumValuesAndWarnsOnce)
    {
        const auto configWith =
            [](std::string const& darkLightMode, std::string const& tlsMode, nlohmann::json const& downloadOptions)
        {
            auto config = nlohmann::json(Persistence::State{});
            config["uiOptions"]["darkLightMode"] = darkLightMode;
            config["uiOptions"]["theme"] = "custom";
            config["sessions"]["files"] = ftpServer(tlsMode);
            config["sftpOptions"]["default"]["downloadOptions"] = downloadOptions;
            return config;
        };
        auto broken = configWith("Dim", "Quantum", {{"symlinkHandling", "Sideways"}, {"doCleanup", false}});
        broken["uiOptions"]["reducedMotion"] = "Sometimes";

        const auto loaded = loadTwice("unknown_config_enum_values", broken);
        const auto control =
            loadTwice("unknown_config_enum_values_control", configWith("System", "Explicit", {{"doCleanup", false}}));

        EXPECT_TRUE(warningsOfKind(loaded.firstWarnings, Persistence::LoadWarningKind::UnknownEntriesRemoved).empty());
        const auto unknownWarnings =
            warningsOfKind(loaded.firstWarnings, Persistence::LoadWarningKind::UnknownValuesDefaulted);
        ASSERT_EQ(unknownWarnings.size(), 1u);
        EXPECT_EQ(
            unknownWarnings.front().arguments,
            (std::vector<std::string>{"- /sessions/files/engine/tlsMode: \"Quantum\"\n"
                                      "- /sftpOptions/default/downloadOptions/symlinkHandling: \"Sideways\"\n"
                                      "- /uiOptions/darkLightMode: \"Dim\"\n"
                                      "- /uiOptions/reducedMotion: \"Sometimes\""})
        );
        EXPECT_TRUE(
            warningsOfKind(loaded.secondWarnings, Persistence::LoadWarningKind::UnknownValuesDefaulted).empty()
        );
        EXPECT_EQ(nlohmann::json::diff(control.written, loaded.written), nlohmann::json::array());
        EXPECT_EQ(loaded.written["uiOptions"]["theme"], "custom");
        EXPECT_EQ(loaded.written["sftpOptions"]["default"]["downloadOptions"]["doCleanup"], false);
    }

    TEST(UnknownConfigEntriesTests, StateHolderShortensLongUnknownValuesAtACharacterBoundary)
    {
        auto config = nlohmann::json(Persistence::State{});
        std::string longValue{};
        for (int index = 0; index < 40; ++index)
            longValue += "\u00e4";
        config["uiOptions"]["darkLightMode"] = longValue;

        const auto loaded = loadTwice("unknown_config_enum_long_value", config);

        const auto unknownWarnings =
            warningsOfKind(loaded.firstWarnings, Persistence::LoadWarningKind::UnknownValuesDefaulted);
        ASSERT_EQ(unknownWarnings.size(), 1u);
        std::string shown{"- /uiOptions/darkLightMode: \""};
        for (int index = 0; index < 29; ++index)
            shown += "\u00e4";
        shown += "...";
        EXPECT_EQ(unknownWarnings.front().arguments, (std::vector<std::string>{shown}));
    }

    TEST(UnknownConfigEntriesTests, StateHolderDoesNotTellTheTextOfAnUnreadableConfig)
    {
        const ScopedVariable configHomeVariable{"XDG_CONFIG_HOME", (temporaryRoot / "unreadable_config_text").string()};
        const auto path = Nui::resolvePath(Constants::persistencePath);
        std::filesystem::create_directories(path.parent_path());
        std::ofstream{path, std::ios_base::binary} << R"({"environment": {"TOKEN": "dummy-secret)";

        const LogCapture log{spdlog::level::trace};
        Persistence::StateHolder holder{};
        Persistence::LoadWarnings warnings{};
        holder.load(
            [&warnings](
                std::optional<std::string> const&, Persistence::StateHolder&, Persistence::LoadWarnings const& loaded
            )
            {
                warnings = loaded;
            }
        );

        const auto unreadable = warningsOfKind(warnings, Persistence::LoadWarningKind::ConfigUnreadable);
        ASSERT_EQ(unreadable.size(), 1u);
        ASSERT_EQ(unreadable.front().arguments.size(), 2u);
        EXPECT_TRUE(unreadable.front().arguments[1].contains("line 1, column 40")) << unreadable.front().arguments[1];
        EXPECT_FALSE(unreadable.front().arguments[1].contains("dummy-secret")) << unreadable.front().arguments[1];
        EXPECT_EQ(log.mentioning("Failed to parse config file"), 1u);
        EXPECT_EQ(log.mentioning("dummy-secret"), 0u);
    }
#endif
}
