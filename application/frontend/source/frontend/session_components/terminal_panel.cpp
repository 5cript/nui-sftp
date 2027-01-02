#include <frontend/session_components/terminal_panel.hpp>
#include <frontend/test_injections.hpp>

#include <frontend/session/session_helpers.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/terminal/frontend_session_manager.hpp>
#include <frontend/notifications.hpp>
#include <persistence/state_holder.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>

#include <script-nui-components/button.hpp>

#include <ui5-sap-icons/icons/save.hpp>
#include <ui5-sap-icons/icons/copy.hpp>
#include <ui5-sap-icons/icons/document-text.hpp>

#include <fmt/format.h>
#include <fmt/ranges.h>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/api/console.hpp>
#include <nui/frontend/api/mouse_event.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/filesystem/file_dialog.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <algorithm>
#include <chrono>
#include <expected>
#include <filesystem>
#include <functional>
#include <ranges>
#include <string>
#include <unordered_map>
#include <utility>

using namespace Nui;
using namespace Nui::Elements;
using namespace Nui::Attributes;

struct TerminalPanel::Implementation
{
    Persistence::StateHolder* stateHolder;
    ConfirmDialog* confirmDialog;
    Nui::Observed<std::unique_ptr<FrontendSessionManager>>* frontendSessionManager;
    Persistence::SessionOptions const* engineOptions;
    std::string sessionLayoutId;

    std::string lostConnectionText;
    std::vector<std::string> savedContents;
    std::function<void()> onReconnectRequested;
    std::function<void()> onCloseSelfRequested;

    /** @brief A terminal and the element its tab shows. */
    struct Terminal
    {
        Ids::TerminalId id;
        /** @brief What it shows once its channel is open. */
        std::string restoredText{};
        /** @brief nullptr while the element is made. */
        std::shared_ptr<Nui::Dom::Element> element{};
        std::optional<Ids::ChannelId> channelId{};
        /** @brief Why the terminal was refused while its element was made. */
        std::optional<std::string> refusal{};
    };

    Nui::Observed<Persistence::TerminalOptions> options;
    std::vector<Terminal> terminals{};
    std::unordered_map<Ids::ChannelId, LocalShellMeta, Ids::IdHash> localShellMeta;
    /** @brief The local shells that ended and whose tabs are still there. */
    std::vector<Ids::ChannelId> endedLocalShells{};

    explicit Implementation(Params&& params)
        : stateHolder{params.stateHolder}
        , confirmDialog{params.confirmDialog}
        , frontendSessionManager{params.frontendSessionManager}
        , engineOptions{params.engineOptions}
        , sessionLayoutId{std::move(params.sessionLayoutId)}
        , lostConnectionText{std::move(params.lostConnectionText)}
        , savedContents{std::move(params.savedContents)}
        , onReconnectRequested{std::move(params.onReconnectRequested)}
        , onCloseSelfRequested{std::move(params.onCloseSelfRequested)}
        , options{engineOptions->terminalOptions.value()}
    {}

    Terminal* findTerminal(Ids::TerminalId const& id)
    {
        const auto found = std::ranges::find(terminals, id, &Terminal::id);
        return found == terminals.end() ? nullptr : &*found;
    }

    void removeTerminal(Ids::TerminalId const& id)
    {
        std::erase_if(
            terminals,
            [&id](Terminal const& terminal)
            {
                return terminal.id == id;
            }
        );
    }

    /**
     * @brief Makes the element of a new terminal with @p makeRenderer, which gets its id. The creation of its channel
     *        may be refused within that.
     * @return The element, or why the terminal was refused.
     */
    std::expected<Nui::val, std::string>
    add(std::string restoredText, std::function<Nui::ElementRenderer(Ids::TerminalId const&)> const& makeRenderer)
    {
        const auto id = Ids::generateTerminalId();
        terminals.push_back({.id = id, .restoredText = std::move(restoredText)});
        auto element = Nui::Dom::makeStandaloneElement(makeRenderer(id));
        auto* const terminal = findTerminal(id);
        if (!terminal)
            return std::unexpected{std::string{"The terminal closed while it was made"}};
        if (terminal->refusal)
        {
            auto refusal = *std::move(terminal->refusal);
            removeTerminal(id);
            return std::unexpected{std::move(refusal)};
        }
        terminal->element = element;
        return element->val();
    }

    /**
     * @brief Writes what the terminal showed in the session before this one, and that the connection is lost if it is.
     */
    void showRestored(Ids::ChannelId const& channelId, std::string const& restoredText)
    {
        auto* const manager = frontendSessionManager->value().get();
        auto* const channel = manager ? manager->channel(channelId) : nullptr;
        if (!channel)
            return;
        channel->replayContent(restoredText);
        if (!lostConnectionText.empty())
            channel->write(lostConnectionText, false);
    }
};

namespace
{
    /** @brief A lost connection ends its channels before it is reported itself. */
    constexpr std::chrono::milliseconds closeDelay{100};
    /** @brief The same for a channel that could not be opened, nobody waits for its tab to go. */
    constexpr std::chrono::milliseconds creationFailureDelay{1000};

    void afterDelay(std::chrono::milliseconds delay, std::function<void()> callback)
    {
        Nui::val::global("setTimeout")(Nui::bind(std::move(callback)), Nui::val{static_cast<int>(delay.count())});
    }

    /**
     * @brief Renders the per-terminal toolbar row (identity icon on the left,
     *        save / copy / copy-plain action buttons on the right).  Shared by
     *        all three channel factories.
     */
    Nui::ElementRenderer renderTerminalToolbar(
        TerminalPanel& self,
        Nui::ElementRenderer identityIcon,
        std::shared_ptr<std::optional<Ids::ChannelId>> channelIdCell,
        std::string const& terminalBackgroundColor
    )
    {
        namespace Snc = ScriptNuiComponents;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // Darken the xterm background 18% for a distinct toolbar strip that
        // works on light and dark themes.
        const std::string barBg = terminalBackgroundColor.empty()
            ? std::string{"#1a1a1a"}
            : fmt::format("color-mix(in srgb, {} 82%, black 18%)", terminalBackgroundColor);

        return div{
            class_ = "terminal-toolbar",
            style = fmt::format("background-color: {};", barBg),
        }(
            span{class_ = "terminal-toolbar__identity"}(std::move(identityIcon)),
            span{class_ = "terminal-toolbar__spacer"}(),
            span{class_ = "terminal-toolbar__actions"}(
                Snc::button({
                    .icon = Ui5Icons::save(),
                    .attributes = {
                        Nui::Attributes::title = language->get("terminalPanel", "saveToFile"),
                        onClick = [&self, channelIdCell](Nui::WebApi::MouseEvent e) {
                            e.stopPropagation();
                            if (channelIdCell && *channelIdCell)
                                self.saveChannelToFile(**channelIdCell);
                        },
                    },
                    .styleVariant = Snc::StyleVariant::Transparent,
                }),
                Snc::button({
                    .icon = Ui5Icons::copy(),
                    .attributes = {
                        Nui::Attributes::title = language->get("terminalPanel", "copyFormatted"),
                        onClick = [&self, channelIdCell](Nui::WebApi::MouseEvent e) {
                            e.stopPropagation();
                            if (channelIdCell && *channelIdCell)
                                self.copyChannelToClipboard(**channelIdCell);
                        },
                    },
                    .styleVariant = Snc::StyleVariant::Transparent,
                }),
                Snc::button({
                    .icon = Ui5Icons::document_text(),
                    .attributes = {
                        Nui::Attributes::title = language->get("terminalPanel", "copyPlain"),
                        onClick = [&self, channelIdCell](Nui::WebApi::MouseEvent e) {
                            e.stopPropagation();
                            if (channelIdCell && *channelIdCell)
                                self.copyChannelToClipboardPlain(**channelIdCell);
                        },
                    },
                    .styleVariant = Snc::StyleVariant::Transparent,
                })
            )
        );
    }

    /**
     * @brief A save of all terminals: what is left to write and what was written.
     */
    struct TerminalSave
    {
        std::filesystem::path directory;
        std::vector<std::string> contents;
        SessionInternal::NumberedSaves plan;
    };

    void reportTerminalSave(TerminalSave const& save)
    {
        const auto directory = save.directory.generic_string();
        const auto failureLine = [](SessionInternal::NumberedSaves::Failure const& failure)
        {
            const auto key = failure.noFreeName ? "terminalNoFreeName" : "terminalWriteFailed";
            return formatWithArguments(
                language->get("terminalPanel", key), {std::to_string(failure.content + 1), failure.name}
            );
        };
        const auto failures =
            fmt::format("{}", fmt::join(save.plan.failures() | std::views::transform(failureLine), "\n"));
        const auto written = fmt::format("{}", fmt::join(save.plan.written(), ", "));

        if (save.plan.failures().empty())
            return Notifications::success(
                formatWithArguments(language->get("terminalPanel", "savedTerminals"), {directory, written})
            );
        if (save.plan.written().empty())
            return Notifications::error(
                formatWithArguments(language->get("terminalPanel", "noTerminalSaved"), {directory, failures})
            );
        Notifications::error(
            formatWithArguments(language->get("terminalPanel", "terminalsNotSaved"), {directory, written, failures})
        );
    }

    void writeNextTerminal(std::shared_ptr<TerminalSave> save)
    {
        const auto attempt = save->plan.next();
        if (!attempt)
            return reportTerminalSave(*save);
        SessionInternal::writeChannelContentToNewFile(
            save->directory / attempt->name,
            save->contents[attempt->content],
            [save](SessionInternal::WriteOutcome outcome)
            {
                save->plan.record(outcome);
                writeNextTerminal(save);
            }
        );
    }

    /**
     * @brief Writes each channel's content to {stem}_{index}{extension} next to @p file, skipping names that exist,
     *        and tells the user which names were written and which contents were not saved.
     */
    void saveTerminalContents(std::filesystem::path const& file, std::vector<std::string> contents)
    {
        if (contents.empty())
            return;
        const auto contentCount = contents.size();
        writeNextTerminal(std::make_shared<TerminalSave>(TerminalSave{
            .directory = file.parent_path(),
            .contents = std::move(contents),
            .plan = SessionInternal::NumberedSaves{file.stem().string(), file.extension().string(), contentCount},
        }));
    }
}

TerminalPanel::TerminalPanel(Params params)
    : impl_{std::make_unique<Implementation>(std::move(params))}
{}
TerminalPanel::~TerminalPanel() = default;
TerminalPanel::TerminalPanel(TerminalPanel&&) = default;
TerminalPanel& TerminalPanel::operator=(TerminalPanel&&) = default;

Nui::val TerminalPanel::addTerminal(std::optional<std::string> restoredText)
{
    return elementOrUndefined(impl_->add(
        restoredText.value_or(std::string{}),
        [this, &restoredText](Ids::TerminalId const& id)
        {
            return makeChannelElement(id, restoredText);
        }
    ));
}

Nui::val TerminalPanel::addLocalShell(std::string const& shellName)
{
    return elementOrUndefined(impl_->add(
        {},
        [this, &shellName](Ids::TerminalId const& id)
        {
            return makeLocalShellChannelElement(id, shellName);
        }
    ));
}

Nui::val TerminalPanel::adoptLocalShell(LocalShellAdoption adoption)
{
    return elementOrUndefined(impl_->add(
        {},
        [this, &adoption](Ids::TerminalId const& id)
        {
            return makeAdoptedLocalShellChannelElement(id, std::move(adoption));
        }
    ));
}

Nui::val TerminalPanel::elementOrUndefined(std::expected<Nui::val, std::string> const& made)
{
    if (made)
        return *made;
    showCreationFailure(made.error());
    return Nui::val::undefined();
}

Nui::ElementRenderer
TerminalPanel::makeChannelElement(Ids::TerminalId const& terminalId, std::optional<std::string> restoredText)
{
    using Nui::Elements::div;

    // clang-format off
    return div{}(
        observe(*impl_->frontendSessionManager),
        [this, terminalId, restoredText = std::move(restoredText)]() -> Nui::ElementRenderer {
            const bool isLocalShellEngine =
                std::holds_alternative<Persistence::ExecutingSessionOptions>(impl_->engineOptions->engine);
            const std::string terminalBackgroundColor =
                (impl_->options->theme && impl_->options->theme->background)
                    ? *impl_->options->theme->background
                    : std::string{};
            // Shared cell that the toolbar closures read on click and that
            // onOpenChannel fills once the channel is actually created.
            auto channelIdCell = std::make_shared<std::optional<Ids::ChannelId>>(std::nullopt);

            return div{
                style = "height: 100%; width: 100%; display: flex; flex-direction: column;",
            }(
                renderTerminalToolbar(
                    *this,
                    SessionInternal::resolveIdentityIcon(impl_->engineOptions->icon, isLocalShellEngine),
                    channelIdCell,
                    terminalBackgroundColor
                ),
                div{
                    style = observe(impl_->options).generate([this](){
                        return fmt::format(
                            "flex: 1 1 auto; min-height: 0; width: 100%; background-color: {};",
                            impl_->options->theme && impl_->options->theme->background
                                ? *impl_->options->theme->background
                                : "#202020"
                        );
                    }),
                    TEST_ID("terminal")
                    class_ = "terminal-channel",
                    "data-terminalid"_attr = terminalId.value(),
                    reference.onMaterialize([this, terminalId, channelIdCell, restoredText](Nui::val element) {
                        Log::info("Channel terminal materialized");
                        if (!impl_->frontendSessionManager->value())
                            return;

                        auto onCreated = [this, terminalId, channelIdCell, restoredText](
                            std::optional<Ids::ChannelId> chId, std::string const& info
                        ) {
                            if (!chId)
                                return onCreationFailed(terminalId, info);
                            *channelIdCell = chId;
                            onOpened(terminalId, *chId);
                            impl_->showRestored(*chId, restoredText.value_or(std::string{}));
                        };

                        // Engine-specific per-call options: shell sessions spawn a process;
                        // SSH sessions carry no per-call options (state lives in the engine).
                        if (auto const* execOpts = std::get_if<Persistence::ExecutingSessionOptions>(&impl_->engineOptions->engine))
                        {
                            ExecutingChannelCreationOptions creationOptions;
                            creationOptions.executingOptions = *execOpts;
                            creationOptions.termios = impl_->engineOptions->termios.value();
                            creationOptions.takesFocus = !restoredText;
                            impl_->frontendSessionManager->value()->createChannel(
                                element,
                                *impl_->options,
                                creationOptions,
                                onCreated,
                                [this](Ids::ChannelId const& id) { onChannelLoss(id); }
                            );
                        }
                        else
                        {
                            ChannelCreationOptions creationOptions{};
                            creationOptions.takesFocus = !restoredText;
                            impl_->frontendSessionManager->value()->createChannel(
                                element,
                                *impl_->options,
                                creationOptions,
                                onCreated,
                                [this](Ids::ChannelId const& id) { onChannelLoss(id); }
                            );
                        }
                    })
                }()
            );
        }
    );
    // clang-format on
}

Nui::ElementRenderer
TerminalPanel::makeLocalShellChannelElement(Ids::TerminalId const& terminalId, std::string const& shellName)
{
    using Nui::Elements::div;

    // Resolve the saved shell's settings up-front. fullyResolve() fills in
    // Referenceable values (termios, terminalOptions, ...) from the top-level
    // state maps; the raw stateCache() leaves them default-constructed (for
    // termios that means every flag bit reads as cleared).
    auto state = impl_->stateHolder->stateCache().fullyResolve();
    auto iter = state.sessions.find(shellName);
    const bool found = (iter != state.sessions.end())
        && std::holds_alternative<Persistence::ExecutingSessionOptions>(iter->second.engine);
    if (!found)
    {
        Log::error("No saved shell named '{}' (or not a shell-type session)", shellName);
        // Emit a harmless placeholder contentPanelManager will keep the tab
        // frame but nothing spawns. The session itself is unaffected.
        return div{}();
    }

    // Capture the shell's settings by value: background color for the outer
    // wrapper, terminal options and termios for the channel itself. Non-reactive
    // to future settings changes, but the tab is short-lived (one shell process)
    // so a fresh open picks up any edits the user has made in between.
    const auto terminalOptions = iter->second.terminalOptions.value();
    const auto termios = iter->second.termios.value();
    const auto execOpts = std::get<Persistence::ExecutingSessionOptions>(iter->second.engine);
    const std::string backgroundColor =
        (terminalOptions.theme && terminalOptions.theme->background)
            ? *terminalOptions.theme->background
            : std::string{"#202020"};
    // The identity icon on the toolbar inherits the shell config's own icon
    // (matches the one shown in the + tab menu).  Captured here at open time.
    const std::string identityIconName = iter->second.icon;

    // clang-format off
    return div{}(
        observe(*impl_->frontendSessionManager),
        [this, terminalId, shellName, terminalOptions, termios, execOpts, backgroundColor, identityIconName]() -> Nui::ElementRenderer {
            auto channelIdCell = std::make_shared<std::optional<Ids::ChannelId>>(std::nullopt);
            return div{
                style = "height: 100%; width: 100%; display: flex; flex-direction: column;",
            }(
                renderTerminalToolbar(
                    *this,
                    SessionInternal::resolveIdentityIcon(identityIconName, /*isLocalShell=*/true),
                    channelIdCell,
                    backgroundColor
                ),
                div{
                    style = fmt::format("flex: 1 1 auto; min-height: 0; width: 100%; background-color: {};", backgroundColor),
                    TEST_ID("terminal")
                    class_ = "terminal-channel",
                    "data-terminalid"_attr = terminalId.value(),
                    reference.onMaterialize([this, terminalId, shellName, terminalOptions, termios, execOpts, channelIdCell](Nui::val element) {
                        Log::info("Local-shell channel terminal materialized");
                        if (!impl_->frontendSessionManager->value())
                            return;

                        // Rename only the Lumino tab (not the outer session title)
                        // and keep LocalShellMeta.cmdline fresh for the next session.
                        auto onProcessChange = [this](Ids::ChannelId const& channelId, std::string const& cmdline)
                        {
                            if (auto metaIter = impl_->localShellMeta.find(channelId);
                                metaIter != impl_->localShellMeta.end())
                                metaIter->second.cmdline = cmdline;

                            Nui::val::global("contentPanelManager")
                                .call<void>("renameTerminalById", impl_->sessionLayoutId, channelId.value(), cmdline);
                            Nui::globalEventContext.executeActiveEventsImmediately();
                        };

                        // Record shell metadata under the assigned ChannelId, for the
                        // LocalShellAdoption of the next session.  The
                        // captured settings snapshot the spawn-time values.
                        auto onCreated = [this, terminalId, shellName, terminalOptions, termios, execOpts, channelIdCell](
                                             std::optional<Ids::ChannelId> const& channelId,
                                             std::string const& info)
                        {
                            if (channelId)
                            {
                                *channelIdCell = channelId;
                                onOpened(terminalId, *channelId);
                                LocalShellMeta meta{
                                    .shellConfigName = shellName,
                                    .cmdline = {},
                                    .terminalOptions = terminalOptions,
                                    .termios = termios,
                                    .execOpts = execOpts,
                                };
                                impl_->localShellMeta.emplace(*channelId, std::move(meta));
                                return;
                            }
                            onCreationFailed(terminalId, info);
                        };

                        // Shell-specific terminalOptions its colour theme, font,
                        // cursor style etc. make each local-shell visibly distinguishable
                        // from the SSH terminal it sits next to.
                        impl_->frontendSessionManager->value()->createLocalShellChannel(
                            element,
                            terminalOptions,
                            execOpts,
                            termios,
                            std::move(onProcessChange),
                            std::move(onCreated),
                            [this](Ids::ChannelId const& id) { onChannelLoss(id); }
                        );
                    })
                }()
            );
        }
    );
    // clang-format on
}

Nui::ElementRenderer
TerminalPanel::makeAdoptedLocalShellChannelElement(Ids::TerminalId const& terminalId, LocalShellAdoption adoption)
{
    using Nui::Elements::div;

    const std::string backgroundColor =
        (adoption.terminalOptions.theme && adoption.terminalOptions.theme->background)
            ? *adoption.terminalOptions.theme->background
            : std::string{"#202020"};
    // Resolve the identity icon by looking up the shell config in persistence,
    // so the adopted terminal shows the same glyph the user configured.
    // Absent config (renamed / deleted since the snapshot was captured) is
    // fine resolveIdentityIcon falls back to a generic local-shell glyph.
    std::string identityIconName;
    {
        auto state = impl_->stateHolder->stateCache().fullyResolve();
        if (auto configIter = state.sessions.find(adoption.shellConfigName);
            configIter != state.sessions.end())
        {
            identityIconName = configIter->second.icon;
        }
    }

    // clang-format off
    return div{}(
        observe(*impl_->frontendSessionManager),
        [this, terminalId, adoption = std::move(adoption), backgroundColor, identityIconName]() -> Nui::ElementRenderer {
            // Process id is known up-front seed the cell so toolbar clicks
            // work the instant the element materializes.
            auto channelIdCell = std::make_shared<std::optional<Ids::ChannelId>>(adoption.processId);
            return div{
                style = "height: 100%; width: 100%; display: flex; flex-direction: column;",
            }(
                renderTerminalToolbar(
                    *this,
                    SessionInternal::resolveIdentityIcon(identityIconName, /*isLocalShell=*/true),
                    channelIdCell,
                    backgroundColor
                ),
                div{
                    style = fmt::format("flex: 1 1 auto; min-height: 0; width: 100%; background-color: {};", backgroundColor),
                    TEST_ID("terminal")
                    class_ = "terminal-channel",
                    "data-terminalid"_attr = terminalId.value(),
                    reference.onMaterialize([this, terminalId, adoption](Nui::val element) {
                        Log::info("Adopted local-shell channel terminal materialized");
                        if (!impl_->frontendSessionManager->value())
                            return;

                        auto onProcessChange = [this](Ids::ChannelId const& channelId, std::string const& cmdline)
                        {
                            if (auto metaIter = impl_->localShellMeta.find(channelId);
                                metaIter != impl_->localShellMeta.end())
                                metaIter->second.cmdline = cmdline;

                            Nui::val::global("contentPanelManager")
                                .call<void>("renameTerminalById", impl_->sessionLayoutId, channelId.value(), cmdline);
                            Nui::globalEventContext.executeActiveEventsImmediately();
                        };

                        // Before the channel opens: a loss until then hands the process to the next session too.
                        // cmdline is carried over, the process did not change during the disconnect.
                        impl_->localShellMeta.insert_or_assign(
                            adoption.processId,
                            LocalShellMeta{
                                .shellConfigName = adoption.shellConfigName,
                                .cmdline = adoption.cmdline,
                                .terminalOptions = adoption.terminalOptions,
                                .termios = adoption.termios,
                                .execOpts = adoption.execOpts,
                            }
                        );
                        auto onCreated = [this, terminalId, processId = adoption.processId](
                                             std::optional<Ids::ChannelId> const& channelId,
                                             std::string const& info)
                        {
                            if (channelId)
                                return onOpened(terminalId, *channelId);
                            impl_->localShellMeta.erase(processId);
                            onCreationFailed(terminalId, info);
                        };

                        impl_->frontendSessionManager->value()->adoptLocalShellChannel(
                            element,
                            adoption,
                            std::move(onProcessChange),
                            std::move(onCreated),
                            [this](Ids::ChannelId const& id) { onChannelLoss(id); }
                        );
                    })
                }()
            );
        }
    );
    // clang-format on
}

void TerminalPanel::saveChannelToFile(Ids::ChannelId const& channelId)
{
    if (!impl_->frontendSessionManager->value())
        return;

    auto* channel = impl_->frontendSessionManager->value()->channel(channelId);
    if (!channel)
    {
        Log::warn("saveChannelToFile: no channel '{}'", channelId.value());
        return;
    }

    // Capture the dump synchronously the dialog is async and by the time the
    // user picks a path the xterm may have scrolled further, which is fine but
    // we want the save to reflect what was on screen at click time.
    auto dump = channel->getAllTextContent();

    Nui::FileDialog::showSaveDialog(
        Nui::FileDialog::SaveDialogOptions{
            .title = language->get("terminalPanel", "saveDialogTitle"),
            .defaultPath = "%userprofile%",
            .filters = {},
            .forcePath = false,
            .forceOverwrite = false,
        },
        [dump = std::move(dump)](std::optional<std::filesystem::path> const& result) mutable
        {
            if (!result.has_value())
            {
                Log::info("User cancelled save-terminal dialog");
                return;
            }
            SessionInternal::writeChannelContentToFile(*result, dump);
        }
    );
}

void TerminalPanel::copyChannelToClipboard(Ids::ChannelId const& channelId)
{
    if (!impl_->frontendSessionManager->value())
        return;

    auto* channel = impl_->frontendSessionManager->value()->channel(channelId);
    if (!channel)
    {
        Log::warn("copyChannelToClipboard: no channel '{}'", channelId.value());
        return;
    }

    const auto dump = channel->getAllTextContent();
    // See static/source/index.js the shim wraps navigator.clipboard.writeText
    // and logs its own errors on the JS side.  Fire-and-forget here.
    Nui::val::global("writeTerminalDumpToClipboard")
        .call<void>("call", Nui::val::global("globalThis"), dump);
}

void TerminalPanel::copyChannelToClipboardPlain(Ids::ChannelId const& channelId)
{
    if (!impl_->frontendSessionManager->value())
        return;

    auto* channel = impl_->frontendSessionManager->value()->channel(channelId);
    if (!channel)
    {
        Log::warn("copyChannelToClipboardPlain: no channel '{}'", channelId.value());
        return;
    }

    // ANSI/control-byte stripping happens on the JS side.
    const auto dump = channel->getAllTextContent();
    Nui::val::global("writeTerminalPlainToClipboard")
        .call<void>("call", Nui::val::global("globalThis"), dump);
}

void TerminalPanel::onInputWithoutConnection(std::string const& input)
{
    if (input == "\r" || input == "\n")
    {
        if (impl_->onCloseSelfRequested)
            impl_->onCloseSelfRequested();
        return;
    }

    if (input == "r" || input == "R")
    {
        if (impl_->onReconnectRequested)
            impl_->onReconnectRequested();
        return;
    }

    if (input == "s" || input == "S")
    {
        Nui::FileDialog::showSaveDialog(
            Nui::FileDialog::SaveDialogOptions{
                // all are optional
                .title = language->get("terminalPanel", "saveDialogTitle"),
                .defaultPath = "%userprofile%",
                .filters = {},
                .forcePath = false,
                .forceOverwrite = false,
            },
            [contents = impl_->savedContents](std::optional<std::filesystem::path> const& result) mutable
            {
                if (!result.has_value())
                {
                    Log::info("User cancelled the save dialog of a lost session");
                    return;
                }

                saveTerminalContents(result.value(), std::move(contents));
            }
        );
        return;
    }
}

void TerminalPanel::onCreationFailed(Ids::TerminalId const& id, std::string const& info)
{
    Log::error(Log::Toast::Skip, "Failed to open the channel of a terminal: {}", info);
    auto* const terminal = impl_->findTerminal(id);
    if (!terminal)
        return;
    if (!terminal->element)
    {
        terminal->refusal = info;
        return;
    }
    afterDelay(
        creationFailureDelay,
        lifetime_.guarded(
            [this, id, info]()
            {
                auto const* const failed = impl_->findTerminal(id);
                // The user closed the tab meanwhile.
                if (!failed)
                    return;
                const auto element = failed->element;
                impl_->removeTerminal(id);
                Nui::val::global("contentPanelManager")
                    .call<void>("closeTerminalByNode", impl_->sessionLayoutId, element->val());
                showCreationFailure(info);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        )
    );
}

void TerminalPanel::showCreationFailure(std::string const& info)
{
    impl_->confirmDialog->open({
        .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
        .headerText = language->get("sessionFrontend", "channelCreationFailedHeader"),
        .text = fmt::format(fmt::runtime(language->get("sessionFrontend", "channelCreationFailedText")), info),
        .buttons = ConfirmDialog::Button::Ok,
        .neverShowAgainId = "channelCreationFailed",
    });
}

void TerminalPanel::onChannelLoss(Ids::ChannelId const& id)
{
    Log::warn("Channel loss detected for channel '{}'", id.value());

    if (impl_->localShellMeta.erase(id) > 0u)
        impl_->endedLocalShells.push_back(id);

    // The channels of a connection may report their loss before the connection does. Its session needs the terminals
    // with their text then.
    afterDelay(
        closeDelay,
        lifetime_.guarded(
            [this, id]()
            {
                std::erase(impl_->endedLocalShells, id);
                Nui::val::global("contentPanelManager")
                    .call<void>("closeTerminalById", impl_->sessionLayoutId, id.value());
            }
        )
    );
}

void TerminalPanel::closeEndedLocalShells()
{
    for (auto const& id : std::exchange(impl_->endedLocalShells, {}))
        Nui::val::global("contentPanelManager").call<void>("closeTerminalById", impl_->sessionLayoutId, id.value());
}

std::string TerminalPanel::textOf(Ids::TerminalId const& id) const
{
    auto const* const terminal = impl_->findTerminal(id);
    if (!terminal)
        return {};
    auto* const manager = impl_->frontendSessionManager->value().get();
    auto* const channel = manager && terminal->channelId ? manager->channel(*terminal->channelId) : nullptr;
    return channel ? channel->getAllTextContent() : terminal->restoredText;
}

void TerminalPanel::onOpened(Ids::TerminalId const& id, Ids::ChannelId const& channelId)
{
    if (auto* const terminal = impl_->findTerminal(id))
    {
        terminal->channelId = channelId;
        return;
    }
    // Its tab was closed before. Delayed, the channel is still being opened here.
    afterDelay(
        std::chrono::milliseconds{0},
        lifetime_.guarded(
            [this, channelId]()
            {
                closeChannel(channelId);
            }
        )
    );
}

void TerminalPanel::onTabClosed(Ids::TerminalId const& id)
{
    auto const* const terminal = impl_->findTerminal(id);
    if (!terminal)
        return;
    const auto channelId = terminal->channelId;
    impl_->removeTerminal(id);
    if (channelId)
        closeChannel(*channelId);
}

void TerminalPanel::closeChannel(Ids::ChannelId const& channelId)
{
    if (impl_->frontendSessionManager->value())
        impl_->frontendSessionManager->value()->closeChannel(channelId);
    impl_->localShellMeta.erase(channelId);
}

TerminalPanel::LocalShellMeta const*
TerminalPanel::findLocalShellMeta(Ids::ChannelId const& channelId) const
{
    auto iter = impl_->localShellMeta.find(channelId);
    return iter == impl_->localShellMeta.end() ? nullptr : &iter->second;
}

void TerminalPanel::clearLocalShellMeta()
{
    impl_->localShellMeta.clear();
}
