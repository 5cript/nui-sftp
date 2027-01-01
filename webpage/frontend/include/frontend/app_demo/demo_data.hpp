#pragma once

#include <frontend/app_demo/file_tree.hpp>

#include <nlohmann/json.hpp>

#include <cstdint>

namespace NuiSftpPage::AppDemo
{
    inline constexpr char const* localUser = "demo";
    inline constexpr char const* localHost = "workstation";
    inline constexpr char const* localHome = "/home/demo";
    inline constexpr char const* remoteUser = "demo";
    inline constexpr char const* remoteHost = "example.com";
    inline constexpr char const* remoteHome = "/home/demo";
    inline constexpr char const* remoteWebsite = "/var/www/website";

    /** @brief The one session that connects. */
    inline constexpr char const* demoSession = "demo-server";

    /**
     * @brief The files of the computer the app runs on.
     *
     * @param now The Unix time in seconds, the ages of the files follow it.
     */
    FileTree localFiles(std::int64_t now);

    /**
     * @brief The files of the server, an older state of the same website.
     */
    FileTree remoteFiles(std::int64_t now);

    /**
     * @brief The settings and the sessions of the app.
     *
     * @param isDark Which of its two modes the app starts in.
     * @param explorerShare How much of the width of the window the file explorer takes, from 0 to 1.
     */
    nlohmann::json persistentState(bool isDark, double explorerShare = 0.6);

    /** @brief The saved layout of the panels, for servers of every kind. */
    inline constexpr char const* demoLayout = "Workspace";

    /**
     * @brief The command history, as the backend lists it.
     */
    nlohmann::json commandHistory(std::int64_t now);
    nlohmann::json snippetFolders();
    nlohmann::json snippets();
}
