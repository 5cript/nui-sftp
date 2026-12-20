#pragma once

#include <nui/utility/move_detector.hpp>
#include <backend/pty/posix/process_list.hpp>
#include <persistence/state/termios.hpp>

#include <boost/asio/any_io_executor.hpp>
#include <backend/process/boost_process.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <filesystem>

namespace PTY
{
    class PseudoTerminal
    {
      public:
        struct LauncherInit
        {
          public:
            boost::system::error_code on_exec_setup(
                boost::process::v2::posix::default_launcher& launcher,
                const boost::process::v2::filesystem::path& executable,
                const char* const* cmdLine);

            boost::system::error_code on_setup(
                boost::process::v2::posix::default_launcher& launcher,
                const boost::process::v2::filesystem::path& executable,
                const char* const* cmdLine);

            void on_error(
                boost::process::v2::posix::default_launcher& launcher,
                const boost::process::v2::filesystem::path& executable,
                const char* const* cmdLine,
                const boost::system::error_code& error);

            void on_success(
                boost::process::v2::posix::default_launcher& launcher,
                const boost::process::v2::filesystem::path& executable,
                const char* const* cmdLine);

            LauncherInit(PseudoTerminal* terminal)
                : terminal_{terminal}
            {}

          private:
            PseudoTerminal* terminal_;
        };

      public:
        friend std::optional<PseudoTerminal>
        createPseudoTerminal(boost::asio::any_io_executor executor, Persistence::Termios const& termios);

        ~PseudoTerminal();
        PseudoTerminal(PseudoTerminal const&) = delete;
        PseudoTerminal(PseudoTerminal&&);
        PseudoTerminal& operator=(PseudoTerminal const&) = delete;
        PseudoTerminal& operator=(PseudoTerminal&&);

        LauncherInit makeProcessLauncherInit();

        void resize(short width, short height);

        std::vector<TerminalProcess> listProcessesUnderPty();

        /**
         * @brief Starts reading the pty on the strand of the executor.
         *
         * @param onStdout Called on the strand with output.
         * @param onStderr Unused, a pty has one output.
         * @param unacknowledgedLimit With a value, reading stops while that many bytes of output are not given back
         *        with acknowledgeOutput(). The output waits in the pty, which then blocks the writing process.
         */
        void startReading(
            std::function<void(std::string_view)> onStdout,
            std::function<void(std::string_view)> onStderr,
            std::optional<std::size_t> unacknowledgedLimit = std::nullopt
        );
        void stopReading();

        /**
         * @brief The reader of the output is done with @p bytes of it, reading goes on if it stopped. Thread safe, does
         *        nothing unless startReading() was given a limit.
         */
        void acknowledgeOutput(std::size_t bytes);

        /**
         * @brief Queues @p data for the pty and writes it in order without blocking, from any thread.
         * @param data The input for the process on the pty.
         * @return false if the pty is closed and the data was dropped.
         */
        bool write(std::string_view data);

      private:
        PseudoTerminal(boost::asio::any_io_executor executor);

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;

        Nui::MoveDetector moveDetector_;
    };

    std::optional<PseudoTerminal>
    createPseudoTerminal(boost::asio::any_io_executor executor, Persistence::Termios const& termios);
}