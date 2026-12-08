#pragma once

#include <frontend/session_components/operation_queue/transfer_limit.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <functional>
#include <memory>
#include <string>

/**
 * @brief The transfer rate limit in the header of the operation queue: a button that says the limit and a popup
 *        that edits it, with a switch and per direction a number, a unit and a logarithmic slider.
 */
class TransferLimitControl
{
  public:
    struct Options
    {
        /** @brief Tells the controls on the page apart, part of the element ids. Letters, digits, - and _. */
        std::string id;

        /** @brief Called with the limit after the user changed it. A drag of a slider calls it on release. */
        std::function<void(TransferLimit::Limits const&)> onChange = {};
    };

    explicit TransferLimitControl(Options options);

    ~TransferLimitControl();
    TransferLimitControl(TransferLimitControl const&) = delete;
    TransferLimitControl(TransferLimitControl&&);
    TransferLimitControl& operator=(TransferLimitControl const&) = delete;
    TransferLimitControl& operator=(TransferLimitControl&&);

    /**
     * @brief Shows @p limits without a call of onChange.
     */
    void limits(TransferLimit::Limits const& limits);

    /** @brief The limit the control shows. */
    TransferLimit::Limits const& limits() const;

    Nui::ElementRenderer operator()();

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
