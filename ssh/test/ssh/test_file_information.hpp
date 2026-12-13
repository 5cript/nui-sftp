#pragma once

#include <ssh/file_information.hpp>

#include <gtest/gtest.h>
#include <libssh/sftp.h>

#include <filesystem>

namespace SecureShell::Test
{
    TEST(FileInformationTests, AModeTheServerLeftOutIsUnknownNotZero)
    {
        sftp_attributes_struct attributes{};
        attributes.flags = SSH_FILEXFER_ATTR_SIZE;
        attributes.size = 5u;

        EXPECT_EQ(fromSftpAttributes(&attributes).permissions, std::filesystem::perms::unknown);
    }

    TEST(FileInformationTests, AModeTheServerSentIsKept)
    {
        sftp_attributes_struct attributes{};
        attributes.flags = SSH_FILEXFER_ATTR_PERMISSIONS;
        attributes.permissions = 0640u;

        EXPECT_EQ(fromSftpAttributes(&attributes).permissions, static_cast<std::filesystem::perms>(0640u));
    }
}
