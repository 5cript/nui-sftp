#pragma once

#include <string>

namespace NuiSftpPage
{
    /**
     * @brief What decides how long a copy from one folder of a server to another one takes.
     */
    struct CopyConditions
    {
        double gigabytes{16.0};
        double downloadMegabits{100.0};
        double uploadMegabits{20.0};
        /**
         * @brief How much the disk of the server copies in a second.
         */
        double diskMegabytes{500.0};
    };

    /**
     * @brief The durations of both ways, in seconds.
     */
    struct CopyEstimate
    {
        double download;
        double upload;
        double onServer;

        /**
         * @brief The whole way through the local computer.
         */
        double throughComputer() const
        {
            return download + upload;
        }
    };

    /**
     * @brief Calculates both ways from the conditions alone, without any overhead.
     */
    CopyEstimate estimateCopy(CopyConditions const& conditions);

    /**
     * @brief Writes a duration with its two largest units, for example 2 h 3 min.
     *
     * @param seconds The duration.
     */
    std::string describeDuration(double seconds);

    /**
     * @brief Rounds to two significant digits, so a slider shows even numbers.
     *
     * @param value A positive number.
     */
    double roundToTwoDigits(double value);
}
