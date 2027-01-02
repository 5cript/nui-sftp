#include <frontend/opening/terminal_excerpt.hpp>

#include <frontend/browser.hpp>
#include <frontend/opening/app_parts.hpp>
#include <frontend/opening/command_output.hpp>
#include <frontend/opening/terminal_screen.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/fragment.hpp>

#include <fmt/format.h>

#include <chrono>
#include <cstddef>
#include <string>
#include <vector>

namespace NuiSftpPage::Opening
{
    namespace
    {
        using namespace std::chrono_literals;

        struct Command
        {
            std::string text;
            std::vector<TerminalLine> output;
        };

        // The server of the walkthrough answers the same, see app_demo/shell.cpp.
        Command const& firstCommand()
        {
            static Command const command{
                .text = "du -sh *",
                .output = {
                    {.text = "4.3K    about.html"},
                    {.text = "229M    backups"},
                    {.text = "4.5K    blog"},
                    {.text = "4.3K    css"},
                    {.text = "202M    images"},
                    {.text = "4.9K    index.html"},
                    {.text = "4.1K    robots.txt"},
                },
            };
            return command;
        }

        std::vector<Command> const& nextCommands()
        {
            static std::vector<Command> const commands{
                {.text = "df -h", .output = CommandOutput::diskSpace()},
                {.text = "uptime", .output = CommandOutput::uptime()},
                {.text = "tail -n 3 /var/log/nginx/access.log", .output = CommandOutput::lastRequests()},
                {
                    .text = "ls -la",
                    .output = {
                        {.text = "total 28"},
                        {.text = "drwxr-xr-x 9 demo demo 4096 Dec  1 21:31 ", .directoryName = "."},
                        {.text = "drwxr-xr-x 3 demo demo 4096 Oct 31 21:31 ", .directoryName = ".."},
                        {.text = "-rw-r--r-- 1 demo demo  292 Oct 31 21:31 about.html"},
                        {.text = "drwxr-xr-x 4 demo demo 4096 Dec 30 21:31 ", .directoryName = "backups"},
                        {.text = "drwxr-xr-x 4 demo demo 4096 Dec 23 21:31 ", .directoryName = "blog"},
                        {.text = "drwxr-xr-x 3 demo demo 4096 Oct 31 21:31 ", .directoryName = "css"},
                        {.text = "drwxr-xr-x 8 demo demo 4096 Dec 23 21:31 ", .directoryName = "images"},
                        {.text = "-rw-r--r-- 1 demo demo  908 Oct 31 21:31 index.html"},
                        {.text = "-rw-r--r-- 1 demo demo   75 Oct 31 21:31 robots.txt"},
                    },
                },
            };
            return commands;
        }
    }

    struct TerminalExcerpt::Implementation
    {
        Nui::Observed<std::vector<TerminalLine>> lines{};
        Nui::Observed<std::string> typed{};
        Nui::Observed<std::string> announcement{};
        Browser::Timer typing{};
        std::size_t next = 0u;
        bool isRunning = false;

        Implementation()
        {
            print(firstCommand());
        }

        void print(Command const& command)
        {
            constexpr std::size_t most = 60u;
            auto all = lines.value();
            all.push_back({.text = command.text, .isCommand = true});
            all.insert(all.end(), command.output.begin(), command.output.end());
            if (all.size() > most)
                all.erase(all.begin(), all.end() - static_cast<std::ptrdiff_t>(most));
            lines = std::move(all);
        }

        Command const& current() const
        {
            return nextCommands()[next];
        }

        void finish()
        {
            typing.stop();
            print(current());
            typed = std::string{};
            announcement = fmt::format("{}: {}", current().text, current().output.front().text);
            next = (next + 1u) % nextCommands().size();
        }

        void type()
        {
            auto const& text = current().text;
            if (typed.value().size() == text.size())
                return finish();
            typed = text.substr(0u, typed.value().size() + 1u);
            auto const isComplete = typed.value().size() == text.size();
            typing.start(
                isComplete ? 180ms : 38ms,
                [this]()
                {
                    type();
                }
            );
        }

        // A second click does not wait for the first one.
        void run()
        {
            if (isRunning && !typing.isWaiting())
                type();
            else
                finish();
        }
    };

    TerminalExcerpt::TerminalExcerpt()
        : impl_{std::make_unique<Implementation>()}
    {}
    TerminalExcerpt::~TerminalExcerpt() = default;

    Nui::ElementRenderer TerminalExcerpt::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{class_ = "app-excerpt__panel"}(
            AppParts::tabBar({"Terminal"}),
            AppParts::terminalToolbar(),
            button{
                class_ = "app-excerpt__terminal",
                type = "button",
                "aria-label"_attr = "Run the next command",
                onClick = [impl = impl_.get()]() {
                    impl->run();
                }
            }(
                terminalScreen(
                    {.account = "demo@example.com", .directory = "/var/www/website"}, impl_->lines, impl_->typed
                )
            ),
            p{class_ = "visually-hidden", role = "status"}(impl_->announcement)
        );
        // clang-format on
    }

    void TerminalExcerpt::setRunning(bool isRunning)
    {
        impl_->isRunning = isRunning;
        if (!isRunning && impl_->typing.isWaiting())
            impl_->finish();
    }
}
