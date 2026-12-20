#include "test_bypass.hpp"
#include "test_decide.hpp"
#include "test_environment_url.hpp"

#include <gtest/gtest.h>

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
