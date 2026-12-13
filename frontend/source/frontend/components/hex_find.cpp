#include <frontend/components/hex_find.hpp>
#include <frontend/test_injections.hpp>
#include <text_document/byte_search.hpp>
#include <utility/language.hpp>

#include <script-nui-components/text_input.hpp>
#include <ui5-sap-icons/icons/decline.hpp>
#include <ui5-sap-icons/icons/navigation-down-arrow.hpp>
#include <ui5-sap-icons/icons/navigation-up-arrow.hpp>

#include <fmt/format.h>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/dom/basic_element.hpp>
#include <nui/frontend/elements.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <utility>

namespace Components
{
    namespace
    {
        namespace Snc = ScriptNuiComponents;

        /**
         * @brief The bytes @p query stands for: its UTF-8 as text, else the hex bytes it names. Nothing for an empty
         *        query or one that names no hex bytes.
         */
        std::optional<std::string> patternOf(std::string const& query, bool asText)
        {
            if (!asText)
                return TextDocument::parseHexPattern(query);
            if (query.empty())
                return std::nullopt;
            return query;
        }
    }

    struct HexFind::Implementation
    {
        Documents::DocumentStore* store;
        Ids::DocumentId id;
        std::function<void(TextDocument::HexRange)> onMatch;
        std::function<void()> onChange;
        std::function<void()> onClose;
        Nui::Observed<bool> open{false};
        /** @brief Whether the field holds text, else hex bytes. */
        Nui::Observed<bool> asText{false};
        Nui::Observed<std::string> query{};
        /** @brief The bytes the field stands for, nothing while it stands for none. */
        Nui::Observed<std::optional<std::string>> pattern{};
        /** @brief Invalid while the field holds something that names no hex bytes. */
        Nui::Observed<Snc::ValueState> queryState{Snc::ValueState::Valid};
        Nui::Observed<std::string> invalidMessage{};
        std::weak_ptr<Nui::Dom::BasicElement> field{};

        Implementation(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(TextDocument::HexRange)> onMatch,
            std::function<void()> onChange,
            std::function<void()> onClose
        )
            : store{store}
            , id{std::move(id)}
            , onMatch{std::move(onMatch)}
            , onChange{std::move(onChange)}
            , onClose{std::move(onClose)}
            , invalidMessage{language->get("documentEditor", "hexFindInvalid")}
        {}

        /**
         * @brief The match the selection is, nothing where it is none.
         */
        std::optional<std::size_t> selectedMatch(Documents::Document const& document) const
        {
            const auto selection = Documents::hexSelectionOf(document);
            auto const& bytes = pattern.value();
            if (!selection || !bytes)
                return std::nullopt;
            if (Documents::hexBytesOf(document).substr(selection->begin, selection->end - selection->begin) != *bytes)
                return std::nullopt;
            return selection->begin;
        }

        void select(std::optional<std::size_t> match)
        {
            if (match)
                onMatch({.begin = *match, .end = *match + pattern.value()->size()});
        }

        void show()
        {
            open = true;
            Nui::globalEventContext.executeActiveEventsImmediately();
            onChange();
            if (const auto element = field.lock())
            {
                element->val().call<void>("focus");
                element->val().call<void>("select");
            }
        }

        void close()
        {
            if (!open.value())
                return;
            open = false;
            Nui::globalEventContext.executeActiveEventsImmediately();
            onChange();
        }

        void next()
        {
            auto const* const document = store->find(id);
            if (document == nullptr)
                return;
            if (!pattern.value())
                return show();
            const auto current = selectedMatch(*document);
            const auto from = current ? *current + 1u : document->hexCursor.value();
            select(TextDocument::findNext(Documents::hexBytesOf(*document), *pattern.value(), from));
        }

        void previous()
        {
            auto const* const document = store->find(id);
            if (document == nullptr)
                return;
            if (!pattern.value())
                return show();
            const auto before = selectedMatch(*document).value_or(document->hexCursor.value());
            select(TextDocument::findPrevious(Documents::hexBytesOf(*document), *pattern.value(), before));
        }

        /**
         * @brief Takes what the field stands for now and selects its first match from the selection's start, or
         *        from the cursor without a selection.
         */
        void search()
        {
            pattern = patternOf(query.value(), asText.value());
            const auto invalid = !asText.value() && !query.value().empty() && !pattern.value();
            queryState = invalid ? Snc::ValueState::Invalid : Snc::ValueState::Valid;
            Nui::globalEventContext.executeActiveEventsImmediately();
            onChange();
            auto const* const document = store->find(id);
            if (document == nullptr || !pattern.value())
                return;
            const auto selection = Documents::hexSelectionOf(*document);
            const auto from = selection ? selection->begin : document->hexCursor.value();
            select(TextDocument::findNext(Documents::hexBytesOf(*document), *pattern.value(), from));
        }

        void keyDown(Nui::WebApi::KeyboardEvent const& event)
        {
            const auto key = event.key();
            if (event.isComposing())
                return;
            if (key == "Enter" || key == "F3")
            {
                event.preventDefault();
                return event.shiftKey() ? previous() : next();
            }
            if (key == "Escape")
            {
                event.preventDefault();
                close();
                onClose();
            }
        }

        /**
         * @brief Where the selected match is among all: "3 of 9", "? of 9" where the selection is none, empty while
         *        nothing is looked for.
         */
        std::string countText(Documents::Document const& document) const
        {
            if (!open.value() || query.value().empty())
                return {};
            auto const& bytes = pattern.value();
            if (!bytes)
                return language->get("documentEditor", "hexFindInvalid");
            const auto position =
                TextDocument::matchPositionOf(Documents::hexBytesOf(document), *bytes, selectedMatch(document));
            if (position.total == 0u)
                return language->get("documentEditor", "hexFindNone");
            return fmt::format(
                fmt::runtime(language->get("documentEditor", "hexFindCount")),
                position.index ? std::to_string(*position.index) : std::string{"?"},
                position.total ? std::to_string(*position.total) : fmt::format("{}+", TextDocument::matchCountLimit)
            );
        }

        Nui::ElementRenderer modeButton(bool text)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            // clang-format off
            return button{
                class_ = "hex-find-mode",
                TEST_ID(text ? "hex-find-text" : "hex-find-hex")
                type = "button",
                "aria-pressed"_attr = observe(asText).generate([text](bool shownAsText) {
                    return shownAsText == text ? std::string{"true"} : std::string{"false"};
                }),
                onClick = [this, text]() {
                    asText = text;
                    search();
                    if (const auto element = field.lock())
                        element->val().call<void>("focus");
                },
            }(language->get("documentEditor", text ? "hexFindText" : "hexFindHex"));
            // clang-format on
        }

        Nui::ElementRenderer iconButton(
            std::string const& label,
            char const* testId,
            std::function<void()> onPress,
            Nui::ElementRenderer icon
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Attributes::title;

            // clang-format off
            return button{
                class_ = "hex-find-button",
                TEST_ID(testId)
                type = "button",
                title = label,
                "aria-label"_attr = label,
                onClick = [onPress = std::move(onPress)]() {
                    onPress();
                },
            }(std::move(icon));
            // clang-format on
        }

        Nui::ElementRenderer widget(Documents::Document const& document)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            const auto label = language->get("documentEditor", "find");
            // clang-format off
            return div{
                class_ = "hex-find",
                TEST_ID("hex-find")
                "role"_attr = "dialog",
                "aria-label"_attr = language->get("documentEditor", "hexFindLabel"),
                "hidden"_prop = observe(open).generate([](bool shown) { return !shown; }),
            }(
                span{
                    class_ = "hex-find-modes",
                    "role"_attr = "group",
                }(modeButton(false), modeButton(true)),
                Snc::textInput({
                    .value = query,
                    .attributes = {
                        TEST_ID("hex-find-input")
                        "aria-label"_attr = label,
                        placeHolder = observe(asText).generate([](bool text) {
                            return language->get("documentEditor", text ? "hexFindTextHint" : "hexFindHexHint");
                        }),
                        "autocomplete"_attr = "off",
                        "spellcheck"_attr = "false",
                        reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& element) {
                            field = std::move(element);
                        },
                        onInput = [this](Nui::val event) {
                            query = event["target"]["value"].as<std::string>();
                            search();
                        },
                        onKeyDown = [this](Nui::WebApi::KeyboardEvent event) {
                            keyDown(event);
                        },
                    },
                    .dontUpdateValue = true,
                    .valueState = &queryState,
                    .validationMessage = &invalidMessage,
                }),
                span{
                    class_ = "hex-find-count",
                    TEST_ID("hex-find-count")
                    "aria-live"_attr = "polite",
                }(observe(open, query, pattern, document.hexCursor, document.hexAnchor, document.hexBytesChanges).generate(
                    [this, &document]() {
                        return countText(document);
                    }
                )),
                iconButton(language->get("documentEditor", "hexFindPrevious"), "hex-find-previous", [this]() {
                    previous();
                }, Ui5Icons::navigation_up_arrow()),
                iconButton(language->get("documentEditor", "hexFindNext"), "hex-find-next", [this]() {
                    next();
                }, Ui5Icons::navigation_down_arrow()),
                iconButton(language->get("documentEditor", "hexFindClose"), "hex-find-close", [this]() {
                    close();
                    onClose();
                }, Ui5Icons::decline())
            );
            // clang-format on
        }
    };

    HexFind::HexFind(
        Documents::DocumentStore* store,
        Ids::DocumentId id,
        std::function<void(TextDocument::HexRange)> onMatch,
        std::function<void()> onChange,
        std::function<void()> onClose
    )
        : impl_{std::make_unique<
              Implementation>(store, std::move(id), std::move(onMatch), std::move(onChange), std::move(onClose))}
    {}

    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(HexFind);

    void HexFind::open()
    {
        impl_->show();
    }

    void HexFind::close()
    {
        impl_->close();
    }

    void HexFind::next()
    {
        impl_->next();
    }

    void HexFind::previous()
    {
        impl_->previous();
    }

    std::string_view HexFind::found() const
    {
        if (!impl_->open.value() || !impl_->pattern.value())
            return {};
        return *impl_->pattern.value();
    }

    Nui::Observed<bool> const& HexFind::isOpen() const
    {
        return impl_->open;
    }

    Nui::ElementRenderer HexFind::operator()(Documents::Document const& document)
    {
        return impl_->widget(document);
    }
}
