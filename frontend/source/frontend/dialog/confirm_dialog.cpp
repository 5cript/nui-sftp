#include <frontend/dialog/confirm_dialog.hpp>
#include <frontend/dialog/dialog_keys.hpp>
#include <frontend/dialog/localized_button_labels.hpp>
#include <frontend/test_injections.hpp>
#include <log/log.hpp>
#include <utility/language.hpp>
#include <persistence/state_holder.hpp>

#include <script-nui-components/button.hpp>
#include <script-nui-components/resizeable_table.hpp>
#include <script-nui-components/switch.hpp>

#include <script-nui-components/dialog.hpp>

#include <nui/rpc.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/dom/basic_element.hpp>
#include <nui/frontend/api/keyboard_event.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <bit>
#include <functional>
#include <optional>
#include <utility>

using namespace std::string_literals;
namespace Snc = ScriptNuiComponents;

struct ConfirmDialog::Implementation
{
    std::string id;
    Persistence::StateHolder* stateHolder;
    std::unique_ptr<ScriptNuiComponents::Dialog> dialog;
    Snc::ResizableTable table;
    Nui::Observed<std::string> text;
    Nui::Observed<bool> listItemsPresent{false};
    Nui::Observed<bool> showNeverAgain{false};
    Nui::Observed<bool> neverAgainChecked{false};
    std::string currentNeverShowAgainId;
    /** @brief The onClose of the dialog on screen, empty once it ran. */
    std::function<void(std::optional<Button>)> pendingOnClose;
    void const* askedBy{nullptr};
    /** @brief The only button of the dialog on screen, closing it without a button presses that. */
    std::optional<Button> onlyButton{};
    std::unique_ptr<DialogKeys> keys{};
    /** @brief Alternates between "a" and "b", each change starts the pulse of drawAttention() anew. */
    Nui::Observed<std::string> attentionPulse{};
    /** @brief Counts the questions asked, for tests to tell a question from the next one with the same text. */
    TEST_ONLY(Nui::Observed<std::size_t> question{0u};)

    Implementation(std::string id, Persistence::StateHolder& stateHolder)
        : id{std::move(id)}
        , stateHolder{&stateHolder}
        , dialog{}
        , table{
              Snc::ResizableTable::HeaderRow{
                  // Resizeable with dynamic width:
                  Snc::ResizableTable::HeaderTableCell{language->get("confirmDialog", "items"), 600, false},
              },
              // no footer
              std::nullopt,
              // no add feature
              std::nullopt
          }
    {}

    /**
     * @brief Runs the onClose of the dialog that just closed. It may open the next one.
     */
    void answer(std::optional<Button> button)
    {
        keys->closed();
        if (const auto onClose = std::exchange(pendingOnClose, {}))
            onClose(button ? button : onlyButton);
    }
};

ConfirmDialog::ConfirmDialog(std::string id, Persistence::StateHolder& stateHolder)
    : impl_{std::make_unique<Implementation>(std::move(id), stateHolder)}
{
    impl_->keys = std::make_unique<DialogKeys>(
        impl_->id,
        [implementation = impl_.get()](std::optional<Button> button)
        {
            // The dialog answers its close without a button, so its onClose is taken first.
            const auto onClose = std::exchange(implementation->pendingOnClose, {});
            implementation->dialog->close();
            if (onClose)
                onClose(button ? button : implementation->onlyButton);
        }
    );
    impl_->dialog = std::make_unique<ScriptNuiComponents::Dialog>(impl_->id, dialogBody());
}

ROAR_PIMPL_SPECIAL_FUNCTIONS_IMPL(ConfirmDialog);

void ConfirmDialog::open(OpenOptions const& options)
{
    // The dialog on screen is replaced, it closes without a button. Its onClose may open another one.
    while (impl_->pendingOnClose)
        std::exchange(impl_->pendingOnClose, {})(std::nullopt);

    if (options.neverShowAgainId.has_value())
    {
        auto const& neverShow = impl_->stateHolder->stateCache().uiOptions.neverShowAgainDialogs;
        if (neverShow.find(*options.neverShowAgainId) != neverShow.end())
        {
            options.onClose(std::nullopt);
            return;
        }
        impl_->currentNeverShowAgainId = *options.neverShowAgainId;
        impl_->neverAgainChecked = false;
        impl_->showNeverAgain = true;
    }
    else
    {
        impl_->currentNeverShowAgainId.clear();
        impl_->showNeverAgain = false;
    }

    impl_->listItemsPresent = !options.listItems.empty();
    impl_->table.clear();
    // Each row is a nested reactive range plus DOM nodes, so a multi-thousand
    // item drop (bulk transfer confirmation) would build that many rows on the
    // WASM thread and stall. The list is purely informational; the action still
    // runs on the full set, so cap the rendered rows and summarize the rest.
    constexpr std::size_t maxListedRows = 200;
    const auto totalRows = options.listItems.size();
    const auto shownRows = std::min(totalRows, maxListedRows);
    for (std::size_t idx = 0; idx < shownRows; ++idx)
        impl_->table.addRow({options.listItems[idx].text});
    if (totalRows > shownRows)
        impl_->table.addRow({fmt::format(fmt::runtime(language->get("confirmDialog", "andMore")), totalRows - shownRows)});
    impl_->text = options.text;
    TEST_ONLY(impl_->question = impl_->question.value() + 1u;)
    impl_->dialog->setButtonLabels(options.buttonLabels.value_or(localizedButtonLabels()));
    impl_->pendingOnClose = options.onClose;
    impl_->askedBy = options.askedBy;
    // Enter and Escape press the only button.
    impl_->onlyButton =
        std::has_single_bit(static_cast<unsigned>(options.buttons)) ? std::optional{options.buttons} : std::nullopt;
    const bool hasCancel = (options.buttons & Button::Cancel) != Button::Unknown;
    impl_->keys->opens(impl_->onlyButton || !hasCancel ? impl_->onlyButton : std::optional{Button::Cancel});
    impl_->dialog->open(
        {.styleVariant = options.styleVariant,
            .headerText = options.headerText,
            .buttons = options.buttons,
            .initialFocus = options.focusButton ? options.focusButton : impl_->onlyButton,
            .onClose =
                [implementation = impl_.get()](std::optional<Button> button)
            {
                implementation->answer(button);
            },
            .modal = true,
            .mayCloseWithoutButton = impl_->onlyButton || hasCancel}
    );
}

bool ConfirmDialog::isOpen() const
{
    return static_cast<bool>(impl_->pendingOnClose);
}

void ConfirmDialog::drawAttention()
{
    if (!isOpen())
        return;
    impl_->attentionPulse = impl_->attentionPulse.value() == "a" ? "b" : "a";
    Nui::globalEventContext.executeActiveEventsImmediately();
}

void ConfirmDialog::close()
{
    auto onClose = std::exchange(impl_->pendingOnClose, {});
    if (!onClose)
        return;
    impl_->dialog->close();
    onClose(std::nullopt);
}

void ConfirmDialog::closeQuestionOf(void const* asker)
{
    if (impl_->askedBy == asker)
        close();
}

Nui::ElementRenderer ConfirmDialog::dialogBody()
{
    using namespace Nui::Elements;
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    // clang-format off
    return section{
        TEST_ATTRIBUTE("question", impl_->question)
        TEST_ATTRIBUTE("attention", impl_->attentionPulse)
        class_ = "confirm-dialog dialog-attention",
        "data-attention-pulse"_attr = impl_->attentionPulse,
    }(
        textarea{
            class_ = "confirm-dialog-text",
            "readonly"_attr = true,
            "rows"_attr = 10,
            style = "width: 100%; height: 200px; margin-bottom: 10px; resize: auto;"
        }(impl_->text),
        div{
            style = "margin-bottom: 10px;"
        }(
            observe(impl_->listItemsPresent),
            [this](bool present) -> Nui::ElementRenderer {
                if (!present)
                    return Nui::nil();
                return impl_->table({style = "max-height: 200px;"});
            }
        ),
        div{
            style = "display: flex; align-items: center; gap: 8px; margin-top: 10px;"
        }(
            observe(impl_->showNeverAgain),
            [this](bool show) -> Nui::ElementRenderer {
                if (!show)
                    return Nui::nil();
                return div{
                    style = "display: flex; align-items: center; gap: 8px;"
                }(
                    Snc::switch_({
                        .isChecked = impl_->neverAgainChecked,
                        .onChange = [this](bool checked, auto const&) {
                            impl_->neverAgainChecked = checked;
                            impl_->stateHolder->loadModifySave(
                                [checked, id = impl_->currentNeverShowAgainId](Persistence::State& state) {
                                    if (checked)
                                        state.uiOptions.neverShowAgainDialogs.insert(id);
                                    else
                                        state.uiOptions.neverShowAgainDialogs.erase(id);
                                }
                            );
                        },
                        .dontUpdateValue = true,
                    }),
                    div{
                        style = "font-size: 14px; color: var(--muted);"
                    }(language->getObserved("confirmDialog", "neverShowAgain"))
                );
            }
        ),
        impl_->keys->hint()
    );
    // clang-format on
}

Nui::ElementRenderer ConfirmDialog::operator()()
{
    return (*impl_->dialog)();
}