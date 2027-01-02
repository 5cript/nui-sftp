#include <frontend/copy_row.hpp>

#include <frontend/browser.hpp>
#include <frontend/icons.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <chrono>
#include <memory>

namespace NuiSftpPage
{
    namespace
    {
        constexpr std::chrono::milliseconds answerTime{1600};

        enum class Answer
        {
            None,
            Copied,
            Refused,
        };

        struct CopyState
        {
            Nui::Observed<Answer> answer{Answer::None};
            unsigned int copies{0u};
        };

        void showAnswer(std::shared_ptr<CopyState> const& state, Answer answer)
        {
            state->answer = answer;
            Nui::globalEventContext.executeActiveEventsImmediately();
            Browser::callLater(
                answerTime,
                [state, copy = ++state->copies]()
                {
                    // A later copy shows its answer for its own time.
                    if (copy != state->copies)
                        return;
                    state->answer = Answer::None;
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            );
        }

        void copyToClipboard(Nui::val const& button, std::string const& text, std::shared_ptr<CopyState> const& state)
        {
            auto const refuse = [button, state]()
            {
                Nui::val::global("window")
                    .call<Nui::val>("getSelection")
                    .call<void>("selectAllChildren", button.call<Nui::val>("querySelector", std::string{"code"}));
                showAnswer(state, Answer::Refused);
            };

            auto const clipboard = Nui::val::global("navigator")["clipboard"];
            if (clipboard.isUndefined() || clipboard.isNull())
                return refuse();

            auto const confirm = [state]()
            {
                showAnswer(state, Answer::Copied);
            };
            clipboard.call<Nui::val>("writeText", text).call<void>("then", Nui::bind(confirm), Nui::bind(refuse));
        }

        std::string describe(Answer answer)
        {
            switch (answer)
            {
                case Answer::Copied:
                    return "Copied";
                case Answer::Refused:
                    return "Not copied, the command is selected";
                case Answer::None:
                    break;
            }
            return {};
        }
    }

    Nui::ElementRenderer copyRow(std::string command, std::string source)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::code;
        using Nui::Elements::div;
        using Nui::Elements::span;

        auto const state = std::make_shared<CopyState>();
        std::shared_ptr<Nui::Observed<Answer>> const answer{state, &state->answer};

        // clang-format off
        return div{class_ = "copy-row"}(
            button{
                class_ = "copy-row__button",
                type = "button",
                "aria-label"_attr = fmt::format("Copy the command {}", command),
                onClick = [command, state](Nui::val event) {
                    copyToClipboard(event["currentTarget"], command, state);
                },
            }(
                code{}(command),
                source.empty() ? Nui::ElementRenderer{Nui::nil()}
                               : Nui::ElementRenderer{span{class_ = "copy-row__source"}(source)},
                span{
                    class_ = Nui::observe(answer).generate([](Answer current) -> std::string {
                        return current == Answer::Copied ? "copy-row__state copy-row__state--copied"
                                                         : "copy-row__state";
                    }),
                }(
                    Nui::observe(answer),
                    [](Answer current) -> Nui::ElementRenderer {
                        return icon(current == Answer::Copied ? Icon::Check : Icon::Copy);
                    }
                )
            ),
            span{class_ = "visually-hidden", role = "status"}(
                Nui::observe(answer).generate([](Answer current) {
                    return describe(current);
                })
            )
        );
        // clang-format on
    }
}
