#pragma once

#include <frontend/app_demo/command_library.hpp>
#include <frontend/app_demo/open_documents.hpp>
#include <frontend/app_demo/simulated_session.hpp>
#include <frontend/app_demo/world.hpp>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief Takes the place of the C++ backend of the app: answers its calls and sends its events, with files and a
     *        server that only exist in memory. Nothing in it touches the browser.
     */
    class SimulatedBackend
    {
      public:
        struct Environment
        {
            /** @brief Gives the Unix time in seconds. */
            std::function<std::int64_t()> clock{};
            /** @brief Calls a function the app registered, a missing one is ignored. */
            std::function<void(std::string const&, nlohmann::json const&)> emit{};
            /** @brief Told once per event, in the order the app did them. */
            std::function<void(Milestone)> reached{};
            /** @brief Called for calls that are not simulated, they are answered all the same. */
            std::function<void(std::string const&)> unknownCall{};
            /** @brief The texts of the app: an object with one object per language code. */
            std::string languages{};
            /** @brief The version the app shows. */
            std::string version{};
            /** @brief Which of its two modes the app starts in. */
            bool isDark{true};
            /** @brief How much of the width of its window the file explorer takes. */
            double explorerShare{0.6};
        };

        explicit SimulatedBackend(Environment environment);
        SimulatedBackend(SimulatedBackend const&) = delete;
        SimulatedBackend(SimulatedBackend&&) = delete;
        SimulatedBackend& operator=(SimulatedBackend const&) = delete;
        SimulatedBackend& operator=(SimulatedBackend&&) = delete;
        ~SimulatedBackend() = default;

        /**
         * @brief A call of the app.
         *
         * @param arguments All arguments, with the name the answer goes to in front if there is one.
         */
        void call(std::string const& name, nlohmann::json arguments);

        /**
         * @brief Moves the time on: transfers, timers and programs that keep running.
         */
        void advance(std::chrono::milliseconds passed);

        /** @brief A terminal of any session does not wait for a new command. */
        bool isTerminalBusy() const;

      private:
        struct Timer
        {
            std::chrono::milliseconds left{0};
            /** @brief Zero for a timer that runs once. */
            std::chrono::milliseconds interval{0};
            int id{-1};
            std::function<void()> run{};
        };

        struct Prompt
        {
            std::function<void(bool)> onAnswer{};
        };

        void dispatch(std::string const& name, nlohmann::json const& arguments, Reply const& reply);
        bool callSession(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callApplication(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callTimers(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callLocalFiles(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callLocalQueue(std::string_view name, nlohmann::json const& arguments, Reply const& reply);
        bool callSessionManager(std::string_view name, nlohmann::json const& arguments, Reply const& reply);

        void connect(nlohmann::json const& parameters, Reply const& reply);
        void ask(char const* prompter, nlohmann::json question, std::function<void(bool)> onAnswer);
        void addLocalCopy(nlohmann::json const& arguments);
        void addLocalDelete(nlohmann::json const& arguments);
        nlohmann::json properties(std::string const& path) const;
        int addTimer(std::chrono::milliseconds delay, std::chrono::milliseconds interval);
        SimulatedSession* findSession(std::string const& sessionId);

        Environment environment_;
        World world_;
        CommandLibrary commands_;
        OpenDocuments documents_;
        TransferQueue localQueue_;
        std::string state_;
        std::vector<Timer> timers_{};
        int nextTimer_{0};
        int nextThrottle_{0};
        int nextPrompt_{1};
        std::map<int, Prompt> prompts_{};
        std::map<std::string, std::unique_ptr<SimulatedSession>> sessions_{};
        /** @brief Ended sessions stay until the page closes, what they started may still refer to them. */
        std::vector<std::unique_ptr<SimulatedSession>> endedSessions_{};
    };
}
