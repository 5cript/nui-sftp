#pragma once

#include <ssh/config_scan.hpp>

#include <paths/native.hpp>

#include <libssh/libssh.h>
#include <fmt/format.h>
#include <gtest/gtest.h>

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

extern std::filesystem::path temporaryRoot;

#ifndef _WIN32
namespace SecureShell::Test
{
    namespace ConfigScanSupport
    {
        /** @brief A query of a case: the host and the options a session sets before libssh reads the config. */
        struct CaseQuery
        {
            std::string host{};
            std::optional<std::string> user{};
            /** @brief The SSH directory below "~/.ssh", unset for "~/.ssh" itself. */
            std::optional<std::string> sshSubdirectory{};
            std::optional<std::string> proxyJump{};
            std::optional<std::string> proxyCommand{};
            /** @brief "NONE", "PC:<command>", "PJ:<hops>", "ERR" for a config libssh rejects, "UNKNOWN". */
            std::string expected{};
        };

        struct ScanCase
        {
            std::string name{};
            /**
             * @brief Paths below "~/.ssh"; "global" is the global config, paths starting with "etc/" lie in the
             *        directory relative Includes of the global config lead to.
             */
            std::vector<std::pair<std::string, std::string>> files{};
            std::vector<CaseQuery> queries{};
            /** @brief Whether libssh can be asked the same: not with the global config or a "~" Include. */
            bool checkedByLibssh{true};
        };

        std::string localUser()
        {
            const auto files = systemConfigFiles();
            return files ? files->localUser : std::string{};
        }

        std::string hopText(JumpHop const& hop)
        {
            const auto host = hop.host.find(':') == std::string::npos ? hop.host : fmt::format("[{}]", hop.host);
            return fmt::format(
                "{}{}{}", hop.user ? *hop.user + "@" : "", host, hop.port ? fmt::format(":{}", *hop.port) : ""
            );
        }

        /** @brief The decision of an entry in the notation of the cases. */
        std::string describe(std::expected<ConfigEntry, std::string> const& entry)
        {
            if (!entry)
                return entry.error().starts_with("libssh rejects") ? "ERR" : "UNKNOWN";
            if (entry->proxyJump && !entry->proxyJump->empty())
            {
                std::string hops{};
                for (auto const& hop : *entry->proxyJump)
                    hops += (hops.empty() ? "" : ",") + hopText(hop);
                return "PJ:" + hops;
            }
            if (entry->proxyCommand)
                return "PC:" + *entry->proxyCommand;
            return "NONE";
        }

        /** @brief Sets an environment variable for the lifetime of the object. */
        class ScopedEnvironment
        {
          public:
            ScopedEnvironment(char const* name, char const* value)
                : name_{name}
            {
                ::setenv(name, value, 1);
            }
            ~ScopedEnvironment()
            {
                ::unsetenv(name_);
            }
            ScopedEnvironment(ScopedEnvironment const&) = delete;
            ScopedEnvironment(ScopedEnvironment&&) = delete;
            ScopedEnvironment& operator=(ScopedEnvironment const&) = delete;
            ScopedEnvironment& operator=(ScopedEnvironment&&) = delete;

          private:
            char const* name_;
        };

        std::optional<std::string> optionOf(ssh_session session, ssh_options_e option)
        {
            char* value = nullptr;
            if (ssh_options_get(session, option, &value) != SSH_OK || value == nullptr)
                return std::nullopt;
            std::string result{value};
            ssh_string_free_char(value);
            return result;
        }

        /** @brief What libssh decides for a host, with the host, port and user after the config. */
        struct LibsshAnswer
        {
            std::string decision{};
            std::string host{};
            unsigned int port{};
            std::optional<std::string> user{};
        };

        /**
         * @brief Asks libssh with OPENSSH_PROXYJUMP=1: libssh then writes a ProxyJump as a ProxyCommand that the
         *        getter shows, "ssh [-l user] [-p port] [-J rest] -W '[%h]:%p' host", without changing any file.
         */
        LibsshAnswer askLibssh(ConfigQuery const& query, ConfigFiles const& files)
        {
            const ScopedEnvironment proxyJumpAsCommand{"OPENSSH_PROXYJUMP", "1"};
            const std::unique_ptr<ssh_session_struct, decltype(&ssh_free)> session{ssh_new(), &ssh_free};
            ssh_options_set(session.get(), SSH_OPTIONS_HOST, query.host.c_str());
            if (query.user)
                ssh_options_set(session.get(), SSH_OPTIONS_USER, query.user->c_str());
            if (query.port)
            {
                const int port = *query.port;
                ssh_options_set(session.get(), SSH_OPTIONS_PORT, &port);
            }
            const auto sshDirectory = Paths::nativeToUtf8(query.sshDirectory.value_or(files.homeDirectory / ".ssh"));
            ssh_options_set(session.get(), SSH_OPTIONS_SSH_DIR, sshDirectory.c_str());
            if (query.proxyJump && ssh_options_set(session.get(), SSH_OPTIONS_PROXYJUMP, query.proxyJump->c_str()) != 0)
                return LibsshAnswer{.decision = "UNKNOWN"};
            if (query.proxyCommand)
                ssh_options_set(session.get(), SSH_OPTIONS_PROXYCOMMAND, query.proxyCommand->c_str());
            if (ssh_options_parse_config(session.get(), Paths::nativeToUtf8(files.userConfig).c_str()) != 0)
                return LibsshAnswer{.decision = "ERR"};

            LibsshAnswer answer{};
            answer.host = optionOf(session.get(), SSH_OPTIONS_HOST).value_or("");
            ssh_options_get_port(session.get(), &answer.port);
            answer.user = optionOf(session.get(), SSH_OPTIONS_USER);
            const auto command = optionOf(session.get(), SSH_OPTIONS_PROXYCOMMAND);
            answer.decision = command ? "PC:" + *command : "NONE";
            static const std::regex jumpCommand{
                R"(ssh(?: -l (\S+))?(?: -p (\S+))?(?: -J (\S+))? -W '\[%h\]:%p' (\S+))"
            };
            std::smatch parts{};
            if (command && std::regex_match(*command, parts, jumpCommand))
            {
                const JumpHop first{
                    .user = parts[1].matched ? std::optional<std::string>{parts[1].str()} : std::nullopt,
                    .host = parts[4].str(),
                    .port = parts[2].matched ? std::optional{static_cast<std::uint16_t>(std::stoi(parts[2].str()))}
                                             : std::nullopt,
                };
                answer.decision = "PJ:" + hopText(first) + (parts[3].matched ? "," + parts[3].str() : "");
            }
            return answer;
        }

        /** @brief Writes a case below the temporary directory and returns the files libssh would read there. */
        ConfigFiles writeCase(std::string const& name, std::vector<std::pair<std::string, std::string>> const& files)
        {
            const auto root = temporaryRoot / "config_scan" / name;
            std::filesystem::remove_all(root);
            ConfigFiles result{
                .homeDirectory = root / "home",
                .userConfig = root / "home" / ".ssh" / "config",
                .globalConfig = std::nullopt,
                .globalIncludeDirectory = root / "etc",
                .localUser = localUser(),
            };
            std::filesystem::create_directories(root / "home" / ".ssh");
            for (auto const& [relative, content] : files)
            {
                std::filesystem::path path{};
                if (relative == "global")
                {
                    path = root / "etc" / "ssh_config";
                    result.globalConfig = path;
                }
                else if (relative.starts_with("etc/"))
                    path = root / relative;
                else
                    path = root / "home" / ".ssh" / relative;
                std::filesystem::create_directories(path.parent_path());
                std::ofstream{path, std::ios_base::binary} << content;
            }
            return result;
        }

        ConfigQuery queryOf(CaseQuery const& caseQuery, ConfigFiles const& files)
        {
            return ConfigQuery{
                .host = caseQuery.host,
                .user = caseQuery.user,
                .proxyJump = caseQuery.proxyJump,
                .proxyCommand = caseQuery.proxyCommand,
                .sshDirectory = caseQuery.sshSubdirectory
                    ? std::optional{files.homeDirectory / ".ssh" / *caseQuery.sshSubdirectory}
                    : std::nullopt,
            };
        }

        /** @brief Checks that libssh comes to the same decision and the same host, port and user. */
        void expectLibsshAgrees(ConfigQuery const& query, ConfigFiles const& files)
        {
            const auto entry = scanConfig(query, files);
            const auto answer = askLibssh(query, files);
            EXPECT_EQ(describe(entry), answer.decision) << "for " << query.host;
            if (!entry)
                return;
            EXPECT_EQ(entry->host, answer.host) << "for " << query.host;
            EXPECT_EQ(entry->port.value_or(22u), answer.port) << "for " << query.host;
            EXPECT_EQ(entry->user, answer.user) << "for " << query.host;
        }

        std::string proxyCommandMarker(std::string const& tag)
        {
            return fmt::format("ProxyCommand sh -c 'echo PCMARK-{} %h >> $PCMARK_FILE'", tag);
        }

        std::string proxyCommandOf(std::string const& tag)
        {
            return fmt::format("PC:sh -c 'echo PCMARK-{} %h >> $PCMARK_FILE'", tag);
        }

        std::vector<ScanCase> scanCases()
        {
            const auto user = localUser();
            return {
                {"host_star",
                    {{"config", "Host *.example.com\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example.com", .expected = "PJ:j1.example"},
                        {.host = "srv.example.org", .expected = "NONE"}}},
                {"host_question",
                    {{"config", "Host srv?.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv1.example", .expected = "PJ:j1.example"},
                        {.host = "srv10.example", .expected = "NONE"}}},
                {"host_negation_after",
                    {{"config", "Host *.example !secret.example\n    ProxyJump j1.example\n"}},
                    {{.host = "a.example", .expected = "PJ:j1.example"},
                        {.host = "secret.example", .expected = "PJ:j1.example"}}},
                {"host_negation_before",
                    {{"config", "Host !secret.example *.example\n    ProxyJump j1.example\n"}},
                    {{.host = "a.example", .expected = "PJ:j1.example"},
                        {.host = "secret.example", .expected = "NONE"}}},
                {"host_negation_only_at_top",
                    {{"config", "Host !secret.example\n    ProxyJump j1.example\n"}},
                    {{.host = "a.example", .expected = "NONE"}, {.host = "secret.example", .expected = "NONE"}}},
                {"host_negation_only_after_star",
                    {{"config", "Host *\n    User someone\nHost !secret.example\n    ProxyJump j1.example\n"}},
                    {{.host = "a.example", .user = "u", .expected = "NONE"},
                        {.host = "secret.example", .user = "u", .expected = "NONE"}}},
                {"host_list",
                    {{"config", "Host a.example b.example\n    ProxyJump j1.example\n"}},
                    {{.host = "a.example", .expected = "PJ:j1.example"},
                        {.host = "b.example", .expected = "PJ:j1.example"},
                        {.host = "c.example", .expected = "NONE"}}},
                {"host_case",
                    {{"config", "Host SRV.Example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "SRV.EXAMPLE", .expected = "PJ:j1.example"}}},
                {"host_after_hostname",
                    {{"config", "Host srv\n    HostName real.example\nHost real.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv", .expected = "PJ:j1.example"},
                        {.host = "real.example", .expected = "PJ:j1.example"}}},
                {"first_wins_two_blocks",
                    {{"config", "Host srv.example\n    ProxyJump j1.example\nHost *\n    ProxyJump j2.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "other.example", .expected = "PJ:j2.example"}}},
                {"proxycommand_before_proxyjump",
                    {{"config",
                        fmt::format(
                            "Host srv.example\n    {}\nHost *\n    ProxyJump j2.example\n", proxyCommandMarker("a")
                        )}},
                    {{.host = "srv.example", .expected = proxyCommandOf("a")},
                        {.host = "other.example", .expected = "PJ:j2.example"}}},
                {"proxyjump_before_proxycommand",
                    {{"config",
                        fmt::format(
                            "Host srv.example\n    ProxyJump j1.example\nHost *\n    {}\n", proxyCommandMarker("b")
                        )}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "other.example", .expected = proxyCommandOf("b")}}},
                {"both_in_one_block",
                    {{"config",
                        fmt::format("Host srv.example\n    {}\n    ProxyJump j1.example\n", proxyCommandMarker("c"))}},
                    {{.host = "srv.example", .expected = proxyCommandOf("c")}}},
                {"top_level_before_host",
                    {{"config", "ProxyJump top.example\nHost srv.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:top.example"}}},
                {"proxyjump_none",
                    {{"config", "Host srv.example\n    ProxyJump none\nHost *\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "NONE"},
                        {.host = "other.example", .expected = "PJ:j1.example"}}},
                {"proxycommand_none",
                    {{"config", "Host srv.example\n    ProxyCommand none\nHost *\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "NONE"},
                        {.host = "other.example", .expected = "PJ:j1.example"}}},
                {"session_option_wins",
                    {{"config",
                        fmt::format(
                            "Host srv.example\n    {}\nHost other.example\n    ProxyJump j1.example\n",
                            proxyCommandMarker("d")
                        )}},
                    {{.host = "srv.example", .proxyJump = "opt.example", .expected = "PJ:opt.example"},
                        {.host = "other.example", .proxyCommand = "nc_opt", .expected = "PC:nc_opt"}}},
                {"include_glob",
                    {{"config", "Include conf.d/*.conf\nHost *\n    ProxyJump last.example\n"},
                        {"conf.d/20-b.conf", "Host srv.example\n    ProxyJump j2.example\n"},
                        {"conf.d/10-a.conf", "Host srv.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "other.example", .expected = "PJ:last.example"}}},
                {"include_in_host_block",
                    {{"config", "Host srv.example\n    Include extra.conf\nHost *\n    ProxyJump last.example\n"},
                        {"extra.conf", "ProxyJump j3.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j3.example"},
                        {.host = "other.example", .expected = "PJ:last.example"}}},
                {"include_tilde",
                    {{"config", "Include ~/.ssh/tilde.conf\n"},
                        {"tilde.conf", "Host srv.example\n    ProxyJump j4.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j4.example"}},
                    false},
                {"include_missing",
                    {{"config", "Include nothere.conf\nHost srv.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"include_host_inside_include",
                    {{"config", "Host srv.example\n    Include inner.conf\n    ProxyJump after-include.example\n"},
                        {"inner.conf", "Host other.example\n    User x\n"}},
                    {{.host = "srv.example", .expected = "NONE"}}},
                {"include_relative_with_ssh_dir",
                    {{"config", "Include rel.conf\n"},
                        {"rel.conf", "Host srv.example\n    ProxyJump from-home-ssh.example\n"},
                        {"other/rel.conf", "Host srv.example\n    ProxyJump from-ssh-dir.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:from-home-ssh.example"},
                        {.host = "srv.example", .sshSubdirectory = "other", .expected = "PJ:from-ssh-dir.example"}}},
                {"default_config_with_ssh_dir",
                    {{"config", "Host srv.example\n    ProxyJump from-home-ssh.example\n"},
                        {"other/config", "Host srv.example\n    ProxyJump from-ssh-dir.example\n"}},
                    {{.host = "srv.example", .sshSubdirectory = "other", .expected = "PJ:from-home-ssh.example"}}},
                {"global_file",
                    {{"config", "Host other.example\n    User x\n"},
                        {"global", "Host srv.example\n    ProxyJump from-global.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:from-global.example"}},
                    false},
                {"global_after_user",
                    {{"config", "Host srv.example\n    ProxyJump from-user.example\n"},
                        {"global", "Host srv.example\n    ProxyJump from-global.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:from-user.example"}},
                    false},
                {"global_relative_include",
                    {{"config", "\n"},
                        {"global", "Include ssh_config.d/*.conf\n"},
                        {"etc/ssh_config.d/20-systemd-ssh-proxy.conf",
                            "Host .host\n    ProxyCommand /usr/lib/systemd/systemd-ssh-proxy %h %p\n"}},
                    {{.host = ".host", .expected = "PC:/usr/lib/systemd/systemd-ssh-proxy %h %p"},
                        {.host = "srv.example", .expected = "NONE"}},
                    false},
                {"match_all",
                    {{"config", "Match all\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"match_host",
                    {{"config", "Match host *.example,!secret.example\n    ProxyJump j1.example\n"}},
                    {{.host = "a.example", .expected = "PJ:j1.example"},
                        {.host = "secret.example", .expected = "NONE"}}},
                {"match_host_after_hostname",
                    {{"config",
                        "Host srv\n    HostName real.example\nMatch host real.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv", .expected = "PJ:j1.example"}}},
                {"match_originalhost",
                    {{"config", "Match originalhost srv.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "NONE"}, {.host = "other.example", .expected = "NONE"}}},
                {"match_user",
                    {{"config", "Match user alice\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .user = "alice", .expected = "PJ:j1.example"},
                        {.host = "srv.example", .user = "bob", .expected = "NONE"}}},
                {"match_user_from_config",
                    {{"config", "Host srv.example\n    User alice\nMatch user alice\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "srv.example", .user = "bob", .expected = "NONE"}}},
                {"match_localuser",
                    {{"config",
                        fmt::format(
                            "Match localuser {}\n    ProxyJump j1.example\nMatch localuser nobody-at-all\n    "
                            "ProxyJump j2.example\n",
                            user
                        )}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"match_exec",
                    {{"config", "Match exec \"true\"\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "UNKNOWN"}}},
                {"match_exec_after_a_failed_criterion",
                    {{"config", "Match host other.example exec \"true\"\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "NONE"}}},
                {"match_canonical",
                    {{"config", "Match canonical host srv.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"match_final",
                    {{"config", "Match final host srv.example\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"match_localnetwork",
                    {{"config", "Match localnetwork 127.0.0.0/8\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "UNKNOWN"}}},
                {"match_unknown_criterion",
                    {{"config", "Match tagged foo\n    ProxyJump j1.example\nHost *\n    ProxyJump j2.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j2.example"}}},
                {"match_negated_host",
                    {{"config", "Match !host secret.example\n    ProxyJump j1.example\n"}},
                    {{.host = "a.example", .expected = "PJ:j1.example"},
                        {.host = "secret.example", .expected = "NONE"}}},
                {"spec_full",
                    {{"config",
                        "Host srv.example\n    ProxyJump alice@j1.example:2222,bob@[2001:db8::1]:2200,j3.example\n"}},
                    {{.host = "srv.example",
                        .expected = "PJ:alice@j1.example:2222,bob@[2001:db8::1]:2200,j3.example"}}},
                {"spec_ipv6_no_port",
                    {{"config", "Host srv.example\n    ProxyJump [2001:db8::2]\n"}},
                    {{.host = "srv.example", .expected = "PJ:[2001:db8::2]"}}},
                {"spec_ipv6_bare",
                    {{"config", "Host srv.example\n    ProxyJump carol@2001:db8::3\n"}},
                    {{.host = "srv.example", .expected = "ERR"}, {.host = "other.example", .expected = "NONE"}}},
                {"spec_uri",
                    {{"config", "Host srv.example\n    ProxyJump ssh://alice@j1.example:2222\n"}},
                    {{.host = "srv.example", .expected = "PJ:ssh://alice@j1.example:2222"}}},
                {"spec_invalid",
                    {{"config", "Host srv.example\n    ProxyJump @@bad\n"}},
                    {{.host = "srv.example", .expected = "PJ:@@bad"}, {.host = "other.example", .expected = "NONE"}}},
                {"spec_equals",
                    {{"config", "Host srv.example\n    ProxyJump=j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"spec_quoted",
                    {{"config", "Host srv.example\n    ProxyJump \"j1.example\"\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"spec_space_after_comma",
                    {{"config", "Host srv.example\n    ProxyJump j1.example, j2.example\n"}},
                    {{.host = "srv.example", .expected = "ERR"}, {.host = "other.example", .expected = "ERR"}}},
                {"spec_keyword_case",
                    {{"config", "Host srv.example\n    PROXYJUMP j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"}}},
                {"spec_token",
                    {{"config", "Host srv.example\n    ProxyJump %h-jump.example\n"}},
                    {{.host = "srv.example", .expected = "ERR"}, {.host = "other.example", .expected = "NONE"}}},
                {"nested_jump_host_entry",
                    {{"config",
                        "Host srv.example\n    ProxyJump j1.example\nHost j1.example\n    ProxyJump j0.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "j1.example", .expected = "PJ:j0.example"}}},
                {"nested_star_loops",
                    {{"config", "Host *\n    ProxyJump j1.example\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "j1.example", .expected = "PJ:j1.example"}}},
                {"nested_jump_host_proxycommand",
                    {{"config",
                        fmt::format(
                            "Host srv.example\n    ProxyJump j1.example\nHost j1.example\n    {}\n",
                            proxyCommandMarker("nested")
                        )}},
                    {{.host = "srv.example", .expected = "PJ:j1.example"},
                        {.host = "j1.example", .expected = proxyCommandOf("nested")}}},
                {"nested_jump_host_proxyjump_none",
                    {{"config",
                        "Host srv.example\n    ProxyJump j1.example,j2.example\nHost j2.example\n    ProxyJump none\n"}},
                    {{.host = "srv.example", .expected = "PJ:j1.example,j2.example"},
                        {.host = "j2.example", .expected = "NONE"}}},
            };
        }
    }

    using namespace ConfigScanSupport;

    class ConfigScanCases : public ::testing::TestWithParam<ScanCase>
    {};

    TEST_P(ConfigScanCases, DecidesAsLibssh)
    {
        auto const& scanCase = GetParam();
        const auto files = writeCase(scanCase.name, scanCase.files);
        for (auto const& caseQuery : scanCase.queries)
        {
            const auto query = queryOf(caseQuery, files);
            EXPECT_EQ(describe(scanConfig(query, files)), caseQuery.expected) << "for " << caseQuery.host;
            if (scanCase.checkedByLibssh && caseQuery.expected != "UNKNOWN")
                expectLibsshAgrees(query, files);
        }
    }

    INSTANTIATE_TEST_SUITE_P(
        ConfigScanTests,
        ConfigScanCases,
        ::testing::ValuesIn(scanCases()),
        [](::testing::TestParamInfo<ScanCase> const& info)
        {
            return info.param.name;
        }
    );

    class ConfigScanChainTests : public ::testing::Test
    {
      protected:
        /** @brief Writes the user config, then checks every hop's entry against libssh before following the chain. */
        std::expected<FirstHop, std::string>
        firstHopOf(std::string const& config, ConfigQuery query, std::vector<ConfigQuery> const& hops = {})
        {
            const auto name = ::testing::UnitTest::GetInstance()->current_test_info()->name();
            files_ = writeCase(fmt::format("chain_{}", name), {{"config", config}});
            for (auto const& hop : hops)
                expectLibsshAgrees(hop, files_);
            return findFirstHop(query, files_);
        }

        ConfigFiles files_{};
    };

    TEST_F(ConfigScanChainTests, ASessionWithoutJumpsConnectsToTheServerAfterItsHostNameAndPort)
    {
        const auto hop = firstHopOf(
            "Host srv\n    HostName real.example\n    Port 2201\n    User alice\n", {.host = "srv"}, {{.host = "srv"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->kind, FirstHop::Kind::Server);
        EXPECT_EQ(hop->host, "real.example");
        EXPECT_EQ(hop->port, 2201u);
        EXPECT_EQ(hop->user, "alice");
    }

    TEST_F(ConfigScanChainTests, AProxyCommandOfTheServerMakesTheConnection)
    {
        const auto hop = firstHopOf("Host srv\n    ProxyCommand nc %h %p\n", {.host = "srv"});
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->kind, FirstHop::Kind::ProxyCommand);
        EXPECT_EQ(hop->proxyCommand, "nc %h %p");
    }

    TEST_F(ConfigScanChainTests, TheJumpHostsOwnEntryAddsAHop)
    {
        const auto hop = firstHopOf(
            "Host srv.example\n    ProxyJump j1.example\nHost j1.example\n    ProxyJump j0.example\n",
            {.host = "srv.example"},
            {{.host = "j1.example"}, {.host = "j0.example"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->kind, FirstHop::Kind::JumpHost);
        EXPECT_EQ(hop->host, "j0.example");
    }

    TEST_F(ConfigScanChainTests, AJumpHostAliasResolvesToItsHostNamePortAndUser)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump j1alias\nHost j1alias\n    HostName jump1.example\n    Port 2200\n    User test\n",
            {.host = "srv"},
            {{.host = "j1alias"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->kind, FirstHop::Kind::JumpHost);
        EXPECT_EQ(hop->host, "jump1.example");
        EXPECT_EQ(hop->port, 2200u);
        EXPECT_EQ(hop->user, "test");
    }

    TEST_F(ConfigScanChainTests, ThePortAndUserOfTheJumpSpecWinOverTheJumpHostsEntry)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump bob@j1:2222\nHost j1\n    Port 2200\n    User test\n",
            {.host = "srv"},
            {{.host = "j1", .user = "bob", .port = 2222u}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->port, 2222u);
        EXPECT_EQ(hop->user, "bob");
    }

    TEST_F(ConfigScanChainTests, AJumpHostsProxyJumpReplacesTheHopsThatRemain)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump j1,j2\nHost j2\n    ProxyJump t1\n",
            {.host = "srv"},
            {{.host = "j2"}, {.host = "t1"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->host, "t1");
    }

    TEST_F(ConfigScanChainTests, ProxyJumpNoneOnAJumpHostDropsTheHopsBeforeIt)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump j1,j2\nHost j2\n    ProxyJump none\n", {.host = "srv"}, {{.host = "j2"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->kind, FirstHop::Kind::JumpHost);
        EXPECT_EQ(hop->host, "j2");
    }

    TEST_F(ConfigScanChainTests, AProxyCommandOnTheFirstJumpHostMakesTheConnection)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump j1\nHost j1\n    ProxyCommand nc %h %p\n", {.host = "srv"}, {{.host = "j1"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->kind, FirstHop::Kind::ProxyCommand);
    }

    TEST_F(ConfigScanChainTests, AProxyCommandOnAJumpHostWithHopsLeftDoesNotCount)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump j1,j2\nHost j2\n    ProxyCommand nc %h %p\n", {.host = "srv"}, {{.host = "j2"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->kind, FirstHop::Kind::JumpHost);
        EXPECT_EQ(hop->host, "j1");
    }

    TEST_F(ConfigScanChainTests, AChainThroughThreeEntriesEndsAtTheLast)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump a\nHost a\n    ProxyJump b\nHost b\n    ProxyJump c\n",
            {.host = "srv"},
            {{.host = "a"}, {.host = "b"}, {.host = "c"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->host, "c");
    }

    TEST_F(ConfigScanChainTests, AJumpHostThatJumpsThroughItselfIsUnknown)
    {
        EXPECT_FALSE(firstHopOf("Host *\n    ProxyJump j1.example\n", {.host = "srv.example"}));
        EXPECT_FALSE(firstHopOf("Host srv\n    ProxyJump srv\n", {.host = "srv"}));
    }

    TEST_F(ConfigScanChainTests, AChainLongerThanLibsshFollowsIsUnknown)
    {
        std::string config{"Host srv\n    ProxyJump h1\n"};
        for (int index = 1; index <= 9; ++index)
            config += fmt::format("Host h{}\n    ProxyJump h{}\n", index, index + 1);
        const auto hop = firstHopOf(config, {.host = "srv"});
        ASSERT_FALSE(hop);
        EXPECT_NE(hop.error().find("longer"), std::string::npos);
    }

    TEST_F(ConfigScanChainTests, ASessionThatBypassesTheConfigStillFollowsTheJumpHostsEntries)
    {
        const auto hop = firstHopOf(
            "Host srv\n    ProxyJump wrong\nHost j1\n    ProxyJump j0\n",
            {.host = "srv", .proxyJump = "j1", .processConfig = false},
            {{.host = "j1"}}
        );
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->host, "j0");
    }

    TEST_F(ConfigScanChainTests, AnUnknownEntryOfAJumpHostMakesTheChainUnknown)
    {
        EXPECT_FALSE(
            firstHopOf("Host srv\n    ProxyJump j1\nMatch host j1 exec \"true\"\n    User x\n", {.host = "srv"})
        );
    }

    TEST_F(ConfigScanChainTests, JumpHostsReadIncludesRelativeToTheHomeSshDirectory)
    {
        files_ = writeCase(
            "chain_jump_host_includes",
            {{"config", "Include rel.conf\nHost srv\n    ProxyJump j1\n"},
                {"rel.conf", "Host j1\n    ProxyJump from-home-ssh\n"},
                {"other/rel.conf", "Host j1\n    ProxyJump from-ssh-dir\n"}}
        );
        const auto hop = findFirstHop({.host = "srv", .sshDirectory = files_.homeDirectory / ".ssh" / "other"}, files_);
        ASSERT_TRUE(hop) << hop.error();
        EXPECT_EQ(hop->host, "from-home-ssh");
    }
}
#endif
