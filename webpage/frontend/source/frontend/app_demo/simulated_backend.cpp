#include <frontend/app_demo/demo_data.hpp>
#include <frontend/app_demo/simulated_backend.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        constexpr std::chrono::milliseconds connectDuration{450};
        constexpr double localCopyRate = 220.0e6;
        constexpr double localDeleteRate = 1.0e6;
        constexpr char const* onlyDemoServer = "The server of this page is simulated, only demo-server can be reached.";

        nlohmann::json places()
        {
            auto list = nlohmann::json::array({{{"kind", "home"}, {"name", "Home"}, {"path", localHome}}});
            constexpr std::array folders{
                std::pair{"desktop", "Desktop"},
                std::pair{"downloads", "Downloads"},
                std::pair{"documents", "Documents"},
                std::pair{"pictures", "Pictures"},
                std::pair{"videos", "Videos"},
                std::pair{"music", "Music"},
            };
            for (auto const& [kind, name] : folders)
                list.push_back({{"kind", kind}, {"name", name}, {"path", joinPath(localHome, name)}});
            return list;
        }

        /** @brief What a call is answered that is not simulated: nothing happened, and it says so. */
        nlohmann::json notSimulated(std::string const& name)
        {
            return failed(fmt::format("{} is not part of the simulation on this page", name));
        }
    }

    SimulatedBackend::SimulatedBackend(Environment environment)
        : environment_{std::move(environment)}
        , world_{
              .local = localFiles(environment_.clock()),
              .remote = remoteFiles(environment_.clock()),
              .clock = environment_.clock,
              .emit = environment_.emit,
              .later =
                  [this](std::chrono::milliseconds delay, std::function<void()> run)
              {
                  timers_.push_back({.left = delay, .run = std::move(run)});
              },
              .reached = environment_.reached,
              .localFileChanged =
                  [this](std::string const& path)
              {
                  for (auto const& [sessionId, session] : sessions_)
                      session->localFileChanged(path);
              },
          }
        , commands_{environment_.clock}
        , documents_{
              world_,
              [this](std::string const& sessionId)
              {
                  return findSession(sessionId);
              },
          }
        , localQueue_{
              [this](std::string const& event, nlohmann::json const& payload)
              {
                  world_.emit("LocalOperationQueue::" + event, payload);
              },
              environment_.clock,
          }
        , state_{persistentState(environment_.isDark, environment_.explorerShare).dump()}
    {}

    void SimulatedBackend::call(std::string const& name, nlohmann::json arguments)
    {
        Reply reply = [](nlohmann::json const&) {};
        const auto isAnswered = !arguments.empty() && arguments.front().is_string() &&
            arguments.front().get<std::string>().starts_with("temp_") &&
            arguments.front().get<std::string>().ends_with(name);
        if (isAnswered)
        {
            reply = [this, responseName = arguments.front().get<std::string>()](nlohmann::json const& answer)
            {
                world_.emit(responseName, answer);
            };
            arguments.erase(0u);
        }
        try
        {
            dispatch(name, arguments, reply);
        }
        catch (nlohmann::json::exception const& exception)
        {
            // The app sent something else than expected, it still gets its answer.
            environment_.unknownCall(fmt::format("{}: {}", name, exception.what()));
            reply(notSimulated(name));
        }
    }

    void SimulatedBackend::advance(std::chrono::milliseconds passed)
    {
        std::vector<std::function<void()>> due{};
        for (auto timer = timers_.begin(); timer != timers_.end();)
        {
            timer->left -= passed;
            if (timer->left.count() > 0)
            {
                ++timer;
                continue;
            }
            due.push_back(timer->run);
            if (timer->interval.count() == 0)
            {
                timer = timers_.erase(timer);
                continue;
            }
            timer->left = timer->interval;
            ++timer;
        }
        for (auto const& run : due)
            run();
        localQueue_.advance(passed);
        for (auto const& [sessionId, session] : sessions_)
            session->advance(passed);
    }

    bool SimulatedBackend::isTerminalBusy() const
    {
        return std::ranges::any_of(
            sessions_,
            [](auto const& session)
            {
                return session.second->isTerminalBusy();
            }
        );
    }

    void SimulatedBackend::dispatch(std::string const& name, nlohmann::json const& arguments, Reply const& reply)
    {
        constexpr std::string_view commandPrefix{"CommandStore::"};
        constexpr std::string_view documentPrefix{"DocumentStore::"};
        if (name.starts_with(commandPrefix))
        {
            const auto answer = commands_.call(
                name.substr(commandPrefix.size()), arguments.empty() ? nlohmann::json::object() : arguments.front()
            );
            if (answer)
                return reply(*answer);
        }
        if (name.starts_with(documentPrefix) &&
            documents_.call(
                name.substr(documentPrefix.size()),
                arguments.empty() ? nlohmann::json::object() : arguments.front(),
                reply
            ))
            return;
        if (callSession(name, arguments, reply) || callApplication(name, arguments, reply) ||
            callTimers(name, arguments, reply) || callLocalFiles(name, arguments, reply) ||
            callLocalQueue(name, arguments, reply) || callSessionManager(name, arguments, reply))
            return;
        environment_.unknownCall(name);
        reply(notSimulated(name));
    }

    SimulatedSession* SimulatedBackend::findSession(std::string const& sessionId)
    {
        const auto position = sessions_.find(sessionId);
        return position == sessions_.end() ? nullptr : position->second.get();
    }

    bool SimulatedBackend::callSession(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        constexpr std::string_view separator{"::"};
        const auto scopeEnd = name.find(separator);
        if (scopeEnd == std::string_view::npos)
            return false;
        const auto scope = name.substr(0u, scopeEnd);
        if (scope != "Session" && scope != "OperationQueue" && scope != "FileTracker")
            return false;
        const auto rest = name.substr(scopeEnd + separator.size());
        const auto idEnd = rest.find(separator);
        if (idEnd == std::string_view::npos)
            return false;
        auto* const session = findSession(std::string{rest.substr(0u, idEnd)});
        if (session != nullptr)
            return session->call(scope, rest.substr(idEnd + separator.size()), arguments, reply);
        reply({{"error", "The session has ended"}});
        return true;
    }

    bool SimulatedBackend::callApplication(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "log")
            return true;
        if (name == "loggerReady")
        {
            constexpr int informationLevel = 2;
            world_.emit("setLogLevel", informationLevel);
        }
        else if (name == "Main::getVersion")
            reply({
                {"version", environment_.version},
                {"gitBranch", "main"},
                {"gitTag", ""},
                {"browserEngine", "chromium"},
                {"localPlatform", "posix"},
            });
        else if (name == "Main::getDevToolsEnabled")
            reply({{"enabled", false}});
        else if (name == "Main::getInitialPersistenceLoadWarning")
            reply({{"isRoot", false}, {"warnings", nlohmann::json::array()}});
        else if (name == "StateHolder::load")
            reply({{"state", state_}, {"warnings", nlohmann::json::array()}});
        else if (name == "StateHolder::save")
        {
            state_ = arguments.at(0).get<std::string>();
            reply(succeeded());
        }
        else if (name == "StateHolder::loadLanguageFiles")
            reply({{"jsonString", environment_.languages}});
        else if (name.starts_with("observed_"))
        {
            // The settings ask for the list of themes this way, it is shared state the app listens to.
            world_.emit("observed_17_app_wide_events.hpp", nlohmann::json::array({"Plain", "Blue", "Nebula"}));
        }
        else if (
            name == "StateHolder::clearWarnings" || name == "FileTracker::stopAll" || name == "setLogLevel" ||
            name == "AppClose::attach" || name == "AppClose::asking" || name == "NativeFileDrop::claim" ||
            name == "CertificateTrust::forget" || name == "Nui::setWindowTitle"
        )
            reply(succeeded());
        else if (
            name == "AppClose::close" || name == "Nui::openDevTools" || name == "Nui::terminate" ||
            name.starts_with("Nui::show")
        )
            // The window belongs to the page, it is not closed, and the browser has no native dialogs to offer.
            reply(nullptr);
        else if (name == "Proxy::environment")
            reply(nlohmann::json::object());
        else if (name == "CertificateTrust::trustedKey")
            reply({{"lasting", false}, {"publicKeySha256", ""}});
        else if (name == "DocumentBackups::list")
            reply({{"success", true}, {"backups", nlohmann::json::array()}});
        else if (name == "FileTracking::countOrphaned")
            reply({{"success", true}, {"count", 0}});
        else if (name.ends_with("Prompter::promptDone"))
        {
            const auto prompt = prompts_.extract(arguments.at(0).get<int>());
            if (!prompt.empty())
                prompt.mapped().onAnswer(arguments.at(1) != "refuse");
        }
        else
            return false;
        return true;
    }

    int SimulatedBackend::addTimer(std::chrono::milliseconds delay, std::chrono::milliseconds interval)
    {
        const auto id = nextTimer_++;
        timers_.push_back({
            .left = delay,
            .interval = interval,
            .id = id,
            .run = [this, id]()
            {
                world_.emit(fmt::format("Nui::timerCall_{}", id), nullptr);
            },
        });
        return id;
    }

    bool SimulatedBackend::callTimers(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "Nui::setInterval" || name == "Nui::setTimeout")
        {
            const auto delay = std::chrono::milliseconds{std::max(1, arguments.at(0).get<int>())};
            reply(addTimer(delay, name == "Nui::setInterval" ? delay : std::chrono::milliseconds{0}));
        }
        else if (name == "Nui::removeTimer")
            std::erase_if(
                timers_,
                [&arguments](Timer const& timer)
                {
                    return timer.id == arguments.at(0).get<int>();
                }
            );
        else if (name == "Nui::throttle")
            reply(nextThrottle_++);
        else if (name == "Nui::mayCallThrottled")
            reply(true);
        else
            return name == "Nui::removeThrottle";
        return true;
    }

    nlohmann::json SimulatedBackend::properties(std::string const& path) const
    {
        auto const* const node = world_.local.find(path);
        if (node == nullptr)
            return failed(fmt::format("'{}' does not exist", path));
        return {
            {"success", true},
            {"entry", world_.local.entryOf(*node, false)},
            {"path", normalPath(path)},
            {"resolvedPath", normalPath(path)},
        };
    }

    bool SimulatedBackend::callLocalFiles(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "NuiFileExplorer::DefaultPlaces::list")
        {
            reply({{"success", true}, {"places", places()}});
            return true;
        }
        if (name == "RpcSystem::getUsername")
        {
            reply({{"success", true}, {"username", localUser}});
            return true;
        }
        if (name == "RpcSystem::getHostname")
        {
            reply({{"success", true}, {"hostname", localHost}});
            return true;
        }
        constexpr std::string_view prefix{"RpcFilesystem::"};
        if (!name.starts_with(prefix))
            return false;
        const auto call = name.substr(prefix.size());
        // Some calls name their path in an object, some send it alone.
        const auto parameter = arguments.empty() ? nlohmann::json{} : arguments.front();
        const auto path = [&parameter]() -> std::string
        {
            if (parameter.is_object())
                return parameter.value("path", "");
            return parameter.is_string() ? parameter.get<std::string>() : std::string{};
        }();
        auto& tree = world_.local;
        const auto now = world_.clock();
        if (call == "getHome")
            reply({{"success", true}, {"path", localHome}});
        else if (call == "openerCapabilities")
            reply({
                {"success", true},
                {"capabilities",
                    {
                        {"canOpenFile", false},
                        {"canOpenInFileManager", false},
                        {"reason", "This page cannot start a local application"},
                    }},
            });
        else if (call == "listFiles")
        {
            auto const* const node = tree.find(path);
            if (node == nullptr || !node->isDirectory)
            {
                reply({{"success", false}, {"error", fmt::format("'{}' does not exist", path)}, {"isGone", true}});
                return true;
            }
            auto files = nlohmann::json::array();
            for (auto const& child : node->children)
                files.push_back(tree.entryOf(child, false));
            reply({{"success", true}, {"files", std::move(files)}});
        }
        else if (call == "properties")
            reply(properties(path));
        else if (call == "exists")
            reply({{"success", true}, {"exists", tree.exists(path)}});
        else if (call == "existsBatch")
        {
            std::vector<bool> exists{};
            for (auto const& each : arguments.at(0))
                exists.push_back(tree.exists(each.get<std::string>()));
            reply({{"success", true}, {"exists", exists}});
        }
        else if (call == "createDirectory" || call == "createFile")
        {
            if (tree.exists(path))
            {
                reply(failed(fmt::format("'{}' already exists", path)));
                return true;
            }
            if (call == "createFile")
                tree.write(path, {}, now);
            else
                tree.makeDirectories(path, now);
            reply(succeeded());
        }
        else if (call == "rename")
        {
            const auto source = parameter.is_object() ? parameter.value("oldPath", "") : path;
            const auto target =
                parameter.is_object() ? parameter.value("newPath", "") : arguments.at(1).get<std::string>();
            reply(
                tree.rename(source, target, now) ? succeeded() : failed(fmt::format("'{}' cannot be renamed", source))
            );
        }
        else
            return false;
        return true;
    }

    bool SimulatedBackend::callLocalQueue(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        constexpr std::string_view prefix{"LocalOperationQueue::"};
        if (!name.starts_with(prefix))
            return false;
        const auto call = name.substr(prefix.size());
        if (call == "addCopy")
            addLocalCopy(arguments);
        else if (call == "addDelete")
            addLocalDelete(arguments);
        reply(succeeded());
        if (call == "cancel")
            localQueue_.cancel(arguments.at(1).get<std::string>());
        else if (call == "cancelAll")
            localQueue_.cancelAll();
        else if (call == "pause")
            localQueue_.pause(arguments.at(1) == true);
        return true;
    }

    void SimulatedBackend::addLocalCopy(nlohmann::json const& arguments)
    {
        auto const& request = arguments.at(2);
        const auto isMove = request.at("move") == true;
        std::vector<TransferQueue::Entry> entries{};
        std::vector<std::string> sources{};
        std::string destinationFolder{};
        for (auto const& entry : request.at("entries"))
        {
            const auto source = entry.at("source").get<std::string>();
            auto destination = entry.at("destination").get<std::string>();
            if (!isMove && source == destination)
                destination = freeCopyPath(world_.local, source);
            std::ranges::move(
                copyEntries(world_.local, source, world_.local, destination, world_.clock), std::back_inserter(entries)
            );
            sources.push_back(source);
            destinationFolder = parentPath(destination);
        }
        localQueue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(arguments.at(1).get<std::string>()),
                    .type = isMove ? SharedData::OperationType::LocalMove : SharedData::OperationType::LocalCopy,
                    .insertRefresh = true,
                    .localPath = localPathOf(sources.empty() ? "/" : parentPath(sources.front())),
                    .scanPhase = true,
                    .localDestination = localPathOf(destinationFolder),
                },
            .entries = std::move(entries),
            .progressKind = TransferQueue::ProgressKind::Bulk,
            .progressEvent = "onCopyProgress",
            .scanEvent = "onScanProgress",
            .bytesPerSecond = localCopyRate,
            .onEnd = [this, isMove, sources](bool hasArrived)
            {
                for (auto const& source : sources)
                {
                    if (hasArrived && isMove)
                        world_.local.remove(source);
                }
            },
        });
    }

    void SimulatedBackend::addLocalDelete(nlohmann::json const& arguments)
    {
        std::vector<TransferQueue::Entry> entries{};
        for (auto const& item : arguments.at(2).at("items"))
        {
            const auto path = item.at("path").get<std::string>();
            entries.push_back({
                .shownPath = path,
                .apply = [this, path]()
                {
                    world_.local.remove(path);
                },
            });
        }
        const auto first = entries.empty() ? std::string{"/"} : entries.front().shownPath;
        localQueue_.add({
            .added =
                {
                    .operationId = Ids::makeOperationId(arguments.at(1).get<std::string>()),
                    .type = SharedData::OperationType::LocalDelete,
                    .insertRefresh = true,
                    .localPath = localPathOf(entries.size() == 1u ? first : parentPath(first)),
                    .scanPhase = true,
                },
            .entries = std::move(entries),
            .progressKind = TransferQueue::ProgressKind::Items,
            .progressEvent = "onDeleteProgress",
            .scanEvent = "onScanProgress",
            .bytesPerSecond = localDeleteRate,
        });
    }

    bool
    SimulatedBackend::callSessionManager(std::string_view name, nlohmann::json const& arguments, Reply const& reply)
    {
        if (name == "SessionManager::connect")
        {
            connect(arguments.at(0), reply);
            return true;
        }
        if (name == "SessionManager::disconnect")
        {
            auto ended = sessions_.extract(arguments.at(0).at("sessionId").get<std::string>());
            if (!ended.empty())
                endedSessions_.push_back(std::move(ended.mapped()));
            reply(succeeded());
            return true;
        }
        if (name == "SessionManager::operationsAtClose")
        {
            reply({{"success", true}, {"operations", nlohmann::json::array()}});
            return true;
        }
        const auto isHarmless = name.starts_with("Workspace::") || name == "SessionManager::resumeInterrupted" ||
            name == "SessionManager::abortOperationsAtClose";
        if (isHarmless)
            reply(succeeded());
        return isHarmless;
    }

    void SimulatedBackend::connect(nlohmann::json const& parameters, Reply const& reply)
    {
        auto const& options = parameters.at("engineOptions");
        const auto host = options.value("host", "");
        const auto port = options.value("port", 0);
        const auto refuse = [reply](bool)
        {
            reply({{"error", onlyDemoServer}});
        };
        if (options.contains("tlsMode"))
            return ask(
                "CertificateTrustPrompter",
                {
                    {"host", host},
                    {"port", port},
                    {"subject", "CN=" + host},
                    {"issuer", "CN=" + host},
                    {"notBefore", "2026-03-02 09:14:05 UTC"},
                    {"notAfter", "2028-03-01 09:14:05 UTC"},
                    {"subjectAlternativeNames", {"DNS:" + host}},
                    {"publicKeySha256",
                        "3F:1C:A8:52:0E:97:6B:D4:11:CE:7A:25:B0:5F:E3:88:49:D6:02:9D:7C:E1:34:AB:60:F7:18:C5:9A:2E:73:"
                        "BD"},
                    {"certificateSha256",
                        "B2:60:4D:F9:13:8A:C7:5E:20:91:EB:36:74:0C:DF:A5:68:F1:2B:84:07:5A:CE:93:1D:E8:46:BF:30:79:A2:"
                        "5C"},
                    {"verifyFailures",
                        nlohmann::json::array({{{"kind", "selfSigned"}, {"reason", "self-signed certificate"}}})},
                    {"pinnedKeyDiffers", false},
                },
                refuse
            );
        if (host != remoteHost)
            return ask(
                "HostKeyPrompter",
                {
                    {"problem", "unknown"},
                    {"jumpHost", false},
                    {"host", host},
                    {"port", port},
                    {"keyType", "ssh-ed25519"},
                    {"fingerprint", "SHA256:q7Lw0uXvB3nRj5cYdT9mKe2HsPzA8GfVtQ1oNiWx4Ck"},
                    {"knownHostsFile", std::string{localHome} + "/.ssh/known_hosts"},
                    {"trustedKey", ""},
                    {"removalCommand", ""},
                },
                refuse
            );
        world_.later(
            connectDuration,
            [this, reply]()
            {
                const auto sessionId = world_.newId();
                sessions_[sessionId] = std::make_unique<SimulatedSession>(world_, sessionId);
                reply({{"id", sessionId}});
                world_.reached(Milestone::Connected);
            }
        );
    }

    void SimulatedBackend::ask(char const* prompter, nlohmann::json question, std::function<void(bool)> onAnswer)
    {
        const auto promptId = nextPrompt_++;
        question["promptId"] = promptId;
        prompts_[promptId] = {.onAnswer = std::move(onAnswer)};
        world_.later(
            connectDuration,
            [this, name = fmt::format("{}::prompt", prompter), question = std::move(question)]()
            {
                world_.emit(name, question);
            }
        );
    }
}
