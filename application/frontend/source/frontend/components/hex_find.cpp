#include <frontend/components/hex_find.hpp>
#include <frontend/monaco_glue.hpp>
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
#include <cstdint>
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
        /**
         * @brief How many matches there are in a version of the bytes.
         */
        struct Counted
        {
            /** @brief The Document::hexBytesChanges of the bytes counted. */
            std::uint64_t bytesVersion{0};
            /** @brief Nothing past TextDocument::matchCountLimit. */
            std::optional<std::size_t> total{};
        };

        Documents::DocumentStore* store;
        Ids::DocumentId id;
        std::function<void(TextDocument::HexRange, TextDocument::HexPane)> onMatch;
        HexWidgetEvents events;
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
        std::weak_ptr<Nui::Dom::BasicElement> root{};
        /** @brief Whether the focus is in the widget, the only time its count speaks to screen readers. */
        Nui::Observed<bool> focused{false};
        /** @brief The matches of the pattern, counted once per version of the bytes, nothing before. */
        std::optional<Counted> counted{};

        Implementation(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(TextDocument::HexRange, TextDocument::HexPane)> onMatch,
            HexWidgetEvents events
        )
            : store{store}
            , id{std::move(id)}
            , onMatch{std::move(onMatch)}
            , events{std::move(events)}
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
            if (!match)
                return;
            const auto pane = asText.value() ? TextDocument::HexPane::Ascii : TextDocument::HexPane::Bytes;
            onMatch({.begin = *match, .end = *match + pattern.value()->size()}, pane);
        }

        /**
         * @brief Whether the focus going to @p target stays in the widget.
         */
        bool staysInside(Nui::val const& target) const
        {
            const auto element = root.lock();
            return element && MonacoGlue::isSet(target) && element->val().call<bool>("contains", target);
        }

        void show()
        {
            open = true;
            Nui::globalEventContext.executeActiveEventsImmediately();
            events.onChange();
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
            events.onChange();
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
            counted.reset();
            const auto invalid = !asText.value() && !query.value().empty() && !pattern.value();
            queryState = invalid ? Snc::ValueState::Invalid : Snc::ValueState::Valid;
            Nui::globalEventContext.executeActiveEventsImmediately();
            events.onChange();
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
            if (event.isComposing() || events.onKey(event))
                return;
            if (key == "Enter")
            {
                event.preventDefault();
                return event.shiftKey() ? previous() : next();
            }
            if (key == "Escape")
            {
                event.preventDefault();
                close();
                events.onClose();
            }
        }

        /**
         * @brief How many matches the pattern has in the document's bytes, nothing past the limit and for no
         *        pattern. Counted again only when the bytes or the pattern changed.
         */
        std::optional<std::size_t> totalOf(Documents::Document const& document)
        {
            auto const& bytes = pattern.value();
            if (!bytes)
                return std::nullopt;
            const auto version = document.hexBytesChanges.value();
            if (!counted || counted->bytesVersion != version)
            {
                const auto shown = Documents::hexBytesOf(document);
                counted = Counted{
                    .bytesVersion = version,
                    .total = TextDocument::countMatchesBefore(shown, *bytes, shown.size()),
                };
            }
            return counted->total;
        }

        /**
         * @brief Whether there is no match to step to.
         */
        bool nothingFound(Documents::Document const& document)
        {
            return !pattern.value() || totalOf(document) == 0u;
        }

        /**
         * @brief Where the selected match is among all: "3 of 9", "? of 9" where the selection is none, empty while
         *        nothing is looked for.
         */
        std::string countText(Documents::Document const& document)
        {
            if (!open.value() || query.value().empty())
                return {};
            auto const& bytes = pattern.value();
            if (!bytes)
                return language->get("documentEditor", "hexFindInvalid");
            const auto total = totalOf(document);
            if (total == 0u)
                return language->get("documentEditor", "hexFindNone");
            const auto match = selectedMatch(document);
            const auto number =
                match ? TextDocument::matchNumberOf(Documents::hexBytesOf(document), *bytes, *match) : std::nullopt;
            return fmt::format(
                fmt::runtime(language->get("documentEditor", "hexFindCount")),
                number ? std::to_string(*number) : std::string{"?"},
                total ? std::to_string(*total) : fmt::format("{}+", TextDocument::matchCountLimit)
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

        static Nui::ElementRenderer iconButton(
            std::string const& label,
            [[maybe_unused]] char const* testId,
            std::function<void()> onPress,
            Nui::ElementRenderer icon,
            Nui::Attribute disabled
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
                std::move(disabled),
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
            const auto stepDisabled = [this, &document]()
            {
                return "disabled"_prop = observe(open, pattern, document.hexBytesChanges)
                                             .generate(
                                                 [this, &document]()
                                                 {
                                                     return nothingFound(document);
                                                 }
                                             );
            };
            // clang-format off
            return div{
                class_ = "hex-find",
                TEST_ID("hex-find")
                reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& element) {
                    root = std::move(element);
                },
                "role"_attr = "dialog",
                "aria-label"_attr = language->get("documentEditor", "hexFindLabel"),
                "hidden"_prop = observe(open).generate([](bool shown) { return !shown; }),
                "focusin"_event = [this]() {
                    focused = true;
                },
                "focusout"_event = [this](Nui::val event) {
                    focused = staysInside(event["relatedTarget"]);
                },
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
                            // An input method searches once it is done.
                            if (!event["isComposing"].as<bool>())
                                search();
                        },
                        "compositionend"_event = [this](Nui::val event) {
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
                    "aria-live"_attr = observe(focused).generate([](bool inside) {
                        return inside ? "polite" : "off";
                    }),
                }(observe(open, query, pattern, document.hexCursor, document.hexAnchor, document.hexBytesChanges).generate(
                    [this, &document]() {
                        return countText(document);
                    }
                )),
                iconButton(language->get("documentEditor", "hexFindPrevious"), "hex-find-previous", [this]() {
                    previous();
                }, Ui5Icons::navigation_up_arrow(), stepDisabled()),
                iconButton(language->get("documentEditor", "hexFindNext"), "hex-find-next", [this]() {
                    next();
                }, Ui5Icons::navigation_down_arrow(), stepDisabled()),
                iconButton(language->get("documentEditor", "hexFindClose"), "hex-find-close", [this]() {
                    close();
                    events.onClose();
                }, Ui5Icons::decline(), "disabled"_prop = false)
            );
            // clang-format on
        }
    };

    HexFind::HexFind(
        Documents::DocumentStore* store,
        Ids::DocumentId id,
        std::function<void(TextDocument::HexRange, TextDocument::HexPane)> onMatch,
        HexWidgetEvents events
    )
        : impl_{std::make_unique<Implementation>(store, std::move(id), std::move(onMatch), std::move(events))}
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

    double HexFind::height() const
    {
        const auto element = impl_->root.lock();
        if (!element)
            return 0.0;
        return element->val()["offsetHeight"].as<double>();
    }

    Nui::ElementRenderer HexFind::operator()(Documents::Document const& document)
    {
        return impl_->widget(document);
    }
}
