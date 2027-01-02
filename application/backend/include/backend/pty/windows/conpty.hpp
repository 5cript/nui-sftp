#pragma once

#include <backend/process/boost_process.hpp>

#include <nui/utility/move_detector.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>

namespace ConPTY
{
    class PseudoConsole
    {
      public:
        ROAR_PIMPL_SPECIAL_FUNCTIONS(PseudoConsole);

        /// Factory method to create a new pseudo console.
        friend PseudoConsole createPseudoConsole();

        bool prepareProcessLauncher(boost::process::v2::windows::default_launcher& launcher);
        void closeOtherPipeEnd();

        void resize(short width, short height);

        /**
         * @brief Starts reading the console on a thread of its own.
         *
         * @param onStdout Called on the reading thread with output.
         * @param onStderr Unused, a console has one output.
         * @param unacknowledgedLimit With a value, reading stops while that many bytes of output are not given back
         *        with acknowledgeOutput(). The output waits in the pipe, which then blocks the writing process.
         */
        void startReading(
            std::function<void(std::string_view)> onStdout,
            std::function<void(std::string_view)> onStderr,
            std::optional<std::size_t> unacknowledgedLimit = std::nullopt
        );

        void stopReading();

        /**
         * @brief Closes the console, which ends the programs attached to it. Keep reading meanwhile: the close waits
         *        for its last output to be read. Does nothing the second time.
         */
        void close();

        /**
         * @brief Closes the console and lets the reader pass on all output it still holds, past the limit.
         * @param onFinished Called on the reading thread after the last output was passed on.
         * @return false when nothing is read, @p onFinished is not called then.
         */
        bool closeAndFinishReading(std::function<void()> onFinished);

        /**
         * @brief The reader of the output is done with @p bytes of it, reading goes on if it stopped. Thread safe, does
         *        nothing unless startReading() was given a limit.
         */
        void acknowledgeOutput(std::size_t bytes);

        bool write(std::string_view data);

      private:
        PseudoConsole();
        bool initialize();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;

        Nui::MoveDetector moveDetector_;
    };

    PseudoConsole createPseudoConsole();
}