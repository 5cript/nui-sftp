#include <backend/process/process_store.hpp>
#include <utility/error_message.hpp>
#include <utility/output_credit.hpp>
#include <backend/rpc_helper.hpp>

#include <backend/process/boost_process.hpp>
#include <csignal>
#include <nlohmann/json.hpp>
#include <roar/utility/base64.hpp>
#include <boost/uuid/uuid_io.hpp>
#include <log/log.hpp>

#include <fmt/format.h>

#include <cstdint>
#include <optional>

#ifdef _WIN32
#    include <backend/pty/windows/conpty.hpp>
#else
#    include <backend/pty/posix/pty.hpp>
#    include <backend/process/fork_pool.hpp>
#endif

using namespace std::chrono_literals;
namespace bp2 = boost::process::v2;

namespace
{
    struct ProcessInfo
    {
        bool isPty{false};
    };

    enum class ProcessAttachedState
    {
        PseudoConsole = 0,
        ProcessInfo = 1
    };
}

ProcessStore::ProcessStore(
    boost::asio::any_io_executor executor,
    Nui::Window& wnd,
    Nui::RpcHub& hub,
    ForkPool* forkPool
)
    : executor_{std::move(executor)}
    , wnd_{&wnd}
    , hub_{&hub}
    , processes_{}
    , uuidGenerator_{}
#ifndef _WIN32
    , forkPool_{forkPool}
#endif
{
#ifdef _WIN32
    (void)forkPool;
#else
    if (forkPool_)
        forkPool_->setMessageHandler(
            [this](nlohmann::json const& msg)
            {
                handleWorkerMessage(msg);
            }
        );
#endif
}
ProcessStore::~ProcessStore()
{
#ifdef _WIN32
    // Console programs take the close of their console as the exit request, without it each sits out its exit timeout.
    for (auto const& [id, process] : processes_)
    {
        if (process->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
            process->getState<ConPTY::PseudoConsole>(ProcessAttachedState::PseudoConsole).close();
    }
#endif
}

std::string ProcessStore::emplace(
    std::string const& command,
    std::vector<std::string> const& arguments,
    Environment const& environment,
#ifdef _WIN32
    Persistence::Termios const&,
#else
    Persistence::Termios const& termios,
#endif
    bool isPty,
    std::chrono::seconds defaultExitWaitTimeout
)
{
    const auto processId = boost::uuids::to_string(uuidGenerator_());
    processes_[processId] = std::make_shared<Process>(
        executor_,
        [this, processId]()
        {
            wnd_->runInJavascriptThread(
                [this, processId]()
                {
                    notifyChildExit(*hub_, processId);
                }
            );
        }
    );
    processes_[processId]->attachState(ProcessAttachedState::ProcessInfo, ProcessInfo{isPty});

    if (isPty)
    {
#ifdef _WIN32
        using namespace ConPTY;
        auto pty = createPseudoConsole();
        processes_[processId]->attachState(0, std::move(pty));

        bp2::windows::default_launcher launcher;
        auto& pty2 = processes_[processId]->getState<ConPTY::PseudoConsole>(ProcessAttachedState::PseudoConsole);
        pty2.prepareProcessLauncher(launcher);
        processes_[processId]->spawn(
            command,
            arguments,
            environment,
            defaultExitWaitTimeout,
            [launcher = std::make_shared<bp2::windows::default_launcher>(std::move(launcher))](
                auto executor, auto const& executable, auto const& arguments, auto const& env
            ) mutable
            {
                return std::make_unique<bp2::process>(
                    (*launcher)(executor, executable, arguments, bp2::process_environment{env})
                );
            }
        );
        pty2.closeOtherPipeEnd();
#else
        using namespace PTY;
        auto pty = createPseudoTerminal(executor_, termios);
        if (!pty)
        {
            processes_.erase(processId);
            Log::error("Failed to create PTY");
        }
        Log::info("Created PTY");
        processes_[processId]->attachState(0, std::move(pty).value());

        auto& pty2 = processes_[processId]->getState<PTY::PseudoTerminal>(ProcessAttachedState::PseudoConsole);
        processes_[processId]->spawn(
            command,
            arguments,
            environment,
            defaultExitWaitTimeout,
            [&pty2](auto executor, auto const& executable, auto const& arguments, auto const& env)
            {
                bp2::posix::default_launcher launcher;
                return std::make_unique<bp2::process>(launcher(
                    executor, executable, arguments, bp2::process_environment{env}, pty2.makeProcessLauncherInit()
                ));
            }
        );
#endif
    }
    else
    {
        processes_[processId]->spawn(command, arguments, environment, defaultExitWaitTimeout);
    }
    return processId;
}

#ifndef _WIN32
void ProcessStore::spawnDetached(std::string const& exe, std::vector<std::string> const& args)
{
    if (!forkPool_)
        return;
    forkPool_->send(
        nlohmann::json{
            {"command", "spawn"},
            {"payload", {{"exe", exe}, {"args", args}}},
        }
    );
}

void ProcessStore::handleWorkerMessage(nlohmann::json const& msg)
{
    auto const type = msg.value("type", std::string{});
    auto const procId = msg.value("id", std::string{});

    if (type == "open")
    {
        wnd_->runInJavascriptThread(
            [this, procId, msg]()
            {
                RpcHelper::callRemoteSafely(
                    *hub_, msg["responseId"].get<std::string>(), nlohmann::json{{"id", procId}}
                );
            }
        );
    }
    // forkPoolProcesses_ belongs to the JavaScript thread, which also runs the RPC calls that use it.
    if (type == "stdout")
    {
        wnd_->runInJavascriptThread(
            [this, procId, data = msg.value("data", std::string{})]()
            {
                const auto iter = forkPoolProcesses_.find(procId);
                if (iter == forkPoolProcesses_.end())
                    return;
                RpcHelper::callRemoteSafely(
                    *hub_, iter->second.stdoutReceptacle, nlohmann::json{{"id", procId}, {"data", data}}
                );
            }
        );
    }
    else if (type == "exit")
    {
        wnd_->runInJavascriptThread(
            [this, procId]()
            {
                const auto iter = forkPoolProcesses_.find(procId);
                if (iter == forkPoolProcesses_.end())
                    return;
                forkPoolProcesses_.erase(iter);
                RpcHelper::callRemoteSafely(
                    *hub_, fmt::format("execTerminalExit_{}", procId), nlohmann::json{{"id", procId}}
                );
            }
        );
    }
    else if (type == "listProcesses")
    {
        const auto responseId = msg.value("responseId", std::string{});
        if (msg.contains("error"))
        {
            const auto errMsg = msg["error"].get<std::string>();
            wnd_->runInJavascriptThread(
                [this, responseId, errMsg]()
                {
                    RpcHelper::callRemoteSafely(*hub_, responseId, nlohmann::json{{"error", errMsg}});
                }
            );
            return;
        }
        const auto procsList = msg["procs"];
        wnd_->runInJavascriptThread(
            [this, responseId, procsList]()
            {
                if (procsList.empty())
                {
                    RpcHelper::callRemoteSafely(*hub_, responseId, nlohmann::json{{"error", "No processes found"}});
                    return;
                }
                nlohmann::json j = nlohmann::json::object();
                j["latest"] = {
                    {"pid", procsList.front()["pid"]},
                    {"cmdline", procsList.front()["cmdline"]},
                };
                j["all"] = procsList;
                RpcHelper::callRemoteSafely(*hub_, responseId, j);
            }
        );
    }
    else if (type == "error")
    {
        Log::error("ForkPool worker error for process {}: {}", procId, msg.value("message", std::string{}));
    }
}
#endif

void ProcessStore::pruneDeadProcesses()
{
    for (auto iter = processes_.begin(); iter != processes_.end();)
    {
        if (!iter->second->running())
        {
            iter = processes_.erase(iter);
        }
        else
        {
            ++iter;
        }
    }
}

void ProcessStore::notifyChildExit(Nui::RpcHub& hub, std::string const& id)
{
    auto process = processes_.find(id);
    if (process == processes_.end())
    {
        Log::error("Process not found");
        return;
    }

#ifdef _WIN32
    // The console may hold output the reader did not take yet, at the limit a lot. The exit reaches the frontend
    // after it: posted by the reading thread, it waits behind the output that thread posted before.
    if (process->second->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
    {
        auto& console = process->second->getState<ConPTY::PseudoConsole>(ProcessAttachedState::PseudoConsole);
        const auto finishing = console.closeAndFinishReading(
            [this, processId = id]()
            {
                wnd_->runInJavascriptThread(
                    [this, processId]()
                    {
                        endChild(*hub_, processId);
                    }
                );
            }
        );
        if (finishing)
            return;
    }
#endif
    endChild(hub, id);
}

void ProcessStore::endChild(Nui::RpcHub& hub, std::string const& processId)
{
    auto process = processes_.find(processId);
    if (process == processes_.end())
        return;

    process->second->exit();
    processes_.erase(process);
    RpcHelper::callRemoteSafely(hub, fmt::format("execTerminalExit_{}", processId), nlohmann::json{{"id", processId}});
}

void ProcessStore::notifyChildExit(Nui::RpcHub& hub, long long pid)
{
    for (auto& [id, process] : processes_)
    {
        if (process->pid() == pid)
        {
            process->exit();
            const auto idCopy = id;
            processes_.erase(id);
            RpcHelper::callRemoteSafely(
                hub, fmt::format("execTerminalExit_{}", idCopy), nlohmann::json{{"id", idCopy}, {"pid", pid}}
            );
            return;
        }
    }
}

void ProcessStore::acknowledgeOutput(std::string const& processId, std::size_t bytes)
{
#ifndef _WIN32
    if (forkPoolProcesses_.contains(processId))
    {
        if (forkPool_)
            forkPool_->send(
                nlohmann::json{
                    {"id", processId},
                    {"command", "acknowledgeOutput"},
                    {"payload", {{"bytes", bytes}}},
                }
            );
        return;
    }
#endif
    // Output of a process that just ended is still acknowledged by the page.
    const auto process = processes_.find(processId);
    if (process == processes_.end() || !process->second->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
        return;
#ifdef _WIN32
    process->second->getState<ConPTY::PseudoConsole>(ProcessAttachedState::PseudoConsole).acknowledgeOutput(bytes);
#else
    process->second->getState<PTY::PseudoTerminal>(ProcessAttachedState::PseudoConsole).acknowledgeOutput(bytes);
#endif
}

void ProcessStore::registerRpc(Nui::Window& wnd, Nui::RpcHub& hub)
{
    hub.registerFunction(
        "ProcessStore::spawn",
        [this, hub = &hub, wnd = &wnd](std::string const& responseId, nlohmann::json const& parameters)
        {
            try
            {
                Log::debug("Spawning process with parameters: {}", parameters.dump(4));

                const auto command = parameters.at("command").get<std::string>();
                const auto arguments = parameters.at("arguments").get<std::vector<std::string>>();
                const auto environment =
                    parameters.at("environment").get<std::unordered_map<std::string, std::string>>();
                const std::chrono::seconds defaultExitWaitTimeout =
                    std::chrono::seconds{parameters.at("defaultExitWaitTimeout").get<int>()};

                const auto isPty = parameters.at("isPty").get<bool>();
                const auto stdoutReceptacle = parameters.at("stdout").get<std::string>();
                const auto stderrReceptacle = parameters.at("stderr").get<std::string>();

                Environment env;

                if (parameters.contains("cleanEnvironment"))
                {
                    const auto cleanEnvironment = parameters.at("cleanEnvironment").get<bool>();
                    if (!cleanEnvironment)
                        env.loadFromCurrent();
                }
                else
                {
                    env.loadFromCurrent();
                }

                if (parameters.contains("pathExtension"))
                {
                    const auto pathExtension = parameters.at("pathExtension").get<std::string>();
                    if (!pathExtension.empty())
                        env.extendPath(pathExtension);
                }

                Persistence::Termios termios = {};
                if (parameters.contains("termios"))
                    termios = parameters.at("termios").get<Persistence::Termios>();

                // A terminal acknowledges the output it wrote, which keeps it from reading more than it can show.
                const auto unacknowledgedLimit = parameters.value("acknowledgesOutput", false)
                    ? std::optional<std::size_t>{Utility::OutputCredit::defaultLimit}
                    : std::nullopt;

                env.merge(environment);

#ifndef _WIN32
                if (isPty && forkPool_)
                {
                    const auto processId = boost::uuids::to_string(uuidGenerator_());
                    forkPoolProcesses_.emplace(processId, ForkPoolProcess{stdoutReceptacle, stderrReceptacle});
                    nlohmann::json payload{
                        {"exe", command},
                        {"args", arguments},
                        {"env", env.environment()},
                        {"termios", termios},
                        {"responseId", responseId},
                    };
                    if (unacknowledgedLimit)
                        payload["unacknowledgedLimit"] = *unacknowledgedLimit;
                    forkPool_->send(
                        nlohmann::json{
                            {"id", processId},
                            {"command", "spawn"},
                            {"payload", std::move(payload)},
                        }
                    );
                    return;
                }
#endif

                auto id = std::make_shared<std::string>();
                const auto processId =
                    emplace(command, arguments, std::move(env), std::move(termios), isPty, defaultExitWaitTimeout);

                *id = processId;

#ifdef _WIN32
                using PtyType = ConPTY::PseudoConsole;
#else
                using PtyType = PTY::PseudoTerminal;
#endif

                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"id", processId}});

                if (processes_[processId]->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
                {
                    Log::info("Starting PTY reading");
                    auto& pty = processes_[processId]->getState<PtyType>(ProcessAttachedState::PseudoConsole);
                    pty.startReading(
                        [wnd, hub, stdoutReceptacle, id](std::string_view message)
                        {
                            wnd->runInJavascriptThread(
                                [hub, stdoutReceptacle, id, msg = std::string{message}]()
                                {
                                    RpcHelper::callRemoteSafely(
                                        *hub,
                                        stdoutReceptacle,
                                        nlohmann::json{{"id", *id}, {"data", Roar::base64Encode(msg)}}
                                    );
                                }
                            );
                        },
                        [wnd, hub, stderrReceptacle, id](std::string_view message)
                        {
                            wnd->runInJavascriptThread(
                                [hub, stderrReceptacle, id, msg = std::string{message}]()
                                {
                                    RpcHelper::callRemoteSafely(
                                        *hub,
                                        stderrReceptacle,
                                        nlohmann::json{{"id", *id}, {"data", Roar::base64Encode(msg)}}
                                    );
                                }
                            );
                        },
                        unacknowledgedLimit
                    );
                }
                else
                {
                    Log::info("Starting non-PTY reading");
                    processes_[processId]->startReading(
                        [hub, stdoutReceptacle, id, wnd](std::string_view message)
                        {
                            wnd->runInJavascriptThread(
                                [hub, stdoutReceptacle, id, msg = std::string{message}]()
                                {
                                    RpcHelper::callRemoteSafely(
                                        *hub,
                                        stdoutReceptacle,
                                        nlohmann::json{{"id", *id}, {"data", Roar::base64Encode(msg)}}
                                    );
                                }
                            );
                            return true;
                        },
                        [hub, stderrReceptacle, id, wnd](std::string_view message)
                        {
                            wnd->runInJavascriptThread(
                                [hub, stderrReceptacle, id, msg = std::string{message}]()
                                {
                                    RpcHelper::callRemoteSafely(
                                        *hub,
                                        stderrReceptacle,
                                        nlohmann::json{{"id", *id}, {"data", Roar::base64Encode(msg)}}
                                    );
                                }
                            );
                            return true;
                        }
                    );
                }
            }
            catch (std::exception const& e)
            {
                Log::error("Failed to spawn process: {}", Utility::errorMessage(e));
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", Utility::errorMessage(e)}});
                return;
            }
        }
    );

    hub.registerFunction(
        "ProcessStore::terminate",
        [this, hub = &hub](std::string const& responseId, nlohmann::json const& parameters)
        {
            try
            {
                const auto id = parameters.at("id").get<std::string>();
                Log::info("Terminating process with UUID: {}", id);

#ifndef _WIN32
                {
                    auto iter = forkPoolProcesses_.find(id);
                    if (iter != forkPoolProcesses_.end())
                    {
                        if (forkPool_)
                            forkPool_->send(nlohmann::json{{"id", id}, {"command", "kill"}});
                        forkPoolProcesses_.erase(iter);
                        RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
                        return;
                    }
                }
#else
                auto process = processes_.find(id);
                if (process == processes_.end())
                {
                    RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "Process not found"}});
                    return;
                }
                auto& proc = process->second;
                if (proc->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
                {
                    proc->getState<ConPTY::PseudoConsole>(ProcessAttachedState::PseudoConsole).stopReading();
                }

                process->second->exit(0s);
                processes_.erase(process);
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
#endif
            }
            catch (std::exception const& e)
            {
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", Utility::errorMessage(e)}});
                return;
            }
        }
    );

    hub.registerFunction(
        "ProcessStore::exit",
        [this, hub = &hub](std::string const& responseId, std::string const& id)
        {
            try
            {
                Log::info("Exiting process with UUID: {}", id);

#ifndef _WIN32
                {
                    auto iter = forkPoolProcesses_.find(id);
                    if (iter != forkPoolProcesses_.end())
                    {
                        if (forkPool_)
                            forkPool_->send(nlohmann::json{{"id", id}, {"command", "kill"}});
                        forkPoolProcesses_.erase(iter);
                        RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
                        return;
                    }
                }
#else
                auto process = processes_.find(id);
                if (process == processes_.end())
                {
                    RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "Process not found"}});
                    return;
                }
                auto& proc = process->second;
                if (proc->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
                {
                    proc->getState<ConPTY::PseudoConsole>(ProcessAttachedState::PseudoConsole).stopReading();
                }

                process->second->exit();
                processes_.erase(process);
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
#endif
            }
            catch (std::exception const& e)
            {
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", Utility::errorMessage(e)}});
                return;
            }
        }
    );

    hub.registerFunction(
        "ProcessStore::write",
        [this, hub = &hub](std::string const& responseId, std::string const& id, std::string const& data)
        {
            try
            {
#ifndef _WIN32
                {
                    auto iter = forkPoolProcesses_.find(id);
                    if (iter != forkPoolProcesses_.end())
                    {
                        if (forkPool_)
                            forkPool_->send(
                                nlohmann::json{
                                    {"id", id},
                                    {"command", "stdin"},
                                    {"payload", {{"data", data}}},
                                }
                            );
                        RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
                        return;
                    }
                }
#endif

                auto process = processes_.find(id);
                if (process == processes_.end())
                {
                    RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "Process not found"}});
                    return;
                }

#ifdef _WIN32
                using PtyType = ConPTY::PseudoConsole;
#else
                using PtyType = PTY::PseudoTerminal;
#endif

                if (process->second->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
                {
                    auto& pty = process->second->getState<PtyType>(ProcessAttachedState::PseudoConsole);
                    pty.write(Roar::base64Decode(data));
                }
                else
                    process->second->write(Roar::base64Decode(data) + "\r");

                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
            }
            catch (std::exception const& e)
            {
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", Utility::errorMessage(e)}});
                return;
            }
        }
    );

    hub.registerFunction(
        "ProcessStore::acknowledgeOutput",
        [this, hub = &hub](std::string const& responseId, std::string const& id, std::uint32_t bytes)
        {
            acknowledgeOutput(id, bytes);
            RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
        }
    );

    hub.registerFunction(
        "ProcessStore::ptyProcesses",
        [this, hub = &hub](std::string const& responseId, std::string const& id)
        {
            try
            {
#ifndef _WIN32
                {
                    auto iter = forkPoolProcesses_.find(id);
                    if (iter != forkPoolProcesses_.end())
                    {
                        if (forkPool_)
                            forkPool_->send(
                                nlohmann::json{
                                    {"id", id},
                                    {"command", "listProcesses"},
                                    {"payload", {{"responseId", responseId}}},
                                }
                            );
                        else
                            RpcHelper::callRemoteSafely(
                                *hub, responseId, nlohmann::json{{"error", "No fork pool available"}}
                            );
                        return;
                    }
                }
#endif
                auto process = processes_.find(id);
                if (process == processes_.end())
                {
                    RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "Process not found"}});
                    return;
                }

#ifdef _WIN32
            // using PtyType = ConPTY::PseudoConsole;
#else
                using PtyType = PTY::PseudoTerminal;
#endif

                if (process->second->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
                {
#ifdef _WIN32
                    RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "Not implemented"}});
#else
                    auto& pty = process->second->getState<PtyType>(ProcessAttachedState::PseudoConsole);
                    const auto procs = pty.listProcessesUnderPty();
                    if (procs.empty())
                    {
                        RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "No processes found"}});
                        return;
                    }
                    nlohmann::json j = nlohmann::json::object();
                    j["latest"] = {
                        {"pid", procs.front().pid},
                        {"cmdline", procs.front().cmdline},
                    };
                    j["all"] = nlohmann::json::array();
                    for (const auto& p : procs)
                    {
                        j["all"].push_back({
                            {"pid", p.pid},
                            {"cmdline", p.cmdline},
                        });
                    }
                    RpcHelper::callRemoteSafely(*hub, responseId, j);
#endif
                }
                else
                {
                    RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "Process is not a PTY"}});
                }
            }
            catch (std::exception const& e)
            {
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", Utility::errorMessage(e)}});
                return;
            }
        }
    );

    hub.registerFunction(
        "ProcessStore::ptyResize",
        [this, hub = &hub](std::string const& responseId, std::string const& id, int cols, int rows)
        {
            try
            {
                Log::debug("Resizing PTY with UUID: {} to cols: {}, rows: {}", id, cols, rows);

#ifndef _WIN32
                {
                    auto iter = forkPoolProcesses_.find(id);
                    if (iter != forkPoolProcesses_.end())
                    {
                        if (forkPool_)
                            forkPool_->send(
                                nlohmann::json{
                                    {"id", id},
                                    {"command", "resize"},
                                    {"payload", {{"cols", cols}, {"rows", rows}}},
                                }
                            );
                        RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
                        return;
                    }
                }
#endif

                auto process = processes_.find(id);
                if (process == processes_.end())
                {
                    RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", "Process not found"}});
                    return;
                }

#ifdef _WIN32
                using PtyType = ConPTY::PseudoConsole;
#else
                using PtyType = PTY::PseudoTerminal;
#endif

                if (process->second->getState<ProcessInfo>(ProcessAttachedState::ProcessInfo).isPty)
                {
                    auto& pty = process->second->getState<PtyType>(ProcessAttachedState::PseudoConsole);
                    pty.resize(cols, rows);
                }

#ifndef _WIN32
                // Does nothing ?
                process->second->signal(SIGWINCH);
#endif

                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"success", true}});
            }
            catch (std::exception const& e)
            {
                RpcHelper::callRemoteSafely(*hub, responseId, nlohmann::json{{"error", Utility::errorMessage(e)}});
                return;
            }
        }
    );
}