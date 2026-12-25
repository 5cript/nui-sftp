#include "test_blocking_tunnel.hpp"
#include "test_bypass.hpp"
#include "test_decide.hpp"
#include "test_environment_report.hpp"
#include "test_environment_url.hpp"
#include "test_http_connect_codec.hpp"
#include "test_socks5_codec.hpp"
#include "test_targets.hpp"
#include "test_tunnel.hpp"

#include <gtest/gtest.h>

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
