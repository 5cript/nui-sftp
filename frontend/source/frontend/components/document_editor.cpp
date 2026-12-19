#include <frontend/components/document_bottom_bar.hpp>
#include <frontend/components/document_editor.hpp>
#include <frontend/components/hex_view.hpp>
#include <frontend/components/raw_text_decorations.hpp>
#include <frontend/close_tab_rules.hpp>
#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/input_dialog.hpp>
#include <frontend/documents/document_store.hpp>
#include <frontend/documents/languages.hpp>
#include <frontend/monaco_glue.hpp>
#include <frontend/test_injections.hpp>
#include <log/log.hpp>
#include <text_document/raw_text_markers.hpp>
#include <utility/language.hpp>
#include <utility/lifetime_token.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/message_strip.hpp>
#include <script-nui-components/popover.hpp>
#include <script-nui-components/spinner.hpp>
#include <ui5-sap-icons/icons/accept.hpp>
#include <ui5-sap-icons/icons/alert.hpp>
#include <ui5-sap-icons/icons/cloud.hpp>
#include <ui5-sap-icons/icons/disconnected.hpp>
#include <ui5-sap-icons/icons/locked.hpp>
#include <ui5-sap-icons/icons/save.hpp>
#include <ui5-sap-icons/icons/slim-arrow-down.hpp>
#include <ui5-sap-icons/icons/sys-monitor.hpp>

#include <fmt/chrono.h>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <nui/event_system/listen.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/filesystem/file_dialog.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <chrono>
#include <cstddef>
#include <ctime>
#include <expected>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace Components
{
    namespace
    {
        namespace Snc = ScriptNuiComponents;

        using MonacoGlue::codeEditorUtility;
        using MonacoGlue::isSet;

        std::string readOnlyTooltip(SharedData::DocumentReadOnlyReason reason)
        {
            switch (reason)
            {
                case SharedData::DocumentReadOnlyReason::OwnedByAnotherUser:
                    return language->get("documentEditor", "readOnlyOwnedByAnotherUser");
                case SharedData::DocumentReadOnlyReason::WriteProtected:
                    return language->get("documentEditor", "readOnlyWriteProtected");
            }
            return {};
        }

        /**
         * @brief What a refused reload left: the reason, with the system's message as a second line where it has one.
         */
        std::string reloadFailureText(Documents::OpenFailure const& failure, bool remote)
        {
            using SharedData::DocumentOpenFailure;
            const auto withMessage = [&failure](std::string const& text)
            {
                return failure.message.empty() ? text : fmt::format("{}\n{}", text, failure.message);
            };
            if (!failure.failure)
                return withMessage(language->get("documentEditor", "reloadFailed"));
            switch (*failure.failure)
            {
                case DocumentOpenFailure::TooLarge:
                    return fmt::format(fmt::runtime(language->get("documentEditor", "reloadTooLarge")), failure.size);
                case DocumentOpenFailure::NotText:
                    return language->get("documentEditor", remote ? "reloadNotTextOnServer" : "reloadNotText");
                case DocumentOpenFailure::NotAFile:
                    return language->get("documentEditor", "reloadNotAFile");
                case DocumentOpenFailure::NotFound:
                    return withMessage(language->get("documentEditor", "reloadNotFound"));
                case DocumentOpenFailure::ReadFailed:
                    return withMessage(language->get("documentEditor", "reloadReadFailed"));
                case DocumentOpenFailure::NotConnected:
                    return language->get("documentEditor", "reloadNotConnected");
                case DocumentOpenFailure::UnknownDocument:
                case DocumentOpenFailure::StillSaving:
                case DocumentOpenFailure::Overlaps:
                    break;
            }
            return language->get("documentEditor", "reloadFailed");
        }

        /**
         * @brief The local clock time of @p time, nothing when the C library cannot tell.
         */
        std::optional<std::string> clockTimeOf(std::chrono::system_clock::time_point time)
        {
            const auto seconds = std::chrono::system_clock::to_time_t(time);
            std::tm local{};
            if (localtime_r(&seconds, &local) == nullptr)
                return std::nullopt;
            return fmt::format("{:%H:%M}", local);
        }

        /**
         * @brief What the header shows a moment after a save: "Saved" with the time of day.
         */
        std::string savedText(Documents::Document const& document)
        {
            const auto clockTime = clockTimeOf(document.savedAt);
            if (!clockTime)
                return language->get("documentEditor", "saved");
            return fmt::format(fmt::runtime(language->get("documentEditor", "savedAt")), *clockTime);
        }

        /**
         * @brief The counts of a Raw text document's line endings as the bar shows them, "LF 19, CRLF 4", "?" once the
         *        endings are lost.
         */
        std::string countsText(
            std::optional<TextDocument::EndingCounts> const& counts,
            TextDocument::LineEnding defaultEnding
        )
        {
            if (!counts)
                return "?";
            std::vector<std::string> parts;
            for (auto const& count : TextDocument::shownCounts(*counts, defaultEnding))
                parts.push_back(fmt::format("{} {}", lineEndingName(count.ending).value(), count.count));
            return fmt::format("{}", fmt::join(parts, ", "));
        }

        /**
         * @brief The path's tooltip: the path, and on a second line what narrow tabs hide from the bottom bar, in Raw
         *        text the counts of the endings. A language Monaco does not know is left out.
         */
        std::string pathTooltip(Documents::Document const& document)
        {
            std::vector<std::string> details{encodingName(document.byteOrderMark.value())};
            if (document.rawText)
            {
                details.push_back(fmt::format(
                    fmt::runtime(language->get("documentEditor", "mixedEndings")),
                    countsText(document.rawTextFacts.value().endingCounts, document.lineEnding.value())
                ));
            }
            else if (auto lineEnding = lineEndingName(document.lineEnding.value()))
            {
                details.push_back(std::move(*lineEnding));
            }
            if (auto languageName = Documents::languageNameOf(document.language.value()))
                details.push_back(std::move(*languageName));
            const auto* const sizeText = Documents::isRemote(document.origin) ? "sizeBytesOnServer" : "sizeBytes";
            details.push_back(
                fmt::format(fmt::runtime(language->get("documentEditor", sizeText)), document.savedBytes.size())
            );
            return fmt::format("{}\n{}", Documents::originText(document.origin), fmt::join(details, " · "));
        }

        Documents::SaveFailureTexts saveFailureTexts()
        {
            const auto text = [](char const* key)
            {
                return language->get("documentEditor", key);
            };
            return {
                .notConnected = text("saveNotConnected"),
                .stopped = text("saveStopped"),
                .notAFile = text("saveNotAFile"),
                .cannotKeepPermissions = text("saveCannotKeepPermissions"),
                .nameTooLong = text("saveNameTooLong"),
                .permissionDenied = text("savePermissionDenied"),
                .noSpace = text("saveNoSpace"),
                .serverRefused = text("saveServerRefused"),
                .serverRefusedWith = text("saveServerRefusedWith"),
                .connectionProblem = text("saveConnectionProblem"),
                .notQueued = text("saveNotQueued"),
                .uploadFailed = text("saveUploadFailed"),
                .uploadFailedWith = text("saveUploadFailedWith"),
            };
        }

        /**
         * @brief The second line of the Save as failure: what the save banner would say, or a text of Save as's own.
         *        Refusals of the frontend itself have none.
         */
        std::string saveAsFailureReason(Documents::SaveFailure const& failure, bool remote)
        {
            using SharedData::DocumentSaveFailure;
            if (!failure.failure)
                return {};
            switch (*failure.failure)
            {
                case DocumentSaveFailure::Conflict:
                    return language->get("documentEditor", "saveAsChangedMeanwhile");
                case DocumentSaveFailure::Vanished:
                    return language->get("documentEditor", "saveAsRemovedMeanwhile");
                case DocumentSaveFailure::TargetExists:
                    return language->get("documentEditor", "saveAsMadeMeanwhile");
                default:
                    return Documents::saveFailureReason(saveFailureTexts(), failure, remote);
            }
        }

        /**
         * @brief Why Save as failed: the reason, with what caused it as a second line where it is known.
         */
        std::string saveAsFailureText(Documents::SaveFailure const& failure, bool remote)
        {
            using SharedData::DocumentSaveFailure;
            if (failure.failure == DocumentSaveFailure::NotAFile)
                return language->get("documentEditor", "saveAsNotAFile");
            if (failure.failure == DocumentSaveFailure::ReadOnly)
                return language->get("documentEditor", "saveAsReadOnly");
            const auto text = language->get("documentEditor", "saveAsFailed");
            const auto reason = saveAsFailureReason(failure, remote);
            return reason.empty() ? text : fmt::format("{}\n{}", text, reason);
        }

        /**
         * @brief The label of the origin mark: the host of a remote document, "Local" for a local one.
         */
        std::string originLabel(Documents::Origin const& origin)
        {
            if (auto const* remote = std::get_if<Documents::RemoteOrigin>(&origin))
                return remote->server.host;
            return language->get("documentEditor", "local");
        }

        /**
         * @brief Whether a save or a reload of the document is under way, which the header's and the banner's
         *        buttons wait for.
         */
        bool busy(Documents::Document const& document)
        {
            const auto state = document.saveState.value();
            return state == Documents::SaveState::Saving || state == Documents::SaveState::Reloading;
        }
    }

    struct DocumentEditor::Implementation
    {
        Documents::DocumentStore* store;
        ConfirmDialog* confirmDialog;
        InputDialog* inputDialog;
        Ids::DocumentId id;
        Nui::val editor{Nui::val::undefined()};
        /** @brief Ctrl+S of this editor, disposed before it. */
        Nui::val saveAction{Nui::val::undefined()};
        /** @brief The markers of a document in Raw text, removed before the editor. */
        std::unique_ptr<RawTextDecorations> rawTextDecorations{};
        /** @brief Where the Monaco editor goes, undefined until it is on the page. */
        Nui::val textHost{Nui::val::undefined()};
        /** @brief Ctrl+Shift+S of this editor, disposed before it. */
        Nui::val saveAsAction{Nui::val::undefined()};
        /** @brief What Ctrl+S calls, in the text and in Hex. */
        std::function<void()> onSaveKey{};
        /** @brief What Ctrl+Shift+S and the Save as choice call. */
        std::function<void()> onSaveAsKey{};
        /** @brief Whether the page runs on macOS, where the shortcuts take Cmd. Before saveMenu, which reads it. */
        bool macOs{CloseTab::isMacOsUserAgent(Nui::val::global("navigator")["userAgent"].as<std::string>())};
        /** @brief The menu of the arrow beside Save. */
        Snc::Popover saveMenu;
        HexView hexView;
        DocumentBottomBar bottomBar;
        /** @brief Applies changed editor settings to the editor. */
        Nui::ListenRemover<Nui::Observed<Persistence::EditorOptions>> optionsListener{};
        Utility::LifetimeToken lifetime{};

        Implementation(
            Documents::DocumentStore* store,
            ConfirmDialog* confirmDialog,
            InputDialog* inputDialog,
            Ids::DocumentId id
        )
            : store{store}
            , confirmDialog{confirmDialog}
            , inputDialog{inputDialog}
            , id{std::move(id)}
            , saveMenu{
                  {
                      .id = fmt::format("document-save-menu-{}", this->id.value()),
                      .onToggle =
                          [this](bool opened)
                          {
                              if (opened)
                                  focusFirstMenuChoice();
                          },
                  },
                  saveMenuBody()
              }
            , hexView{
                  store,
                  this->id,
                  [this]()
                  {
                      if (onSaveKey)
                          onSaveKey();
                  },
                  [this]()
                  {
                      if (onSaveAsKey)
                          onSaveAsKey();
                  }
              }
            , bottomBar{
                  store,
                  this->id,
                  [this](TextDocument::DocumentMode mode)
                  {
                      switchMode(mode);
                  },
                  [this]()
                  {
                      focusShown();
                  },
                  hexView
              }
            , optionsListener{Nui::smartListen(
                  store->editorOptions(),
                  [this](Persistence::EditorOptions const& options)
                  {
                      if (isSet(editor))
                          codeEditorUtility().call<void>("applySettings", editor, Documents::monacoSettingsOf(options));
                  }
              )}
        {}

        ~Implementation()
        {
            rawTextDecorations.reset();
            bottomBar.detach();
            if (isSet(saveAction))
                saveAction.call<void>("dispose");
            if (isSet(saveAsAction))
                saveAsAction.call<void>("dispose");
            if (isSet(editor))
                codeEditorUtility().call<void>("dispose", editor);
        }

        Implementation(Implementation const&) = delete;
        Implementation(Implementation&&) = delete;
        Implementation& operator=(Implementation const&) = delete;
        Implementation& operator=(Implementation&&) = delete;

        void attach(Nui::val host, Documents::Document const& document)
        {
            textHost = std::move(host);
            attachEditor(document);
        }

        /**
         * @brief Makes the Monaco editor of the document's model, where there is one and no editor yet.
         */
        void attachEditor(Documents::Document const& document)
        {
            auto const* const model = Documents::monacoModelOf(document);
            if (model == nullptr || isSet(editor) || !isSet(textHost))
                return;
            editor = model->attach(
                textHost, document.readOnly.has_value(), Documents::monacoSettingsOf(store->editorOptions().value())
            );
            saveAction = codeEditorUtility().call<Nui::val>(
                "onSaveKey",
                editor,
                Nui::bind(
                    [this]()
                    {
                        if (onSaveKey)
                            onSaveKey();
                    }
                )
            );
            saveAsAction = codeEditorUtility().call<Nui::val>(
                "onSaveAsKey",
                editor,
                Nui::bind(
                    [this]()
                    {
                        if (onSaveAsKey)
                            onSaveAsKey();
                    }
                )
            );
            bottomBar.attach(editor);
            if (document.rawText)
                rawTextDecorations = std::make_unique<RawTextDecorations>(editor, document);
        }

        /**
         * @brief Shows the document in @p mode. Between Text and Raw text in the same editor, with the cursor and the
         *        scroll position kept; Hex and back from it keep the model and the editor as they are.
         */
        void switchMode(TextDocument::DocumentMode mode)
        {
            using TextDocument::DocumentMode;
            auto const* const document = store->find(id);
            if (document == nullptr || !store->canSwitchMode(id, mode))
                return;
            const auto keepsModel = mode == DocumentMode::Hex || (mode == DocumentMode::RawText && document->rawText) ||
                (mode == DocumentMode::Text && document->model);
            const auto viewState =
                !keepsModel && isSet(editor) ? editor.call<Nui::val>("saveViewState") : Nui::val::undefined();
            // The markers follow the old model, which goes.
            if (!keepsModel)
                rawTextDecorations.reset();
            store->switchMode(id, mode);
            if (mode == DocumentMode::Hex)
                return hexView.show();
            auto const* const model = Documents::monacoModelOf(*document);
            if (model == nullptr)
                return;
            if (!isSet(editor))
            {
                attachEditor(*document);
            }
            else if (!keepsModel)
            {
                editor.call<void>("setModel", model->handle());
                if (isSet(viewState))
                    editor.call<void>("restoreViewState", viewState);
                if (document->rawText)
                    rawTextDecorations = std::make_unique<RawTextDecorations>(editor, *document);
            }
            focusShown();
        }

        /**
         * @brief Gives the focus to what shows the document: the text, or the Hex view.
         */
        void focusShown()
        {
            auto const* const document = store->find(id);
            if (document != nullptr && document->mode.value() == TextDocument::DocumentMode::Hex)
                return hexView.focus();
            if (isSet(editor))
                editor.call<void>("focus");
        }

        Nui::ElementRenderer saveStateMark(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return span{
                class_ = "document-editor-save-state",
                TEST_ID("document-save-state")
            }(
                observe(document.dirty, document.saveState, document.justSaved),
                [&document]() -> Nui::ElementRenderer {
                    if (document.saveState.value() == Documents::SaveState::Saving)
                        return span{class_ = "document-editor-save-state-saving"}(
                            Snc::spinner({.size = "12px", .thickness = "2px", .color = std::nullopt}),
                            span{class_ = "document-editor-save-state-text"}(language->get("documentEditor", "saving"))
                        );
                    if (document.dirty.value())
                        return span{class_ = "document-editor-save-state-unsaved"}(
                            span{class_ = "document-editor-unsaved-dot"}(),
                            span{class_ = "document-editor-save-state-text"}(language->get("documentEditor", "unsaved"))
                        );
                    if (document.justSaved.value())
                        return span{class_ = "document-editor-save-state-saved"}(
                            Ui5Icons::accept(),
                            span{class_ = "document-editor-save-state-text"}(savedText(document))
                        );
                    return Nui::nil();
                }
            );
            // clang-format on
        }

        Nui::ElementRenderer saveButton(Documents::Document const& document, std::function<void()> onSave)
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto tooltip = language->get("documentEditor", macOs ? "saveTooltipMacOs" : "saveTooltip");
            // clang-format off
            return Snc::button({
                .text = language->get("documentEditor", "save"),
                .icon = Ui5Icons::save(),
                .attributes = {
                    TEST_ID("document-save")
                    "data-class"_attr = "document-editor-save",
                    type = "button",
                    title = tooltip,
                    "aria-label"_attr = tooltip,
                    "aria-keyshortcuts"_attr = macOs ? "Meta+S" : "Control+S",
                    disabled = observe(document.dirty, document.saveState).generate([&document]() {
                        return !document.dirty.value() || busy(document);
                    }),
                    onClick = std::move(onSave),
                },
                .styleVariant = observe(document.dirty).generate([](bool dirty) {
                    return dirty ? Snc::StyleVariant::Primary : Snc::StyleVariant::Regular;
                }),
            });
            // clang-format on
        }

        /**
         * @brief The arrow beside Save that opens its menu.
         */
        Nui::ElementRenderer saveMoreButton(Documents::Document const& document)
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto tooltip = language->get("documentEditor", "saveMoreTooltip");
            // clang-format off
            return Snc::button({
                .icon = Ui5Icons::slim_arrow_down(),
                .attributes = {
                    TEST_ID("document-save-more")
                    "data-class"_attr = "document-editor-save-more",
                    type = "button",
                    title = tooltip,
                    "aria-label"_attr = tooltip,
                    "aria-haspopup"_attr = "menu",
                    saveMenu.target(),
                    saveMenu.anchor(),
                    // A document without text, such as a binary file in Hex, has nothing to save as.
                    disabled = observe(document.saveState, document.mode).generate([&document]() {
                        return busy(document) || Documents::monacoModelOf(document) == nullptr;
                    }),
                },
            });
            // clang-format on
        }

        /**
         * @brief Puts the focus on the first choice of the open save menu, as a menu does for the keyboard.
         */
        void focusFirstMenuChoice() const
        {
            const auto menu = Nui::val::global("document").call<Nui::val>("getElementById", saveMenu.id());
            if (!isSet(menu))
                return;
            const auto choice = menu.call<Nui::val>("querySelector", std::string{"[role=menuitem]"});
            if (isSet(choice))
                choice.call<void>("focus");
        }

        /**
         * @brief The menu of the arrow beside Save: Save as.
         */
        Nui::ElementRenderer saveMenuBody()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            const auto title = language->get("documentEditor", "saveMenu");
            // clang-format off
            return div{class_ = "document-editor-menu", role = "menu", "aria-label"_attr = title}(
                button{
                    class_ = "document-editor-menu-choice",
                    TEST_ID("document-save-as")
                    type = "button",
                    role = "menuitem",
                    "aria-keyshortcuts"_attr = macOs ? "Meta+Shift+S" : "Control+Shift+S",
                    onClick = [this]() {
                        saveMenu.close();
                        if (onSaveAsKey)
                            onSaveAsKey();
                    },
                }(
                    span{}(language->get("documentEditor", "saveAs")),
                    span{class_ = "document-editor-menu-hint"}(
                        language->get("documentEditor", macOs ? "saveAsHintMacOs" : "saveAsHint")
                    )
                )
            );
            // clang-format on
        }

        /**
         * @brief Asks the system's save dialog where to save the local document @p document, then saves it there.
         */
        void chooseLocalTarget(Documents::Document const& document)
        {
            auto const* const current = std::get_if<Paths::LocalPath>(&document.origin);
            if (current == nullptr)
                return;
            Nui::FileDialog::showSaveDialog(
                Nui::FileDialog::SaveDialogOptions{
                    .title = language->get("documentEditor", "saveAsTitle"),
                    .defaultPath = Documents::saveDialogPathOf(*current, macOs),
                    .filters = {},
                    .forcePath = false,
                    .forceOverwrite = false,
                },
                lifetime.guarded(
                    [this](std::optional<std::filesystem::path> const& chosen)
                    {
                        if (!chosen)
                            return;
                        auto path = Paths::LocalPath::fromUtf8(chosen->string());
                        if (!path)
                            return Log::error("Save as chose a path that is not absolute or not UTF-8");
                        // The system's dialog asked before it chose a file that is there.
                        saveAsTo(*std::move(path), Documents::ExistingFile::Replace);
                    }
                )
            );
        }

        /**
         * @brief Asks for the path on the server where to save the remote document @p document, prefilled with its
         *        own: a relative one is taken from its folder. Then saves it there.
         */
        void chooseRemoteTarget(Documents::Document const& document)
        {
            auto const* const current = std::get_if<Documents::RemoteOrigin>(&document.origin);
            if (current == nullptr || inputDialog == nullptr)
                return;
            inputDialog->open({
                .whatFor = language->get("documentEditor", "saveAsPrompt"),
                .prompt = language->get("documentEditor", "saveAsPrompt"),
                .headerText = language->get("documentEditor", "saveAsTitle"),
                .initialValue = current->path.value(),
                .onConfirm = lifetime.guarded(
                    [this, origin = *current](std::optional<std::string> const& entered)
                    {
                        // Blanks alone name nothing.
                        if (!entered || entered->find_first_not_of(" \t") == std::string::npos)
                            return;
                        auto path = origin.path.resolveLink(*entered);
                        if (!path)
                        {
                            return showSaveAsFailure(
                                *entered,
                                fmt::format(
                                    "{}\n{}",
                                    language->get("documentEditor", "saveAsFailed"),
                                    language->get("documentEditor", "saveAsNoPath")
                                )
                            );
                        }
                        auto target = origin;
                        target.path = *path;
                        target.savedTo = *std::move(path);
                        saveAsTo(std::move(target), Documents::ExistingFile::Refuse);
                    }
                ),
            });
        }

        /**
         * @brief Asks before Save as replaces the file at @p target, which is there, and saves on Yes.
         */
        void askReplace(Documents::Origin target)
        {
            const auto name = Documents::fileNameOf(target);
            confirmDialog->open({
                .headerText = fmt::format(fmt::runtime(language->get("documentEditor", "replaceHeader")), name),
                .text = fmt::format(fmt::runtime(language->get("documentEditor", "replaceText")), name),
                .buttons = ConfirmDialog::Button::Yes | ConfirmDialog::Button::No,
                // The document may be gone by the answer.
                .onClose = lifetime.guarded(
                    [this, target = std::move(target)](std::optional<ConfirmDialog::Button> button) mutable
                    {
                        if (button == ConfirmDialog::Button::Yes)
                            saveAsTo(std::move(target), Documents::ExistingFile::Replace);
                    }
                ),
            });
        }

        /**
         * @brief Saves the document to the file of @p target, asking before it replaces one that is there and telling
         *        a failure in a dialog.
         */
        void saveAsTo(Documents::Origin target, Documents::ExistingFile existing)
        {
            // Two documents of one file would overwrite each other's saves.
            if (store->othersHold(id, target))
            {
                const auto name = Documents::fileNameOf(target);
                return showSaveAsFailure(
                    name, fmt::format(fmt::runtime(language->get("documentEditor", "saveAsOpenElsewhere")), name)
                );
            }
            store->saveAs(
                id,
                target,
                existing,
                lifetime.guarded(
                    [this, target, existing](std::expected<void, Documents::SaveFailure> const& saved) mutable
                    {
                        if (saved)
                            return focusShown();
                        // Asked once: a Replace refused as well tells why instead of asking again.
                        if (saved.error().failure == SharedData::DocumentSaveFailure::TargetExists &&
                            existing == Documents::ExistingFile::Refuse)
                        {
                            return askReplace(std::move(target));
                        }
                        // The frontend's own refusals are for the log, the dialog only says it failed.
                        if (!saved.error().failure)
                            Log::warn("Save as refused: {}", saved.error().message);
                        showSaveAsFailure(
                            Documents::fileNameOf(target), saveAsFailureText(saved.error(), Documents::isRemote(target))
                        );
                    }
                )
            );
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        /**
         * @brief Tells in a dialog that Save as to the file @p name failed, and why in @p text.
         */
        void showSaveAsFailure(std::string const& name, std::string text)
        {
            confirmDialog->open({
                .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                .headerText = fmt::format(fmt::runtime(language->get("documentEditor", "saveAsFailedHeader")), name),
                .text = std::move(text),
                .buttons = ConfirmDialog::Button::Ok,
            });
        }

        /**
         * @brief The warning beside Save of a document whose saves cannot check for changes made elsewhere.
         */
        Nui::ElementRenderer uncheckedMark()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::span;

            const auto tooltip = language->get("documentEditor", "uncheckedTooltip");
            // clang-format off
            return span{
                class_ = "document-editor-unchecked",
                TEST_ID("document-unchecked")
                title = tooltip,
                role = "img",
                "aria-label"_attr = tooltip,
            }(
                Ui5Icons::alert()
            );
            // clang-format on
        }

        Nui::ElementRenderer readOnlyMark(SharedData::DocumentReadOnlyReason reason)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return span{
                class_ = "document-editor-read-only",
                TEST_ID("document-read-only")
                title = readOnlyTooltip(reason),
            }(
                Ui5Icons::locked(),
                span{class_ = "document-editor-read-only-text"}(language->get("documentEditor", "readOnly"))
            );
            // clang-format on
        }

        Nui::ElementRenderer header(Documents::Document const& document, std::function<void()> onSave)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            const auto remote = Documents::isRemote(document.origin);

            // clang-format off
            return div{class_ = "document-editor-header"}(
                span{
                    class_ = "document-editor-origin",
                    TEST_ID("document-origin")
                }(
                    remote ? Ui5Icons::cloud() : Ui5Icons::sys_monitor(),
                    span{class_ = "document-editor-origin-label"}(originLabel(document.origin))
                ),
                span{
                    class_ = "document-editor-path",
                    TEST_ID("document-path")
                    title = observe(
                        document.mode,
                        document.lineEnding,
                        document.byteOrderMark,
                        document.language,
                        document.saveState,
                        document.rawTextFacts,
                        document.moves
                    ).generate(
                        [&document]() {
                            return pathTooltip(document);
                        }
                    ),
                }(
                    observe(document.moves),
                    [&document]() -> Nui::ElementRenderer {
                        const auto path = Documents::pathTextOf(document.origin);
                        const auto name = Documents::fileNameOf(document.origin);
                        return Nui::Elements::fragment(
                            span{class_ = "document-editor-directories"}(path.substr(0, path.size() - name.size())),
                            span{class_ = "document-editor-file-name"}(name)
                        );
                    }
                ),
                document.readOnly
                    ? readOnlyMark(*document.readOnly)
                    : span{class_ = "document-editor-save-area"}(
                        saveStateMark(document),
                        document.unchecked ? uncheckedMark() : Nui::nil(),
                        span{class_ = "document-editor-save-split"}(
                            saveButton(document, onSave),
                            saveMoreButton(document)
                        ),
                        saveMenu()
                    )
            );
            // clang-format on
        }

        /**
         * @brief Save as in a banner that swapped the header and its arrow away.
         */
        static Nui::ElementRenderer
        bannerSaveAsButton(Documents::Document const& document, std::function<void()> onSaveAs)
        {
            using namespace Nui::Attributes;

            // clang-format off
            return Snc::button({
                .text = language->get("documentEditor", "saveAs"),
                .attributes = {
                    TEST_ID("document-banner-save-as")
                    type = "button",
                    disabled = observe(document.saveState).generate([&document]() { return busy(document); }),
                    onClick = std::move(onSaveAs),
                },
            });
            // clang-format on
        }

        Nui::ElementRenderer saveFailedBanner(
            Documents::Document const& document,
            std::function<void()> onRetry,
            std::function<void()> onSaveAs
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return Snc::messageStrip({
                .text = fmt::format(
                    fmt::runtime(language->get("documentEditor", "saveFailed")),
                    Documents::saveFailureReason(
                        saveFailureTexts(), document.lastSaveFailure, Documents::isRemote(document.origin)
                    )
                ),
                .styleVariant = Snc::StyleVariant::Danger,
                .actions = span{class_ = "document-editor-banner-actions"}(
                    Snc::button({
                        .text = language->get("documentEditor", "retry"),
                        .attributes = {
                            TEST_ID("document-save-retry")
                            type = "button",
                            onClick = std::move(onRetry),
                        },
                    }),
                    bannerSaveAsButton(document, std::move(onSaveAs))
                ),
                .attributes = {
                    TEST_ID("document-save-failed")
                    "data-class"_attr = "document-editor-banner",
                    title = Documents::originText(document.origin),
                },
            });
            // clang-format on
        }

        Nui::ElementRenderer saveConflictBanner(
            Documents::Document const& document,
            std::function<void()> onOverwrite,
            std::function<void()> onReload,
            std::function<void()> onSaveAs
        )
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto remote = Documents::isRemote(document.origin);
            const auto text = [remote](char const* local, char const* onServer)
            {
                return language->get("documentEditor", remote ? onServer : local);
            };
            // clang-format off
            return Snc::messageStrip({
                .text = text("saveConflict", "saveConflictRemote"),
                .styleVariant = Snc::StyleVariant::Warning,
                .actions = Nui::Elements::span{class_ = "document-editor-banner-actions"}(
                    Snc::button({
                        .text = text("overwrite", "replaceOnServer"),
                        .attributes = {
                            TEST_ID("document-overwrite")
                            type = "button",
                            disabled = observe(document.saveState).generate([&document]() { return busy(document); }),
                            onClick = std::move(onOverwrite),
                        },
                        .styleVariant = Snc::StyleVariant::Warning,
                    }),
                    Snc::button({
                        .text = text("reload", "keepServers"),
                        .attributes = {
                            TEST_ID("document-reload")
                            type = "button",
                            disabled = observe(document.saveState).generate([&document]() { return busy(document); }),
                            onClick = std::move(onReload),
                        },
                    }),
                    bannerSaveAsButton(document, std::move(onSaveAs))
                ),
                .attributes = {
                    TEST_ID("document-save-conflict")
                    "data-class"_attr = "document-editor-banner",
                    title = text("saveConflictTooltip", "saveConflictRemoteTooltip"),
                },
            });
            // clang-format on
        }

        /**
         * @brief Puts the cursor at the end of @p line, in the middle of the view, and the focus into the text.
         */
        void goToLineEnd(std::size_t line)
        {
            if (!isSet(editor))
                return;
            auto position = Nui::val::object();
            position.set("lineNumber", line);
            position.set("column", editor.call<Nui::val>("getModel").call<Nui::val>("getLineMaxColumn", line));
            editor.call<void>("setPosition", position);
            editor.call<void>("revealLineInCenter", line);
            editor.call<void>("focus");
        }

        /**
         * @brief Goes to the end of the first of @p lines whose end comes after the cursor, from the first again after
         *        the last. From Hex it shows the text first.
         */
        void goToNextLineEnd(std::vector<std::size_t> const& lines)
        {
            auto const* const document = store->find(id);
            if (document != nullptr && document->mode.value() == TextDocument::DocumentMode::Hex)
                switchMode(TextDocument::DocumentMode::RawText);
            if (!isSet(editor))
                return;
            const auto position = editor.call<Nui::val>("getPosition");
            if (!isSet(position))
                return;
            const auto cursorLine = position["lineNumber"].as<std::size_t>();
            const auto maxColumn =
                editor.call<Nui::val>("getModel").call<Nui::val>("getLineMaxColumn", cursorLine).as<std::size_t>();
            const auto next =
                TextDocument::nextLineEndAfter(lines, cursorLine, position["column"].as<std::size_t>() < maxColumn);
            if (next)
                goToLineEnd(*next);
        }

        /**
         * @brief The banner under the header about the lone CRs before an empty line, at the end of the lines
         *        @p ambiguous: saved, each with the empty line reads back as one CRLF. It names the first and counts
         *        the others.
         */
        Nui::ElementRenderer
        loneCrBanner(Documents::Document const& document, std::vector<std::size_t> const& ambiguous)
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto tooltip = ambiguous.size() == 1u ? "loneCrTooltip" : "loneCrMoreTooltip";

            const auto first = ambiguous.front();
            const auto text = ambiguous.size() == 1u
                ? fmt::format(fmt::runtime(language->get("documentEditor", "loneCr")), first, first + 1u)
                : fmt::format(
                      fmt::runtime(language->get("documentEditor", "loneCrMore")),
                      first,
                      first + 1u,
                      ambiguous.size() - 1u
                  );
            // clang-format off
            return Snc::messageStrip({
                .text = text,
                .styleVariant = Snc::StyleVariant::Warning,
                .actions = Snc::button({
                    .text = language->get("documentEditor", "goToLine"),
                    .attributes = {
                        TEST_ID("document-lone-cr-go-to-line")
                        type = "button",
                        onClick = [this, &document]() {
                            goToNextLineEnd(document.rawTextFacts.value().ambiguousLines);
                        },
                    },
                }),
                .attributes = {
                    TEST_ID("document-lone-cr")
                    "data-class"_attr = "document-editor-banner",
                    title = language->get("documentEditor", tooltip),
                },
            });
            // clang-format on
        }

        /**
         * @brief The text key and tooltip key of the banner for a document that does not save through its session:
         *        the reason the backend refused to bind it, else that the server is not connected.
         */
        static std::pair<char const*, char const*> notConnectedKeys(Documents::Document const& document)
        {
            if (document.connection.value() == Documents::Connection::Reconnecting)
                return {"reconnecting", "notConnectedTooltip"};
            if (document.connection.value() != Documents::Connection::Refused)
                return {"notConnected", "notConnectedTooltip"};
            if (document.refusal == SharedData::DocumentOpenFailure::Overlaps)
                return {"heldOnServer", "refusedTooltip"};
            if (document.refusal == SharedData::DocumentOpenFailure::StillSaving)
                return {"stillSavingOnServer", "refusedTooltip"};
            return {"notConnected", "refusedTooltip"};
        }

        /**
         * @brief The test attribute of the banner of a document that does not save through its session.
         */
        static std::string connectionTestValue(Documents::Connection connection)
        {
            switch (connection)
            {
                case Documents::Connection::Reconnecting:
                    return "reconnecting";
                case Documents::Connection::Refused:
                    return "refused";
                case Documents::Connection::Connected:
                case Documents::Connection::NotConnected:
                    break;
            }
            return "not-connected";
        }

        /**
         * @brief The banner under the header of a remote document that does not save through its session: its server
         *        is not connected, with a spinner while the session tries to get it back, or the backend refused to
         *        bind it to the session, with why.
         */
        static Nui::ElementRenderer notConnectedBanner(Documents::Document const& document)
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            auto const* const remote = std::get_if<Documents::RemoteOrigin>(&document.origin);
            const auto host = remote == nullptr ? std::string{} : remote->server.host;
            const bool reconnecting = document.connection.value() == Documents::Connection::Reconnecting;
            const auto [textKey, tooltipKey] = notConnectedKeys(document);
            // clang-format off
            return Snc::messageStrip({
                .text = fmt::format(fmt::runtime(language->get("documentEditor", textKey)), host),
                .styleVariant = Snc::StyleVariant::Primary,
                .icon = reconnecting
                    ? Snc::spinner({.size = "12px", .thickness = "2px", .color = std::nullopt})
                    : Ui5Icons::disconnected(),
                .attributes = {
                    TEST_ID("document-not-connected")
                    TEST_ATTRIBUTE("connection", connectionTestValue(document.connection.value()))
                    "data-class"_attr = "document-editor-banner",
                    title = language->get("documentEditor", tooltipKey),
                },
            });
            // clang-format on
        }

        /**
         * @brief The local date and time of @p seconds since the Unix epoch, nothing when the C library cannot tell.
         */
        static std::optional<std::string> dateTimeOf(std::uint64_t seconds)
        {
            const auto time = static_cast<std::time_t>(seconds);
            std::tm local{};
            if (localtime_r(&time, &local) == nullptr)
                return std::nullopt;
            return fmt::format("{:%Y-%m-%d %H:%M}", local);
        }

        /**
         * @brief The banner under the header of a document restored from a local backup, until it is saved.
         */
        static Nui::ElementRenderer restoredBanner(Documents::RestoredBackup const& restored)
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto keptAt = dateTimeOf(restored.keptAt).value_or("?");
            // clang-format off
            return Snc::messageStrip({
                .text = fmt::format(fmt::runtime(language->get("documentEditor", "restoredFromBackup")), keptAt),
                .styleVariant = Snc::StyleVariant::Primary,
                .attributes = {
                    TEST_ID("document-restored-backup")
                    "data-class"_attr = "document-editor-banner",
                    title = language->get("documentEditor", "restoredFromBackupTooltip"),
                },
            });
            // clang-format on
        }

        /**
         * @brief The banners under the header, which stay while saving goes on: a document restored from a local
         *        backup, a server that is not connected, a lone CR before an empty line.
         */
        Nui::ElementRenderer notices(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "document-editor-notices"}(
                div{}(
                    observe(document.restoredFrom),
                    [&document]() -> Nui::ElementRenderer {
                        if (!document.restoredFrom.value())
                            return Nui::nil();
                        return restoredBanner(*document.restoredFrom.value());
                    }
                ),
                div{}(
                    observe(document.connection),
                    [&document]() -> Nui::ElementRenderer {
                        if (document.connection.value() == Documents::Connection::Connected)
                            return Nui::nil();
                        return notConnectedBanner(document);
                    }
                ),
                div{}(
                    observe(document.rawTextFacts),
                    [this, &document]() -> Nui::ElementRenderer {
                        auto const& ambiguous = document.rawTextFacts.value().ambiguousLines;
                        if (ambiguous.empty())
                            return Nui::nil();
                        return loneCrBanner(document, ambiguous);
                    }
                )
            );
            // clang-format on
        }

        void showReloadFailure(Documents::Document const& document, Documents::OpenFailure const& failure)
        {
            confirmDialog->open({
                .styleVariant = ScriptNuiComponents::StyleVariant::Danger,
                .headerText = fmt::format(
                    fmt::runtime(language->get("documentEditor", "reloadFailedHeader")),
                    Documents::fileNameOf(document.origin)
                ),
                .text = reloadFailureText(failure, Documents::isRemote(document.origin)),
                .buttons = ConfirmDialog::Button::Ok,
            });
        }
    };

    DocumentEditor::DocumentEditor(
        Documents::DocumentStore* store,
        ConfirmDialog* confirmDialog,
        InputDialog* inputDialog,
        Ids::DocumentId id
    )
        : impl_{std::make_unique<Implementation>(store, confirmDialog, inputDialog, std::move(id))}
    {
        impl_->onSaveKey = [this]()
        {
            save();
        };
        impl_->onSaveAsKey = [this]()
        {
            saveAs();
        };
    }

    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(DocumentEditor);

    Nui::ElementRenderer DocumentEditor::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        auto const* const document = impl_->store->find(impl_->id);
        if (document == nullptr)
            return Nui::nil();

        const auto onSave = [this]()
        {
            save();
        };
        const auto onOverwrite = [this]()
        {
            overwrite();
        };
        const auto onReload = [this]()
        {
            reload();
        };
        const auto onSaveAs = [this]()
        {
            saveAs();
        };

        // clang-format off
        return div{
            class_ = "document-editor",
            TEST_ID("document-editor")
            TEST_ATTRIBUTE("document-id", impl_->id.value())
            TEST_ATTRIBUTE("path", observe(document->moves).generate([document]() {
                return Documents::pathTextOf(document->origin);
            }))
            TEST_ATTRIBUTE("origin", observe(document->moves).generate([document]() {
                return Documents::originText(document->origin);
            }))
            TEST_ATTRIBUTE("dirty", document->dirty)
            TEST_ATTRIBUTE("mode", observe(document->mode).generate([](TextDocument::DocumentMode mode) {
                return modeKeyOf(mode);
            }))
            TEST_ATTRIBUTE("answered-saves", document->answeredSaves)
        }(
            div{class_ = "document-editor-top"}(
                // Only a problem swaps the header, Idle and Saving keep it (and a focused Save).
                observe(document->saveProblem),
                [this, document, onSave, onOverwrite, onReload, onSaveAs]() -> Nui::ElementRenderer {
                    switch (document->saveProblem.value())
                    {
                        case Documents::SaveProblem::Failed:
                            return impl_->saveFailedBanner(*document, onSave, onSaveAs);
                        case Documents::SaveProblem::Conflict:
                            return impl_->saveConflictBanner(*document, onOverwrite, onReload, onSaveAs);
                        case Documents::SaveProblem::None:
                            break;
                    }
                    return impl_->header(*document, onSave);
                }
            ),
            impl_->notices(*document),
            div{
                class_ = "document-editor-text",
                TEST_ID("document-text")
                "hidden"_prop = observe(document->mode).generate([](TextDocument::DocumentMode mode) {
                    return mode == TextDocument::DocumentMode::Hex;
                }),
                reference.onMaterialize([this, document](Nui::val element) {
                    impl_->attach(std::move(element), *document);
                }),
            }(),
            impl_->hexView(*document),
            impl_->bottomBar(*document)
        );
        // clang-format on
    }

    void DocumentEditor::save()
    {
        auto const* const document = impl_->store->find(impl_->id);
        if (document == nullptr || document->readOnly || !document->dirty.value() || busy(*document))
            return;
        // The header follows the document's save state, nothing else waits for the result.
        impl_->store->save(impl_->id, [](std::expected<void, Documents::SaveFailure> const&) {});
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void DocumentEditor::saveAs()
    {
        auto const* const document = impl_->store->find(impl_->id);
        if (document == nullptr || document->readOnly || busy(*document) ||
            Documents::monacoModelOf(*document) == nullptr)
        {
            return;
        }
        if (Documents::isRemote(document->origin))
            return impl_->chooseRemoteTarget(*document);
        impl_->chooseLocalTarget(*document);
    }

    void DocumentEditor::overwrite()
    {
        auto const* const document = impl_->store->find(impl_->id);
        if (document == nullptr || document->saveState.value() != Documents::SaveState::Conflict)
            return;
        impl_->store->save(
            impl_->id, [](std::expected<void, Documents::SaveFailure> const&) {}, Documents::SaveCheck::Overwrite
        );
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void DocumentEditor::reload()
    {
        auto const* const document = impl_->store->find(impl_->id);
        if (document == nullptr || document->saveState.value() != Documents::SaveState::Conflict)
            return;
        impl_->store->reload(
            impl_->id,
            impl_->lifetime.guarded(
                [this](std::expected<void, Documents::OpenFailure> const& reloaded)
                {
                    auto const* const document = impl_->store->find(impl_->id);
                    if (!reloaded && document != nullptr)
                        impl_->showReloadFailure(*document, reloaded.error());
                }
            )
        );
    }
}
