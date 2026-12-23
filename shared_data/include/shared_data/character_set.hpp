#pragma once

#include <boost/describe/enum.hpp>

namespace SharedData
{
    /**
     * @brief A character set of file names on a server. Every one keeps ASCII as it is.
     */
    enum class CharacterSet
    {
        Utf8,
        Windows1250,
        Windows1251,
        Windows1252,
        Windows1253,
        Windows1254,
        Windows1255,
        Windows1256,
        Windows1257,
        Windows1258,
        Iso8859_1,
        Iso8859_2,
        Iso8859_3,
        Iso8859_4,
        Iso8859_5,
        Iso8859_6,
        Iso8859_7,
        Iso8859_8,
        Iso8859_9,
        Iso8859_13,
        Iso8859_15,
        ShiftJis
    };
    BOOST_DESCRIBE_ENUM(
        CharacterSet,
        Utf8,
        Windows1250,
        Windows1251,
        Windows1252,
        Windows1253,
        Windows1254,
        Windows1255,
        Windows1256,
        Windows1257,
        Windows1258,
        Iso8859_1,
        Iso8859_2,
        Iso8859_3,
        Iso8859_4,
        Iso8859_5,
        Iso8859_6,
        Iso8859_7,
        Iso8859_8,
        Iso8859_9,
        Iso8859_13,
        Iso8859_15,
        ShiftJis
    )
}
