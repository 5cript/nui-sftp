#include <frontend/terminal/terminal_output.hpp>
#include <utility/base64_decoded_size.hpp>

#include <cstddef>
#include <string>
#include <utility>

bool receiveTerminalOutput(
    Nui::val const& message,
    Utility::OutputAcknowledger& acknowledger,
    TerminalOutputHandler const& handler
)
{
    if (!message.hasOwnProperty("data"))
        return false;
    // The decoded text is not the bytes the backend counted, the UTF-8 decoder replaces what is no UTF-8. The base64
    // text stays in JavaScript, its length and its padding are all the count needs.
    const auto encoded = message["data"];
    auto receipt = acknowledger.receive(
        Utility::base64DecodedSize(encoded["length"].as<std::size_t>(), encoded.call<std::string>("slice", -2))
    );
    if (handler)
        handler(Nui::val::global("decodeUtf8Base64")(encoded).as<std::string>(), std::move(receipt));
    return true;
}
