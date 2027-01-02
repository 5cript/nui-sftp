#include <frontend/opening/snippets_excerpt.hpp>

#include <frontend/browser.hpp>
#include <frontend/opening/app_parts.hpp>
#include <frontend/opening/command_output.hpp>
#include <frontend/opening/terminal_screen.hpp>

#include <ui5-sap-icons/icons/add.hpp>
#include <ui5-sap-icons/icons/copy.hpp>
#include <ui5-sap-icons/icons/favorite.hpp>
#include <ui5-sap-icons/icons/folder.hpp>
#include <ui5-sap-icons/icons/grid.hpp>
#include <ui5-sap-icons/icons/inbox.hpp>
#include <ui5-sap-icons/icons/list.hpp>
#include <ui5-sap-icons/icons/media-play.hpp>
#include <ui5-sap-icons/icons/paste.hpp>
#include <ui5-sap-icons/icons/search.hpp>
#include <ui5-sap-icons/icons/unfavorite.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace NuiSftpPage::Opening
{
    namespace
    {
        using namespace std::chrono_literals;

        /**
         * @brief The part of a command that is asked for when it runs. The app starts with an empty field.
         */
        struct Placeholder
        {
            std::string name;
            std::string suggestion;
        };

        struct Snippet
        {
            std::string name;
            std::string folder;
            std::string tag;
            std::string command;
            std::optional<Placeholder> placeholder{};
            bool isFavorite = false;
        };

        constexpr std::array<char const*, 3u> folders{"Git", "Logs", "System"};
        constexpr char const* all = "All";
        constexpr char const* favorites = "Favorites";

        std::vector<Snippet> snippets()
        {
            return {
                {.name = "Branches", .folder = "Git", .tag = "branches", .command = "git branch -vv"},
                {
                    .name = "Create branch",
                    .folder = "Git",
                    .tag = "branches",
                    .command = "git switch -c {{branch}}",
                    .placeholder = Placeholder{.name = "branch", .suggestion = "fix/login"},
                },
                {
                    .name = "Recent commits",
                    .folder = "Git",
                    .tag = "history",
                    .command = "git log --oneline --graph --decorate -n 4",
                },
                {
                    .name = "Status",
                    .folder = "Git",
                    .tag = "status",
                    .command = "git status -sb",
                    .isFavorite = true,
                },
                {
                    .name = "Last requests",
                    .folder = "Logs",
                    .tag = "nginx",
                    .command = "tail -n 3 /var/log/nginx/access.log",
                },
                {
                    .name = "Log of a service",
                    .folder = "Logs",
                    .tag = "journal",
                    .command = "journalctl -n 3 -u {{service}}",
                    .placeholder = Placeholder{.name = "service", .suggestion = "nginx"},
                },
                {
                    .name = "Disk space",
                    .folder = "System",
                    .tag = "storage",
                    .command = "df -h",
                    .isFavorite = true,
                },
                {.name = "Memory", .folder = "System", .tag = "memory", .command = "free -h"},
                {.name = "Uptime", .folder = "System", .tag = "load", .command = "uptime"},
            };
        }

        std::string marker(Placeholder const& placeholder)
        {
            return fmt::format("{{{{{}}}}}", placeholder.name);
        }

        std::string fill(Snippet const& snippet, std::string const& value)
        {
            auto command = snippet.command;
            if (!snippet.placeholder || value.empty())
                return command;
            auto const name = marker(*snippet.placeholder);
            return command.replace(command.find(name), name.size(), value);
        }

        bool isIn(Snippet const& snippet, std::string const& selection)
        {
            return selection == all || (selection == favorites && snippet.isFavorite) || snippet.folder == selection;
        }

        /**
         * @brief The server the snippets run on, as far as they ask for it.
         */
        class Server
        {
          public:
            std::vector<TerminalLine> run(std::string const& command)
            {
                constexpr std::string_view newBranch = "git switch -c ";
                constexpr std::string_view journal = "journalctl -n 3 -u ";
                if (command.starts_with(newBranch))
                    return {{.text = createBranch(command.substr(newBranch.size()))}};
                if (command.starts_with(journal))
                    return logOf(command.substr(journal.size()));
                if (command.starts_with("git branch"))
                    return listBranches();
                if (command.starts_with("git log"))
                    return listCommits();
                if (command.starts_with("git status"))
                    return status();
                if (command.starts_with("tail"))
                    return CommandOutput::lastRequests();
                if (command.starts_with("df"))
                    return CommandOutput::diskSpace();
                if (command.starts_with("free"))
                    return {
                        {.text = "               total        used        free      shared  buff/cache   available"},
                        {.text = "Mem:           3.8Gi       1.1Gi       612Mi        18Mi       2.1Gi       2.4Gi"},
                        {.text = "Swap:          2.0Gi          0B       2.0Gi"},
                    };
                return CommandOutput::uptime();
            }

          private:
            std::string createBranch(std::string const& name)
            {
                constexpr std::string_view allowed =
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._/-";
                if (name.find_first_not_of(allowed) != std::string::npos || name.front() == '-')
                    return fmt::format("fatal: '{}' is not a valid branch name", name);
                if (branches_.contains(name))
                    return fmt::format("fatal: a branch named '{}' already exists", name);
                branches_[name] = "4f1c2ab Add a health check endpoint";
                current_ = name;
                return fmt::format("Switched to a new branch '{}'", name);
            }

            std::vector<TerminalLine> listBranches() const
            {
                std::size_t longest = 0u;
                for (auto const& [name, commit] : branches_)
                    longest = std::max(longest, name.size());
                std::vector<TerminalLine> lines{};
                for (auto const& [name, commit] : branches_)
                    lines.push_back(
                        {.text = fmt::format("{} {:<{}} {}", name == current_ ? '*' : ' ', name, longest, commit)}
                    );
                return lines;
            }

            std::vector<TerminalLine> listCommits() const
            {
                auto const names = current_ == "main"
                    ? "HEAD -> main, origin/main"
                    : fmt::format("HEAD -> {}, origin/main, main", current_);
                return {
                    {.text = fmt::format("* 4f1c2ab ({}) Add a health check endpoint", names)},
                    {.text = "* b82d0e6 Read the port from the environment"},
                    {.text = "* 7aa91f4 Log slow requests"},
                    {.text = "* 1d53c08 Update the dependencies"},
                };
            }

            std::vector<TerminalLine> status() const
            {
                return {
                    {.text = current_ == "main" ? "## main...origin/main" : fmt::format("## {}", current_)},
                    {.text = " M src/config.js"},
                };
            }

            static std::vector<TerminalLine> logOf(std::string const& service)
            {
                if (service != "nginx" && service != "nginx.service")
                    return {{.text = "-- No entries --"}};
                return {
                    {.text = "Jan 01 06:25:02 web-1 systemd[1]: Reloading nginx.service - A high performance web "
                             "server..."},
                    {.text = "Jan 01 06:25:02 web-1 nginx[48211]: signal process started"},
                    {.text = "Jan 01 06:25:02 web-1 systemd[1]: Reloaded nginx.service - A high performance web "
                             "server."},
                };
            }

            std::map<std::string, std::string> branches_{
                {"main", "4f1c2ab [origin/main] Add a health check endpoint"},
                {"rate-limit", "9e07d31 [origin/rate-limit: ahead 2] Count requests per address"},
            };
            std::string current_{"main"};
        };

        Nui::ElementRenderer commandPreview(Snippet const& snippet)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            if (!snippet.placeholder)
                return span{class_ = "cmds-preview"}(snippet.command);
            auto const name = marker(*snippet.placeholder);
            auto const position = snippet.command.find(name);
            return span{
                class_ = "cmds-preview"
            }(text{snippet.command.substr(0u, position)}(),
                span{class_ = "cmds-variable"}(name),
                text{snippet.command.substr(position + name.size())}());
        }

        Nui::ElementRenderer toolbar()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "cmds-toolbar app-part", "aria-hidden"_attr = "true"}(
                div{class_ = "cmds-search-box"}(
                    Ui5Icons::search(),
                    span{class_ = "cmds-search app-excerpt__placeholder"}("Search snippets...")
                ),
                span{class_ = "cmds-button"}(Ui5Icons::copy(), span{}("Copy all")),
                span{class_ = "cmds-button"}(Ui5Icons::paste(), span{}("Import")),
                span{class_ = "cmds-button cmds-button-primary"}(Ui5Icons::add(), span{}("New snippet"))
            );
            // clang-format on
        }
    }

    struct SnippetsExcerpt::Implementation
    {
        Nui::Observed<std::vector<Snippet>> library{snippets()};
        Nui::Observed<std::string> selection{folders.front()};
        Nui::Observed<std::string> selectedTag{};
        /**
         * @brief The one whose placeholder is asked for.
         */
        Nui::Observed<std::optional<Snippet>> asked{};
        Nui::Observed<std::string> value{};
        Nui::Observed<std::vector<TerminalLine>> lines{
            std::vector<TerminalLine>{{.text = "Last login: Fri Jan  1 06:26:11 2027 from 192.0.2.10"}}
        };
        Nui::Observed<std::string> typed{};
        Nui::Observed<std::string> announcement{};
        Nui::val content{Nui::val::undefined()};
        Server server{};
        Browser::Timer focusLater{};

        void insert(std::string const& command)
        {
            typed = command;
            announcement = fmt::format("Inserted: {}", command);
        }

        void run(std::string const& command)
        {
            constexpr std::size_t most = 60u;
            auto const output = server.run(command);
            auto shown = lines.value();
            shown.push_back({.text = command, .isCommand = true});
            shown.insert(shown.end(), output.begin(), output.end());
            if (shown.size() > most)
                shown.erase(shown.begin(), shown.end() - static_cast<std::ptrdiff_t>(most));
            lines = std::move(shown);
            typed = std::string{};
            announcement = fmt::format("{}: {}", command, output.front().text);
        }

        void ask(Snippet const& snippet)
        {
            value = snippet.placeholder->suggestion;
            asked = snippet;
            // Without a mouse the field would open the keyboard of the phone over the picture.
            focusSoon(
                Nui::val::global("window")
                        .call<Nui::val>("matchMedia", std::string{"(hover: hover)"})["matches"]
                        .as<bool>()
                    ? ".cmds-variable-field input"
                    : ".cmds-editor .cmds-button-primary"
            );
        }

        void stopAsking()
        {
            // The focus would be lost with the form, and the next Tab would leave the ride.
            focusSoon(fmt::format(".cmds-card[data-name='{}'] .cmds-run", asked.value()->name));
            asked = std::nullopt;
        }

        void focusSoon(std::string selector)
        {
            focusLater.start(
                0ms,
                [this, selector = std::move(selector)]()
                {
                    auto const target = content.call<Nui::val>("querySelector", selector);
                    if (target.isNull())
                        return;
                    auto options = Nui::val::object();
                    options.set("preventScroll", true);
                    target.call<void>("focus", options);
                }
            );
        }

        void submit(bool runsIt)
        {
            auto const command = fill(*asked.value(), value.value());
            stopAsking();
            if (runsIt)
                run(command);
            else
                insert(command);
        }

        void toggleFavorite(std::string const& name)
        {
            auto const position = std::ranges::find(library.value(), name, &Snippet::name);
            position->isFavorite = !position->isFavorite;
            library.modify();
        }

        Nui::ElementRenderer
        folder(std::string const& name, Nui::ElementRenderer icon, std::vector<Snippet> const& available)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            auto const count = std::ranges::count_if(
                available,
                [&name](Snippet const& snippet)
                {
                    return isIn(snippet, name);
                }
            );
            // clang-format off
            return button{
                class_ = Nui::observe(selection).generate([name](std::string const& selected) -> std::string {
                    return selected == name ? "cmds-folder cmds-folder-selected" : "cmds-folder";
                }),
                type = "button",
                "aria-pressed"_attr = Nui::observe(selection).generate(
                    [name](std::string const& selected) -> std::string {
                        return selected == name ? "true" : "false";
                    }
                ),
                onClick = [this, name]() {
                    selectedTag = std::string{};
                    selection = name;
                },
            }(
                std::move(icon),
                span{class_ = "cmds-folder-name"}(name),
                span{class_ = "cmds-folder-trailing"}(
                    span{class_ = "cmds-folder-count"}(std::to_string(count))
                )
            );
            // clang-format on
        }

        Nui::ElementRenderer sidebar(std::vector<Snippet> const& available)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            std::vector<Nui::ElementRenderer> entries{
                folder(all, Ui5Icons::list(), available),
                folder(favorites, Ui5Icons::favorite(), available),
                div{class_ = "cmds-sidebar-separator"}(),
            };
            for (auto const* const name : folders)
                entries.push_back(folder(name, Ui5Icons::folder(), available));
            entries.push_back(folder("Unfiled", Ui5Icons::inbox(), available));
            // clang-format off
            return div{class_ = "cmds-sidebar"}(
                div{class_ = "cmds-folder-list"}(
                    Nui::range(std::move(entries)),
                    [](long long, Nui::ElementRenderer const& entry) -> Nui::ElementRenderer {
                        return entry;
                    }
                ),
                span{class_ = "cmds-new-folder app-part", "aria-hidden"_attr = "true"}(
                    Ui5Icons::add(), span{}("New folder")
                ),
                span{class_ = "cmds-new-folder cmds-more-folders app-part", "aria-hidden"_attr = "true"}(
                    Ui5Icons::grid(), span{}("More folders")
                )
            );
            // clang-format on
        }

        std::vector<std::string> shownTags() const
        {
            std::vector<std::string> tags{};
            for (auto const& snippet : library.value())
            {
                if (isIn(snippet, selection.value()))
                    tags.push_back(snippet.tag);
            }
            std::ranges::sort(tags);
            auto const repeated = std::ranges::unique(tags);
            tags.erase(repeated.begin(), repeated.end());
            return tags;
        }

        Nui::ElementRenderer tagList()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "script-nui-pill-list"}(
                Nui::range(shownTags()),
                [this](long long, std::string const& tag) -> Nui::ElementRenderer {
                    auto const isSelected = selectedTag.value() == tag ? "true" : "false";
                    return button{
                        class_ = "script-nui-pill",
                        type = "button",
                        "data-clickable"_attr = "true",
                        "data-selected"_attr = isSelected,
                        "aria-pressed"_attr = isSelected,
                        onClick = [this, tag]() {
                            selectedTag = selectedTag.value() == tag ? std::string{} : tag;
                        },
                    }(span{class_ = "script-nui-pill-label"}(tag));
                }
            );
            // clang-format on
        }

        Nui::ElementRenderer card(Snippet const& snippet)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            auto const start = [this, snippet](bool runsIt)
            {
                if (snippet.placeholder)
                    ask(snippet);
                else if (runsIt)
                    run(snippet.command);
                else
                    insert(snippet.command);
            };
            // clang-format off
            return div{class_ = "cmds-card", "data-name"_attr = snippet.name}(
                div{class_ = "cmds-card-header"}(
                    span{class_ = "cmds-card-name"}(snippet.name),
                    div{class_ = "cmds-card-actions"}(
                        button{
                            class_ = snippet.isFavorite ? "cmds-action cmds-action-active cmds-action-favorited"
                                                        : "cmds-action",
                            type = "button",
                            "aria-label"_attr = fmt::format("{}: favorite", snippet.name),
                            "aria-pressed"_attr = snippet.isFavorite ? "true" : "false",
                            onClick = [this, name = snippet.name]() {
                                toggleFavorite(name);
                            },
                        }(snippet.isFavorite ? Ui5Icons::favorite() : Ui5Icons::unfavorite())
                    )
                ),
                commandPreview(snippet),
                div{class_ = "cmds-card-footer"}(
                    div{class_ = "cmds-card-tags"}(span{class_ = "cmds-tag"}(snippet.tag)),
                    div{class_ = "cmds-card-meta"}(
                        snippet.placeholder
                            ? Nui::ElementRenderer{span{class_ = "cmds-parameter-count"}("1 param")}
                            : Nui::nil(),
                        div{class_ = "cmds-card-buttons"}(
                            button{
                                class_ = "cmds-insert",
                                type = "button",
                                "aria-label"_attr = fmt::format("Insert {}", snippet.name),
                                onClick = [start]() {
                                    start(false);
                                },
                            }(Ui5Icons::paste(), span{}("Insert")),
                            button{
                                class_ = "cmds-run",
                                type = "button",
                                "aria-label"_attr = fmt::format("Run {}", snippet.name),
                                onClick = [start]() {
                                    start(true);
                                },
                            }(Ui5Icons::media_play(), span{}("Run"))
                        )
                    )
                )
            );
            // clang-format on
        }

        // All and the favorites are grouped by folder.
        Nui::ElementRenderer grid()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            auto const isGrouped = selection.value() == all || selection.value() == favorites;
            std::vector<Nui::ElementRenderer> cards{};
            std::string group{};
            for (auto const& snippet : library.value())
            {
                if (!isIn(snippet, selection.value()) ||
                    (!selectedTag.value().empty() && snippet.tag != selectedTag.value()))
                    continue;
                if (isGrouped && snippet.folder != group)
                    cards.push_back(div{class_ = "cmds-group-header"}(snippet.folder));
                group = snippet.folder;
                cards.push_back(card(snippet));
            }
            if (cards.empty())
                return div{class_ = "cmds-empty"}("No snippets here yet.");
            return div{
                class_ = "cmds-grid"
            }(Nui::range(std::move(cards)),
                [](long long, Nui::ElementRenderer const& shown) -> Nui::ElementRenderer
                {
                    return shown;
                });
        }

        Nui::ElementRenderer form(Snippet const& snippet)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::label;

            // clang-format off
            return div{class_ = "cmds-editor-backdrop"}(
                div{class_ = "cmds-editor cmds-variable-form"}(
                    div{class_ = "cmds-editor-title"}("Fill Variables"),
                    div{class_ = "cmds-variable-fields"}(
                        div{class_ = "cmds-variable-field"}(
                            label{"for"_attr = "snippet-placeholder"}(snippet.placeholder->name),
                            input{
                                id = "snippet-placeholder",
                                type = "text",
                                "autocomplete"_attr = "off",
                                "autocapitalize"_attr = "off",
                                "spellcheck"_attr = "false",
                                "value"_prop = value.value(),
                                onInput = [this](Nui::val event) {
                                    value = event["target"]["value"].as<std::string>();
                                },
                                onKeyDown = [this](Nui::val event) {
                                    auto const key = event["key"].as<std::string>();
                                    if (key == "Enter" && !value.value().empty())
                                        submit(true);
                                    else if (key == "Escape")
                                        stopAsking();
                                },
                            }()
                        )
                    ),
                    div{class_ = "cmds-variable-preview"}(
                        Nui::observe(value).generate([snippet](std::string const& filled) {
                            return fill(snippet, filled);
                        })
                    ),
                    div{class_ = "cmds-editor-buttons"}(
                        button{
                            class_ = "cmds-button",
                            type = "button",
                            onClick = [this]() {
                                submit(false);
                            },
                        }("Insert"),
                        button{
                            class_ = "cmds-button cmds-button-primary",
                            type = "button",
                            disabled = Nui::observe(value).generate([](std::string const& filled) {
                                return filled.empty();
                            }),
                            onClick = [this]() {
                                submit(true);
                            },
                        }("Run"),
                        button{
                            class_ = "cmds-button",
                            type = "button",
                            onClick = [this]() {
                                stopAsking();
                            },
                        }("Cancel")
                    )
                )
            );
            // clang-format on
        }
    };

    SnippetsExcerpt::SnippetsExcerpt()
        : impl_{std::make_unique<Implementation>()}
    {}
    SnippetsExcerpt::~SnippetsExcerpt() = default;

    Nui::ElementRenderer SnippetsExcerpt::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{
            class_ = "app-excerpt__panel",
            reference.onMaterialize([impl = impl_.get()](Nui::val element) {
                impl->content = element;
            })
        }(
            AppParts::tabBar({"Command Snippets", "Command History"}),
            div{class_ = "command-snippets-panel"}(
                div{class_ = "cmds-sidebar-host"}(
                    Nui::observe(impl_->library),
                    [impl = impl_.get()](std::vector<Snippet> const& available) -> Nui::ElementRenderer {
                        return impl->sidebar(available);
                    }
                ),
                div{class_ = "cmds-main"}(
                    toolbar(),
                    div{class_ = "app-excerpt__tags"}(
                        Nui::observe(impl_->library, impl_->selection, impl_->selectedTag),
                        [impl = impl_.get()]() -> Nui::ElementRenderer {
                            return impl->tagList();
                        }
                    ),
                    div{class_ = "cmds-grid-host"}(
                        Nui::observe(impl_->library, impl_->selection, impl_->selectedTag),
                        [impl = impl_.get()]() -> Nui::ElementRenderer {
                            return impl->grid();
                        }
                    )
                ),
                div{class_ = "cmds-variable-form-host"}(
                    Nui::observe(impl_->asked),
                    [impl = impl_.get()](std::optional<Snippet> const& asked) -> Nui::ElementRenderer {
                        return asked ? impl->form(*asked) : Nui::nil();
                    }
                )
            ),
            AppParts::terminalToolbar(),
            span{class_ = "app-excerpt__terminal"}(
                terminalScreen(
                    {.account = "demo@example.com", .directory = "~/api-server"}, impl_->lines, impl_->typed
                )
            ),
            p{class_ = "visually-hidden", role = "status"}(impl_->announcement)
        );
        // clang-format on
    }

    // It waits for a click.
    void SnippetsExcerpt::setRunning(bool)
    {}
}
