#pragma once

#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <memory>

class InputDialog
{
  public:
    InputDialog(std::string id);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(InputDialog);

    Nui::ElementRenderer operator()();

    struct OpenOptions
    {
        std::string whatFor{};
        std::string prompt{};
        std::string headerText{};
        std::string initialValue{};
        bool isPassword{false};
        /** @brief Who asks, see closeQuestionOf(). */
        void const* askedBy{nullptr};
        std::function<void(std::optional<std::string> const&)> onConfirm;
    };
    void open(OpenOptions const& options);

    /**
     * @brief Takes the question @p asker asked off the screen like a cancel, for an asker that goes away. Leaves the
     *        question of anyone else alone.
     */
    void closeQuestionOf(void const* asker);

  private:
    Nui::ElementRenderer dialogBody();

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};