#pragma once

#include <frontend/app_demo/file_tree.hpp>
#include <frontend/app_demo/line_editor.hpp>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace NuiSftpPage::AppDemo
{
    /**
     * @brief A small shell on the files of the simulated server.
     */
    class Shell
    {
      public:
        struct Account
        {
            std::string user{};
            std::string host{};
            std::string home{};
        };

        /**
         * @param files The files of the server, they outlive the shell.
         * @param clock Gives the Unix time in seconds.
         */
        Shell(FileTree& files, Account account, std::function<std::int64_t()> clock);

        /**
         * @brief What a new terminal shows first.
         */
        std::string start();

        /**
         * @brief Takes what the terminal sends.
         *
         * @return What the terminal has to write.
         */
        std::string input(std::string_view bytes);

        /**
         * @brief Moves the time on, for commands that keep running.
         *
         * @return What the terminal has to write.
         */
        std::string advance(std::chrono::milliseconds passed);

        void columns(std::size_t count);

        /** @brief A program runs, or a line was begun. */
        bool isBusy() const;

        /** @brief The shell was left with exit. */
        bool hasEnded() const;

        /** @brief Called with every command line that was run. */
        std::function<void(std::string const&)> onCommand{};

        /** @brief Called after a command changed files. */
        std::function<void()> onFilesChanged{};

      private:
        struct Result
        {
            std::string output{};
            bool failed{false};
        };
        using Arguments = std::vector<std::string>;
        using Command = Result (Shell::*)(Arguments const&, std::string const& standardInput);

        static std::map<std::string, Command, std::less<>> const& commands();

        std::string prompt();
        std::string runLine(std::string const& line);
        Result runPipeline(std::string_view text);
        Result runCommand(Arguments arguments, std::string const& standardInput);
        std::vector<std::string> completionsOf(std::string const& text) const;
        std::string resolved(std::string_view path) const;
        /** @brief Splits into words, resolves quotes, variables, "~" and "*". */
        Arguments wordsOf(std::string_view text) const;
        void expandPattern(std::string const& word, Arguments& words) const;
        std::string timeText(std::int64_t time, char const* format) const;
        /** @brief The content of the files named, or the standard input without one. */
        Result contentOf(std::string const& command, Arguments const& paths, std::string const& standardInput) const;
        Result copyOrMove(Arguments const& arguments, bool isMove);

        Result listDirectory(Arguments const& arguments, std::string const&);
        Result changeDirectory(Arguments const& arguments, std::string const&);
        Result printDirectory(Arguments const& arguments, std::string const&);
        Result concatenate(Arguments const& arguments, std::string const& standardInput);
        Result echo(Arguments const& arguments, std::string const&);
        Result head(Arguments const& arguments, std::string const& standardInput);
        Result tail(Arguments const& arguments, std::string const& standardInput);
        Result grep(Arguments const& arguments, std::string const& standardInput);
        Result wordCount(Arguments const& arguments, std::string const& standardInput);
        Result sort(Arguments const& arguments, std::string const& standardInput);
        Result unique(Arguments const& arguments, std::string const& standardInput);
        Result cut(Arguments const& arguments, std::string const& standardInput);
        Result diskUsage(Arguments const& arguments, std::string const&);
        Result diskFree(Arguments const& arguments, std::string const&);
        Result makeDirectory(Arguments const& arguments, std::string const&);
        Result remove(Arguments const& arguments, std::string const&);
        Result copy(Arguments const& arguments, std::string const&);
        Result move(Arguments const& arguments, std::string const&);
        Result touch(Arguments const& arguments, std::string const&);
        Result find(Arguments const& arguments, std::string const&);
        Result date(Arguments const& arguments, std::string const&);
        Result uptime(Arguments const& arguments, std::string const&);
        Result whoAmI(Arguments const& arguments, std::string const&);
        Result hostName(Arguments const& arguments, std::string const&);
        Result systemName(Arguments const& arguments, std::string const&);
        Result showHistory(Arguments const& arguments, std::string const&);
        Result clearScreen(Arguments const& arguments, std::string const&);
        Result help(Arguments const& arguments, std::string const&);
        Result exit(Arguments const& arguments, std::string const&);
        Result succeed(Arguments const& arguments, std::string const&);

        FileTree* files_;
        Account account_;
        std::function<std::int64_t()> clock_;
        std::string directory_;
        LineEditor editor_;
        bool isPiped_{false};
        bool hasEnded_{false};
        bool changedFiles_{false};
        /** @brief "tail -f" goes on with requests of visitors until Ctrl+C. */
        bool isFollowing_{false};
        std::chrono::milliseconds untilNextRequest_{0};
        std::size_t requestCount_{0u};
    };
}
