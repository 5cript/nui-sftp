#include "test_file_tree.hpp"
#include "test_shell.hpp"
#include "test_simulated_backend.hpp"
#include "test_window_layout.hpp"

#include <gtest/gtest.h>

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
