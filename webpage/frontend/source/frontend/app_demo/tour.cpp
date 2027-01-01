#include <frontend/app_demo/demo_data.hpp>
#include <frontend/app_demo/tour.hpp>

#include <fmt/format.h>

#include <string>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        using namespace std::chrono_literals;
        using Kind = TourAction::Kind;

        /** @brief Only the session in front, the others stay in the document. */
        const std::string session{".terminal-session-visible "};

        /** @brief Another transfer may have to end first. */
        constexpr std::chrono::milliseconds transferTimeout = 40s;
        /** @brief The editor is loaded with its first document. */
        constexpr std::chrono::milliseconds editorTimeout = 30s;

        constexpr int leftColumn = 0;
        constexpr int rightColumn = 1;

        Target item(int column, std::string name)
        {
            return {.selector = ".nui-file-grid-item-icons", .text = std::move(name), .column = column};
        }

        Target favorite(int column, std::string name)
        {
            return {.selector = ".nui-file-grid-places-item", .text = std::move(name), .column = column};
        }

        /** @brief The button that names the computer a column shows. */
        Target origin(int column, std::string name = {})
        {
            return {
                .selector = ".nui-file-grid-path-bar .nui-file-grid-origin-chip",
                .text = std::move(name),
                .column = column,
            };
        }

        Target files(int column)
        {
            return {.selector = ".nui-file-grid-icons", .column = column};
        }

        Target menuItem(std::string label)
        {
            return {
                .selector =
                    ".script-nui-popup-menu:not(.script-nui-popup-menu--measuring) .script-nui-popup-menu__item",
                .text = std::move(label),
                .textIn = ".script-nui-popup-menu__label",
            };
        }

        Target dialogButton(std::string const& name)
        {
            return {.selector = "dialog#ConfirmDialog[open] #ConfirmDialog_" + name};
        }

        TourAction click(Target target)
        {
            return {.kind = Kind::Click, .target = std::move(target)};
        }

        TourAction type(std::string text)
        {
            return {.kind = Kind::Type, .text = std::move(text)};
        }

        TourAction waitFor(Target target)
        {
            return {.kind = Kind::WaitFor, .target = std::move(target)};
        }

        /** @brief Skipped right away when the target is not there. */
        TourAction clickIfThere(Target target)
        {
            auto action = click(std::move(target));
            action.onlyWith = action.target;
            action.patience = 0ms;
            return action;
        }

        TourAction waitFor(Target target, std::chrono::milliseconds timeout)
        {
            return {.kind = Kind::WaitFor, .target = std::move(target), .timeout = timeout};
        }

        Target panelTab(std::string const& title)
        {
            return {.selector = session + ".lm-TabBar-tab", .text = title, .textIn = ".lm-TabBar-tabLabel"};
        }

        Target editorMode(std::string name)
        {
            return {.selector = session + "[data-class=document-editor-modes] button", .text = std::move(name)};
        }

        Target serverSelect(std::string name = {})
        {
            return {
                .selector = ".toolbar > .script-nui-select",
                .text = std::move(name),
                .textIn = ".script-nui-select-prefix + span",
            };
        }

        Target selectOption(std::string name)
        {
            return {.selector = ".script-nui-select-popover div[data-index]", .text = std::move(name)};
        }

        TourAction confirmIfAsked()
        {
            auto action = click(dialogButton("yes"));
            action.onlyWith = action.target;
            return action;
        }

        std::vector<TourAction> showOrigin(int column, std::string const& name)
        {
            auto open = click(origin(column));
            open.unless = {origin(column, name)};
            auto pick = click({
                .selector = ".nui-file-grid-origin-menu-item:not(:disabled)",
                .text = name,
                .textIn = ".nui-file-grid-origin-menu-item-label",
                .column = column,
            });
            pick.unless = {origin(column, name)};
            return {std::move(open), std::move(pick), waitFor(origin(column, name))};
        }

        std::vector<TourAction> joined(std::initializer_list<std::vector<TourAction>> parts)
        {
            std::vector<TourAction> actions{};
            for (auto const& part : parts)
                actions.insert(actions.end(), part.begin(), part.end());
            return actions;
        }

        /** @brief Both columns with icons, with the places beside them and without a search. */
        std::vector<TourAction> showExplorer()
        {
            std::vector<TourAction> actions{
                click(panelTab("File Explorer")),
                clickIfThere({.selector = session + ".nui-file-grid-head-end button[title='Two Sides']"}),
            };
            for (const auto column : {leftColumn, rightColumn})
            {
                auto showPlaces = click({.selector = ".nui-file-grid-head-tools > button", .column = column});
                showPlaces.unless = {{.selector = ".nui-file-grid-places-item", .column = column}};
                auto openView = click({.selector = "button[id^='nfe-view']", .column = column});
                openView.unless = {files(column)};
                auto pickIcons = click(menuItem("Icons"));
                pickIcons.unless = {files(column)};
                auto clearSearch = clickIfThere({
                    .selector = ".nui-file-grid-filter input:not(:placeholder-shown)",
                    .column = column,
                });
                clearSearch.kind = Kind::Clear;
                for (auto* const action : {&showPlaces, &openView, &pickIcons, &clearSearch})
                    actions.push_back(std::move(*action));
            }
            return actions;
        }

        /** @brief The operation queue in front and running. */
        std::vector<TourAction> showQueue()
        {
            return {
                clickIfThere(panelTab("Operation Queue")),
                clickIfThere({.selector = session + ".opq-controls > button", .text = "Continue"}),
            };
        }

        /** @brief Closes what an earlier step or a person left open over the session. */
        std::vector<TourAction> closeDialogs()
        {
            std::vector<TourAction> actions{};
            // A question may have been asked on top of another dialog.
            constexpr int layers = 2;
            for (int layer = 0; layer != layers; ++layer)
            {
                for (auto const* const answer : {"cancel", "no", "ok"})
                    actions.push_back(
                        clickIfThere({.selector = fmt::format("dialog[open] button[id$='_{}']", answer)})
                    );
            }
            actions.push_back(clickIfThere({.selector = session + ".sync-dialog-header button[title='Close']"}));
            actions.push_back(clickIfThere({.selector = ".settings-page-header > button.script-nui-button"}));
            return actions;
        }

        std::vector<TourAction> openSession()
        {
            auto openList = click(serverSelect());
            openList.unless = {serverSelect(demoSession)};
            auto pickServer = click(selectOption(demoSession));
            pickServer.unless = {serverSelect(demoSession)};
            return {
                std::move(openList),
                std::move(pickServer),
                click({.selector = ".toolbar > button", .text = "Connect"}),
                waitFor({.selector = session + ".nui-file-grid-path-bar"}),
            };
        }
    }

    std::vector<TourAction> completeActions(TourStep const& step)
    {
        if (!step.panel)
            return joined({closeDialogs(), step.actions});
        auto connecting = openSession();
        for (auto& action : connecting)
            action.unless.push_back(*step.panel);
        return joined({closeDialogs(), connecting, step.actions});
    }

    Target layoutSelect()
    {
        return {.selector = ".toolbar > .script-nui-button ~ .script-nui-select"};
    }

    Target layoutOption()
    {
        return selectOption(demoLayout);
    }

    std::vector<TourStep> tourSteps()
    {
        auto leaveHex = click(editorMode("Text"));
        leaveHex.onlyWith = Target{.selector = session + ".document-editor .hex-view-frame"};
        leaveHex.patience = 300ms;

        std::vector<TourStep> steps{};
        steps.push_back({
            .name = "connect",
            .title = "Connect",
            .text = "The server is picked in the toolbar. Connect opens a session with a terminal, the files of both "
                    "sides and the operation queue.",
            .pictureDescription = "The window of the app after connecting to demo-server.",
            .milestone = Milestone::Connected,
            .actions = openSession(),
        });
        steps.push_back({
            .name = "upload",
            .title = "Upload a file",
            .text = "photos.zip is selected and dragged to the remote column. The operation queue shows the progress "
                    "and the speed.",
            .pictureDescription =
                "The files of both sides, and the operation queue with a running and a finished upload.",
            .milestone = Milestone::UploadedFile,
            .actions = joined({
                showQueue(),
                showExplorer(),
                showOrigin(leftColumn, "Local"),
                showOrigin(rightColumn, "Remote"),
                {
                    click(favorite(leftColumn, "website")),
                    click(favorite(rightColumn, "website")),
                    {
                        .kind = Kind::Drag,
                        .target = item(leftColumn, "photos.zip"),
                        .destination = files(rightColumn),
                        .text = "photos.zip",
                    },
                    confirmIfAsked(),
                    confirmIfAsked(),
                    waitFor(item(rightColumn, "photos.zip"), transferTimeout),
                },
            }),
            .panel = panelTab("File Explorer"),
        });
        steps.push_back({
            .name = "terminal",
            .title = "Run a command",
            .text = "The terminal uses the same SSH connection as the file explorer. The command du -sh * lists the "
                    "sizes of everything in the folder of the website.",
            .pictureDescription = "The terminal with the sizes of everything in the website folder.",
            .milestone = Milestone::RanCommand,
            .actions =
                {
                    click(panelTab("Terminal")),
                    click({.selector = session + ".terminal-channel .xterm-screen"}),
                    {.kind = Kind::Interrupt},
                    type("cd /var/www/website\r"),
                    type("du -sh *\r"),
                },
            .panel = panelTab("Terminal"),
        });
        steps.push_back({
            .name = "server-copy",
            .title = "Copy on the server",
            .text = "With both columns on Remote, a selected folder is dragged to another place on the server and the "
                    "question is answered with Copy. The server copies it itself, nothing is downloaded.",
            .pictureDescription = "Both columns show the server, and the operation queue copies a folder on it.",
            .milestone = Milestone::CopiedOnServer,
            .actions = joined({
                showQueue(),
                showExplorer(),
                showOrigin(leftColumn, "Remote"),
                showOrigin(rightColumn, "Remote"),
                {
                    click(favorite(leftColumn, "website")),
                    click(favorite(rightColumn, "website")),
                    {.kind = Kind::DoubleClick, .target = item(rightColumn, "backups")},
                    waitFor(item(rightColumn, "2026-12.tar.gz")),
                    {
                        .kind = Kind::Drag,
                        .target = item(leftColumn, "images"),
                        .destination = files(rightColumn),
                        .text = "images",
                    },
                    click({.selector = "dialog#ConfirmDialog[open] button", .text = "Copy"}),
                    confirmIfAsked(),
                    waitFor(item(rightColumn, "images"), transferTimeout),
                },
            }),
            .panel = panelTab("File Explorer"),
        });
        steps.push_back({
            .name = "editor",
            .title = "Open a file in the editor",
            .text = "A double click opens index.html as text. The same document can also be shown as raw text and in "
                    "hex.",
            .pictureDescription = "index.html from the server in the hex view of the editor.",
            .milestone = Milestone::OpenedDocument,
            .actions = joined({
                showExplorer(),
                showOrigin(rightColumn, "Remote"),
                {
                    click(favorite(rightColumn, "website")),
                    {.kind = Kind::DoubleClick, .target = item(rightColumn, "index.html")},
                    waitFor(editorMode("Text"), editorTimeout),
                    // The document may still be open from the last time.
                    leaveHex,
                    waitFor({.selector = session + ".document-editor .view-line span[class^=mtk]"}, editorTimeout),
                    {.kind = Kind::Pause, .pause = 900ms},
                    click(editorMode("Hex")),
                    {.kind = Kind::Pause, .pause = 600ms},
                },
            }),
            .panel = panelTab("File Explorer"),
        });
        steps.push_back({
            .name = "synchronize",
            .title = "Compare both folders",
            .text =
                "The folder website is selected in both columns, then Synchronize is picked in the context menu. The "
                "dialog lists what is different. Nothing is transferred before that is confirmed.",
            .pictureDescription =
                "The synchronize dialog with the differences between the local and the remote folder.",
            .milestone = Milestone::ComparedFolders,
            .actions = joined({
                showExplorer(),
                showOrigin(leftColumn, "Local"),
                showOrigin(rightColumn, "Remote"),
                {
                    click(favorite(leftColumn, "Home")),
                    click(item(leftColumn, "website")),
                    click(favorite(rightColumn, "website")),
                    waitFor(item(rightColumn, "index.html")),
                    {.kind = Kind::DoubleClick, .target = item(rightColumn, "..")},
                    click(item(rightColumn, "website")),
                    {.kind = Kind::ContextMenu, .target = item(rightColumn, "website")},
                    click(menuItem("Synchronize...")),
                    waitFor({.selector = session + ".sync-dialog .sync-footer-summary"}),
                },
            }),
            .panel = panelTab("File Explorer"),
        });
        return steps;
    }
}
