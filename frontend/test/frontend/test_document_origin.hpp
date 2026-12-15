#pragma once

#include <frontend/documents/document_origin.hpp>

#include <gtest/gtest.h>

#include <string>

namespace Documents::Test
{
    namespace DocumentOriginTestDetail
    {
        inline RemoteOrigin remote(std::string const& path, std::string user = "deploy")
        {
            return RemoteOrigin{
                .sessionId = Ids::makeSessionId("session"),
                .server =
                    {.protocol = RemoteProtocol::Sftp, .host = "demo.example.org", .port = 22, .user = std::move(user)},
                .path = Paths::RemotePath::make(path).value(),
            };
        }
    }

    TEST(DocumentOriginTests, ARemoteOriginShowsItsPathOnTheServerAndUserAtHost)
    {
        using DocumentOriginTestDetail::remote;
        const Origin origin = remote("/srv/www/deploy.sh");

        EXPECT_TRUE(isRemote(origin));
        EXPECT_EQ(fileNameOf(origin), "deploy.sh");
        EXPECT_EQ(pathTextOf(origin), "/srv/www/deploy.sh");
        EXPECT_EQ(originText(origin), "deploy@demo.example.org:/srv/www/deploy.sh");
        EXPECT_EQ(originText(Origin{remote("/srv/www/deploy.sh", "")}), "demo.example.org:/srv/www/deploy.sh");
    }

    TEST(DocumentOriginTests, ALocalOriginIsItsPath)
    {
        const auto path = Paths::LocalPath::make("/home/test/notes.txt").value();
        const Origin origin = path;

        EXPECT_FALSE(isRemote(origin));
        EXPECT_EQ(fileNameOf(origin), "notes.txt");
        EXPECT_EQ(pathTextOf(origin), path.toUtf8());
        EXPECT_EQ(originText(origin), path.toUtf8());
    }

    TEST(DocumentOriginTests, APathWithoutANameIsShownWhole)
    {
        using DocumentOriginTestDetail::remote;
        const Origin origin = remote("/");

        EXPECT_FALSE(baseNameOf(origin).has_value());
        EXPECT_EQ(fileNameOf(origin), "/");
    }

    TEST(DocumentOriginTests, TheSameFileIsTheSamePathOnTheSameServerForTheSameLogin)
    {
        using DocumentOriginTestDetail::remote;
        const Origin first = remote("/srv/deploy.sh");
        auto otherSession = remote("/srv/deploy.sh");
        otherSession.sessionId = Ids::makeSessionId("reconnected");
        auto otherHost = remote("/srv/deploy.sh");
        otherHost.server.host = "other.example.org";
        auto otherPort = remote("/srv/deploy.sh");
        otherPort.server.port = 2222;
        auto otherProtocol = remote("/srv/deploy.sh");
        otherProtocol.server.protocol = RemoteProtocol::Ftp;
        const Origin local = Paths::LocalPath::make("/srv/deploy.sh").value();

        EXPECT_TRUE(sameFile(first, otherSession));
        EXPECT_FALSE(sameFile(first, remote("/srv/other.sh")));
        EXPECT_FALSE(sameFile(first, remote("/srv/deploy.sh", "root")));
        EXPECT_FALSE(sameFile(first, otherHost));
        EXPECT_FALSE(sameFile(first, otherPort));
        EXPECT_FALSE(sameFile(first, otherProtocol));
        EXPECT_FALSE(sameFile(first, local));
        EXPECT_TRUE(sameFile(local, Origin{Paths::LocalPath::make("/srv/deploy.sh").value()}));
    }

    TEST(DocumentOriginTests, ALinkIsTheSameFileAsWhereItEnds)
    {
        using DocumentOriginTestDetail::remote;
        auto link = remote("/home/deploy/site/index.html");
        link.savedTo = Paths::RemotePath::make("/srv/site/index.html").value();

        EXPECT_TRUE(sameFile(link, remote("/srv/site/index.html")));
        EXPECT_TRUE(sameFile(remote("/srv/site/index.html"), link));
        EXPECT_TRUE(sameFile(link, remote("/home/deploy/site/index.html")));
        EXPECT_FALSE(sameFile(link, remote("/srv/site/other.html")));
    }
}
