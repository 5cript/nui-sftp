#pragma once

#include <proxy/bypass.hpp>

#include <gtest/gtest.h>

namespace Proxy::Test
{
    TEST(BypassTests, EntriesAreSplitAtCommasWithBlanksAndEmptyOnesDropped)
    {
        EXPECT_EQ(
            bypassEntriesOf(" example.com, ,10.0.0.0/8,,  .local "),
            (std::vector<std::string>{"example.com", "10.0.0.0/8", ".local"})
        );
        EXPECT_TRUE(bypassEntriesOf("").empty());
    }

    TEST(BypassTests, AStarAloneMatchesEverything)
    {
        EXPECT_TRUE(bypasses({"*"}, "example.com"));
        EXPECT_TRUE(bypasses({"*"}, "192.0.2.1"));
        EXPECT_FALSE(bypasses({"*.example.com"}, "ftp.example.com"));
    }

    TEST(BypassTests, ANameMatchesItselfAndItsSubdomains)
    {
        EXPECT_TRUE(bypasses({"example.com"}, "example.com"));
        EXPECT_TRUE(bypasses({"example.com"}, "ftp.example.com"));
        EXPECT_TRUE(bypasses({".example.com"}, "ftp.example.com"));
        EXPECT_TRUE(bypasses({".example.com"}, "example.com"));
        EXPECT_FALSE(bypasses({"example.com"}, "notexample.com"));
        EXPECT_FALSE(bypasses({"ftp.example.com"}, "example.com"));
        EXPECT_FALSE(bypasses({"."}, "example.com"));
    }

    TEST(BypassTests, CaseAndATrailingDotDoNotMatter)
    {
        EXPECT_TRUE(bypasses({"Example.COM."}, "ftp.example.com"));
        EXPECT_TRUE(bypasses({"example.com"}, "FTP.Example.Com."));
    }

    TEST(BypassTests, AddressesMatchTheSameAddressOnly)
    {
        EXPECT_TRUE(bypasses({"192.0.2.1"}, "192.0.2.1"));
        EXPECT_FALSE(bypasses({"192.0.2.1"}, "192.0.2.10"));
        EXPECT_TRUE(bypasses({"::1"}, "::1"));
        EXPECT_TRUE(bypasses({"[2001:db8::1]"}, "2001:DB8:0::1"));
        EXPECT_TRUE(bypasses({"2001:db8::1"}, "[2001:db8::1]"));
    }

    TEST(BypassTests, ANameNeverMatchesAnAddressEntryAndTheOtherWayRound)
    {
        EXPECT_FALSE(bypasses({"127.0.0.1"}, "localhost"));
        EXPECT_FALSE(bypasses({"10.0.0.0/8"}, "intranet"));
        EXPECT_FALSE(bypasses({"1"}, "10.0.0.1"));
    }

    TEST(BypassTests, CidrRangesMatchTheAddressesInThem)
    {
        EXPECT_TRUE(bypasses({"10.0.0.0/8"}, "10.200.3.4"));
        EXPECT_FALSE(bypasses({"10.0.0.0/8"}, "11.0.0.1"));
        EXPECT_TRUE(bypasses({"192.168.16.0/20"}, "192.168.31.255"));
        EXPECT_FALSE(bypasses({"192.168.16.0/20"}, "192.168.32.0"));
        EXPECT_TRUE(bypasses({"0.0.0.0/0"}, "203.0.113.9"));
        EXPECT_TRUE(bypasses({"192.0.2.7/32"}, "192.0.2.7"));
        EXPECT_FALSE(bypasses({"192.0.2.7/32"}, "192.0.2.6"));
        EXPECT_TRUE(bypasses({"2001:db8::/32"}, "2001:db8:ffff::1"));
        EXPECT_FALSE(bypasses({"2001:db8::/32"}, "2001:db9::1"));
        EXPECT_FALSE(bypasses({"10.0.0.0/8"}, "::ffff:10.0.0.1"));
    }

    TEST(BypassTests, BrokenRangesMatchNothing)
    {
        EXPECT_FALSE(bypasses({"10.0.0.0/33"}, "10.0.0.1"));
        EXPECT_FALSE(bypasses({"10.0.0.0/x"}, "10.0.0.1"));
        EXPECT_FALSE(bypasses({"intranet/8"}, "10.0.0.1"));
        EXPECT_FALSE(bypasses({"10.0.0.0/"}, "10.0.0.1"));
    }

    TEST(BypassTests, NoEntriesMatchNothing)
    {
        EXPECT_FALSE(bypasses({}, "example.com"));
    }
}
