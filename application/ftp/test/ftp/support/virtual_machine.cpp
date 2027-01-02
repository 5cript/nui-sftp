#include <ftp/support/virtual_machine.hpp>

#include <boost/asio/buffer.hpp>
#include <boost/asio/local/connect_pair.hpp>
#include <boost/asio/read_until.hpp>
#include <boost/asio/write.hpp>
#include <fmt/format.h>

#include <fcntl.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#    include <sys/prctl.h>
#endif

#include <cstddef>
#include <fstream>
#include <optional>
#include <utility>

namespace FileTransferProtocol::Test
{
    namespace asio = boost::asio;

    namespace
    {
        using Clock = std::chrono::steady_clock;

        /** @brief The exit status of the scripts when this machine lacks something. */
        constexpr int unavailableStatus = 2;
        constexpr std::string_view unavailablePrefix = "not available: ";

        /**
         * @brief Runs in the forked child, where only async-signal-safe functions may be called.
         */
        [[noreturn]] void becomeScript(char const* script, int channel, [[maybe_unused]] pid_t parent)
        {
#ifdef __linux__
            // A killed parent runs no destructor. QEMU in turn ends with the script.
            if (::prctl(PR_SET_PDEATHSIG, SIGKILL) != 0 || ::getppid() != parent)
                ::_exit(1);
#endif
            // Ctrl+C in a debugger is for the test alone, the VM would end under it.
            ::setpgid(0, 0);
            for (const auto standard : {STDIN_FILENO, STDOUT_FILENO, STDERR_FILENO})
                ::dup2(channel, standard);
            ::execl(script, script, "--for-tests", nullptr);
            ::_exit(127);
        }
    }

    std::expected<std::unique_ptr<VirtualMachine>, VirtualMachine::StartFailure>
    VirtualMachine::start(std::filesystem::path const& script, std::filesystem::path const& log, Limits limits)
    {
        std::unique_ptr<VirtualMachine> machine{new VirtualMachine{log, limits}};
        const auto started = machine->launch(script).and_then(
            [&machine]()
            {
                return machine->awaitSites();
            }
        );
        if (started)
            return machine;

        if (machine->end() == unavailableStatus)
        {
            const auto reason = machine->output_.find(unavailablePrefix);
            if (reason != std::string::npos)
            {
                const auto begin = reason + unavailablePrefix.size();
                const auto length = machine->output_.find('\n', begin) - begin;
                return std::unexpected(
                    StartFailure{.unavailable = true, .message = machine->output_.substr(begin, length)}
                );
            }
        }
        const auto problem = fmt::format("The VM of {} did not come up: {}", script.string(), started.error());
        return std::unexpected(StartFailure{.message = machine->withLog(problem)});
    }

    VirtualMachine::VirtualMachine(std::filesystem::path log, Limits limits)
        : log_{std::move(log)}
        , limits_{limits}
    {}

    VirtualMachine::~VirtualMachine()
    {
        end();
    }

    std::expected<void, std::string> VirtualMachine::launch(std::filesystem::path const& script)
    {
        asio::local::stream_protocol::socket theirs{context_};
        boost::system::error_code error{};
        asio::local::connect_pair(channel_, theirs, error);
        if (error)
            return std::unexpected(fmt::format("no socket pair, {}", error.message()));
        // Other children of this process must not hold the channel open.
        for (const auto descriptor : {channel_.native_handle(), theirs.native_handle()})
            ::fcntl(descriptor, F_SETFD, FD_CLOEXEC);
#ifdef SO_NOSIGPIPE
        // Asio does this for the sockets it opens, not for a pair. macOS has no flag for it on a send.
        const int on = 1;
        ::setsockopt(channel_.native_handle(), SOL_SOCKET, SO_NOSIGPIPE, &on, sizeof(on));
#endif

        const auto parent = ::getpid();
        process_ = ::fork();
        if (process_ == 0)
            becomeScript(script.c_str(), theirs.native_handle(), parent);
        if (process_ < 0)
            return std::unexpected<std::string>("fork failed");
        return {};
    }

    std::expected<void, std::string> VirtualMachine::awaitSites()
    {
        constexpr std::string_view sitePrefix = "site ";
        const auto deadline = Clock::now() + limits_.start;
        auto line = nextLine(deadline);
        for (; line && *line != "ready"; line = nextLine(deadline))
        {
            if (!line->starts_with(sitePrefix))
                continue;
            const auto space = line->find(' ', sitePrefix.size());
            if (space != std::string::npos)
                sites_[line->substr(sitePrefix.size(), space - sitePrefix.size())] = line->substr(space + 1u);
        }
        if (!line)
            return std::unexpected(std::move(line).error());
        return {};
    }

    std::expected<void, std::string> VirtualMachine::makeWorkspace(std::string_view name)
    {
        boost::system::error_code error{};
        asio::write(channel_, asio::buffer(fmt::format("{}\n", name)), error);
        if (error)
            return std::unexpected(withLog("The VM is gone"));

        const auto prefix = fmt::format("workspace {} ", name);
        const auto deadline = Clock::now() + limits_.workspace;
        auto line = nextLine(deadline);
        while (line && !line->starts_with(prefix))
            line = nextLine(deadline);
        if (!line)
        {
            end();
            return std::unexpected(withLog(fmt::format("The VM {}", line.error())));
        }
        if (line->substr(prefix.size()) != "0")
            return std::unexpected(withLog("workspace.cmd failed"));
        return {};
    }

    std::expected<std::string, std::string> VirtualMachine::nextLine(Clock::time_point deadline)
    {
        std::optional<boost::system::error_code> outcome{};
        std::size_t length{0u};
        asio::async_read_until(
            channel_,
            asio::dynamic_buffer(unread_),
            '\n',
            [&outcome, &length](boost::system::error_code const& error, std::size_t count)
            {
                outcome = error;
                length = count;
            }
        );
        context_.restart();
        context_.run_until(deadline);
        if (!outcome)
        {
            channel_.cancel();
            context_.run();
            return std::unexpected<std::string>("did not answer in time");
        }
        if (*outcome)
        {
            output_ += std::exchange(unread_, {});
            return std::unexpected<std::string>("ended");
        }

        auto line = unread_.substr(0u, length);
        unread_.erase(0u, length);
        output_ += line;
        line.erase(line.find_last_not_of("\r\n") + 1u);
        return line;
    }

    int VirtualMachine::end()
    {
        if (process_ <= 0)
            return -1;
        // The script ends with its input. The channel ends once everything that writes to it is gone, QEMU as well.
        boost::system::error_code ignored{};
        channel_.shutdown(asio::local::stream_protocol::socket::shutdown_send, ignored);
        const auto deadline = Clock::now() + limits_.end;
        while (nextLine(deadline))
        {}
        if (Clock::now() >= deadline)
            ::kill(process_, SIGKILL);

        int status{0};
        ::waitpid(std::exchange(process_, -1), &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    std::string VirtualMachine::withLog(std::string_view problem) const
    {
        std::error_code ignored{};
        std::filesystem::create_directories(log_.parent_path(), ignored);
        std::ofstream stream{log_};
        stream << output_;
        stream.close();
        if (!stream)
            return fmt::format("{}, its log could not be written. It says: {}", problem, output_);
        return fmt::format("{}, see {}", problem, log_.generic_string());
    }
}
