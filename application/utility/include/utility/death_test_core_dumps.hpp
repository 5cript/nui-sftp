#pragma once

#include <gtest/gtest.h>

#ifdef __linux__
#    include <sys/prctl.h>
#endif

namespace Utility
{
    /**
     * @brief Keeps a gtest death test from leaving a core dump of a crash it expects. Only its re-executed child is
     *        affected, a test that crashes unexpectedly still dumps. Call it after InitGoogleTest. Does nothing
     *        outside of Linux, where a core dump handler like systemd-coredump stores every crash.
     */
    inline void disableCoreDumpsInDeathTestChild()
    {
#ifdef __linux__
        if (!GTEST_FLAG_GET(internal_run_death_test).empty())
            ::prctl(PR_SET_DUMPABLE, 0, 0, 0, 0);
#endif
    }
}
