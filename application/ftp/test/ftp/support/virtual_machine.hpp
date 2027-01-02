#pragma once

#include <boost/asio/io_context.hpp>
#include <boost/asio/local/stream_protocol.hpp>

#include <sys/types.h>

#include <chrono>
#include <expected>
#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <string_view>

namespace FileTransferProtocol::Test
{
    /**
     * @brief A throwaway VM with the sites of one server, started by its vm/run.sh. It ends with this object, and with
     *        this process however that ends.
     */
    class VirtualMachine
    {
      public:
        /**
         * @brief The longest waits for the VM and its scripts.
         */
        struct Limits
        {
            /** @brief The script gives up on Windows after 90 s, the steps behind that have no limit of their own. */
            std::chrono::milliseconds start{180'000};
            std::chrono::milliseconds workspace{30'000};
            /** @brief What does not end by itself until then is killed. */
            std::chrono::milliseconds end{5'000};
        };

        struct StartFailure
        {
            /** @brief This machine lacks something the VM needs, as opposed to something being broken. */
            bool unavailable{false};
            std::string message{};
        };

        /**
         * @brief Starts the VM and waits until its sites are set up. The VM ends with the calling thread.
         *
         * @param script The run.sh, called with --for-tests.
         * @param log Gets everything the VM and its scripts said once something is broken.
         */
        static std::expected<std::unique_ptr<VirtualMachine>, StartFailure>
        start(std::filesystem::path const& script, std::filesystem::path const& log, Limits limits);

        ~VirtualMachine();
        VirtualMachine(VirtualMachine const&) = delete;
        VirtualMachine& operator=(VirtualMachine const&) = delete;
        VirtualMachine(VirtualMachine&&) = delete;
        VirtualMachine& operator=(VirtualMachine&&) = delete;

        /**
         * @brief The address of every site by its name.
         */
        std::map<std::string, std::string> const& sites() const noexcept
        {
            return sites_;
        }

        /**
         * @brief Wipes every workspace and makes a new one with the fixtures. Ends a VM that does not answer, so the
         *        next call fails at once.
         */
        std::expected<void, std::string> makeWorkspace(std::string_view name);

        /**
         * @brief Writes the log.
         *
         * @return @p problem with the path of the log.
         */
        std::string withLog(std::string_view problem) const;

      private:
        VirtualMachine(std::filesystem::path log, Limits limits);

        std::expected<void, std::string> launch(std::filesystem::path const& script);
        std::expected<void, std::string> awaitSites();
        std::expected<std::string, std::string> nextLine(std::chrono::steady_clock::time_point deadline);
        /** @brief Ends the VM, waits until it is gone and returns the exit status of the script, -1 for none. */
        int end();

      private:
        std::filesystem::path log_;
        Limits limits_;
        boost::asio::io_context context_{};
        /** @brief The input and the output of the script. */
        boost::asio::local::stream_protocol::socket channel_{context_};
        pid_t process_{-1};
        std::string unread_{};
        std::string output_{};
        std::map<std::string, std::string> sites_{};
    };
}
