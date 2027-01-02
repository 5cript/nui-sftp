#include <frontend/components/hex_go_to.hpp>
#include <frontend/test_injections.hpp>
#include <text_document/hex_view.hpp>
#include <utility/language.hpp>

#include <script-nui-components/text_input.hpp>

#include <fmt/format.h>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/dom/basic_element.hpp>
#include <nui/frontend/elements.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

namespace Components
{
    namespace
    {
        namespace Snc = ScriptNuiComponents;
    }

    struct HexGoTo::Implementation
    {
        Documents::DocumentStore* store;
        Ids::DocumentId id;
        std::function<void(std::size_t)> onGo;
        HexWidgetEvents events;
        Nui::Observed<bool> open{false};
        Nui::Observed<std::string> text{};
        /** @brief Why Enter did not go, empty while it has not failed. */
        Nui::Observed<std::string> refusal{};
        Nui::Observed<Snc::ValueState> textState{Snc::ValueState::Valid};
        std::weak_ptr<Nui::Dom::BasicElement> field{};
        std::weak_ptr<Nui::Dom::BasicElement> root{};

        Implementation(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(std::size_t)> onGo,
            HexWidgetEvents events
        )
            : store{store}
            , id{std::move(id)}
            , onGo{std::move(onGo)}
            , events{std::move(events)}
        {}

        void refuse(std::string reason)
        {
            refusal = std::move(reason);
            textState = Snc::ValueState::Invalid;
            Nui::globalEventContext.executeActiveEventsImmediately();
            // The refusal makes the field higher.
            events.onChange();
        }

        /**
         * @brief Why @p offset cannot be gone to in @p size bytes, nothing where it can.
         */
        static std::optional<std::string> refusalFor(std::optional<std::uint64_t> offset, std::size_t size)
        {
            if (!offset)
                return language->get("documentEditor", "goToOffsetInvalid");
            if (size == 0u)
                return language->get("documentEditor", "goToOffsetEmpty");
            if (*offset >= size)
                return fmt::format(
                    fmt::runtime(language->get("documentEditor", "goToOffsetPastEnd")),
                    TextDocument::describeOffset(size - 1u)
                );
            return std::nullopt;
        }

        void go()
        {
            auto const* const document = store->find(id);
            if (document == nullptr)
                return;
            const auto offset = TextDocument::parseOffset(text.value());
            if (const auto reason = refusalFor(offset, Documents::hexBytesOf(*document).size()))
                return refuse(*reason);
            close();
            onGo(static_cast<std::size_t>(*offset));
        }

        void show()
        {
            text = std::string{};
            refusal = std::string{};
            textState = Snc::ValueState::Valid;
            open = true;
            Nui::globalEventContext.executeActiveEventsImmediately();
            events.onChange();
            if (const auto element = field.lock())
                element->val().call<void>("focus");
        }

        void close()
        {
            if (!open.value())
                return;
            open = false;
            Nui::globalEventContext.executeActiveEventsImmediately();
            events.onChange();
        }

        /**
         * @brief Closes the field when the focus went somewhere outside it.
         */
        void focusLeft(Nui::val const& event)
        {
            const auto element = root.lock();
            const auto target = event["relatedTarget"];
            if (element && !target.isNull() && !target.isUndefined() && element->val().call<bool>("contains", target))
                return;
            close();
        }

        void keyDown(Nui::WebApi::KeyboardEvent const& event)
        {
            const auto key = event.key();
            if (event.isComposing() || events.onKey(event))
                return;
            if (key == "Enter")
            {
                event.preventDefault();
                return go();
            }
            if (key == "Escape")
            {
                event.preventDefault();
                close();
                events.onClose();
            }
        }

        Nui::ElementRenderer widget()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            const auto label = language->get("documentEditor", "goToOffset");
            // clang-format off
            return div{
                class_ = "hex-go-to",
                TEST_ID("hex-go-to")
                reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& element) {
                    root = std::move(element);
                },
                "focusout"_event = [this](Nui::val event) {
                    focusLeft(event);
                },
                "role"_attr = "dialog",
                "aria-label"_attr = label,
                "hidden"_prop = observe(open).generate([](bool shown) { return !shown; }),
            }(
                Snc::textInput({
                    .value = text,
                    .attributes = {
                        TEST_ID("hex-go-to-input")
                        "aria-label"_attr = label,
                        placeHolder = language->get("documentEditor", "goToOffsetHint"),
                        "autocomplete"_attr = "off",
                        "spellcheck"_attr = "false",
                        reference = [this](std::weak_ptr<Nui::Dom::BasicElement>&& element) {
                            field = std::move(element);
                        },
                        onInput = [this](Nui::val event) {
                            text = event["target"]["value"].as<std::string>();
                            refusal = std::string{};
                            textState = Snc::ValueState::Valid;
                        },
                        onKeyDown = [this](Nui::WebApi::KeyboardEvent event) {
                            keyDown(event);
                        },
                    },
                    .dontUpdateValue = true,
                    .valueState = &textState,
                    .validationMessage = &refusal,
                }),
                span{
                    class_ = "hex-go-to-refusal",
                    TEST_ID("hex-go-to-refusal")
                    "aria-live"_attr = "polite",
                    "hidden"_prop = observe(refusal).generate([](std::string const& reason) { return reason.empty(); }),
                }(refusal)
            );
            // clang-format on
        }
    };

    HexGoTo::HexGoTo(
        Documents::DocumentStore* store,
        Ids::DocumentId id,
        std::function<void(std::size_t)> onGo,
        HexWidgetEvents events
    )
        : impl_{std::make_unique<Implementation>(store, std::move(id), std::move(onGo), std::move(events))}
    {}

    ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(HexGoTo);

    void HexGoTo::open()
    {
        impl_->show();
    }

    void HexGoTo::close()
    {
        impl_->close();
    }

    Nui::Observed<bool> const& HexGoTo::isOpen() const
    {
        return impl_->open;
    }

    double HexGoTo::height() const
    {
        const auto element = impl_->root.lock();
        if (!element)
            return 0.0;
        return element->val()["offsetHeight"].as<double>();
    }

    Nui::ElementRenderer HexGoTo::operator()()
    {
        return impl_->widget();
    }
}
