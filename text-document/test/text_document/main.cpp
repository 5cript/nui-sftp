#include "test_detect.hpp"
#include "test_escape_codec.hpp"
#include "test_line_endings.hpp"
#include "test_terminator_table.hpp"

#include <gtest/gtest.h>

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
