#include <frontend/app_demo/demo_data.hpp>

#include <fmt/chrono.h>
#include <fmt/format.h>

#include <array>
#include <string_view>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        constexpr std::int64_t minute = 60;
        constexpr std::int64_t hour = 60 * minute;
        constexpr std::int64_t day = 24 * hour;

        constexpr std::string_view indexPage = R"html(<!doctype html>
<html lang="en">
<head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>Example Studio</title>
    <link rel="stylesheet" href="css/main.css">
    <link rel="icon" href="images/logo.svg" type="image/svg+xml">
</head>
<body>
    <header class="site-header">
        <img src="images/logo.svg" alt="Example Studio" width="120">
        <nav>
            <a href="about.html">About</a>
            <a href="blog/">Blog</a>
        </nav>
    </header>

    <main id="index">
        <!-- The picture changes with the season. -->
        <img src="images/hero.jpg" alt="The harbour in the morning">
        <h1>Photographs of small harbours</h1>
        <p>
            Pictures from the north coast, taken between 2019 and today.
            The whole collection is one download.
        </p>
        <ul class="downloads">
            <li><a href="photos.zip" download>All photos (86.4 MB)</a></li>
            <li><a href="tour.mp4">A walk along the pier</a></li>
        </ul>
    </main>

    <footer>
        <p>© Example Studio</p>
    </footer>
</body>
</html>
)html";

        constexpr std::string_view indexPageOnServer = R"html(<!doctype html>
<html lang="en">
<head>
    <meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>Example Studio</title>
    <link rel="stylesheet" href="css/main.css">
    <link rel="icon" href="images/logo.svg" type="image/svg+xml">
</head>
<body>
    <header class="site-header">
        <img src="images/logo.svg" alt="Example Studio" width="120">
        <nav>
            <a href="about.html">About</a>
            <a href="blog/">Blog</a>
        </nav>
    </header>

    <main id="index">
        <!-- The picture changes with the season. -->
        <img src="images/hero.jpg" alt="The harbour in the morning">
        <h1>Photographs of small harbours</h1>
        <p>
            Pictures from the north coast, taken between 2019 and today.
        </p>
    </main>

    <footer>
        <p>© Example Studio</p>
    </footer>
</body>
</html>
)html";

        constexpr std::string_view aboutPage = R"html(<!doctype html>
<html lang="en">
<head>
    <meta charset="utf-8">
    <title>About Example Studio</title>
    <link rel="stylesheet" href="css/main.css">
</head>
<body>
    <h1>About</h1>
    <p>Two people, one boat and a few cameras.</p>
    <p>Mail: studio@example.com</p>
</body>
</html>
)html";

        constexpr std::string_view mainStyles = R"css(:root {
    --accent: #1f6f78;
    --text: #20302f;
}

body {
    margin: 0 auto;
    max-width: 64rem;
    color: var(--text);
    font-family: "Source Sans 3", sans-serif;
}

.site-header {
    display: flex;
    justify-content: space-between;
    align-items: center;
    padding: 1.5rem 0;
}

.downloads a {
    color: var(--accent);
}
)css";

        constexpr std::string_view printStyles = "nav, footer {\n    display: none;\n}\n";

        constexpr std::string_view logo =
            "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 120 40\">\n"
            "    <path d=\"M4 30q14-22 28 0t28 0\" fill=\"none\" stroke=\"#1f6f78\" stroke-width=\"5\"/>\n"
            "</svg>\n";

        constexpr std::string_view robots =
            "User-agent: *\nDisallow: /drafts/\n\nSitemap: https://example.com/sitemap.xml\n";

        std::string postPage(std::string_view title, std::string_view text)
        {
            return fmt::format(
                "<!doctype html>\n<html lang=\"en\">\n<head>\n    <meta charset=\"utf-8\">\n    <title>{0}</title>\n"
                "    <link rel=\"stylesheet\" href=\"../css/main.css\">\n</head>\n<body>\n    <h1>{0}</h1>\n"
                "    <p>{1}</p>\n</body>\n</html>\n",
                title,
                text
            );
        }

        std::string accessLog(std::int64_t now)
        {
            constexpr std::array<std::string_view, 4> visitors{
                "203.0.113.24",
                "198.51.100.42",
                "192.0.2.15",
                "203.0.113.81",
            };
            constexpr std::array<std::string_view, 6> requests{
                "GET / HTTP/2.0\" 200 1563",
                "GET /css/main.css HTTP/2.0\" 200 412",
                "GET /images/hero.jpg HTTP/2.0\" 200 3412877",
                "GET /about.html HTTP/2.0\" 200 312",
                "GET /photos.zip HTTP/2.0\" 404 153",
                "GET /blog/autumn.html HTTP/2.0\" 200 284",
            };
            constexpr std::size_t lineCount = 60u;
            std::string log{};
            for (std::size_t index = 0u; index != lineCount; ++index)
            {
                const auto time = now - static_cast<std::int64_t>(lineCount - index) * 97;
                log += fmt::format(
                    "{} - - [{:%d/%b/%Y:%H:%M:%S +0000}] \"{}\n",
                    visitors[index / 5u % visitors.size()],
                    std::chrono::sys_seconds{std::chrono::seconds{time}},
                    requests[index % requests.size()]
                );
            }
            return log;
        }

        /** @brief Adds files one after the other, which keeps the lists below readable. */
        class Filler
        {
          public:
            Filler(FileTree& tree, std::int64_t now)
                : tree_{&tree}
                , now_{now}
            {}

            void text(std::string_view path, std::string_view content, std::int64_t age)
            {
                tree_->write(path, std::string{content}, now_ - age);
            }

            /** @brief A file that only has a size. */
            void sized(std::string_view path, std::uint64_t size, std::int64_t age)
            {
                tree_->place(path, {.size = size, .modified = now_ - age}, now_ - age);
            }

            void directory(std::string_view path, std::int64_t age)
            {
                tree_->makeDirectories(path, now_ - age);
            }

          private:
            FileTree* tree_;
            std::int64_t now_;
        };

        nlohmann::json referenced()
        {
            return {{"$ref", "default"}};
        }

        nlohmann::json commonSession(std::string_view order, std::string_view icon)
        {
            return {
                {"startupSession", false},
                {"orderBy", order},
                {"icon", icon},
                {"terminalOptions", referenced()},
                {"termios", referenced()},
                {"queueOptions", referenced()},
                {"historyOptions", referenced()},
                {"layouts", nlohmann::json::object()},
            };
        }

        nlohmann::json secureShellSession(
            std::string_view order,
            std::string_view icon,
            std::string_view host,
            int port,
            std::string_view user
        )
        {
            auto session = commonSession(order, icon);
            session["type"] = "ssh";
            session["engine"] = {
                {"host", host},
                {"port", port},
                {"user", user},
                {"users", nlohmann::json::array({{{"name", user}}})},
                {"openSftpByDefault", true},
                {"proxyOptions", referenced()},
                {"sshOptions", referenced()},
                {"sftpOptions", referenced()},
            };
            return session;
        }

        nlohmann::json fileTransferSession(std::string_view order, std::string_view icon, std::string_view host)
        {
            auto session = commonSession(order, icon);
            session["type"] = "ftp";
            session["engine"] = {
                {"host", host},
                {"port", 21},
                {"users", nlohmann::json::array({{{"name", "anonymous"}}})},
                {"tlsMode", "Explicit"},
                {"fileNameCharacterSet", "Utf8"},
                {"proxyOptions", referenced()},
                {"ftpOptions", referenced()},
                {"sftpOptions", referenced()},
            };
            return session;
        }

        nlohmann::json tabArea(std::initializer_list<char const*> widgets)
        {
            return {{"type", "tab-area"}, {"currentIndex", 0}, {"widgets", nlohmann::json(widgets)}};
        }

        nlohmann::json splitArea(
            char const* orientation,
            std::array<double, 2> const& sizes,
            nlohmann::json first,
            nlohmann::json second
        )
        {
            return {
                {"type", "split-area"},
                {"orientation", orientation},
                {"sizes", sizes},
                {"children", nlohmann::json::array({std::move(first), std::move(second)})},
            };
        }

        nlohmann::json layout(nlohmann::json main)
        {
            const nlohmann::json side{{"flavor", "icons"}};
            return {
                {"main", std::move(main)},
                {"__extra", {{"fileGrid", {{"leftSide", side}, {"rightSide", side}}}}},
            };
        }

        nlohmann::json snippet(
            std::string_view id,
            std::string_view folder,
            std::string_view name,
            std::string_view command,
            std::string_view danger,
            std::string_view tag
        )
        {
            return {
                {"id", id},
                {"folder", folder},
                {"name", name},
                {"command", command},
                {"danger", danger},
                {"tags", nlohmann::json::array({tag})},
                {"favorite", false},
                {"uses", 0},
                {"lastUsed", 0},
            };
        }
    }

    FileTree localFiles(std::int64_t now)
    {
        FileTree tree{localUser};
        Filler fill{tree, now};
        fill.directory("/etc", 300 * day);
        fill.directory("/usr", 300 * day);
        fill.directory("/home/demo/Desktop", 120 * day);
        fill.text(
            "/home/demo/Documents/notes.md",
            "# Notes\n\n- new photos go into photos.zip\n- the old backups can go in spring\n",
            3 * day
        );
        fill.text(
            "/home/demo/Documents/release-notes.md",
            "# 2.4\n\n- a download for all photos\n- a video of the pier\n",
            2 * hour
        );
        fill.sized("/home/demo/Documents/contract.pdf", 284113u, 40 * day);
        fill.sized("/home/demo/Downloads/SourceSans3.zip", 4711520u, 12 * day);
        fill.directory("/home/demo/Music", 200 * day);
        fill.sized("/home/demo/Pictures/harbour-raw-01.jpg", 9814022u, 30 * day);
        fill.sized("/home/demo/Pictures/harbour-raw-02.jpg", 10241873u, 30 * day);
        fill.directory("/home/demo/Videos", 30 * day);
        fill.text("/home/demo/.bashrc", "alias ll='ls -alF'\n", 300 * day);

        fill.text("/home/demo/website/index.html", indexPage, 25 * minute);
        fill.text("/home/demo/website/about.html", aboutPage, 62 * day);
        fill.text("/home/demo/website/robots.txt", robots, 62 * day);
        fill.sized("/home/demo/website/photos.zip", 90596966u, 40 * minute);
        fill.sized("/home/demo/website/tour.mp4", 212480512u, 55 * minute);
        fill.text("/home/demo/website/css/main.css", mainStyles, 62 * day);
        fill.text("/home/demo/website/css/print.css", printStyles, 50 * minute);
        fill.text("/home/demo/website/images/logo.svg", logo, 62 * day);
        fill.sized("/home/demo/website/images/hero.jpg", 3412877u, 62 * day);
        fill.sized("/home/demo/website/images/panorama-east.tif", 98041856u, 62 * day);
        fill.sized("/home/demo/website/images/panorama-west.tif", 104857600u, 62 * day);
        fill.sized("/home/demo/website/images/harbour.jpg", 2871402u, 45 * minute);
        fill.sized("/home/demo/website/images/pier.jpg", 3120418u, 62 * day);
        fill.text(
            "/home/demo/website/blog/autumn.html", postPage("Autumn", "The boats leave the water in October."), 62 * day
        );
        fill.text(
            "/home/demo/website/blog/winter.html",
            postPage("Winter", "Ice on the pier, the light stays low all day."),
            5 * hour
        );
        return tree;
    }

    FileTree remoteFiles(std::int64_t now)
    {
        FileTree tree{remoteUser};
        Filler fill{tree, now};
        fill.text("/etc/hostname", "example.com\n", 200 * day);
        fill.text(
            "/etc/os-release",
            "PRETTY_NAME=\"Debian GNU/Linux 13 (trixie)\"\nNAME=\"Debian GNU/Linux\"\nVERSION_ID=\"13\"\nID=debian\n",
            200 * day
        );
        fill.text(
            "/etc/nginx/nginx.conf",
            "server {\n    listen 443 ssl;\n    server_name example.com;\n    root /var/www/website;\n}\n",
            90 * day
        );
        fill.directory("/home/demo/Desktop", 200 * day);
        fill.directory("/home/demo/Documents", 200 * day);
        fill.directory("/home/demo/Downloads", 200 * day);
        fill.text("/home/demo/.bashrc", "alias ll='ls -alF'\n", 200 * day);
        fill.text("/home/demo/todo.txt", "renew the certificate in March\nlook at the 404s of photos.zip\n", 6 * day);
        fill.text("/var/log/nginx/access.log", accessLog(now), 97);
        fill.sized("/var/log/nginx/access.log.1.gz", 48211u, 1 * day);
        fill.text("/var/log/nginx/error.log", "", 1 * day);

        fill.text("/var/www/website/index.html", indexPageOnServer, 62 * day);
        fill.text("/var/www/website/about.html", aboutPage, 62 * day);
        fill.text("/var/www/website/robots.txt", robots, 62 * day);
        fill.text("/var/www/website/css/main.css", mainStyles, 62 * day);
        fill.text("/var/www/website/images/logo.svg", logo, 62 * day);
        fill.sized("/var/www/website/images/hero.jpg", 3412877u, 62 * day);
        fill.sized("/var/www/website/images/panorama-east.tif", 98041856u, 62 * day);
        fill.sized("/var/www/website/images/panorama-west.tif", 104857600u, 62 * day);
        fill.sized("/var/www/website/images/pier.jpg", 3120418u, 62 * day);
        fill.sized("/var/www/website/images/team.jpg", 2214087u, 9 * day);
        fill.text(
            "/var/www/website/blog/autumn.html", postPage("Autumn", "The boats leave the water in October."), 62 * day
        );
        fill.text(
            "/var/www/website/blog/guest-book.html",
            postPage("Guest book", "Greetings from visitors of the exhibition."),
            9 * day
        );
        fill.sized("/var/www/website/backups/2026-11.tar.gz", 118204416u, 31 * day);
        fill.sized("/var/www/website/backups/2026-12.tar.gz", 121995264u, 2 * day);
        return tree;
    }

    nlohmann::json persistentState(bool isDark, double explorerShare)
    {
        auto demo = secureShellSession("A", "favorite", remoteHost, 22, remoteUser);
        demo["engine"]["sftpOptions"]["defaultDirectory"] = remoteWebsite;
        demo["engine"]["remoteFavorites"] = {remoteWebsite, "/var/log/nginx"};

        const auto shellLayout = layout(splitArea(
            "horizontal",
            {1.0 - explorerShare, explorerShare},
            splitArea("vertical", {0.6, 0.4}, tabArea({"terminal"}), tabArea({"operation-queue", "file-tracking"})),
            tabArea({"file-explorer", "command-history", "command-snippets"})
        ));
        const auto fileLayout = layout(
            splitArea("vertical", {0.7, 0.3}, tabArea({"file-explorer"}), tabArea({"operation-queue", "file-tracking"}))
        );
        return {
            {"sessions",
                {
                    {demoSession, std::move(demo)},
                    {"staging", secureShellSession("B", "flag", "staging.example.com", 22, "deploy")},
                    {"file-server", fileTransferSession("C", "it-host", "ftp.example.net")},
                }},
            {"sessionLayouts", {{"ssh", {{demoLayout, shellLayout}}}, {"ftp", {{demoLayout, fileLayout}}}}},
            {"queueOptions", {{"default", {{"startInPausedState", false}, {"autoRemoveCompletedOperations", false}}}}},
            {"terminalOptions",
                {{"default",
                    {
                        {"fontFamily", "Inconsolata, Hack, JetBrains Mono, Terminus, Fixed, monospace"},
                        {"fontSize", 14},
                        // Text stays sharp when the window is drawn smaller, a canvas would not.
                        {"renderer", "dom"},
                        {"theme", {{"background", "#202020"}, {"white", "#efefef"}}},
                    }}}},
            {"logOptions", {{"logLevel", "Info"}, {"logDirectory", "%state_home2%/{appName}/logs"}}},
            {"localizationOptions", {{"languageCode", "en_US"}, {"dateTimeFormatString", "YYYY-MM-DD HH:mm:ss"}}},
            {"uiOptions",
                {
                    {"darkLightMode", isDark ? "Dark" : "Light"},
                    {"theme", "Nebula"},
                    {"onboardingCompleted", true},
                    // The page has no desktop to open files with, the menus say so as well.
                    {"neverShowAgainDialogs", {"persistenceLoadWarning", "localSideModel.portalUnavailable"}},
                    {"localFavorites", {"/home/demo/website", "/home/demo/Documents"}},
                }},
        };
    }

    nlohmann::json commandHistory(std::int64_t now)
    {
        struct Run
        {
            char const* command;
            std::int64_t age;
            int runs;
            bool isPinned;
        };
        constexpr std::array history{
            Run{"tail -f /var/log/nginx/access.log", 3 * hour, 24, true},
            Run{"df -h", 1 * day, 11, false},
            Run{"ls -la", 1 * day, 42, false},
            Run{"du -sh backups", 2 * day, 6, false},
            Run{"grep -rn hero .", 4 * day, 3, false},
            Run{"uptime", 9 * day, 8, false},
        };
        auto entries = nlohmann::json::array();
        for (auto const& run : history)
        {
            entries.push_back({
                {"id", entries.size() + 1u},
                {"host", fmt::format("{}@{}", remoteUser, remoteHost)},
                {"command", run.command},
                {"firstRun", now - 60 * day},
                {"lastRun", now - run.age},
                {"runs", run.runs},
                {"pinned", run.isPinned},
                {"favorite", false},
            });
        }
        return entries;
    }

    nlohmann::json snippetFolders()
    {
        return nlohmann::json::array({
            {{"id", "folder-files"}, {"name", "Files"}, {"icon", ""}, {"position", 0}},
            {{"id", "folder-logs"}, {"name", "Logs"}, {"icon", ""}, {"position", 1}},
        });
    }

    nlohmann::json snippets()
    {
        return nlohmann::json::array({
            snippet(
                "snippet-1",
                "folder-files",
                "Find files by name",
                "find {{path}} -name \"{{pattern}}\"",
                "safe",
                "search"
            ),
            snippet("snippet-2", "folder-files", "Search in files", "grep -rn \"{{text}}\" {{path}}", "safe", "search"),
            snippet("snippet-3", "folder-files", "Size of a folder", "du -sh {{path}}", "safe", "size"),
            snippet("snippet-4", "folder-files", "Delete folder", "rm -r {{path}}", "danger", "cleanup"),
            snippet(
                "snippet-5", "folder-logs", "Follow access log", "tail -f /var/log/nginx/access.log", "safe", "logs"
            ),
            snippet(
                "snippet-6",
                "folder-logs",
                "Requests of an address",
                "grep {{address}} /var/log/nginx/access.log",
                "safe",
                "logs"
            ),
        });
    }
}
