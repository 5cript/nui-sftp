#include <ssh/config_scan.hpp>

#include <paths/native.hpp>

#include <fmt/format.h>
#include <gimo.hpp>
#include <gimo_ext/std-expected.hpp>

#ifdef _WIN32
#    include <winsock2.h>
#    include <ws2tcpip.h>
#else
#    include <arpa/inet.h>
#    include <glob.h>
#    include <net/if.h>
#    include <pwd.h>
#    include <unistd.h>
#endif

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <set>
#include <string_view>
#include <utility>

namespace SecureShell
{
    namespace
    {
        constexpr unsigned int maximumIncludeDepth = 16u;
        constexpr std::size_t maximumLabelLength = 63u;
        constexpr std::string_view dangerousUserCharacters = "'`\";&<>|(){}$\\,";

        enum class Keyword
        {
            Host,
            Match,
            HostName,
            Port,
            User,
            ProxyCommand,
            ProxyJump,
            Include,
            AddressFamily,
            Other
        };

        enum class MatchCriterion
        {
            All,
            Canonical,
            Final,
            Exec,
            Host,
            OriginalHost,
            User,
            LocalUser,
            LocalNetwork,
            Unknown
        };

        /** @brief Why reading stopped: a line libssh rejects, or something the scan cannot evaluate. */
        struct Failure
        {
            bool rejected{false};
            std::string reason{};
        };

        using Outcome = std::expected<void, Failure>;

        Failure rejected(std::string reason)
        {
            return Failure{.rejected = true, .reason = std::move(reason)};
        }

        Failure unknown(std::string reason)
        {
            return Failure{.rejected = false, .reason = std::move(reason)};
        }

        /** @brief A path as the bytes libssh works with: native bytes on POSIX, UTF-8 on Windows. */
        std::string textOf(std::filesystem::path const& path)
        {
#ifdef _WIN32
            return Paths::nativeToUtf8(path);
#else
            return path.native();
#endif
        }

        bool isBlank(char character)
        {
            return character == ' ' || character == '\t';
        }

        std::string lowercase(std::string_view text)
        {
            std::string result{text};
            std::ranges::transform(
                result,
                result.begin(),
                [](unsigned char character)
                {
                    return static_cast<char>(std::tolower(character));
                }
            );
            return result;
        }

        bool equalsIgnoringCase(std::string_view left, std::string_view right)
        {
            return lowercase(left) == lowercase(right);
        }

        Keyword keywordOf(std::string_view token)
        {
            const auto name = lowercase(token);
            if (name == "host")
                return Keyword::Host;
            if (name == "match")
                return Keyword::Match;
            if (name == "hostname")
                return Keyword::HostName;
            if (name == "port")
                return Keyword::Port;
            if (name == "user")
                return Keyword::User;
            if (name == "proxycommand")
                return Keyword::ProxyCommand;
            if (name == "proxyjump")
                return Keyword::ProxyJump;
            if (name == "include")
                return Keyword::Include;
            if (name == "addressfamily")
                return Keyword::AddressFamily;
            return Keyword::Other;
        }

        MatchCriterion criterionOf(std::string_view token)
        {
            const auto name = lowercase(token);
            constexpr std::pair<std::string_view, MatchCriterion> criteria[] = {
                {"all", MatchCriterion::All},
                {"canonical", MatchCriterion::Canonical},
                {"final", MatchCriterion::Final},
                {"exec", MatchCriterion::Exec},
                {"host", MatchCriterion::Host},
                {"originalhost", MatchCriterion::OriginalHost},
                {"user", MatchCriterion::User},
                {"localuser", MatchCriterion::LocalUser},
                {"localnetwork", MatchCriterion::LocalNetwork},
            };
            const auto found = std::ranges::find(criteria, name, &std::pair<std::string_view, MatchCriterion>::first);
            if (found == std::ranges::end(criteria))
                return MatchCriterion::Unknown;
            return found->second;
        }

        /** @brief The tokens of a config line, split as libssh's ssh_config_get_token splits them. */
        class LineTokens
        {
          public:
            explicit LineTokens(std::string line)
                : line_{std::move(line)}
            {}

            /** @brief The next token, up to a blank or '=', or a quoted block. Empty at the end of the line. */
            std::string next()
            {
                skipBlanks();
                std::string token{};
                bool hadEqual = false;
                if (position_ < line_.size() && line_[position_] == '"')
                {
                    ++position_;
                    bool closed = false;
                    while (position_ < line_.size() && !closed)
                    {
                        const char character = line_[position_++];
                        if (character == '"' && !token.empty() && token.back() == '\\')
                        {
                            token.back() = '"';
                            if (position_ < line_.size())
                                token.push_back(line_[position_++]);
                        }
                        else if (character == '"')
                            closed = true;
                        else
                            token.push_back(character);
                    }
                }
                else
                {
                    const auto start = position_;
                    while (position_ < line_.size() && !isBlank(line_[position_]) && line_[position_] != '=')
                        ++position_;
                    token = line_.substr(start, position_ - start);
                    if (position_ < line_.size())
                        hadEqual = line_[position_++] == '=';
                }
                while (
                    position_ < line_.size() && (isBlank(line_[position_]) || (!hadEqual && line_[position_] == '='))
                )
                {
                    hadEqual = hadEqual || line_[position_] == '=';
                    ++position_;
                }
                return token;
            }

            /** @brief The rest of the line without leading blanks, as libssh reads a ProxyCommand. */
            std::string rest()
            {
                skipBlanks();
                return line_.substr(std::min(position_, line_.size()));
            }

          private:
            void skipBlanks()
            {
                while (position_ < line_.size() && isBlank(line_[position_]))
                    ++position_;
            }

            std::string line_;
            std::size_t position_{0u};
        };

        /** @brief libssh's match_pattern: '*' and '?' wildcards. */
        bool matchesPattern(std::string_view text, std::string_view pattern)
        {
            std::size_t textIndex = 0u;
            std::size_t patternIndex = 0u;
            std::optional<std::size_t> starPattern{};
            std::size_t starText = 0u;
            while (textIndex < text.size())
            {
                if (patternIndex < pattern.size() &&
                    (pattern[patternIndex] == text[textIndex] || pattern[patternIndex] == '?'))
                {
                    ++textIndex;
                    ++patternIndex;
                }
                else if (patternIndex < pattern.size() && pattern[patternIndex] == '*')
                {
                    starPattern = ++patternIndex;
                    starText = textIndex;
                }
                else if (starPattern)
                {
                    patternIndex = *starPattern;
                    textIndex = ++starText;
                }
                else
                    return false;
            }
            while (patternIndex < pattern.size() && pattern[patternIndex] == '*')
                ++patternIndex;
            return patternIndex == pattern.size();
        }

        /** @brief libssh's match_pattern_list: -1 for a negated match, 1 for a match, 0 for none. */
        int matchPatternList(std::optional<std::string> const& text, std::string_view patterns, bool lowercasePatterns)
        {
            bool positive = false;
            std::size_t start = 0u;
            while (start <= patterns.size() && !patterns.empty())
            {
                const auto end = std::min(patterns.find(',', start), patterns.size());
                auto pattern = std::string{patterns.substr(start, end - start)};
                start = end + 1u;
                const bool negated = !pattern.empty() && pattern.front() == '!';
                if (negated)
                    pattern.erase(0u, 1u);
                if (lowercasePatterns)
                    pattern = lowercase(pattern);
                if (text && matchesPattern(*text, pattern))
                {
                    if (negated)
                        return -1;
                    positive = true;
                }
            }
            return positive ? 1 : 0;
        }

        bool matchesCriterion(std::optional<std::string> const& value, std::string_view patterns, bool negate)
        {
            const auto result = matchPatternList(value, patterns, false);
            return negate ? result <= 0 : result > 0;
        }

        /** @brief libssh's ssh_is_ipaddr: an IPv6 scope id counts only for an interface that exists. */
        bool isIpAddress(std::string const& host)
        {
            std::array<unsigned char, 16u> address{};
            if (host.find(':') != std::string::npos)
            {
                auto withoutScope = host;
                if (const auto scope = host.find('%'); scope != std::string::npos)
                {
#ifdef _WIN32
                    return false;
#else
                    if (if_nametoindex(host.c_str() + scope + 1u) == 0u)
                        return false;
                    withoutScope.erase(scope);
#endif
                }
                if (inet_pton(AF_INET6, withoutScope.c_str(), address.data()) == 1)
                    return true;
            }
            return inet_pton(AF_INET, host.c_str(), address.data()) == 1;
        }

        bool isValidHostname(std::string_view host)
        {
            bool anyLabel = false;
            std::size_t start = 0u;
            while (start <= host.size())
            {
                const auto end = std::min(host.find('.', start), host.size());
                const auto label = host.substr(start, end - start);
                start = end + 1u;
                if (label.empty())
                    continue;
                anyLabel = true;
                const auto isAlphanumeric = [](unsigned char character)
                {
                    return std::isalnum(character) != 0;
                };
                if (label.size() > maximumLabelLength || !isAlphanumeric(label.front()) ||
                    !isAlphanumeric(label.back()))
                    return false;
                if (!std::ranges::all_of(
                        label,
                        [&isAlphanumeric](unsigned char character)
                        {
                            return isAlphanumeric(character) || character == '-';
                        }
                    ))
                    return false;
            }
            return anyLabel;
        }

        bool isValidUser(std::string_view user)
        {
            if (user.empty() || user.front() == '-' || user.back() == '\\' ||
                user.find_first_of(dangerousUserCharacters) != std::string_view::npos)
                return false;
            for (std::size_t index = 0u; index + 1u < user.size(); ++index)
            {
                if (std::isspace(static_cast<unsigned char>(user[index])) != 0 && user[index + 1u] == '-')
                    return false;
            }
            return true;
        }

        struct UriParts
        {
            std::optional<std::string> user{};
            std::string host{};
            std::optional<std::uint16_t> port{};
        };

        /** @brief libssh's ssh_config_parse_uri. Without @p checkSyntax only the structure and the port count. */
        std::optional<UriParts> parseUri(std::string_view token, bool checkSyntax, bool ignorePort)
        {
            UriParts parts{};
            if (const auto at = token.rfind('@'); at != std::string_view::npos)
            {
                if (at == 0u || (checkSyntax && !isValidUser(token.substr(0u, at))))
                    return std::nullopt;
                parts.user = std::string{token.substr(0u, at)};
                token.remove_prefix(at + 1u);
            }
            std::size_t hostEnd = token.size();
            if (!token.empty() && token.front() == '[')
            {
                token.remove_prefix(1u);
                hostEnd = token.find(']');
                if (hostEnd == std::string_view::npos)
                    return std::nullopt;
            }
            else if (!ignorePort)
                hostEnd = std::min(token.rfind(':'), token.size());
            if (hostEnd == 0u)
                return std::nullopt;
            parts.host = std::string{token.substr(0u, hostEnd)};
            if (checkSyntax && !isIpAddress(parts.host) && !isValidHostname(parts.host))
                return std::nullopt;
            auto rest = token.substr(hostEnd);
            if (!rest.empty() && rest.front() == ']')
                rest.remove_prefix(1u);
            if (!rest.empty())
            {
                const std::string portText{rest.substr(1u)};
                char* portEnd = nullptr;
                const long port = std::strtol(portText.c_str(), &portEnd, 10);
                if (port < 1 || *portEnd != '\0')
                    return std::nullopt;
                if (const auto masked = static_cast<std::uint16_t>(port & 0xffffu); masked != 0u)
                    parts.port = masked;
            }
            return parts;
        }

        /** @brief Reads the config for one host, keeping what libssh keeps in its session while it parses. */
        class ConfigReader
        {
          public:
            ConfigReader(ConfigQuery const& query, ConfigFiles const& files)
                : files_{files}
                , sshDirectory_{query.sshDirectory.value_or(files.homeDirectory / ".ssh")}
            {}

            std::expected<ConfigEntry, std::string> read(ConfigQuery const& query)
            {
                const auto outcome = applyOptions(query) >>= gimo::and_then(
                    [this, &query]() -> Outcome
                    {
                        if (!query.processConfig)
                            return {};
                        return readTopLevel(files_.userConfig, false) >>=
                            gimo::and_then(
                                [this]() -> Outcome
                                {
                                    if (!files_.globalConfig)
                                        return {};
                                    return readTopLevel(*files_.globalConfig, true);
                                }
                            );
                    }
                );
                if (!outcome)
                    return std::unexpected(outcome.error().reason);
                return entry_;
            }

          private:
            Outcome applyOptions(ConfigQuery const& query)
            {
                const auto host = parseUri(query.host, true, true);
                if (!host)
                    return std::unexpected(unknown("libssh does not take the session's host"));
                entry_.host = host->host;
                entry_.user = host->user;
                if (query.user)
                {
                    seen_.insert(Keyword::User);
                    entry_.user = query.user;
                }
                if (query.port)
                {
                    seen_.insert(Keyword::Port);
                    entry_.port = query.port;
                }
                if (query.proxyCommand)
                {
                    seen_.insert(Keyword::ProxyCommand);
                    setProxyCommand(*query.proxyCommand);
                }
                if (query.proxyJump)
                {
                    seen_.insert(Keyword::ProxyJump);
                    if (!applyProxyJump(*query.proxyJump, true))
                        return std::unexpected(unknown("The session's ProxyJump option is not one libssh takes"));
                }
                return {};
            }

            void setProxyCommand(std::string const& command)
            {
                if (command.empty())
                    return;
                if (equalsIgnoringCase(command, "none"))
                    entry_.proxyCommand.reset();
                else
                    entry_.proxyCommand = command;
            }

            /** @brief libssh's ssh_config_parse_proxy_jump; without @p apply it only checks the value. */
            bool applyProxyJump(std::string_view value, bool apply)
            {
                if (apply)
                {
                    entry_.proxyJump = std::vector<JumpHop>{};
                    proxyJumpText_.reset();
                }
                if (equalsIgnoringCase(value, "none"))
                    return true;
                if (apply)
                    proxyJumpText_ = std::string{value};
                std::vector<JumpHop> hops{};
                std::size_t start = 0u;
                while (start <= value.size())
                {
                    const auto end = std::min(value.find(',', start), value.size());
                    const auto parts = parseUri(value.substr(start, end - start), apply, false);
                    if (!parts)
                        return false;
                    hops.push_back(JumpHop{.user = parts->user, .host = parts->host, .port = parts->port});
                    start = end + 1u;
                }
                if (apply)
                    entry_.proxyJump = std::move(hops);
                return true;
            }

            Outcome readTopLevel(std::filesystem::path const& path, bool global)
            {
                bool parsing = true;
                return readFile(path, 0u, global, parsing);
            }

            Outcome readFile(std::filesystem::path const& path, unsigned int depth, bool global, bool& parsing)
            {
                std::error_code error{};
                if (!std::filesystem::is_regular_file(path, error))
                    return {};
                std::ifstream reader{path, std::ios_base::binary};
                std::string line{};
                unsigned int lineNumber = 0u;
                while (std::getline(reader, line))
                {
                    ++lineNumber;
                    const auto outcome = readLine(std::move(line), depth, global, parsing);
                    if (!outcome)
                    {
                        if (outcome.error().rejected)
                        {
                            return std::unexpected(rejected(
                                fmt::format(
                                    "libssh rejects line {} of {}: {}",
                                    lineNumber,
                                    Paths::nativeToUtf8(path),
                                    outcome.error().reason
                                )
                            ));
                        }
                        return outcome;
                    }
                }
                return {};
            }

            Outcome readLine(std::string line, unsigned int depth, bool global, bool& parsing)
            {
                while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back())) != 0)
                    line.pop_back();
                LineTokens tokens{std::move(line)};
                const auto keywordToken = tokens.next();
                if (keywordToken.empty() || keywordToken.front() == '#')
                    return {};
                const auto keyword = keywordOf(keywordToken);
                const bool appliedOnce = keyword != Keyword::Host && keyword != Keyword::Match &&
                    keyword != Keyword::Include && keyword != Keyword::Other;
                if (parsing && appliedOnce)
                {
                    if (seen_.contains(keyword))
                        return {};
                    seen_.insert(keyword);
                }
                switch (keyword)
                {
                    case Keyword::Include:
                        return include(tokens.next(), depth, global, parsing);
                    case Keyword::Match:
                        return match(tokens, parsing);
                    case Keyword::Host:
                        host(tokens, parsing);
                        return {};
                    case Keyword::HostName:
                        return hostName(tokens.next(), parsing);
                    case Keyword::Port:
                        port(tokens.next(), parsing);
                        return {};
                    case Keyword::User:
                    {
                        auto value = tokens.next();
                        if (parsing && !value.empty())
                            entry_.user = std::move(value);
                        return {};
                    }
                    case Keyword::ProxyCommand:
                        if (parsing && !seen_.contains(Keyword::ProxyJump))
                            setProxyCommand(tokens.rest());
                        return {};
                    case Keyword::ProxyJump:
                    {
                        const auto value = tokens.next();
                        if (value.empty() || !applyProxyJump(value, parsing && !seen_.contains(Keyword::ProxyCommand)))
                            return std::unexpected(rejected("an invalid ProxyJump"));
                        return {};
                    }
                    case Keyword::AddressFamily:
                        return addressFamily(tokens.next(), parsing);
                    case Keyword::Other:
                        return {};
                }
                return {};
            }

            static Outcome addressFamily(std::string const& value, bool parsing)
            {
                if (value.empty())
                    return std::unexpected(rejected("AddressFamily without a value"));
                if (parsing && !equalsIgnoringCase(value, "any") && !equalsIgnoringCase(value, "inet") &&
                    !equalsIgnoringCase(value, "inet6"))
                    return std::unexpected(rejected("an invalid AddressFamily"));
                return {};
            }

            Outcome include(std::string const& value, unsigned int depth, bool global, bool& parsing)
            {
                if (value.empty() || !parsing)
                    return {};
                std::string path{};
                if (value.front() == '/')
                    path = value;
                else if (global)
                    path = fmt::format("{}/{}", textOf(files_.globalIncludeDirectory), value);
                else if (value.front() == '~')
                {
                    if (value.size() > 1u && value[1u] != '/')
                        return std::unexpected(unknown(fmt::format("the Include {} of another user", value)));
                    path = textOf(files_.homeDirectory) + value.substr(1u);
                }
                else
                    path = fmt::format("{}/{}", textOf(sshDirectory_), value);
                if (depth + 1u > maximumIncludeDepth)
                    return {};
                for (auto const& file : expandGlob(path))
                {
                    const auto outcome = readFile(file, depth + 1u, global, parsing);
                    if (!outcome && !outcome.error().rejected)
                        return outcome;
                }
                return {};
            }

            static std::vector<std::filesystem::path> expandGlob(std::string const& pattern)
            {
#ifdef _WIN32
                return {Paths::nativeFromUtf8(pattern)};
#else
                glob_t found{};
                const auto result = glob(pattern.c_str(), GLOB_TILDE, nullptr, &found);
                const std::unique_ptr<glob_t, decltype(&globfree)> owner{&found, &globfree};
                if (result != 0)
                    return {};
                return std::vector<std::filesystem::path>{found.gl_pathv, found.gl_pathv + found.gl_pathc};
#endif
            }

            Outcome match(LineTokens& tokens, bool& parsing)
            {
                parsing = false;
                bool result = true;
                std::size_t arguments = 0u;
                for (auto token = tokens.next(); !token.empty(); token = tokens.next())
                {
                    ++arguments;
                    const bool negate = token.front() == '!';
                    const auto criterion = criterionOf(negate ? token.substr(1u) : token);
                    if (criterion == MatchCriterion::All)
                    {
                        if (arguments > 2u || !tokens.next().empty())
                            return std::unexpected(rejected("Match all with other criteria"));
                        result = result && !negate;
                        break;
                    }
                    if (criterion == MatchCriterion::Canonical || criterion == MatchCriterion::Final)
                        continue;
                    if (criterion == MatchCriterion::Unknown)
                    {
                        result = false;
                        continue;
                    }
                    if (criterion == MatchCriterion::LocalNetwork)
                        return std::unexpected(unknown("Match localnetwork"));
                    const auto argument = tokens.next();
                    if (argument.empty())
                        return std::unexpected(rejected(fmt::format("Match {} without a value", token)));
                    ++arguments;
                    switch (criterion)
                    {
                        case MatchCriterion::Exec:
                            if (result)
                                return std::unexpected(unknown("Match exec"));
                            break;
                        case MatchCriterion::OriginalHost:
                            result = false;
                            break;
                        case MatchCriterion::Host:
                            result = matchesCriterion(entry_.host, argument, negate) && result;
                            break;
                        case MatchCriterion::User:
                            result = matchesCriterion(entry_.user, argument, negate) && result;
                            break;
                        case MatchCriterion::LocalUser:
                            result = matchesCriterion(files_.localUser, argument, negate) && result;
                            break;
                        default:
                            break;
                    }
                }
                parsing = arguments > 0u && result;
                return {};
            }

            void host(LineTokens& tokens, bool& parsing)
            {
                parsing = false;
                const std::optional<std::string> lowerHost{lowercase(entry_.host)};
                int matched = 0;
                std::optional<bool> result{};
                for (auto pattern = tokens.next(); !pattern.empty(); pattern = tokens.next())
                {
                    if (matched < 0)
                        continue;
                    matched = matchPatternList(lowerHost, pattern, true);
                    if (!result && matched != 0)
                        result = matched > 0;
                }
                if (result)
                    parsing = *result;
            }

            Outcome hostName(std::string const& value, bool parsing)
            {
                if (!parsing || value.empty())
                    return {};
                return expandEscapes(value) >>=
                    gimo::and_tap(
                        [this](std::string const& expanded)
                        {
                            if (const auto parts = parseUri(expanded, true, true))
                            {
                                if (parts->user)
                                    entry_.user = parts->user;
                                entry_.host = parts->host;
                            }
                        }
                    ) |
                    gimo::drop_value();
            }

            /**
             * @brief libssh's ssh_path_expand_escape. Where libssh cannot expand, it keeps the value as written, which
             *        no host check passes.
             */
            std::expected<std::string, Failure> expandEscapes(std::string const& value) const
            {
                std::string expanded{};
                std::size_t index = 0u;
                while (index < value.size())
                {
                    const char character = value[index++];
                    if (character != '%')
                    {
                        expanded.push_back(character);
                        continue;
                    }
                    if (index == value.size())
                        break;
                    const char escape = value[index++];
                    if (escape == 'C')
                        return std::unexpected(unknown("the escape %C in a HostName"));
                    const auto replacement = escapeValue(escape);
                    if (!replacement)
                        return value;
                    expanded += *replacement;
                }
                return expanded;
            }

            std::optional<std::string> escapeValue(char escape) const
            {
                switch (escape)
                {
                    case '%':
                        return std::string{"%"};
                    case 'd':
                        return textOf(files_.homeDirectory);
                    case 'u':
                        return files_.localUser;
                    case 'l':
                        return files_.localHostName;
                    case 'h':
                        return entry_.host;
                    case 'r':
                        return entry_.user;
                    case 'p':
                        return fmt::format("{}", entry_.port.value_or(22u));
                    case 'j':
                        return proxyJumpText_.value_or("");
                    default:
                        return std::nullopt;
                }
            }

            void port(std::string const& value, bool parsing)
            {
                if (!parsing || value.empty())
                    return;
                char* end = nullptr;
                const long port = std::strtol(value.c_str(), &end, 10);
                if (end == value.c_str() || port <= 0)
                    return;
                const auto masked = static_cast<std::uint16_t>(port & 0xffffu);
                entry_.port = masked == 0u ? std::nullopt : std::optional<std::uint16_t>{masked};
            }

            ConfigFiles const& files_;
            std::filesystem::path sshDirectory_;
            ConfigEntry entry_{};
            /** @brief The ProxyJump value as written, what "%j" expands to. */
            std::optional<std::string> proxyJumpText_{};
            std::set<Keyword> seen_{};
        };

        SessionConnection connectionOf(ConfigEntry const& entry)
        {
            const bool jumps = entry.proxyJump && !entry.proxyJump->empty();
#ifndef _WIN32
            if (jumps)
            {
                char const* const asCommand = std::getenv("OPENSSH_PROXYJUMP");
                if (asCommand != nullptr && asCommand[0] == '1')
                    return SessionConnection::ProxyCommand;
                return SessionConnection::ProxyJump;
            }
#endif
            if (entry.proxyCommand)
                return SessionConnection::ProxyCommand;
            return SessionConnection::Direct;
        }
    }

    std::expected<ConfigFiles, std::string> systemConfigFiles()
    {
        ConfigFiles files{};
#ifdef _WIN32
        char const* const profile = std::getenv("USERPROFILE");
        char const* const user = std::getenv("USERNAME");
        char const* const programData = std::getenv("PROGRAMDATA");
        if (profile == nullptr || user == nullptr || programData == nullptr)
            return std::unexpected(std::string{"USERPROFILE, USERNAME or PROGRAMDATA is not set"});
        files.homeDirectory = Paths::nativeFromUtf8(profile);
        files.localUser = user;
        files.globalConfig = Paths::nativeFromUtf8(programData) / "ssh" / "ssh_config";
#else
        auto const* const account = getpwuid(getuid());
        if (account == nullptr)
            return std::unexpected(std::string{"The account of the user running the app is unknown"});
        files.homeDirectory = account->pw_dir;
        files.localUser = account->pw_name;
        files.globalConfig = std::filesystem::path{"/etc/ssh/ssh_config"};
#endif
        files.globalIncludeDirectory = "/etc/ssh";
        std::array<char, 256u> hostName{};
        if (gethostname(hostName.data(), static_cast<int>(hostName.size() - 1u)) == 0)
            files.localHostName = hostName.data();
        files.userConfig = files.homeDirectory / ".ssh" / "config";
        return files;
    }

    std::expected<ConfigEntry, std::string> scanConfig(ConfigQuery const& query, ConfigFiles const& files)
    {
        return ConfigReader{query, files}.read(query);
    }

    std::expected<SessionConnection, std::string>
    sessionConnectionOf(ConfigQuery const& query, ConfigFiles const& files)
    {
        return scanConfig(query, files) >>= gimo::and_map(&connectionOf);
    }
}
