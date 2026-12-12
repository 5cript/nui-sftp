#include <frontend/components/document_bottom_bar.hpp>
#include <frontend/test_injections.hpp>
#include <utility/language.hpp>

#include <script-nui-components/popover.hpp>
#include <script-nui-components/tab_strip.hpp>
#include <ui5-sap-icons/icons/accept.hpp>
#include <ui5-sap-icons/icons/search.hpp>

#include <fmt/format.h>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/utility/functions.hpp>

#include <array>
#include <functional>
#include <string>
#include <utility>

namespace Components
{
    namespace
    {
        namespace Snc = ScriptNuiComponents;

        Nui::val codeEditorUtility()
        {
            return Nui::val::global("codeEditor");
        }

        bool isSet(Nui::val const& value)
        {
            return !value.isUndefined() && !value.isNull();
        }

        /**
         * @brief One choice of a bar item's menu.
         */
        template <typename ValueT>
        struct MenuChoice
        {
            ValueT value;
            std::string label;
            std::string hint;
            std::string testId;
        };

        /**
         * @brief A bar item with a menu: how it shows its value, and what names it.
         */
        template <typename ValueT>
        struct BarItem
        {
            std::string (*name)(ValueT);
            std::string tooltip;
            std::string testId;
            std::string itemClass;
        };

        /**
         * @brief A choice of a bar item's menu, checked while @p current holds its value.
         */
        template <typename ValueT>
        Nui::ElementRenderer menuChoice(
            Nui::Observed<ValueT> const& current,
            MenuChoice<ValueT> const& choice,
            std::function<void(ValueT)> const& choose
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            return button{
                class_ = "document-editor-menu-choice",
                TEST_ID(choice.testId)
                type = "button",
                role = "menuitemradio",
                "aria-checked"_attr = observe(current).generate([value = choice.value](ValueT const& now) {
                    return now == value ? std::string{"true"} : std::string{"false"};
                }),
                onClick = [value = choice.value, choose]() {
                    choose(value);
                },
            }(
                span{class_ = "document-editor-menu-check"}(Ui5Icons::accept()),
                span{}(choice.label),
                span{class_ = "document-editor-menu-hint"}(choice.hint)
            );
            // clang-format on
        }

        template <typename... ChoiceTs>
        Nui::ElementRenderer menu(std::string const& title, ChoiceTs... choices)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "document-editor-menu", role = "menu", "aria-label"_attr = title}(
                div{class_ = "document-editor-menu-title"}(title),
                std::move(choices)...
            );
            // clang-format on
        }
    }

    std::string lineEndingName(TextDocument::LineEnding lineEnding)
    {
        return lineEnding == TextDocument::LineEnding::CrLf ? "CRLF" : "LF";
    }

    std::string encodingName(bool byteOrderMark)
    {
        return byteOrderMark ? language->get("documentEditor", "utf8WithBom") : "UTF-8";
    }

    struct DocumentBottomBar::Implementation
    {
        Documents::DocumentStore* store;
        Ids::DocumentId id;
        Nui::val editor{Nui::val::undefined()};
        /** @brief Follows the cursor of the editor until detach. */
        Nui::val cursorSubscription{Nui::val::undefined()};
        /** @brief Follows the find widget of the editor until detach. */
        Nui::val findSubscription{Nui::val::undefined()};
        Nui::Observed<int> line{1};
        Nui::Observed<int> column{1};
        Nui::Observed<bool> findOpen{false};
        /** @brief Only Text exists yet, the strip always shows it. */
        std::shared_ptr<Nui::Observed<std::string>> shownMode{std::make_shared<Nui::Observed<std::string>>("text")};
        std::unique_ptr<Snc::Popover> lineEndingMenu{};
        std::unique_ptr<Snc::Popover> encodingMenu{};

        Implementation(Documents::DocumentStore* store, Ids::DocumentId id)
            : store{store}
            , id{std::move(id)}
        {}

        ~Implementation()
        {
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

        void focusText()
        {
            if (isSet(editor))
                editor.call<void>("focus");
        }

        Nui::ElementRenderer modeStrip()
        {
            using namespace Nui::Attributes;

            // clang-format off
            return Snc::tabStrip({
                .tabs = {
                    {
                        .key = "text",
                        .title = language->get("documentEditor", "modeText"),
                        .attributes = {TEST_ID("document-mode-text")},
                    },
                    {
                        .key = "raw",
                        .title = language->get("documentEditor", "modeRawText"),
                        .attributes = {TEST_ID("document-mode-raw") disabled = true},
                    },
                    {
                        .key = "hex",
                        .title = language->get("documentEditor", "modeHex"),
                        .attributes = {TEST_ID("document-mode-hex") disabled = true},
                    },
                },
                .selected = shownMode,
                .onSelect = [this](std::string const& key) {
                    // The arrow keys reach the disabled tabs too.
                    if (key == "text")
                        return;
                    *shownMode = std::string{"text"};
                    Nui::globalEventContext.executeActiveEventsImmediately();
                },
                .label = language->get("documentEditor", "mode"),
                .attributes = {"data-class"_attr = "document-editor-modes"},
            });
            // clang-format on
        }

        Nui::ElementRenderer cursorItem()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            return span{
                class_ = "document-editor-bar-item",
                TEST_ID("document-cursor")
            }(observe(line, column).generate([this]() {
                return fmt::format(fmt::runtime(language->get("documentEditor", "cursor")), line.value(), column.value());
            }));
            // clang-format on
        }

        /**
         * @brief A bar item that shows @p shown and opens a menu of @p choices, which calls @p choose and closes. Plain
         *        text for read-only documents.
         */
        template <typename ValueT>
        Nui::ElementRenderer menuItem(
            Documents::Document const& document,
            std::unique_ptr<Snc::Popover>& popover,
            Nui::Observed<ValueT> const& shown,
            BarItem<ValueT> item,
            std::array<MenuChoice<ValueT>, 2> const& choices,
            std::function<void(ValueT)> choose
        )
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
            if (document.readOnly)
                return span{class_ = item.itemClass, TEST_ID(item.testId) title = item.tooltip}(
                    observe(shown).generate(text)
                );
            const auto chosen = [this, &popover, choose = std::move(choose)](ValueT value) {
                choose(value);
                popover->close();
                focusText();
                Nui::globalEventContext.executeActiveEventsImmediately();
            };
            popover = std::make_unique<Snc::Popover>(
                Snc::Popover::Options{.id = fmt::format("{}-{}", item.testId, id.value())},
                menu(
                    item.tooltip,
                    menuChoice<ValueT>(shown, choices[0], chosen),
                    menuChoice<ValueT>(shown, choices[1], chosen)
                )
            );
            return fragment(
                button{
                    class_ = item.itemClass,
                    TEST_ID(item.testId)
                    type = "button",
                    title = item.tooltip,
                    "aria-haspopup"_attr = "menu",
                    popover->target(),
                    popover->anchor(),
                }(observe(shown).generate(text)),
                (*popover)()
            );
            // clang-format on
        }

        Nui::ElementRenderer lineEndingItem(Documents::Document const& document)
        {
            using TextDocument::LineEnding;

            return menuItem<LineEnding>(
                document,
                lineEndingMenu,
                document.lineEnding,
                {
                    .name = &lineEndingName,
                    .tooltip = language->get("documentEditor", "lineEnding"),
                    .testId = "document-line-ending",
                    .itemClass = "document-editor-bar-item",
                },
                {{
                    {LineEnding::Lf,
                        "LF",
                        language->get("documentEditor", "lineEndingLfHint"),
                        "document-line-ending-lf"},
                    {LineEnding::CrLf,
                        "CRLF",
                        language->get("documentEditor", "lineEndingCrLfHint"),
                        "document-line-ending-crlf"},
                }},
                [this](LineEnding lineEnding)
                {
                    store->setLineEnding(id, lineEnding);
                }
            );
        }

        Nui::ElementRenderer encodingItem(Documents::Document const& document)
        {
            return menuItem<bool>(
                document,
                encodingMenu,
                document.byteOrderMark,
                {
                    .name = &encodingName,
                    .tooltip = language->get("documentEditor", "encoding"),
                    .testId = "document-encoding",
                    .itemClass = "document-editor-bar-item document-editor-bar-item-low",
                },
                {{
                    {false, encodingName(false), "", "document-encoding-utf8"},
                    {true, encodingName(true), "", "document-encoding-utf8-bom"},
                }},
                [this](bool byteOrderMark)
                {
                    store->setByteOrderMark(id, byteOrderMark);
                }
            );
        }

        Nui::ElementRenderer findButton()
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
                "aria-expanded"_attr = observe(findOpen).generate([](bool open) {
                    return open ? std::string{"true"} : std::string{"false"};
                }),
                onClick = [this]() {
                    if (isSet(editor))
                        codeEditorUtility().call<void>("find", editor);
                },
            }(Ui5Icons::search());
            // clang-format on
        }

        Nui::ElementRenderer bar(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{
                class_ = "document-editor-bar",
                TEST_ID("document-bar")
            }(
                modeStrip(),
                span{class_ = "document-editor-bar-spacer"}(),
                cursorItem(),
                lineEndingItem(document),
                encodingItem(document),
                findButton()
            );
            // clang-format on
        }
    };

    DocumentBottomBar::DocumentBottomBar(Documents::DocumentStore* store, Ids::DocumentId id)
        : impl_{std::make_unique<Implementation>(store, std::move(id))}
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
