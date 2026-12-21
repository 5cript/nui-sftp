#include <frontend/components/document_bottom_bar.hpp>
#include <frontend/documents/languages.hpp>
#include <frontend/monaco_glue.hpp>
#include <frontend/test_injections.hpp>
#include <text_document/hex_view.hpp>
#include <text_document/raw_text_lines.hpp>
#include <text_document/raw_text_markers.hpp>
#include <utility/language.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/popover.hpp>
#include <script-nui-components/tab_strip.hpp>
#include <script-nui-components/text_input.hpp>
#include <ui5-sap-icons/icons/accept.hpp>
#include <ui5-sap-icons/icons/journey-arrive.hpp>
#include <ui5-sap-icons/icons/search.hpp>
#include <ui5-sap-icons/icons/slim-arrow-right.hpp>
#include <ui5-sap-icons/icons/slim-arrow-up.hpp>

#include <fmt/format.h>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/utility/functions.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <memory>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Components
{
    namespace
    {
        namespace Snc = ScriptNuiComponents;
        using MonacoGlue::codeEditorUtility;
        using MonacoGlue::isSet;

        /**
         * @brief One choice of a bar item's menu.
         */
        template <typename ValueT>
        struct MenuChoice
        {
            /** @brief What choosing it sets. */
            ValueT value;
            std::string label;
            /** @brief A short explanation after the label, empty for none. */
            std::string hint;
            std::string testId;
        };

        /**
         * @brief A bar item with a menu: how it shows its value, and what names it.
         */
        template <typename ValueT>
        struct BarItem
        {
            /** @brief The text the item shows for a value. */
            std::function<std::string(ValueT const&)> name;
            /** @brief The item's tooltip. */
            std::string tooltip;
            /** @brief The title and label of the item's menu. */
            std::string menuTitle;
            /** @brief The item's test id, also the start of its popover's id. */
            std::string testId;
            std::string itemClass;
            /** @brief The data-class of the item's menu that the stylesheet places it by, empty for none. */
            std::string menuClass{};
        };

        /** @brief The languages the language menu shows before "More languages...", in its order. */
        constexpr auto commonLanguages = std::to_array<std::string_view>(
            {"plaintext", "shell", "powershell", "json", "yaml", "ini", "python", "bat", "javascript"}
        );

        /**
         * @brief A choice of a bar item's menu, pressed while @p current holds its value.
         * @param extra More attributes of its button.
         */
        template <typename ValueT>
        Nui::ElementRenderer menuChoice(
            Nui::Observed<ValueT> const& current,
            MenuChoice<ValueT> const& choice,
            std::function<void(ValueT)> const& choose,
            std::vector<Nui::Attribute> extra = {}
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            std::vector<Nui::Attribute> attributes{
                class_ = "document-editor-menu-choice",
                TEST_ID(choice.testId)
                type = "button",
                "aria-pressed"_attr = observe(current).generate([value = choice.value](ValueT const& now) {
                    return now == value ? std::string{"true"} : std::string{"false"};
                }),
                onClick = [value = choice.value, choose]() {
                    choose(value);
                },
            };
            std::ranges::move(extra, std::back_inserter(attributes));
            return button{std::move(attributes)}(
                span{class_ = "document-editor-menu-check"}(Ui5Icons::accept()),
                span{}(choice.label),
                span{class_ = "document-editor-menu-hint"}(choice.hint)
            );
            // clang-format on
        }

        /**
         * @brief The content of a bar item's menu: its title and a group of buttons, one per choice.
         */
        template <typename... ChoiceTs>
        Nui::ElementRenderer menu(std::string const& title, ChoiceTs... choices)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "document-editor-menu", role = "group", "aria-label"_attr = title}(
                div{class_ = "document-editor-menu-title"}(title),
                std::move(choices)...
            );
            // clang-format on
        }
    }

    namespace
    {
        /**
         * @brief The name of the language @p id for the bar, empty for an unknown one.
         */
        std::string shownLanguageName(std::string const& id)
        {
            return Documents::languageNameOf(id).value_or(std::string{});
        }

        /**
         * @brief The name of a document's line ending for the bar, empty for LineEnding::None, which none has.
         */
        std::string shownLineEndingName(TextDocument::LineEnding const& lineEnding)
        {
            return lineEndingName(lineEnding).value_or(std::string{});
        }

        /**
         * @brief The mode of the mode strip's tab @p key, nothing for an unknown key.
         */
        std::optional<TextDocument::DocumentMode> modeOfKey(std::string_view key)
        {
            if (key == "text")
                return TextDocument::DocumentMode::Text;
            if (key == "raw")
                return TextDocument::DocumentMode::RawText;
            if (key == "hex")
                return TextDocument::DocumentMode::Hex;
            return std::nullopt;
        }

        /**
         * @brief What switching a Raw text document to Text does to its lines: how many change their ending, or that
         *        all get one once the endings are lost. Empty when no line changes or Text is not available.
         */
        std::string switchToTextEffect(Documents::Document const& document)
        {
            const auto ending = TextDocument::textEndingFor(document.lineEnding.value());
            if (!ending)
                return {};
            const auto name = lineEndingName(*ending).value();
            auto const& counts = document.rawTextFacts.value().endingCounts;
            if (!counts)
                return fmt::format(fmt::runtime(language->get("documentEditor", "switchToTextLost")), name);
            const auto changed = TextDocument::endingsOtherThan(*counts, *ending);
            if (changed == 0u)
                return {};
            if (changed == 1u)
                return fmt::format(fmt::runtime(language->get("documentEditor", "switchToTextLine")), name);
            return fmt::format(fmt::runtime(language->get("documentEditor", "switchToTextLines")), changed, name);
        }

        /**
         * @brief Whether a save or a reload of the document is under way, which no switch of the mode waits for.
         */
        bool busy(Documents::Document const& document)
        {
            const auto state = document.saveState.value();
            return state == Documents::SaveState::Saving || state == Documents::SaveState::Reloading;
        }

        /**
         * @brief The tooltip of the Text tab in Raw text: why it is disabled, by escapes or by new lines ending in a
         *        lone CR. Empty otherwise.
         */
        std::string textTabTooltip(Documents::Document const& document)
        {
            const auto escaped = document.rawTextFacts.value().escapedCount;
            if (escaped == 1u)
                return language->get("documentEditor", "textNotAvailableOne");
            if (escaped > 1u)
                return fmt::format(fmt::runtime(language->get("documentEditor", "textNotAvailable")), escaped);
            if (!TextDocument::textEndingFor(document.lineEnding.value()))
                return language->get("documentEditor", "textNotAvailableCr");
            return {};
        }

        /**
         * @brief The tooltip of the mode strip's tab for @p mode: why the document cannot switch to it now, empty when
         *        it can or shows it.
         */
        std::string modeTabTooltip(Documents::Document const& document, TextDocument::DocumentMode mode)
        {
            if (document.mode.value() == mode)
                return {};
            if (busy(document))
                return language->get("documentEditor", "modeBusy");
            if (mode == TextDocument::DocumentMode::Text && !document.model && !document.rawText)
                return language->get("documentEditor", "textNotAvailableBinary");
            if (mode == TextDocument::DocumentMode::Hex && document.rawText && !document.rawText->lines().tracking())
                return language->get("documentEditor", "hexNotAvailableLost");
            if (mode == TextDocument::DocumentMode::Text)
                return textTabTooltip(document);
            return {};
        }

        /**
         * @brief Whether the event being handled is a key press, not a click.
         */
        bool byKey()
        {
            const auto event = Nui::val::global("event");
            return isSet(event) && event["type"].as<std::string>() == "keydown";
        }

        /**
         * @brief Whether showing the document in @p mode gives it a new model, which its confirm asks about: Text for
         *        a Raw text model, Raw text for a Text model. Hex, the way back from it and a first model do not.
         */
        bool replacesModel(Documents::Document const& document, TextDocument::DocumentMode mode)
        {
            switch (mode)
            {
                case TextDocument::DocumentMode::Text:
                    return document.rawText != nullptr;
                case TextDocument::DocumentMode::RawText:
                    return document.model != nullptr;
                case TextDocument::DocumentMode::Hex:
                    break;
            }
            return false;
        }

        /**
         * @brief Whether the focus is on nothing or on a tab of a mode strip, where Escape on a confirm leaves it: on
         *        the tab that opened it.
         */
        bool focusLeftOnModes()
        {
            const auto page = Nui::val::global("document");
            const auto focused = page["activeElement"];
            if (!isSet(focused) || focused.strictlyEquals(page["body"]))
                return true;
            return isSet(focused.call<Nui::val>("closest", std::string{"[data-class=\"document-editor-modes\"]"}));
        }

        /**
         * @brief The texts and test ids of a confirm before a switch of the mode.
         */
        struct SwitchConfirmTexts
        {
            std::string title;
            std::string confirm;
            std::string cancel;
            /** @brief Names the confirm's elements: document-switch-to-<key>, -confirm, -cancel. */
            std::string key;
        };
    }

    std::string modeKeyOf(TextDocument::DocumentMode mode)
    {
        switch (mode)
        {
            case TextDocument::DocumentMode::Text:
                return "text";
            case TextDocument::DocumentMode::RawText:
                return "raw";
            case TextDocument::DocumentMode::Hex:
                break;
        }
        return "hex";
    }

    std::optional<std::string> lineEndingName(TextDocument::LineEnding lineEnding)
    {
        switch (lineEnding)
        {
            case TextDocument::LineEnding::Lf:
                return "LF";
            case TextDocument::LineEnding::CrLf:
                return "CRLF";
            case TextDocument::LineEnding::Cr:
                return "CR";
            case TextDocument::LineEnding::None:
                break;
        }
        return std::nullopt;
    }

    std::string encodingName(bool byteOrderMark)
    {
        return byteOrderMark ? language->get("documentEditor", "utf8WithBom") : "UTF-8";
    }

    struct DocumentBottomBar::Implementation
    {
        Documents::DocumentStore* store;
        Ids::DocumentId id;
        /** @brief Called with the mode the user chose to show the document in, after its confirm. */
        std::function<void(TextDocument::DocumentMode)> onSwitchMode;
        /** @brief Gives the focus back to what shows the document. */
        std::function<void()> onFocus;
        /** @brief Shows the document in Hex, its find widget and Go to offset are the bar's in Hex. */
        HexView& hexView;
        /** @brief The Monaco editor that shows the document, undefined until attach. */
        Nui::val editor{Nui::val::undefined()};
        /** @brief Follows the cursor of the editor until detach. */
        Nui::val cursorSubscription{Nui::val::undefined()};
        /** @brief Follows the find widget of the editor until detach. */
        Nui::val findSubscription{Nui::val::undefined()};
        /** @brief The cursor's line, from 1. */
        Nui::Observed<int> line{1};
        /** @brief The cursor's column, from 1. */
        Nui::Observed<int> column{1};
        /** @brief Whether Monaco's find widget is open. */
        Nui::Observed<bool> findOpen{false};
        /** @brief The key of the mode strip's selected tab: the document's mode, Text while its confirm is open. */
        std::shared_ptr<Nui::Observed<std::string>> shownMode{std::make_shared<Nui::Observed<std::string>>("text")};
        /**
         * @brief A confirm before a switch of the mode, and its button that switches, to focus it.
         */
        struct SwitchConfirm
        {
            std::unique_ptr<Snc::Popover> popover{};
            std::weak_ptr<Nui::Dom::BasicElement> confirmButton{};
        };
        /** @brief Asks before Raw text goes to Text. */
        SwitchConfirm switchToText{};
        /** @brief Asks before Text goes to Raw text. */
        SwitchConfirm switchToRawText{};
        /** @brief The line ending's menu in Text, none for read-only documents. */
        std::unique_ptr<Snc::Popover> lineEndingMenu{};
        /** @brief The menu of the ending of new lines in Raw text, none for read-only documents. */
        std::unique_ptr<Snc::Popover> newLineEndingMenu{};
        /** @brief The encoding's menu, none for read-only documents. */
        std::unique_ptr<Snc::Popover> encodingMenu{};
        /** @brief The language's menu, also for read-only documents. */
        std::unique_ptr<Snc::Popover> languageMenu{};
        /** @brief The language menu lists all languages, not only the common ones. */
        Nui::Observed<bool> allLanguages{false};
        /** @brief What the listed languages are filtered by, while all are listed. */
        Nui::Observed<std::string> languageFilter{};
        /** @brief The language Enter in the filter takes, none while the filter is empty or leaves none. */
        Nui::Observed<std::optional<std::string>> enterTarget{};
        /** @brief The language menu's filter field, to focus it. */
        std::weak_ptr<Nui::Dom::BasicElement> languageFilterElement{};
        /** @brief All languages in the menu's order: by name, plain text first. */
        std::vector<TextDocument::Language const*> listedLanguages{};
        /** @brief The menu of the items a narrow bar folds away, it opens their menus. */
        std::unique_ptr<Snc::Popover> overflowMenu{};
        /** @brief The overflow menu's button, the menu closes once it is no longer shown. */
        std::weak_ptr<Nui::Dom::BasicElement> overflowButton{};
        /** @brief A ResizeObserver that watches the overflow menu's button while the menu is open. */
        Nui::val overflowButtonObserver{Nui::val::undefined()};

        Implementation(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(TextDocument::DocumentMode)> onSwitchMode,
            std::function<void()> onFocus,
            HexView& hexView
        )
            : store{store}
            , id{std::move(id)}
            , onSwitchMode{std::move(onSwitchMode)}
            , onFocus{std::move(onFocus)}
            , hexView{hexView}
        {
            auto const* const document = store->find(this->id);
            if (document == nullptr)
                return;
            *shownMode = modeKeyOf(document->mode.value());
            if (!document->readOnly)
                makeMenus(*document);
            makeLanguageMenu(*document);
            makeOverflowMenu(*document);
            makeSwitchConfirms(*document);
        }

        ~Implementation()
        {
            stopWatchingOverflowButton();
            detach();
        }

        Implementation(Implementation const&) = delete;
        Implementation(Implementation&&) = delete;
        Implementation& operator=(Implementation const&) = delete;
        Implementation& operator=(Implementation&&) = delete;

        void detach()
        {
            for (auto* const subscription : {&cursorSubscription, &findSubscription})
            {
                if (isSet(*subscription))
                    subscription->call<void>("dispose");
                *subscription = Nui::val::undefined();
            }
            editor = Nui::val::undefined();
        }

        void attach(Nui::val shownIn)
        {
            detach();
            editor = std::move(shownIn);
            cursorSubscription = codeEditorUtility().call<Nui::val>(
                "onCursorChange",
                editor,
                Nui::bind(
                    [this](Nui::val const& newLine, Nui::val const& newColumn)
                    {
                        line = newLine.as<int>();
                        column = newColumn.as<int>();
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    },
                    std::placeholders::_1,
                    std::placeholders::_2
                )
            );
            findSubscription = codeEditorUtility().call<Nui::val>(
                "onFindChange",
                editor,
                Nui::bind(
                    [this](Nui::val const& open)
                    {
                        findOpen = open.as<bool>();
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    },
                    std::placeholders::_1
                )
            );
        }

        void focusShown()
        {
            if (onFocus)
                onFocus();
        }

        /**
         * @brief Selects the tab of the document's mode in the strip.
         */
        void showMode(Documents::Document const& document)
        {
            *shownMode = modeKeyOf(document.mode.value());
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        /**
         * @brief Whether the strip's tab for @p mode is enabled: the document's mode, or one it can switch to.
         */
        bool modeEnabled(Documents::Document const& document, TextDocument::DocumentMode mode) const
        {
            return document.mode.value() == mode || store->canSwitchMode(id, mode);
        }

        /**
         * @brief The confirm before a switch to @p mode.
         */
        SwitchConfirm& confirmOf(TextDocument::DocumentMode mode)
        {
            return mode == TextDocument::DocumentMode::Text ? switchToText : switchToRawText;
        }

        /**
         * @brief Shows the document in the mode of the tab @p key, where it can switch to it; first asks in the
         *        confirm where that gives it a new model.
         */
        void selectMode(Documents::Document const& document, std::string const& key)
        {
            const auto mode = modeOfKey(key);
            // The arrow keys reach the disabled tabs too.
            if (!mode || *mode == document.mode.value() || !store->canSwitchMode(id, *mode))
                return showMode(document);
            if (!replacesModel(document, *mode))
            {
                // The arrow keys walk the strip: the focus stays on the tab they reached.
                const auto keptFocus = byKey() ? Nui::val::global("document")["activeElement"] : Nui::val::undefined();
                onSwitchMode(*mode);
                showMode(document);
                if (isSet(keptFocus))
                    keptFocus.call<void>("focus");
                return;
            }
            auto& confirm = confirmOf(*mode);
            confirm.popover->open();
            if (const auto button = confirm.confirmButton.lock())
                button->val().call<void>("focus");
        }

        /**
         * @brief The tab strip of the modes; a tab whose mode the document cannot switch to now is disabled.
         */
        Nui::ElementRenderer modeStrip(Documents::Document const& document)
        {
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using TextDocument::DocumentMode;

            const auto disabledUnlessSwitchable = [this, &document](DocumentMode mode)
            {
                return observe(document.mode, document.rawTextFacts, document.lineEnding, document.saveState)
                    .generate([this, &document, mode]() {
                        return !modeEnabled(document, mode);
                    });
            };
            const auto tooltip = [&document](DocumentMode mode)
            {
                return observe(document.mode, document.rawTextFacts, document.lineEnding, document.saveState)
                    .generate([&document, mode]() {
                        return modeTabTooltip(document, mode);
                    });
            };
            // clang-format off
            return Snc::tabStrip({
                .tabs = {
                    {
                        .key = "text",
                        .title = language->get("documentEditor", "modeText"),
                        .attributes = {
                            TEST_ID("document-mode-text")
                            disabled = disabledUnlessSwitchable(DocumentMode::Text),
                            title = tooltip(DocumentMode::Text),
                            switchToText.popover->anchor(),
                        },
                    },
                    {
                        .key = "raw",
                        .title = language->get("documentEditor", "modeRawText"),
                        .attributes = {
                            TEST_ID("document-mode-raw")
                            disabled = disabledUnlessSwitchable(DocumentMode::RawText),
                            title = tooltip(DocumentMode::RawText),
                            switchToRawText.popover->anchor(),
                        },
                    },
                    {
                        .key = "hex",
                        .title = language->get("documentEditor", "modeHex"),
                        .attributes = {
                            TEST_ID("document-mode-hex")
                            disabled = disabledUnlessSwitchable(DocumentMode::Hex),
                            title = tooltip(DocumentMode::Hex),
                        },
                    },
                },
                .selected = shownMode,
                .onSelect = [this, &document](std::string const& key) {
                    selectMode(document, key);
                },
                .label = language->get("documentEditor", "mode"),
                .attributes = {"data-class"_attr = "document-editor-modes"},
            });
            // clang-format on
        }

        /**
         * @brief Makes the confirm before a switch to @p mode: @p effect, that the undo history goes, and the buttons
         *        to switch or to stay. Closing it without a choice stays.
         */
        void makeSwitchConfirm(
            Documents::Document const& document,
            TextDocument::DocumentMode mode,
            SwitchConfirmTexts const& texts,
            Nui::ElementRenderer effect
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            auto& confirm = confirmOf(mode);
            // A read-only document has no undo history to lose.
            Nui::ElementRenderer undoLine = Nui::nil();
            if (!document.readOnly)
                undoLine = div{class_ = "document-editor-menu-text"}(language->get("documentEditor", "switchUndo"));
            // clang-format off
            confirm.popover = std::make_unique<Snc::Popover>(
                Snc::Popover::Options{
                    .id = fmt::format("document-switch-to-{}-{}", texts.key, id.value()),
                    .attributes = {TEST_ID(fmt::format("document-switch-to-{}", texts.key))},
                    .onToggle = [this, &document](bool open) {
                        if (open)
                            return;
                        showMode(document);
                        // A click elsewhere keeps the focus where it went.
                        if (focusLeftOnModes())
                            focusShown();
                    },
                },
                div{class_ = "document-editor-menu", role = "group", "aria-label"_attr = texts.title}(
                    div{class_ = "document-editor-menu-title"}(texts.title),
                    std::move(effect),
                    std::move(undoLine),
                    div{class_ = "document-editor-menu-actions"}(
                        Snc::button({
                            .text = texts.confirm,
                            .attributes = {
                                TEST_ID(fmt::format("document-switch-to-{}-confirm", texts.key))
                                type = "button",
                                reference = [&confirm](std::weak_ptr<Nui::Dom::BasicElement>&& element) {
                                    confirm.confirmButton = std::move(element);
                                },
                                onClick = [this, &document, &confirm, mode]() {
                                    confirm.popover->close();
                                    onSwitchMode(mode);
                                    showMode(document);
                                },
                            },
                            .styleVariant = Snc::StyleVariant::Primary,
                        }),
                        Snc::button({
                            // From Hex the document stays there.
                            .text = observe(document.mode).generate([cancel = texts.cancel](TextDocument::DocumentMode shown) {
                                if (shown == TextDocument::DocumentMode::Hex)
                                    return language->get("documentEditor", "stayInHex");
                                return cancel;
                            }),
                            .attributes = {
                                TEST_ID(fmt::format("document-switch-to-{}-cancel", texts.key))
                                type = "button",
                                onClick = [this, &document, &confirm]() {
                                    confirm.popover->close();
                                    showMode(document);
                                    focusShown();
                                },
                            },
                        })
                    )
                )
            );
            // clang-format on
        }

        /**
         * @brief Makes the confirms before a switch: to Text with how many lines change their ending, to Raw text.
         */
        void makeSwitchConfirms(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            makeSwitchConfirm(
                document,
                TextDocument::DocumentMode::Text,
                {
                    .title = language->get("documentEditor", "switchToTextTitle"),
                    .confirm = language->get("documentEditor", "switchToText"),
                    .cancel = language->get("documentEditor", "stayInRawText"),
                    .key = "text",
                },
                div{
                    class_ = "document-editor-menu-text",
                    TEST_ID("document-switch-to-text-effect")
                    "hidden"_prop = observe(document.rawTextFacts, document.lineEnding).generate(
                        [&document]() {
                            return switchToTextEffect(document).empty();
                        }
                    ),
                }(observe(document.rawTextFacts, document.lineEnding).generate([&document]() {
                    return switchToTextEffect(document);
                }))
            );
            makeSwitchConfirm(
                document,
                TextDocument::DocumentMode::RawText,
                {
                    .title = language->get("documentEditor", "switchToRawTextTitle"),
                    .confirm = language->get("documentEditor", "switchToRawText"),
                    .cancel = language->get("documentEditor", "stayInText"),
                    .key = "raw",
                },
                Nui::nil()
            );
            // clang-format on
        }

        Nui::ElementRenderer cursorItem()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            return span{
                class_ = "document-editor-bar-item document-editor-bar-item-cursor",
                TEST_ID("document-cursor")
            }(observe(line, column).generate([this]() {
                return fmt::format(fmt::runtime(language->get("documentEditor", "cursor")), line.value(), column.value());
            }));
            // clang-format on
        }

        static BarItem<TextDocument::LineEnding> lineEndingItem()
        {
            return {
                .name = &shownLineEndingName,
                .tooltip = language->get("documentEditor", "lineEnding"),
                .menuTitle = language->get("documentEditor", "lineEnding"),
                .testId = "document-line-ending",
                .itemClass = "document-editor-bar-item",
            };
        }

        /**
         * @brief The Raw text item for the ending of new lines; it shows the counts of the endings in the file.
         */
        static BarItem<TextDocument::LineEnding> newLineEndingItem()
        {
            return {
                .name = &shownLineEndingName,
                .tooltip = language->get("documentEditor", "lineEndingsInFile"),
                .menuTitle = language->get("documentEditor", "newLineEnding"),
                .testId = "document-new-line-ending",
                .itemClass = "document-editor-bar-item document-editor-bar-item-counts",
            };
        }

        static BarItem<bool> encodingItem()
        {
            return {
                .name = &encodingName,
                .tooltip = language->get("documentEditor", "encoding"),
                .menuTitle = language->get("documentEditor", "encoding"),
                .testId = "document-encoding",
                .itemClass = "document-editor-bar-item document-editor-bar-item-encoding",
                .menuClass = "document-editor-encoding-menu",
            };
        }

        /**
         * @brief The language item: the shown language's name, a menu to change it.
         */
        static BarItem<std::string> languageItem()
        {
            return {
                .name = &shownLanguageName,
                .tooltip = language->get("documentEditor", "language"),
                .menuTitle = language->get("documentEditor", "language"),
                .testId = "document-language",
                .itemClass = "document-editor-bar-item document-editor-bar-item-language",
                .menuClass = "document-editor-language-menu",
            };
        }

        /**
         * @brief Makes @p popover a menu of @p choices for @p item. A choice calls @p choose, closes the menu and
         *        gives the focus back to the text.
         */
        template <typename ValueT, std::size_t ChoiceCount>
        void makeMenu(
            std::unique_ptr<Snc::Popover>& popover,
            BarItem<ValueT> const& item,
            Nui::Observed<ValueT> const& shown,
            std::array<MenuChoice<ValueT>, ChoiceCount> const& choices,
            std::function<void(ValueT)> choose
        )
        {
            using namespace Nui::Attributes;

            const auto chosen = [this, &popover, choose = std::move(choose)](ValueT value)
            {
                choose(value);
                popover->close();
                focusShown();
                Nui::globalEventContext.executeActiveEventsImmediately();
            };
            std::vector<Nui::Attribute> attributes{TEST_ID(fmt::format("{}-menu", item.testId))};
            if (!item.menuClass.empty())
                attributes.push_back("data-class"_attr = item.menuClass);
            popover = std::make_unique<Snc::Popover>(
                Snc::Popover::Options{
                    .id = fmt::format("{}-{}", item.testId, id.value()),
                    .attributes = std::move(attributes),
                },
                [&]<std::size_t... Indexes>(std::index_sequence<Indexes...>) {
                    return menu(item.menuTitle, menuChoice<ValueT>(shown, choices[Indexes], chosen)...);
                }(std::make_index_sequence<ChoiceCount>{})
            );
        }

        /**
         * @brief Makes the menus of a document that can be edited, those of both modes: it can switch.
         */
        void makeMenus(Documents::Document const& document)
        {
            makeLineEndingMenu(document);
            makeNewLineEndingMenu(document);
            makeMenu<bool>(
                encodingMenu,
                encodingItem(),
                document.byteOrderMark,
                std::array<MenuChoice<bool>, 2>{{
                    {false, encodingName(false), "", "document-encoding-utf8"},
                    {true, encodingName(true), "", "document-encoding-utf8-bom"},
                }},
                [this](bool byteOrderMark)
                {
                    store->setByteOrderMark(id, byteOrderMark);
                }
            );
        }

        /**
         * @brief The Text menu of the line ending of every line.
         */
        void makeLineEndingMenu(Documents::Document const& document)
        {
            using TextDocument::LineEnding;

            makeMenu<LineEnding>(
                lineEndingMenu,
                lineEndingItem(),
                document.lineEnding,
                std::array<MenuChoice<LineEnding>, 2>{{
                    {LineEnding::Lf,
                        *lineEndingName(LineEnding::Lf),
                        language->get("documentEditor", "lineEndingLfHint"),
                        "document-line-ending-lf"},
                    {LineEnding::CrLf,
                        *lineEndingName(LineEnding::CrLf),
                        language->get("documentEditor", "lineEndingCrLfHint"),
                        "document-line-ending-crlf"},
                }},
                [this](LineEnding lineEnding)
                {
                    store->setLineEnding(id, lineEnding);
                }
            );
        }

        /**
         * @brief The Raw text menu of the ending of new lines.
         */
        void makeNewLineEndingMenu(Documents::Document const& document)
        {
            using TextDocument::LineEnding;

            makeMenu<LineEnding>(
                newLineEndingMenu,
                newLineEndingItem(),
                document.lineEnding,
                std::array<MenuChoice<LineEnding>, 3>{{
                    {LineEnding::Lf, *lineEndingName(LineEnding::Lf), "", "document-new-line-ending-lf"},
                    {LineEnding::CrLf, *lineEndingName(LineEnding::CrLf), "", "document-new-line-ending-crlf"},
                    {LineEnding::Cr, *lineEndingName(LineEnding::Cr), "", "document-new-line-ending-cr"},
                }},
                [this](LineEnding lineEnding)
                {
                    store->setLineEnding(id, lineEnding);
                }
            );
        }

        /**
         * @brief The id of the language menu's element @p part, unique per document.
         */
        std::string languageMenuId(std::string_view part) const
        {
            return fmt::format("document-language-{}-{}", part, id.value());
        }

        /**
         * @brief Shows the text in the language @p chosen, closes the menu and gives the focus back to the text.
         */
        void chooseLanguage(std::string const& chosen)
        {
            store->setLanguage(id, chosen);
            languageMenu->close();
            focusShown();
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        /**
         * @brief Lists all languages in the menu and focuses its filter.
         */
        void showAllLanguages()
        {
            allLanguages = true;
            Nui::globalEventContext.executeActiveEventsImmediately();
            if (const auto filter = languageFilterElement.lock())
                filter->val().call<void>("focus");
        }

        /**
         * @brief Takes the filter's new text @p filter and the language Enter takes with it.
         */
        void filterLanguages(std::string filter)
        {
            languageFilter = std::move(filter);
            enterTarget = TextDocument::firstContaining(listedLanguages, languageFilter.value());
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        /**
         * @brief Chooses the language the filter marks, as Enter in the filter does. Nothing while none is marked or
         *        an input method composes text.
         */
        void chooseEnterTarget(Nui::WebApi::KeyboardEvent const& event)
        {
            if (event.key() != "Enter" || event.isComposing() || !enterTarget.value())
                return;
            const auto target = *enterTarget.value();
            chooseLanguage(target);
        }

        /**
         * @brief Whether the language menu lists @p listed now: all that pass the filter, or the common ones and the
         *        shown one.
         */
        bool languageListed(TextDocument::Language const& listed, std::string const& shown) const
        {
            if (allLanguages.value())
                return TextDocument::namesContain(listed, languageFilter.value());
            return listed.id == shown || std::ranges::find(commonLanguages, listed.id) != commonLanguages.end();
        }

        /**
         * @brief The CSS order of @p listed in the language menu: the common ones in their order and the shown one
         *        after them, all by name while all are listed.
         */
        std::string languageOrder(TextDocument::Language const& listed) const
        {
            if (allLanguages.value())
                return "order: 0";
            const auto common = std::ranges::find(commonLanguages, listed.id);
            return fmt::format("order: {}", std::ranges::distance(commonLanguages.begin(), common));
        }

        /**
         * @brief The language menu's choice of @p listed, hidden while not listed, marked while Enter takes it.
         */
        Nui::ElementRenderer languageChoice(
            Documents::Document const& document,
            TextDocument::Language const& listed,
            std::function<void(std::string)> const& chosen
        )
        {
            using namespace Nui::Attributes;

            // clang-format off
            return menuChoice<std::string>(
                document.language,
                {listed.id, Documents::languageNameOf(listed), "", fmt::format("document-language-{}", listed.id)},
                chosen,
                {
                    "hidden"_prop = observe(allLanguages, languageFilter, document.language).generate(
                        [this, &listed, &document]() {
                            return !languageListed(listed, document.language.value());
                        }
                    ),
                    "style"_attr = observe(allLanguages).generate([this, &listed]() {
                        return languageOrder(listed);
                    }),
                    "data-enter-target"_attr = observe(enterTarget).generate(
                        [&listed](std::optional<std::string> const& target) {
                            return target == listed.id ? std::string{"true"} : std::string{"false"};
                        }
                    ),
                }
            );
            // clang-format on
        }

        /**
         * @brief The text of the hint which language Enter takes, empty for none.
         */
        static std::string enterHint(std::optional<std::string> const& target)
        {
            if (!target)
                return {};
            return fmt::format(
                fmt::runtime(language->get("documentEditor", "enterChooses")),
                Documents::languageNameOf(*target).value_or(std::string{})
            );
        }

        /**
         * @brief The language menu's filter field with the hint which language Enter takes.
         */
        Nui::ElementRenderer languageFilterField()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            const auto filterLabel = language->get("documentEditor", "filterLanguages");
            // clang-format off
            return div{
                class_ = "document-editor-language-filter",
                "hidden"_prop = observe(allLanguages).generate([](bool all) { return !all; }),
            }(
                Snc::textInput({
                    .value = languageFilter,
                    .attributes = {
                        TEST_ID("document-language-filter")
                        placeHolder = filterLabel,
                        "aria-label"_attr = filterLabel,
                        "aria-controls"_attr = languageMenuId("choices"),
                        "aria-describedby"_attr = languageMenuId("hint"),
                        "autocomplete"_attr = "off",
                        "spellcheck"_attr = "false",
                        reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& element) {
                            languageFilterElement = std::move(element);
                        },
                        onInput = [this](Nui::val event) {
                            filterLanguages(event["target"]["value"].as<std::string>());
                        },
                        onKeyDown = [this](Nui::WebApi::KeyboardEvent event) {
                            chooseEnterTarget(event);
                        },
                    },
                    .dontUpdateValue = true,
                }),
                div{
                    class_ = "document-editor-language-hint",
                    TEST_ID("document-language-hint")
                    Nui::Attributes::id = languageMenuId("hint"),
                    "hidden"_prop = observe(enterTarget).generate([](std::optional<std::string> const& target) {
                        return !target.has_value();
                    }),
                }(observe(enterTarget).generate([](std::optional<std::string> const& target) {
                    return enterHint(target);
                }))
            );
            // clang-format on
        }

        /**
         * @brief Makes the language menu: the common languages and the shown one, "More languages..." lists all with
         *        a filter. Closing it goes back to the common ones.
         */
        void makeLanguageMenu(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            listedLanguages = TextDocument::sortedByName(Documents::languages(), Documents::plainText);
            const std::function<void(std::string)> chosen = [this](std::string const& value)
            {
                chooseLanguage(value);
            };
            std::vector<Nui::ElementRenderer> choices;
            choices.reserve(listedLanguages.size());
            for (auto const* const listed : listedLanguages)
                choices.push_back(languageChoice(document, *listed, chosen));
            const auto title = language->get("documentEditor", "language");
            // clang-format off
            languageMenu = std::make_unique<Snc::Popover>(
                Snc::Popover::Options{
                    .id = fmt::format("document-language-{}", id.value()),
                    .attributes = {
                        TEST_ID("document-language-menu")
                        "data-class"_attr = languageItem().menuClass,
                    },
                    .onToggle = [this](bool open) {
                        if (open)
                            return;
                        allLanguages = false;
                        languageFilter = std::string{};
                        enterTarget = std::nullopt;
                        Nui::globalEventContext.executeActiveEventsImmediately();
                    },
                },
                div{class_ = "document-editor-menu", role = "group", "aria-label"_attr = title}(
                    div{class_ = "document-editor-menu-title"}(title),
                    languageFilterField(),
                    div{
                        class_ = "document-editor-language-choices",
                        Nui::Attributes::id = languageMenuId("choices"),
                    }(
                        Nui::range(std::move(choices)),
                        [](long long, Nui::ElementRenderer const& choice) -> Nui::ElementRenderer {
                            return choice;
                        }
                    ),
                    button{
                        class_ = "document-editor-menu-choice document-editor-language-more",
                        TEST_ID("document-language-more")
                        type = "button",
                        "hidden"_prop = observe(allLanguages).generate([](bool all) { return all; }),
                        onClick = [this]() {
                            showAllLanguages();
                        },
                    }(language->get("documentEditor", "moreLanguages"))
                )
            );
            // clang-format on
        }

        /**
         * @brief Closes the overflow menu and opens @p folded in its place, with the focus on its checked choice.
         */
        void openFolded(Snc::Popover& folded)
        {
            overflowMenu->close();
            folded.open();
            const auto element = Nui::val::global("document").call<Nui::val>("getElementById", folded.id());
            if (!isSet(element))
                return;
            const auto checked =
                element.call<Nui::val>("querySelector", std::string{"button[aria-pressed=\"true\"]:not([hidden])"});
            if (isSet(checked))
                checked.call<void>("focus");
        }

        /**
         * @brief The overflow menu's row of @p item: its title and the value of @p shown. It opens @p folded, without
         *        a menu the row only shows the value. @p rowClass is what the stylesheet shows it by.
         */
        template <typename ValueT>
        Nui::ElementRenderer foldedRow(
            BarItem<ValueT> const& item,
            std::string const& rowClass,
            Nui::Observed<ValueT> const& shown,
            Snc::Popover* folded
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            const auto text = [name = item.name](ValueT const& value)
            {
                return name(value);
            };
            // clang-format off
            if (folded == nullptr)
                return div{
                    class_ = fmt::format("document-editor-overflow-choice document-editor-overflow-plain {}", rowClass),
                    TEST_ID(fmt::format("{}-folded", item.testId))
                }(
                    span{}(item.menuTitle),
                    span{class_ = "document-editor-menu-hint"}(observe(shown).generate(text))
                );
            return button{
                class_ = fmt::format("document-editor-menu-choice document-editor-overflow-choice {}", rowClass),
                TEST_ID(fmt::format("{}-folded", item.testId))
                type = "button",
                onClick = [this, folded]() {
                    openFolded(*folded);
                },
            }(
                span{}(item.menuTitle),
                span{class_ = "document-editor-menu-hint"}(observe(shown).generate(text)),
                span{class_ = "document-editor-overflow-open"}(Ui5Icons::slim_arrow_right())
            );
            // clang-format on
        }

        /**
         * @brief Makes the observer that closes the overflow menu once its button is no longer shown: the bar widened
         *        and folds nothing.
         */
        void makeOverflowButtonObserver()
        {
            overflowButtonObserver = Nui::val::global("ResizeObserver")
                                         .new_(
                                             Nui::bind(
                                                 [this](Nui::val const& entries, Nui::val const&)
                                                 {
                                                     if (entries[0]["contentRect"]["width"].as<double>() <= 0.0)
                                                         overflowMenu->close();
                                                 },
                                                 std::placeholders::_1,
                                                 std::placeholders::_2
                                             )
                                         );
        }

        /**
         * @brief Watches the overflow menu's button while the menu is open.
         */
        void watchOverflowButton()
        {
            stopWatchingOverflowButton();
            const auto button = overflowButton.lock();
            if (!button)
                return;
            // Reports once at the start too, while the button is shown.
            overflowButtonObserver.call<void>("observe", button->val());
        }

        /**
         * @brief Stops watching the overflow menu's button, once the menu closed.
         */
        void stopWatchingOverflowButton()
        {
            if (isSet(overflowButtonObserver))
                overflowButtonObserver.call<void>("disconnect");
        }

        /**
         * @brief Makes the overflow menu: a row per item a narrow bar can fold away, the stylesheet shows the rows of
         *        the folded ones.
         */
        void makeOverflowMenu(Documents::Document const& document)
        {
            using namespace Nui::Attributes;

            makeOverflowButtonObserver();
            // clang-format off
            overflowMenu = std::make_unique<Snc::Popover>(
                Snc::Popover::Options{
                    .id = fmt::format("document-bar-overflow-{}", id.value()),
                    .attributes = {
                        TEST_ID("document-bar-overflow-menu")
                        "data-class"_attr = "document-editor-overflow-menu",
                    },
                    .onToggle = [this](bool open) {
                        if (open)
                            return watchOverflowButton();
                        stopWatchingOverflowButton();
                    },
                },
                menu(
                    language->get("documentEditor", "barOverflow"),
                    foldedRow(encodingItem(), "document-editor-overflow-encoding", document.byteOrderMark, encodingMenu.get()),
                    foldedRow(languageItem(), "document-editor-overflow-language", document.language, languageMenu.get())
                )
            );
            // clang-format on
        }

        /**
         * @brief The overflow menu's button, shown while the bar folds items away. Then it also anchors their menus:
         *        the stylesheet names it their anchor from these custom properties.
         */
        Nui::ElementRenderer overflowItem()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto label = language->get("documentEditor", "barOverflow");
            // A read-only document has no encoding menu, a name nothing else carries keeps the anchor list valid.
            const auto encodingAnchor =
                encodingMenu ? encodingMenu->anchorName() : std::string{"--document-editor-no-encoding-menu"};
            // clang-format off
            return fragment(
                button{
                    class_ = "document-editor-bar-item document-editor-bar-overflow",
                    TEST_ID("document-bar-overflow")
                    type = "button",
                    title = label,
                    "aria-label"_attr = label,
                    reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& element) {
                        overflowButton = std::move(element);
                    },
                    overflowMenu->target(),
                    style = fmt::format(
                        "--document-editor-overflow-anchor: {}; --document-editor-encoding-anchor: {}; "
                        "--document-editor-language-anchor: {};",
                        overflowMenu->anchorName(),
                        encodingAnchor,
                        languageMenu->anchorName()
                    ),
                }(Ui5Icons::slim_arrow_up()),
                (*overflowMenu)()
            );
            // clang-format on
        }

        /**
         * @brief A bar item that shows @p shown and opens @p popover, plain text without one.
         */
        template <typename ValueT>
        static Nui::ElementRenderer
        menuItem(BarItem<ValueT> const& item, Nui::Observed<ValueT> const& shown, Snc::Popover* popover)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::span;

            const auto text = [name = item.name](ValueT const& value)
            {
                return name(value);
            };
            // clang-format off
            if (popover == nullptr)
                return span{class_ = item.itemClass, TEST_ID(item.testId) title = item.tooltip}(
                    observe(shown).generate(text)
                );
            return fragment(
                button{
                    class_ = item.itemClass,
                    TEST_ID(item.testId)
                    type = "button",
                    title = item.tooltip,
                    popover->target(),
                    popover->anchor(),
                }(observe(shown).generate(text)),
                (*popover)()
            );
            // clang-format on
        }

        /**
         * @brief The Raw text item with the counts of the endings in the file, the CR count in the danger colour; it
         *        opens the menu of the ending for new lines.
         */
        Nui::ElementRenderer lineEndingsItem(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::span;

            const auto item = newLineEndingItem();
            // clang-format off
            auto counts = span{}(
                observe(document.rawTextFacts, document.lineEnding),
                [&document]() -> Nui::ElementRenderer {
                    auto const& counts = document.rawTextFacts.value().endingCounts;
                    if (!counts)
                        return span{}("?");
                    std::vector<Nui::ElementRenderer> shown;
                    for (auto const& count : TextDocument::shownCounts(*counts, document.lineEnding.value()))
                    {
                        if (!shown.empty())
                            shown.push_back(span{}(std::string{" · "}));
                        const auto danger = count.ending == TextDocument::LineEnding::Cr && count.count > 0u;
                        shown.push_back(span{class_ = danger ? "document-editor-bar-danger" : ""}(
                            fmt::format("{} {}", lineEndingName(count.ending).value(), count.count)
                        ));
                    }
                    return span{class_ = "document-editor-bar-counts"}(
                        Nui::range(std::move(shown)),
                        [](long long, Nui::ElementRenderer const& count) -> Nui::ElementRenderer {
                            return count;
                        }
                    );
                }
            );
            if (newLineEndingMenu == nullptr)
                return span{class_ = item.itemClass, TEST_ID(item.testId) title = item.tooltip}(std::move(counts));
            return fragment(
                button{
                    class_ = item.itemClass,
                    TEST_ID(item.testId)
                    type = "button",
                    title = item.tooltip,
                    newLineEndingMenu->target(),
                    newLineEndingMenu->anchor(),
                }(std::move(counts)),
                (*newLineEndingMenu)()
            );
            // clang-format on
        }

        /**
         * @brief How many escapes the Raw text holds, in the warning colour, nothing while it holds none.
         */
        Nui::ElementRenderer escapedItem(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::span;

            // clang-format off
            return span{
                class_ = "document-editor-bar-item document-editor-bar-item-mid document-editor-bar-warning",
                TEST_ID("document-escaped")
                title = language->get("documentEditor", "escapedTooltip"),
                "hidden"_prop = observe(document.rawTextFacts).generate([&document]() {
                    return document.rawTextFacts.value().escapedCount == 0u;
                }),
            }(observe(document.rawTextFacts).generate([&document]() {
                return fmt::format(
                    fmt::runtime(language->get("documentEditor", "escapedCount")),
                    document.rawTextFacts.value().escapedCount
                );
            }));
            // clang-format on
        }

        /**
         * @brief The items about lines: the ending in Text, the counts of the endings and the escapes in Raw text.
         */
        Nui::ElementRenderer lineItems(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            return span{class_ = "document-editor-bar-lines"}(
                observe(document.mode),
                [this, &document]() -> Nui::ElementRenderer {
                    if (document.mode.value() == TextDocument::DocumentMode::RawText)
                        return fragment(lineEndingsItem(document), escapedItem(document));
                    return menuItem(lineEndingItem(), document.lineEnding, lineEndingMenu.get());
                }
            );
            // clang-format on
        }

        /**
         * @brief The items of Hex: the cursor's offset, the byte under it, the selection's length and the size
         *        of the bytes, Find and Go to offset.
         */
        Nui::ElementRenderer hexItems(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;
            using Nui::Elements::span;

            const auto byteText = [&document]() -> std::string
            {
                const auto bytes = Documents::hexBytesOf(document);
                const auto cursor = document.hexCursor.value();
                if (cursor >= bytes.size())
                    return {};
                return fmt::format(
                    fmt::runtime(language->get("documentEditor", "hexByte")),
                    TextDocument::describeByte(static_cast<unsigned char>(bytes[cursor]))
                );
            };
            const auto selectionText = [&document]() -> std::string
            {
                const auto selection = Documents::hexSelectionOf(document);
                if (!selection)
                    return {};
                return fmt::format(
                    fmt::runtime(language->get("documentEditor", "hexSelection")), selection->end - selection->begin
                );
            };
            // clang-format off
            return fragment(
                span{
                    class_ = "document-editor-bar-item",
                    TEST_ID("document-hex-offset")
                    title = language->get("documentEditor", "hexOffsetTooltip"),
                }(observe(document.hexCursor).generate([](std::size_t cursor) {
                    return TextDocument::describeOffset(cursor);
                })),
                span{
                    class_ = "document-editor-bar-item document-editor-bar-item-mid",
                    TEST_ID("document-hex-byte")
                    title = language->get("documentEditor", "hexByteTooltip"),
                    "hidden"_prop = observe(document.hexCursor, document.hexBytesChanges).generate([byteText]() {
                        return byteText().empty();
                    }),
                }(observe(document.hexCursor, document.hexBytesChanges).generate(byteText)),
                span{
                    class_ = "document-editor-bar-item document-editor-bar-item-mid",
                    TEST_ID("document-hex-selection")
                    title = language->get("documentEditor", "hexSelectionTooltip"),
                    "hidden"_prop = observe(document.hexCursor, document.hexAnchor, document.hexBytesChanges).generate([selectionText]() {
                        return selectionText().empty();
                    }),
                }(observe(document.hexCursor, document.hexAnchor, document.hexBytesChanges).generate(selectionText)),
                span{
                    class_ = "document-editor-bar-item document-editor-bar-item-low",
                    TEST_ID("document-hex-size")
                    title = language->get("documentEditor", "hexSizeTooltip"),
                }(observe(document.hexBytesChanges).generate([&document]() {
                    return fmt::format(
                        fmt::runtime(language->get("documentEditor", "hexSize")), Documents::hexBytesOf(document).size()
                    );
                })),
                findButton(hexView.findOpen(), [this]() {
                    hexView.openFind();
                }),
                goToOffsetButton()
            );
            // clang-format on
        }

        /**
         * @brief Find, its menu is open while @p open, @p onFind opens it.
         */
        static Nui::ElementRenderer findButton(Nui::Observed<bool> const& open, std::function<void()> onFind)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            const auto label = language->get("documentEditor", "find");
            // clang-format off
            return button{
                class_ = "document-editor-bar-item document-editor-find",
                TEST_ID("document-find")
                type = "button",
                title = language->get("documentEditor", "findTooltip"),
                "aria-label"_attr = label,
                "aria-keyshortcuts"_attr = "Control+F",
                "aria-expanded"_attr = observe(open).generate([](bool shown) {
                    return shown ? std::string{"true"} : std::string{"false"};
                }),
                onClick = [onFind = std::move(onFind)]() {
                    onFind();
                },
            }(Ui5Icons::search());
            // clang-format on
        }

        Nui::ElementRenderer goToOffsetButton()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            // clang-format off
            return button{
                class_ = "document-editor-bar-item document-editor-bar-item-mid",
                TEST_ID("document-go-to-offset")
                type = "button",
                title = language->get("documentEditor", "goToOffsetTooltip"),
                "aria-label"_attr = language->get("documentEditor", "goToOffset"),
                "aria-keyshortcuts"_attr = "Control+G",
                onClick = [this]() {
                    hexView.openGoTo();
                },
            }(Ui5Icons::journey_arrive());
            // clang-format on
        }

        Nui::ElementRenderer bar(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            // Raw text's counts of the endings are wider, its bar folds its items earlier.
            return div{
                class_ = observe(document.mode).generate([](TextDocument::DocumentMode mode) {
                    if (mode == TextDocument::DocumentMode::RawText)
                        return std::string{"document-editor-bar document-editor-bar-raw"};
                    return std::string{"document-editor-bar"};
                }),
                TEST_ID("document-bar")
            }(
                modeStrip(document),
                (*switchToText.popover)(),
                (*switchToRawText.popover)(),
                span{class_ = "document-editor-bar-spacer"}(),
                span{class_ = "document-editor-bar-items"}(
                    observe(document.mode),
                    [this, &document]() -> Nui::ElementRenderer {
                        if (document.mode.value() == TextDocument::DocumentMode::Hex)
                            return hexItems(document);
                        return fragment(
                            cursorItem(),
                            lineItems(document),
                            menuItem(encodingItem(), document.byteOrderMark, encodingMenu.get()),
                            menuItem(languageItem(), document.language, languageMenu.get()),
                            findButton(findOpen, [this]() {
                                if (isSet(editor))
                                    codeEditorUtility().call<void>("find", editor);
                            }),
                            overflowItem()
                        );
                    }
                )
            );
            // clang-format on
        }
    };

    DocumentBottomBar::DocumentBottomBar(
        Documents::DocumentStore* store,
        Ids::DocumentId id,
        std::function<void(TextDocument::DocumentMode)> onSwitchMode,
        std::function<void()> onFocus,
        HexView& hexView
    )
        : impl_{std::make_unique<
              Implementation>(store, std::move(id), std::move(onSwitchMode), std::move(onFocus), hexView)}
    {}

    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(DocumentBottomBar);

    void DocumentBottomBar::attach(Nui::val editor)
    {
        impl_->attach(std::move(editor));
    }

    void DocumentBottomBar::detach()
    {
        impl_->detach();
    }

    Nui::ElementRenderer DocumentBottomBar::operator()(Documents::Document const& document)
    {
        return impl_->bar(document);
    }
}
