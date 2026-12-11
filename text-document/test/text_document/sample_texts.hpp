#pragma once

#include <cstddef>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace TextDocument::Test
{
    /**
     * @brief Small texts with every line ending, lone CRs, invalid UTF-8, NUL bytes, byte order marks, Unicode line
     * separators and binary data.
     */
    inline std::vector<std::pair<std::string, std::string>> sampleTexts()
    {
        std::string chunkBoundary(65535u, 'x');
        chunkBoundary[100] = '\n';
        std::string middle(65534u, 'y');
        middle[50] = '\n';
        chunkBoundary += "\r\n" + middle + "\r\r\ntail\r\r\nend\n";

        std::mt19937 generator{12345u};
        std::string allBytes(4096u, '\0');
        for (std::size_t index = 0; index < allBytes.size(); ++index)
            allBytes[index] = static_cast<char>(index < 256u ? index : generator() % 256u);

        return {
            {"lf", "alpha\nbeta\ngamma\n"},
            {"crlf", "alpha\r\nbeta\r\ngamma\r\n"},
            {"mixed", "one\ntwo\r\nthree\nfour\r\nfive\nsix"},
            {"lone-cr", "one\rtwo\nthree\rfour\nfive\n"},
            {"cr-eof", "one\ntwo\r"},
            {"only-cr", "a\rb\rc\r"},
            {"chunk-boundary", chunkBoundary},
            {"invalid-utf8",
                "ok line\n\xFF\xFE\xC3\x28\xED\xA0\x80\xF0\x9F\x98\n"
                "umlauts \xC3\xA4\xC3\xB6\xC3\xBC \xF0\x9F\x98\x80\r\n"
                "\xC0\xAF\xE0\x80\x80\xF4\x90\x80\x80\rlast \xF0\x9F"},
            {"nul", std::string{"a\0b\n\0\0\r\nafter nul\n\0", 19u}},
            {"bom",
                "\xEF\xBB\xBF"
                "bom\r\nline\n"},
            {"double-bom", "\xEF\xBB\xBF\xEF\xBB\xBFx\n"},
            {"u2028",
                "a\xE2\x80\xA8"
                "b\xE2\x80\xA9"
                "c\nd\xC2\x85"
                "e\r\n"},
            {"empty", ""},
            {"all-bytes", allBytes},
            {"binary-mix",
                std::string{"header one\r\nheader two\n\x00\x01\xFF\rplain\rsecond\n\x89PNG\r\n\x1A\ntail", 52u}},
        };
    }
}
