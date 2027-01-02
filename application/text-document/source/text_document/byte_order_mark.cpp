#include <text_document/byte_order_mark.hpp>

namespace TextDocument
{
    namespace
    {
        constexpr std::string_view byteOrderMarkBytes = "\xEF\xBB\xBF";
    }

    MarkedText splitByteOrderMark(std::string_view bytes)
    {
        if (!bytes.starts_with(byteOrderMarkBytes))
            return MarkedText{.text = bytes};
        return MarkedText{.byteOrderMark = true, .text = bytes.substr(byteOrderMarkBytes.size())};
    }

    std::string joinByteOrderMark(bool byteOrderMark, std::string_view text)
    {
        std::string bytes{};
        bytes.reserve(text.size() + byteOrderMarkBytes.size());
        if (byteOrderMark)
            bytes.append(byteOrderMarkBytes);
        bytes.append(text);
        return bytes;
    }
}
