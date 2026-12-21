#include <persistence/state_holder.hpp>
#include <utility/error_message.hpp>
#include <paths/native.hpp>
#include <persistence/state/state.hpp>
#include <persistence/legacy_migration.hpp>
#include <persistence/unknown_enum_values.hpp>
#include <utility/resources.hpp>
#include <utility/localized_message.hpp>
#include <constants/persistence.hpp>
#include <log/log.hpp>
#include <yaml-cpp/yaml.h>
#include <build_environment.hpp>

#include <fmt/chrono.h>
#include <fmt/ranges.h>
#include <nui/backend/filesystem/special_paths.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <chrono>
#include <string_view>

using namespace std::string_literals;
using namespace std::chrono_literals;

namespace Persistence
{
    namespace
    {
        void setupPersistence()
        {
            const auto path = Nui::resolvePath(Constants::persistencePath);
            const auto parentPath = std::filesystem::path{path}.parent_path();

            if (!std::filesystem::exists(parentPath))
                std::filesystem::create_directories(parentPath);
        }

        std::filesystem::path makeBackup(std::filesystem::path const& path)
        {
            const auto backupFileName = [&path]()
            {
                const auto now = std::chrono::system_clock::now();
                const auto time = fmt::format("{:%Y-%m-%d_%H-%M-%S}", now);

                return path.parent_path() /
                    Paths::nativeFromUtf8(fmt::format("{}.backup_{}", Paths::nativeToUtf8(path.filename()), time));
            }();

            {
                std::ifstream reader{path, std::ios_base::binary};
                std::ofstream writer{backupFileName, std::ios_base::binary};

                writer << reader.rdbuf();
            }
            Log::info("Copied config file to backup: {}", Paths::nativeToUtf8(backupFileName));
            return backupFileName;
        }

        /**
         * @brief @p value cut to at most shownValueLength bytes at a UTF-8 character boundary, marked with "...".
         */
        std::string shortenedValue(std::string const& value)
        {
            constexpr std::size_t shownValueLength = 60u;
            constexpr unsigned char utf8ContinuationMask = 0xC0u;
            constexpr unsigned char utf8ContinuationBits = 0x80u;
            if (value.size() <= shownValueLength)
                return value;
            auto end = shownValueLength;
            while (end > 0 && (static_cast<unsigned char>(value[end]) & utf8ContinuationMask) == utf8ContinuationBits)
                --end;
            return fmt::format("{}...", std::string_view{value}.substr(0, end));
        }

        std::string describeUnknownEnumValues(std::vector<UnknownEnumValue> const& unknownValues)
        {
            std::vector<std::string> lines{};
            lines.reserve(unknownValues.size());
            for (auto const& unknown : unknownValues)
                lines.push_back(
                    fmt::format("- {}: {}", jsonPointerOf(unknown).to_string(), shortenedValue(unknown.value))
                );
            return fmt::format("{}", fmt::join(lines, "\n"));
        }

        /**
         * @brief The message of @p exception without the config text a JSON parse error quotes at its end. That can be
         *        a secret, like the value of an environment variable, and the message is logged.
         */
        std::string messageWithoutConfigText(std::exception const& exception)
        {
            const auto message = Utility::errorMessage(exception);
            return message.substr(0, message.find("; last read: "));
        }

        LoadWarning unreadableConfig(std::filesystem::path const& path, std::exception const& exception)
        {
            const auto message = messageWithoutConfigText(exception);
            Log::error("Failed to parse config file: {}", message);
            return LoadWarning{
                .kind = LoadWarningKind::ConfigUnreadable,
                .arguments = {Paths::nativeToUtf8(makeBackup(path)), message},
            };
        }

        std::optional<LoadWarning> unreadSessionsWarning(State const& state, std::vector<std::string>& reported)
        {
            std::vector<std::string> names{};
            names.reserve(state.unreadSessions.size());
            for (auto const& [name, session] : state.unreadSessions)
                names.push_back(name);
            if (names == reported)
                return std::nullopt;
            reported = names;
            if (names.empty())
                return std::nullopt;

            Log::info("Keeping sessions this version cannot read: {}", fmt::join(names, ", "));
            return LoadWarning{
                .kind = LoadWarningKind::SessionsKeptUnread,
                .arguments = {fmt::format("- {}", fmt::join(names, "\n- "))},
            };
        }
    }

    void StateHolder::load(
        std::function<void(std::optional<std::string> const& error, StateHolder&, LoadWarnings const& warnings)> const&
            onLoad
    )
    {
        setupPersistence();
        const auto path = Nui::resolvePath(Constants::persistencePath);

        std::optional<std::string> error{std::nullopt};
        try
        {
            std::optional<LoadWarning> unreadable{std::nullopt};
            bool fileExisted = false;
            auto before = [&path, &unreadable, &fileExisted]()
            {
                try
                {
                    std::ifstream reader{path, std::ios_base::binary};
                    if (!reader.good())
                    {
                        Log::warn("Config file does not exist, creating it with defaults.");
                        return nlohmann::json(nullptr);
                    }
                    fileExisted = true;
                    return nlohmann::json::parse(reader, nullptr, true, true);
                }
                catch (std::exception const& e)
                {
                    unreadable = unreadableConfig(path, e);
                    return nlohmann::json(nullptr);
                }
            }();

            const auto appendWarnings = [this](LoadWarnings const& warnings)
            {
                cachedWarnings_.insert(cachedWarnings_.end(), warnings.begin(), warnings.end());
            };

            if (before.is_null())
            {
                // Save something valid
                const auto warnings = dataFixer(nlohmann::json::object());
                // On a true first run (no file existed) every default we just populated is expected behaviour, not
                // something to warn about. An unreadable file already says that the defaults replaced it.
                if (unreadable)
                    appendWarnings({*unreadable});
                else if (fileExisted)
                    appendWarnings(warnings);
            }
            else
            {
                const bool migrated = migrateLegacyEntries(before);
                if (migrated)
                    Log::info("Migrated config entries of an earlier version.");
                stateCache_ = State{};
                before.get_to(stateCache_);
                auto warnings = dataFixer(before, migrated);
                if (auto unread = unreadSessionsWarning(stateCache_, reportedUnreadSessions_))
                    warnings.push_back(std::move(*unread));
                const auto missing = stateCache_.collectMissingMembers(stateCache_);
                if (!missing.empty())
                {
                    warnings.push_back(
                        LoadWarning{
                            .kind = LoadWarningKind::MissingFieldsDefaulted,
                            .arguments = {fmt::format("- {}", fmt::join(missing, "\n- "))},
                        }
                    );
                }
                appendWarnings(warnings);
            }
        }
        catch (std::exception const& e)
        {
            Log::error("Failed to load config file: {}", Utility::errorMessage(e));
            error = Utility::errorMessage(e);
        }

        onLoad(error, *this, cachedWarnings_);
    }

    LoadWarnings StateHolder::dataFixer(nlohmann::json const& before, bool migrated)
    {
        const auto after = nlohmann::json(stateCache_);
        const auto diff = nlohmann::json::diff(before, after);
        bool mustSave = migrated || !diff.empty();
        LoadWarnings warnings{};

        const auto addWarning = [&warnings](LoadWarningKind kind, std::vector<std::string> arguments = {})
        {
            warnings.push_back(LoadWarning{.kind = kind, .arguments = std::move(arguments)});
        };

        const auto unknownEnumValues = collectUnknownEnumValues(stateCache_);
        if (!unknownEnumValues.empty())
        {
            Log::warn("Reset config values this version does not know to their defaults.");
            addWarning(LoadWarningKind::UnknownValuesDefaulted, {describeUnknownEnumValues(unknownEnumValues)});
        }
        const auto isResetUnknownValue = [&unknownEnumValues](nlohmann::json const& operation)
        {
            const auto path = operation.value("path", std::string{});
            return std::ranges::any_of(
                unknownEnumValues,
                [&path](UnknownEnumValue const& unknown)
                {
                    return jsonPointerOf(unknown).to_string() == path;
                }
            );
        };

        if (mustSave)
        {
            Log::warn("Config diff: {}", diff.dump());

            // "Not understood by this version and were removed" only makes sense
            // for actual remove ops. Pure-add diffs are the normal case when this
            // version introduces fields the previous config didn't have -- not
            // user-facing noise.
            nlohmann::json droppedOps = nlohmann::json::array();
            for (auto const& op : diff)
            {
                if (op.is_object() && op.value("op", std::string{}) == "remove" && !isResetUnknownValue(op))
                    droppedOps.push_back(op);
            }
            if (!droppedOps.empty())
            {
                addWarning(LoadWarningKind::UnknownEntriesRemoved, {droppedOps.dump(4)});
            }
        }

        if (updateOutdatedExtensionIconPaths(stateCache_.uiOptions))
        {
            Log::info("Updated file type icon paths of an earlier version.");
            mustSave = true;
        }

        for (auto& [name, termios] : stateCache_.termios)
        {
            if (updateMisassignedControlCharacters(termios))
            {
                Log::info("Replaced the misassigned control characters of termios profile '{}'.", name);
                mustSave = true;
            }
        }
        for (auto& [name, session] : stateCache_.sessions)
        {
            if (updateMisassignedControlCharacters(session.termios.value()))
            {
                Log::info("Replaced the misassigned control characters of session '{}'.", name);
                mustSave = true;
            }
        }

        if (stateCache_.migrateTerminalRendererFromDom())
        {
            Log::info("Applied the one-time move of the terminal renderer from DOM to WebGL.");
            mustSave = true;
        }
        if (stateCache_.migrateStrictHostKeyCheckToAsking())
        {
            Log::info("Applied the one-time move of the default SSH options to asking about unknown host keys.");
            mustSave = true;
        }
        if (stateCache_.gatherSessionLayouts())
        {
            Log::info("Gathered the layouts of the servers into the layouts of their type.");
            mustSave = true;
        }

        bool hasMissingDefaults = false;
        auto termiosDefault = stateCache_.termios.find("default");
        if (termiosDefault == stateCache_.termios.end())
        {
            Log::warn("Config file misses termios, adding defaults.");
            stateCache_.termios["default"] = Termios::saneDefaults();
            addWarning(LoadWarningKind::AddedDefaultTermios);
            mustSave = true;
            hasMissingDefaults = true;
        }

        auto terminalOptionsDefault = stateCache_.terminalOptions.find("default");
        if (terminalOptionsDefault == stateCache_.terminalOptions.end())
        {
            Log::warn("Config file misses terminal options, adding defaults.");
            stateCache_.terminalOptions["default"] = TerminalOptions{
#ifdef _WIN32
                .fontFamily = "consolas, monospace",
#elif defined(__APPLE__)
                .fontFamily = "Menlo, SF Mono, Monaco, monospace",
#else
                .fontFamily = "Inconsolata, Hack, JetBrains Mono, Terminus, Fixed, monospace",
#endif
                .fontSize = 12,
                .lineHeight = 1,
                .cursorBlink = false,
                .renderer = "webgl",
                .letterSpacing = 0,
                .theme = TerminalTheme{
                    .background = "#202020",
                    .white = "#efefef",
                },
            };
            addWarning(LoadWarningKind::AddedDefaultTerminalOptions);
            mustSave = true;
            hasMissingDefaults = true;
        }

        auto terminalOptionsNebula = stateCache_.terminalOptions.find("nebula");
        if (terminalOptionsNebula == stateCache_.terminalOptions.end())
        {
            Log::warn("Config file misses 'nebula' terminal options, adding defaults.");
            stateCache_.terminalOptions["nebula"] = TerminalOptions{
#ifdef _WIN32
                .fontFamily = "consolas, monospace",
#elif defined(__APPLE__)
                .fontFamily = "Menlo, SF Mono, Monaco, monospace",
#else
                .fontFamily = "Inconsolata, Hack, JetBrains Mono, Terminus, Fixed, monospace",
#endif
                .fontSize = 14,
                .lineHeight = 1.0,
                .cursorBlink = false,
                .renderer = "webgl",
                .letterSpacing = 0,
                .theme = TerminalTheme{
                    .background = "#0e0e14",
                    .black = "#0a0a14",
                    .blue = "#7aa2f7",
                    .brightBlack = "#3a3a4a",
                    .brightBlue = "#9bbefb",
                    .brightCyan = "#88e0e8",
                    .brightGreen = "#a7f3c5",
                    .brightMagenta = "#c4a8ff",
                    .brightRed = "#ff8585",
                    .brightWhite = "#ecebf2",
                    .brightYellow = "#f4d999",
                    .cursor = "#5fc8d4",
                    .cursorAccent = "#0e0e14",
                    .cyan = "#5fc8d4",
                    .foreground = "#ecebf2",
                    .green = "#7ee8a2",
                    .magenta = "#a78bfa",
                    .red = "#e25c5c",
                    .selectionBackground = "rgba(140, 110, 220, 0.35)",
                    .selectionForeground = "#ecebf2",
                    .selectionInactiveBackground = "rgba(140, 110, 220, 0.18)",
                    .white = "#c5c2d4",
                    .yellow = "#e5c87a",
                },
            };
            addWarning(LoadWarningKind::AddedNebulaTerminalOptions);
            mustSave = true;
            hasMissingDefaults = true;
        }

        auto sshDefault = stateCache_.sshOptions.find("default");
        if (sshDefault == stateCache_.sshOptions.end())
        {
            Log::warn("Config file misses ssh options, adding defaults.");
            stateCache_.sshOptions["default"] = SshOptions{
#ifndef _WIN32
                .tryAgentForAuthentication = true,
                .usePublicKeyAutoAuth = true,
#endif
                .usePasswordAuth = true,
                .logVerbosity = SshLogVerbosity::Off,
                .keyExchangeAlgorithms =
                    "curve25519-sha256,curve25519-sha256@libssh.org,ecdh-sha2-nistp256,"
                    "ecdh-sha2-nistp384,ecdh-sha2-nistp521,diffie-hellman-group1-sha1,diffie-hellman-group14-sha1",
                .strictHostKeyCheck = false,
                .noDelay = true,
#ifdef __WIN32
                .bypassConfig = true,
#endif
                .connectTimeoutSeconds = 5,
                .localeEnv = "en_US.UTF-8",
            };
            addWarning(LoadWarningKind::AddedDefaultSshOptions);
            mustSave = true;
            hasMissingDefaults = true;
        }

        auto sftpDefault = stateCache_.sftpOptions.find("default");
        if (sftpDefault == stateCache_.sftpOptions.end())
        {
            Log::warn("Config file misses sftp options, adding defaults.");
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc99-designator"
            stateCache_.sftpOptions["default"] = SftpOptions{
                .downloadOptions =
                    DownloadOptions{
                        CommonTransferOptions{
                            .tempFileSuffix = ".filepart",
                            .mayOverwrite = false,
                            .tryContinue = defaultTryContinue,
                            .inheritPermissions = defaultInheritPermissions,
#ifdef _WIN32
                            .symlinkHandling = SymlinkHandling::FollowSymlink,
#else
                            .symlinkHandling = SymlinkHandling::AsSymlink,
#endif
                            .failFast = false
                        },
                        .reserveSpace = false,
                        .doCleanup = true,
                    },
                .uploadOptions =
                    UploadOptions{
                        CommonTransferOptions{
                            .tempFileSuffix = ".filepart",
                            .mayOverwrite = false,
                            .tryContinue = defaultTryContinue,
                            .inheritPermissions = defaultInheritPermissions,
#ifdef _WIN32
                            .symlinkHandling = SymlinkHandling::FollowSymlink,
#else
                            .symlinkHandling = SymlinkHandling::AsSymlink,
#endif
                            .failFast = false
                        },
                    },
                .concurrency = defaultSftpConcurrency,
                .bulkConcurrency = defaultBulkConcurrency,
                .operationTimeout = 5s,
                .readUserDirectories = true,
            };
#pragma clang diagnostic pop
            addWarning(LoadWarningKind::AddedDefaultSftpOptions);
            mustSave = true;
            hasMissingDefaults = true;
        }

        if (!stateCache_.proxyOptions.contains("default"))
        {
            // Added without a warning: every config of a version before proxies misses it.
            Log::info("Config file misses proxy options, adding defaults.");
            stateCache_.proxyOptions["default"] = ProxyOptions{.mode = ProxyMode::Environment};
            mustSave = true;
        }

        if (!stateCache_.ftpOptions.contains("default"))
        {
            // Added without a warning: every config of a version before FTP misses it.
            Log::info("Config file misses ftp options, adding defaults.");
            stateCache_.ftpOptions["default"] = FtpOptions{
                .connectTimeoutSeconds = 15,
                .commandTimeoutSeconds = 15,
                .dataInactivityTimeoutSeconds = 30,
                .transferReplyTimeoutSeconds = 15,
                .maxConnections = 4,
                .extendedPassive = FtpExtendedPassive::Automatic,
                .trustPassiveAddress = false,
                .keepIdleAlive = false,
                .idleNoopIntervalSeconds = 60,
                .keepaliveIdleSeconds = 5,
                .keepaliveIntervalSeconds = 2,
                .keepaliveCount = 3,
                .minimumTlsVersion = FtpTlsVersion::Tls12,
            };
            mustSave = true;
        }

        auto queueOptionsDefault = stateCache_.queueOptions.find("default");
        if (queueOptionsDefault == stateCache_.queueOptions.end())
        {
            Log::warn("Config file misses queue options, adding defaults.");
            stateCache_.queueOptions["default"] = QueueOptions{
                .startInPausedState = true,
            };
            addWarning(LoadWarningKind::AddedDefaultQueueOptions);
            mustSave = true;
            hasMissingDefaults = true;
        }

        auto historyOptionsDefault = stateCache_.historyOptions.find("default");
        if (historyOptionsDefault == stateCache_.historyOptions.end())
        {
            Log::warn("Config file misses history options, adding defaults.");
            stateCache_.historyOptions["default"] = HistoryOptions{
                .captureMode = HistoryCaptureMode::smart,
            };
            addWarning(LoadWarningKind::AddedDefaultHistoryOptions);
            mustSave = true;
            hasMissingDefaults = true;

            // Sessions written before the command history existed carry no reference, so the global
            // history settings would not reach them. Point them at the default profile, only now that
            // it is created: later a missing reference is the user's choice.
            for (auto& [sessionName, session] : stateCache_.sessions)
            {
                if (session.historyOptions.hasReference())
                    continue;
                Log::warn("Session '{}' misses a history options reference, pointing it at the default.", sessionName);
                session.historyOptions.ref("default");
            }
        }

        //         if (stateCache_.sessions.empty())
        //         {
        //             Log::warn("Config file misses terminal engines, adding defaults.");
        // #ifdef _WIN32
        //             stateCache_.sessions["msys2_default"] = SessionOptions{
        //                 .type = TerminalEngineType::shell,
        //                 .engine = defaultMsys2SessionOption(),
        //                 .terminalOptions = Reference{"default"},
        //                 .termios = Reference{"default"},
        //             };
        //             extendWarning("Added default msys2 terminal engine.");
        // #elif __APPLE__
        // // nothing
        // #else
        //             stateCache_.sessions["bash_default"] = SessionOptions{
        //                 .type = TerminalEngineType::shell,
        //                 .engine = defaultBashSessionOption(),
        //                 .terminalOptions = Reference{"default"},
        //                 .termios = Reference{"default"},
        //                 .queueOptions = Reference{"default"},

        //             };
        //             extendWarning("Added default bash terminal engine.");
        // #endif
        //             mustSave = true;
        //             hasMissingDefaults = true;
        //         }

        if (hasMissingDefaults)
        {
            addWarning(LoadWarningKind::WroteMissingDefaults);
        }
        if (mustSave)
        {
            Log::warn("Config file misses some defaults or has misunderstood parameters, writing them back to disk.");
            save();
        }
        return warnings;
    }

    void StateHolder::clearWarnings(std::function<void()> const& onComplete)
    {
        cachedWarnings_.clear();
        onComplete();
    }

    void StateHolder::save(std::function<void(std::optional<std::string> const& error)> const& onSaveComplete)
    {
        setupPersistence();
        const auto path = Nui::resolvePath(Constants::persistencePath);

        try
        {
            stateCache_.writeLegacyUsers();
            std::ofstream writer{path, std::ios_base::binary};
            writer << nlohmann::json(stateCache_).dump(4);
            if (onSaved_)
                onSaved_(stateCache_);
            onSaveComplete(std::nullopt);
        }
        catch (std::exception const& e)
        {
            Log::error("Failed to save config file: {}", Utility::errorMessage(e));
            throw;
        }
    }

    void StateHolder::onSaved(std::function<void(State const&)> listener)
    {
        onSaved_ = std::move(listener);
    }

    void StateHolder::registerRpc(Nui::RpcHub& hub)
    {
        hub.registerFunction(
            "StateHolder::load",
            [&hub, this](std::string responseId)
            {
                Log::debug("Received state load request from frontend state holder.");

                load(
                    [responseId, &hub](
                        std::optional<std::string> const& error, StateHolder& holder, LoadWarnings const& warnings
                    )
                    {
                        auto json = nlohmann::json::object();
                        json["warnings"] = warnings;
                        if (error)
                        {
                            json["error"] = *error;
                            hub.callRemote(responseId, json);
                            return;
                        }
                        json["state"] = nlohmann::json(holder.stateCache()).dump();
                        Log::debug("State loaded from disk.");
                        hub.callRemote(responseId, json);
                    }
                );
            }
        );

        hub.registerFunction(
            "StateHolder::save",
            [&hub, this](std::string responseId, std::string const& state)
            {
                Log::debug("Received state save request from frontend state holder.");

                try
                {
                    stateCache_ = nlohmann::json::parse(state).get<State>();
                    save(
                        [&hub, responseId](std::optional<std::string> const& error)
                        {
                            if (error)
                            {
                                hub.callRemote(
                                    responseId,
                                    nlohmann::json{
                                        {"error", *error},
                                    }
                                );
                                return;
                            }
                            Log::debug("State saved to disk.");
                            hub.callRemote(responseId, nlohmann::json{{"success", true}});
                        }
                    );
                }
                catch (std::exception const& e)
                {
                    hub.callRemote(
                        responseId,
                        nlohmann::json{
                            {"error",
                                Utility::localizedMessage("backend.persistence.saveFailed", Utility::errorMessage(e))},
                        }
                    );
                }
            }
        );

        hub.registerFunction(
            "StateHolder::clearWarnings",
            [&hub, this](std::string responseId)
            {
                cachedWarnings_.clear();
                hub.callRemote(responseId, nlohmann::json{{"success", true}});
            }
        );

        hub.registerFunction(
            "StateHolder::loadLanguageFiles",
            [this, &hub](std::string responseId)
            {
                Log::debug("Received language file load request from frontend state holder.");

                loadLanguageFiles(
                    [responseId, &hub](std::optional<nlohmann::json> const& jsonOpt)
                    {
                        if (jsonOpt)
                        {
                            auto response = nlohmann::json::object();
                            response["jsonString"] = jsonOpt->dump();
                            hub.callRemote(responseId, response);
                        }
                        else
                        {
                            hub.callRemote(
                                responseId,
                                nlohmann::json{
                                    {"error", "Failed to load language file."},
                                }
                            );
                        }
                    }
                );
            }
        );
    }

    void StateHolder::loadLanguageFile(
        std::filesystem::path const& filePath,
        std::function<void(std::optional<nlohmann::json> const&)> const& onLoadComplete
    )
    {
        // Convert to json:
        nlohmann::json json;

        try
        {
            std::ifstream file{filePath, std::ios::binary};
            if (!file)
            {
                Log::error("Cannot open the language file '{}'.", Paths::nativeToUtf8(filePath));
                onLoadComplete(std::nullopt);
                return;
            }
            YAML::Node config = YAML::Load(file);
            auto translateNode = [&](this const auto& translateNode, YAML::Node const& node) -> nlohmann::json
            {
                if (node.IsScalar())
                {
                    return node.as<std::string>();
                }
                else if (node.IsMap())
                {
                    nlohmann::json obj = nlohmann::json::object();
                    for (auto const& item : node)
                    {
                        obj[item.first.as<std::string>()] = translateNode(item.second);
                    }
                    return obj;
                }
                return nullptr;
            };
            json = translateNode(config);
        }
        catch (std::exception const& e)
        {
            Log::error("Failed to parse language file: {}", Utility::errorMessage(e));
            onLoadComplete(std::nullopt);
            return;
        }
        onLoadComplete(std::move(json));
    }

    void StateHolder::loadLanguageFiles(std::function<void(std::optional<nlohmann::json> const&)> const& onLoadComplete)
    {
        const auto files = findFilesInSearchPaths(resourceRoot(programDirectory_), "assets/languages/*.yaml");
        if (files.empty())
        {
            Log::error("No language files found in any search path.");
            onLoadComplete(std::nullopt);
            return;
        }

        nlohmann::json assembled = nlohmann::json::object();
        for (const auto& file : files)
        {
            std::optional<nlohmann::json> content;
            loadLanguageFile(
                file,
                [&content](const auto maybeJson)
                {
                    content = maybeJson;
                }
            );
            if (!content)
            {
                Log::error("Failed to load language file: {}", Paths::nativeToUtf8(file));
                onLoadComplete(std::nullopt);
                return;
            }
            assembled[Paths::nativeToUtf8(file.stem())] = *content;
        }
        onLoadComplete(std::move(assembled));
    }
}