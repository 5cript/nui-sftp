#pragma once

#include <utility/output_acknowledger.hpp>

#include <nui/frontend/val.hpp>

#include <functional>
#include <string>

/**
 * @brief Takes output of a terminal channel and the receipt to complete once the terminal processed it.
 */
using TerminalOutputHandler = std::function<void(std::string const& data, Utility::OutputReceipt receipt)>;

/**
 * @brief Passes the base64 output of a message from the backend to @p handler, with a receipt of @p acknowledger for
 *        the bytes the backend sent.
 *
 * @param message The message, which carries the output as `data`.
 * @return false when the message carries no output.
 */
bool receiveTerminalOutput(
    Nui::val const& message,
    Utility::OutputAcknowledger& acknowledger,
    TerminalOutputHandler const& handler
);
