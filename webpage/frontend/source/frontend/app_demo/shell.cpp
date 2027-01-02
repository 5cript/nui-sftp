#include <frontend/app_demo/shell.hpp>

#include <fmt/chrono.h>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <charconv>
#include <iterator>
#include <ranges>
#include <string_view>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        /** @brief How the line begins with which the app installs its command history in a remote shell. */
        constexpr std::string_view integrationLine = " [ -n \"$BASH_VERSION$ZSH_VERSION\" ]";

        constexpr std::array<std::string_view, 6> visitedPages{
            "/",
            "/about.html",
            "/blog/",
            "/css/style.css",
            "/images/hero.jpg",
            "/robots.txt",
        };
        constexpr std::array<std::string_view, 5> visitors{
            "203.0.113.24",
            "198.51.100.42",
            "192.0.2.15",
            "203.0.113.81",
            "198.51.100.7",
        };
        constexpr std::chrono::milliseconds requestInterval{1400};

        std::string withCarriageReturns(std::string_view text)
        {
            std::string result{};
            result.reserve(text.size());
            for (const auto letter : text)
            {
                if (letter == '\n')
                    result.push_back('\r');
                result.push_back(letter);
            }
            return result;
        }

        std::vector<std::string> linesOf(std::string_view text)
        {
            std::vector<std::string> lines{};
            for (auto const& line : std::views::split(text, '\n'))
                lines.emplace_back(line.begin(), line.end());
            if (!lines.empty() && lines.back().empty())
                lines.pop_back();
            return lines;
        }

        std::string joined(std::vector<std::string> const& lines)
        {
            std::string text{};
            for (auto const& line : lines)
                text.append(line).append("\n");
            return text;
        }

        /** @brief What a disk needs for it: whole blocks, one of them for every folder. */
        std::uint64_t occupiedSize(FileNode const& node)
        {
            constexpr std::uint64_t blockSize = 4096u;
            if (!node.isDirectory)
                return (node.size + blockSize - 1u) / blockSize * blockSize;
            auto size = blockSize;
            for (auto const& child : node.children)
                size += occupiedSize(child);
            return size;
        }

        std::string readableSize(std::uint64_t size)
        {
            constexpr std::array<char, 4> units{'K', 'M', 'G', 'T'};
            if (size < 1024u)
                return fmt::format("{}", size);
            auto value = static_cast<double>(size) / 1024.0;
            std::size_t unit = 0u;
            while (value >= 1024.0 && unit + 1u < units.size())
            {
                value /= 1024.0;
                ++unit;
            }
            // Like the tools of a server, which always round up.
            if (value < 10.0)
                return fmt::format("{:.1f}{}", std::ceil(value * 10.0) / 10.0, units[unit]);
            return fmt::format("{:.0f}{}", std::ceil(value), units[unit]);
        }

        std::string permissionText(FileNode const& node)
        {
            constexpr std::string_view letters{"rwxrwxrwx"};
            std::string text{node.isDirectory ? "d" : "-"};
            for (std::size_t index = 0u; index != letters.size(); ++index)
            {
                const auto isSet = (node.permissions >> (letters.size() - 1u - index)) & 1u;
                text.push_back(isSet != 0u ? letters[index] : '-');
            }
            return text;
        }

        bool matchesPattern(std::string_view pattern, std::string_view text)
        {
            if (pattern.empty())
                return text.empty();
            if (pattern.front() == '*')
                return matchesPattern(pattern.substr(1u), text) ||
                    (!text.empty() && matchesPattern(pattern, text.substr(1u)));
            return !text.empty() && (pattern.front() == '?' || pattern.front() == text.front()) &&
                matchesPattern(pattern.substr(1u), text.substr(1u));
        }

        /** @brief The arguments split into options, one letter each, and the rest. */
        struct Options
        {
            std::string letters{};
            std::vector<std::string> paths{};

            explicit Options(std::vector<std::string> const& arguments)
            {
                for (auto const& argument : arguments)
                {
                    if (argument.starts_with('-') && argument.size() > 1u)
                        letters += argument.substr(1u);
                    else
                        paths.push_back(argument);
                }
            }

            bool has(char letter) const
            {
                return letters.contains(letter);
            }
        };

        /** @brief Takes "-n 5", "-n5" and "-5" out of the arguments of head and tail. */
        std::size_t takeLineCount(std::vector<std::string>& arguments)
        {
            std::size_t count = 10u;
            for (std::size_t index = 0u; index < arguments.size(); ++index)
            {
                auto const& argument = arguments[index];
                const auto digits = argument.find_first_of("0123456789");
                const auto isCount = argument.starts_with('-') && digits != std::string::npos;
                const auto isSplit = argument == "-n" && index + 1u < arguments.size();
                if (!isCount && !isSplit)
                    continue;
                const auto number = isSplit ? arguments[index + 1u] : argument.substr(digits);
                std::from_chars(number.data(), number.data() + number.size(), count);
                const auto begin = arguments.begin() + static_cast<std::ptrdiff_t>(index);
                arguments.erase(begin, begin + (isSplit ? 2 : 1));
                break;
            }
            return count;
        }
    }

    Shell::Shell(FileTree& files, Account account, std::function<std::int64_t()> clock)
        : files_{&files}
        , account_{std::move(account)}
        , clock_{std::move(clock)}
        , directory_{account_.home}
        , editor_{{
              .onLine =
                  [this](std::string const& line)
              {
                  return runLine(line);
              },
              .onInterrupt =
                  [this]()
              {
                  isFollowing_ = false;
                  return prompt();
              },
              .onEndOfInput = [this]() -> std::string
              {
                  hasEnded_ = true;
                  return "logout\r\n";
              },
              .completionsOf =
                  [this](std::string const& text)
              {
                  return completionsOf(text);
              },
          }}
    {}

    std::string Shell::start()
    {
        return fmt::format(
                   "Last login: {} from 192.0.2.10\r\n", timeText(clock_() - 15 * 3600, "{:%a %b %e %H:%M:%S %Y}")
               ) +
            prompt();
    }

    std::string Shell::input(std::string_view bytes)
    {
        // A real shell runs it and clears its echo, nothing of it is seen in the terminal either way.
        if (bytes.starts_with(integrationLine))
            return {};
        if (isFollowing_ && !bytes.contains('\x03'))
            return {};
        auto output = editor_.input(bytes);
        if (std::exchange(changedFiles_, false) && onFilesChanged)
            onFilesChanged();
        return output;
    }

    std::string Shell::advance(std::chrono::milliseconds passed)
    {
        if (!isFollowing_)
            return {};
        untilNextRequest_ -= passed;
        if (untilNextRequest_.count() > 0)
            return {};
        untilNextRequest_ = requestInterval;
        const auto index = requestCount_++;
        return fmt::format(
            "{} - - [{}] \"GET {} HTTP/2.0\" 200 {}\r\n",
            visitors[index % visitors.size()],
            timeText(clock_(), "{:%d/%b/%Y:%H:%M:%S +0000}"),
            visitedPages[(index * 7u + 2u) % visitedPages.size()],
            1180u + index * 977u % 9000u
        );
    }

    void Shell::columns(std::size_t count)
    {
        editor_.columns(count);
    }

    bool Shell::isBusy() const
    {
        return isFollowing_ || editor_.hasText();
    }

    bool Shell::hasEnded() const
    {
        return hasEnded_;
    }

    std::map<std::string, Shell::Command, std::less<>> const& Shell::commands()
    {
        static const std::map<std::string, Command, std::less<>> table{
            {"cat", &Shell::concatenate},
            {"cd", &Shell::changeDirectory},
            {"clear", &Shell::clearScreen},
            {"cp", &Shell::copy},
            {"cut", &Shell::cut},
            {"date", &Shell::date},
            {"df", &Shell::diskFree},
            {"du", &Shell::diskUsage},
            {"echo", &Shell::echo},
            {"exit", &Shell::exit},
            {"find", &Shell::find},
            {"grep", &Shell::grep},
            {"head", &Shell::head},
            {"help", &Shell::help},
            {"history", &Shell::showHistory},
            {"hostname", &Shell::hostName},
            {"logout", &Shell::exit},
            {"ls", &Shell::listDirectory},
            {"mkdir", &Shell::makeDirectory},
            {"mv", &Shell::move},
            {"pwd", &Shell::printDirectory},
            {"rm", &Shell::remove},
            {"sort", &Shell::sort},
            {"tail", &Shell::tail},
            {"touch", &Shell::touch},
            {"true", &Shell::succeed},
            {"uname", &Shell::systemName},
            {"uniq", &Shell::unique},
            {"uptime", &Shell::uptime},
            {"wc", &Shell::wordCount},
            {"whoami", &Shell::whoAmI},
        };
        return table;
    }

    std::string Shell::prompt()
    {
        auto shown = directory_;
        if ((shown + "/").starts_with(account_.home + "/"))
            shown.replace(0u, account_.home.size(), "~");
        const auto account = fmt::format("{}@{}", account_.user, account_.host);
        const auto text =
            fmt::format("\x1b]0;{0}: {1}\a\x1b[01;32m{0}\x1b[00m:\x1b[01;34m{1}\x1b[00m$ ", account, shown);
        editor_.prompt(text, account.size() + shown.size() + 3u);
        return text;
    }

    std::string Shell::runLine(std::string const& line)
    {
        if (line.find_first_not_of(' ') == std::string::npos)
            return prompt();
        if (onCommand)
            onCommand(line);
        // What the integration of the app makes a real shell report, it fills the command history.
        std::string output{"\x1b]633;E; " + line + "\a"};
        std::string_view rest{line};
        bool hasFailed = false;
        while (!rest.empty() && !hasEnded_)
        {
            const auto both = rest.find("&&");
            const auto semicolon = rest.find(';');
            const auto end = std::min({both, semicolon, rest.size()});
            auto result = runPipeline(rest.substr(0u, end));
            output += withCarriageReturns(result.output);
            hasFailed = result.failed;
            if (end == rest.size() || (end == both && hasFailed))
                break;
            rest.remove_prefix(end + (end == both ? 2u : 1u));
        }
        if (hasEnded_ || isFollowing_)
            return output;
        return output + prompt();
    }

    Shell::Result Shell::runPipeline(std::string_view text)
    {
        // A redirection is only known at the end of a line, which is where people put it.
        std::string target{};
        bool isAppended = false;
        if (const auto arrow = text.find('>'); arrow != std::string_view::npos)
        {
            isAppended = text.substr(arrow).starts_with(">>");
            const auto words = wordsOf(text.substr(arrow + (isAppended ? 2u : 1u)));
            if (words.empty())
                return {.output = "bash: syntax error near unexpected token `newline'\n", .failed = true};
            target = words.front();
            text = text.substr(0u, arrow);
        }

        Result result{};
        const auto parts = std::views::split(text, '|') | std::ranges::to<std::vector<std::string>>();
        for (std::size_t index = 0u; index != parts.size(); ++index)
        {
            isPiped_ = index + 1u != parts.size() || !target.empty();
            result = runCommand(wordsOf(parts[index]), result.output);
        }
        isPiped_ = false;

        if (target.empty())
            return result;
        const auto path = resolved(target);
        auto const* const existing = files_->find(path);
        if (existing != nullptr && existing->isDirectory)
            return {.output = fmt::format("bash: {}: Is a directory\n", target), .failed = true};
        auto content = isAppended && existing != nullptr ? FileTree::bytesOf(*existing) : std::string{};
        files_->write(path, content + result.output, clock_());
        changedFiles_ = true;
        return {.failed = result.failed};
    }

    Shell::Result Shell::runCommand(Arguments arguments, std::string const& standardInput)
    {
        if (!arguments.empty() && arguments.front() == "sudo")
            arguments.erase(arguments.begin());
        if (arguments.empty())
            return {};
        const auto name = arguments.front();
        arguments.erase(arguments.begin());
        if (name == "ll")
        {
            arguments.insert(arguments.begin(), "-alF");
            return listDirectory(arguments, standardInput);
        }
        const auto command = commands().find(name);
        if (command == commands().end())
            return {.output = fmt::format("bash: {}: command not found\n", name), .failed = true};
        return (this->*command->second)(arguments, standardInput);
    }

    std::vector<std::string> Shell::completionsOf(std::string const& text) const
    {
        const auto lastSpace = text.rfind(' ');
        const auto word = lastSpace == std::string::npos ? text : text.substr(lastSpace + 1u);
        std::vector<std::string> completions{};
        if (lastSpace == std::string::npos)
        {
            for (auto const& [name, command] : commands())
            {
                if (name.starts_with(word))
                    completions.push_back(name);
            }
            return completions;
        }
        const auto slash = word.rfind('/');
        const auto directory = slash == std::string::npos ? std::string{} : word.substr(0u, slash + 1u);
        const auto begin = slash == std::string::npos ? word : word.substr(slash + 1u);
        auto const* const node = files_->find(resolved(directory));
        if (node == nullptr)
            return {};
        for (auto const& child : node->children)
        {
            if (child.name.starts_with(begin))
                completions.push_back(directory + child.name + (child.isDirectory ? "/" : ""));
        }
        return completions;
    }

    std::string Shell::resolved(std::string_view path) const
    {
        if (path == "~" || path.starts_with("~/"))
            return normalPath(account_.home + std::string{path.substr(1u)});
        return joinPath(directory_, path);
    }

    Shell::Arguments Shell::wordsOf(std::string_view text) const
    {
        Arguments words{};
        std::string word{};
        bool hasWord = false;
        bool isQuoted = false;
        char quote = '\0';
        const auto finish = [&]()
        {
            if (!hasWord)
                return;
            if (!isQuoted && word.find_first_of("*?") != std::string::npos)
                expandPattern(word, words);
            else
                words.push_back(word);
            word.clear();
            hasWord = false;
            isQuoted = false;
        };
        const auto variable = [this](std::string_view name) -> std::string
        {
            if (name == "HOME")
                return account_.home;
            if (name == "USER")
                return account_.user;
            if (name == "HOSTNAME")
                return account_.host;
            if (name == "PWD")
                return directory_;
            return name == "SHELL" ? "/bin/bash" : "";
        };
        for (std::size_t index = 0u; index < text.size(); ++index)
        {
            const auto letter = text[index];
            if (quote != '\0' && letter == quote)
                quote = '\0';
            else if (quote == '\0' && (letter == '"' || letter == '\''))
            {
                quote = letter;
                hasWord = true;
                isQuoted = true;
            }
            else if (quote != '\'' && letter == '$')
            {
                auto end = index + 1u;
                while (
                    end < text.size() && (std::isalnum(static_cast<unsigned char>(text[end])) != 0 || text[end] == '_')
                )
                    ++end;
                word += end == index + 1u ? "$" : variable(text.substr(index + 1u, end - index - 1u));
                hasWord = true;
                index = end - 1u;
            }
            else if (quote == '\0' && letter == ' ')
                finish();
            else
            {
                word.push_back(letter);
                hasWord = true;
            }
        }
        finish();
        return words;
    }

    void Shell::expandPattern(std::string const& word, Arguments& words) const
    {
        const auto slash = word.rfind('/');
        const auto directory = slash == std::string::npos ? std::string{} : word.substr(0u, slash + 1u);
        const auto pattern = slash == std::string::npos ? word : word.substr(slash + 1u);
        const auto countBefore = words.size();
        if (auto const* const node = files_->find(resolved(directory)); node != nullptr)
        {
            for (auto const& child : node->children)
            {
                if (!child.name.starts_with('.') && matchesPattern(pattern, child.name))
                    words.push_back(directory + child.name);
            }
        }
        if (words.size() == countBefore)
            words.push_back(word);
    }

    std::string Shell::timeText(std::int64_t time, char const* format) const
    {
        const auto point = std::chrono::sys_seconds{std::chrono::seconds{time}};
        return fmt::format(fmt::runtime(format), point);
    }

    Shell::Result
    Shell::contentOf(std::string const& command, Arguments const& paths, std::string const& standardInput) const
    {
        if (paths.empty())
            return {.output = standardInput};
        Result result{};
        for (auto const& path : paths)
        {
            auto const* const node = files_->find(resolved(path));
            if (node == nullptr || node->isDirectory)
            {
                result.output += fmt::format(
                    "{}: {}: {}\n", command, path, node == nullptr ? "No such file or directory" : "Is a directory"
                );
                result.failed = true;
                continue;
            }
            if (!node->content)
            {
                result.output += fmt::format("{}: {}: binary file, not shown\n", command, path);
                result.failed = true;
                continue;
            }
            result.output += *node->content;
        }
        return result;
    }

    Shell::Result Shell::listDirectory(Arguments const& arguments, std::string const&)
    {
        const Options options{arguments};
        const auto isLong = options.has('l');
        const auto showsAll = options.has('a') || options.has('A');
        const auto display = [this](FileNode const& node, std::string const& shown)
        {
            if (!node.isDirectory || isPiped_)
                return shown;
            return fmt::format("\x1b[01;34m{}\x1b[0m", shown);
        };
        const auto longLine = [&](FileNode const& node, std::string const& shown)
        {
            const auto isRecent = clock_() - node.modified < 180 * 24 * 3600;
            return fmt::format(
                "{} {} {} {} {:>{}} {} {}\n",
                permissionText(node),
                node.isDirectory ? node.children.size() + 2u : 1u,
                files_->owner(),
                files_->owner(),
                options.has('h') ? readableSize(node.size) : fmt::format("{}", node.size),
                options.has('h') ? 4 : 9,
                timeText(node.modified, isRecent ? "{:%b %e %H:%M}" : "{:%b %e  %Y}"),
                display(node, shown)
            );
        };

        Result result{};
        const auto paths = options.paths.empty() ? Arguments{"."} : options.paths;
        for (auto const& path : paths)
        {
            auto const* const node = files_->find(resolved(path));
            if (node == nullptr)
            {
                result.output += fmt::format("ls: cannot access '{}': No such file or directory\n", path);
                result.failed = true;
                continue;
            }
            if (!node->isDirectory)
            {
                result.output += isLong ? longLine(*node, path) : path + "\n";
                continue;
            }
            if (paths.size() > 1u)
                result.output += fmt::format("{}{}:\n", result.output.empty() ? "" : "\n", path);
            std::vector<FileNode const*> shownNodes{};
            for (auto const& child : node->children)
            {
                if (showsAll || !child.name.starts_with('.'))
                    shownNodes.push_back(&child);
            }
            if (options.has('t'))
                std::ranges::stable_sort(shownNodes, std::ranges::greater{}, &FileNode::modified);
            if (options.has('S'))
                std::ranges::stable_sort(shownNodes, std::ranges::greater{}, &FileNode::size);
            if (options.has('r'))
                std::ranges::reverse(shownNodes);
            if (isLong)
            {
                result.output += fmt::format("total {}\n", shownNodes.size() * 4u);
                if (options.has('a'))
                    result.output += longLine(*node, ".") + longLine(*files_->find(parentPath(resolved(path))), "..");
                for (auto const* const child : shownNodes)
                    result.output += longLine(*child, child->name);
                continue;
            }
            std::string line{};
            for (auto const* const child : shownNodes)
                line += display(*child, child->name) + (isPiped_ || options.has('1') ? "\n" : "  ");
            if (!line.empty() && !line.ends_with('\n'))
                line.replace(line.size() - 2u, 2u, "\n");
            result.output += line;
        }
        return result;
    }

    Shell::Result Shell::changeDirectory(Arguments const& arguments, std::string const&)
    {
        const auto target = arguments.empty() ? account_.home : resolved(arguments.front());
        auto const* const node = files_->find(target);
        if (node == nullptr || !node->isDirectory)
        {
            return {
                .output = fmt::format(
                    "bash: cd: {}: {}\n",
                    arguments.empty() ? target : arguments.front(),
                    node == nullptr ? "No such file or directory" : "Not a directory"
                ),
                .failed = true,
            };
        }
        directory_ = target;
        return {};
    }

    Shell::Result Shell::printDirectory(Arguments const&, std::string const&)
    {
        return {.output = directory_ + "\n"};
    }

    Shell::Result Shell::concatenate(Arguments const& arguments, std::string const& standardInput)
    {
        return contentOf("cat", Options{arguments}.paths, standardInput);
    }

    Shell::Result Shell::echo(Arguments const& arguments, std::string const&)
    {
        std::string text{};
        for (auto const& argument : arguments)
            text += (text.empty() ? "" : " ") + argument;
        return {.output = text + "\n"};
    }

    Shell::Result Shell::head(Arguments const& arguments, std::string const& standardInput)
    {
        auto remaining = arguments;
        const auto count = takeLineCount(remaining);
        auto result = contentOf("head", Options{remaining}.paths, standardInput);
        auto lines = linesOf(result.output);
        lines.resize(std::min(lines.size(), count));
        result.output = joined(lines);
        return result;
    }

    Shell::Result Shell::tail(Arguments const& arguments, std::string const& standardInput)
    {
        auto remaining = arguments;
        const auto count = takeLineCount(remaining);
        const Options options{remaining};
        auto result = contentOf("tail", options.paths, standardInput);
        auto lines = linesOf(result.output);
        if (lines.size() > count)
            lines.erase(lines.begin(), lines.end() - static_cast<std::ptrdiff_t>(count));
        result.output = joined(lines);
        const auto isLog = !options.paths.empty() && options.paths.back().ends_with("access.log");
        if (!result.failed && !isPiped_ && options.has('f') && isLog)
        {
            isFollowing_ = true;
            untilNextRequest_ = requestInterval;
        }
        return result;
    }

    Shell::Result Shell::grep(Arguments const& arguments, std::string const& standardInput)
    {
        Options options{arguments};
        if (options.paths.empty())
            return {.output = "Usage: grep [OPTION]... PATTERNS [FILE]...\n", .failed = true};
        const auto pattern = options.paths.front();
        options.paths.erase(options.paths.begin());
        const auto lowered = [&options](std::string text)
        {
            if (options.has('i'))
                std::ranges::transform(
                    text,
                    text.begin(),
                    [](unsigned char letter)
                    {
                        return std::tolower(letter);
                    }
                );
            return text;
        };
        const auto wanted = lowered(pattern);
        std::string output{};
        std::size_t count = 0u;
        const auto search = [&](std::string const& text, std::string const& label)
        {
            std::size_t number = 0u;
            for (auto const& line : linesOf(text))
            {
                ++number;
                const auto position = lowered(line).find(wanted);
                if ((position != std::string::npos) == options.has('v'))
                    continue;
                ++count;
                if (options.has('c'))
                    continue;
                output += label.empty() ? "" : fmt::format("\x1b[35m{}\x1b[m\x1b[36m:\x1b[m", label);
                if (options.has('n'))
                    output += fmt::format("\x1b[32m{}\x1b[m\x1b[36m:\x1b[m", number);
                if (isPiped_ || options.has('v'))
                    output += line + "\n";
                else
                    output += line.substr(0u, position) + "\x1b[01;31m" + line.substr(position, wanted.size()) +
                        "\x1b[m" + line.substr(position + wanted.size()) + "\n";
            }
        };
        std::function<void(FileNode const&, std::string const&)> searchBelow =
            [&](FileNode const& node, std::string const& path)
        {
            if (node.content)
                search(*node.content, path);
            for (auto const& child : node.children)
                searchBelow(child, path == "." ? child.name : path + "/" + child.name);
        };

        if (options.has('r') || options.has('R'))
        {
            const auto path = options.paths.empty() ? std::string{"."} : options.paths.front();
            if (auto const* const node = files_->find(resolved(path)); node != nullptr)
                searchBelow(*node, path);
        }
        else if (options.paths.size() > 1u)
        {
            for (auto const& path : options.paths)
            {
                if (auto const* const node = files_->find(resolved(path)); node != nullptr && node->content)
                    search(*node->content, path);
            }
        }
        else
        {
            const auto content = contentOf("grep", options.paths, standardInput);
            if (content.failed)
                return content;
            search(content.output, {});
        }
        if (options.has('c'))
            output = fmt::format("{}\n", count);
        return {.output = std::move(output), .failed = count == 0u};
    }

    Shell::Result Shell::wordCount(Arguments const& arguments, std::string const& standardInput)
    {
        const Options options{arguments};
        auto result = contentOf("wc", options.paths, standardInput);
        if (result.failed)
            return result;
        const auto lineCount = std::ranges::count(result.output, '\n');
        std::size_t words = 0u;
        bool isInWord = false;
        for (const unsigned char letter : result.output)
        {
            const auto isSpace = std::isspace(letter) != 0;
            words += !isSpace && !isInWord ? 1u : 0u;
            isInWord = !isSpace;
        }
        const auto name = options.paths.empty() ? std::string{} : " " + options.paths.front();
        if (options.has('l'))
            return {.output = fmt::format("{}{}\n", lineCount, name)};
        return {.output = fmt::format("{:>3} {:>4} {:>5}{}\n", lineCount, words, result.output.size(), name)};
    }

    Shell::Result Shell::sort(Arguments const& arguments, std::string const& standardInput)
    {
        const Options options{arguments};
        auto result = contentOf("sort", options.paths, standardInput);
        auto lines = linesOf(result.output);
        std::ranges::stable_sort(lines);
        if (options.has('n'))
        {
            std::ranges::stable_sort(
                lines,
                {},
                [](std::string const& line)
                {
                    double value = 0.0;
                    const auto begin = line.find_first_not_of(' ');
                    if (begin != std::string::npos)
                        std::from_chars(line.data() + begin, line.data() + line.size(), value);
                    return value;
                }
            );
        }
        if (options.has('r'))
            std::ranges::reverse(lines);
        result.output = joined(lines);
        return result;
    }

    Shell::Result Shell::unique(Arguments const& arguments, std::string const& standardInput)
    {
        const Options options{arguments};
        auto result = contentOf("uniq", options.paths, standardInput);
        std::string output{};
        const auto lines = linesOf(result.output);
        for (auto const& group : lines | std::views::chunk_by(std::ranges::equal_to{}))
            output +=
                (options.has('c') ? fmt::format("{:>7} ", std::ranges::distance(group)) : "") + group.front() + "\n";
        result.output = std::move(output);
        return result;
    }

    Shell::Result Shell::cut(Arguments const& arguments, std::string const& standardInput)
    {
        // Knows -c1-80 and -d' ' -f1, which is what ends most pipes.
        const auto valueOf = [&arguments](std::string_view option) -> std::string
        {
            for (std::size_t index = 0u; index != arguments.size(); ++index)
            {
                if (arguments[index] == option)
                    return index + 1u == arguments.size() ? std::string{} : arguments[index + 1u];
                if (arguments[index].starts_with(option))
                    return arguments[index].substr(option.size());
            }
            return {};
        };
        const auto characters = valueOf("-c");
        const auto field = valueOf("-f");
        const auto delimiter = valueOf("-d");
        if (characters.empty() && field.empty())
            return {
                .output = "cut: you must specify a list of bytes, characters, or fields\n",
                .failed = true,
            };
        const auto range = characters.empty() ? field : characters;
        std::size_t first = 1u;
        const auto dash = range.find('-');
        std::from_chars(range.data(), range.data() + std::min(dash, range.size()), first);
        auto last = first;
        if (dash != std::string::npos)
        {
            last = std::string::npos;
            std::from_chars(range.data() + dash + 1u, range.data() + range.size(), last);
        }
        first = std::max<std::size_t>(first, 1u);

        std::string output{};
        for (auto const& line : linesOf(standardInput))
        {
            if (!characters.empty())
            {
                if (first <= line.size())
                    output += line.substr(first - 1u, last - first + 1u);
                output += "\n";
                continue;
            }
            const auto parts = std::views::split(line, delimiter.empty() ? '\t' : delimiter.front()) |
                std::ranges::to<std::vector<std::string>>();
            std::string kept{};
            for (auto index = first; index <= std::min(last, parts.size()); ++index)
                kept += (kept.empty() ? "" : delimiter) + parts[index - 1u];
            output += kept + "\n";
        }
        return {.output = std::move(output)};
    }

    Shell::Result Shell::diskUsage(Arguments const& arguments, std::string const&)
    {
        const Options options{arguments};
        const auto sizeText = [&options](FileNode const& node)
        {
            const auto size = occupiedSize(node);
            return options.has('h') ? readableSize(size) : fmt::format("{}", size / 1024u);
        };
        Result result{};
        for (auto const& path : options.paths.empty() ? Arguments{"."} : options.paths)
        {
            auto const* const node = files_->find(resolved(path));
            if (node == nullptr)
            {
                result.output += fmt::format("du: cannot access '{}': No such file or directory\n", path);
                result.failed = true;
                continue;
            }
            if (!options.has('s'))
            {
                for (auto const& child : node->children)
                {
                    if (child.isDirectory)
                        result.output += fmt::format("{}\t{}/{}\n", sizeText(child), path, child.name);
                }
            }
            result.output += fmt::format("{}\t{}\n", sizeText(*node), path);
        }
        return result;
    }

    Shell::Result Shell::diskFree(Arguments const& arguments, std::string const&)
    {
        if (Options{arguments}.has('h'))
            return {
                .output =
                    "Filesystem      Size  Used Avail Use% Mounted on\n"
                    "/dev/vda1        78G   31G   44G  42% /\n"
                    "tmpfs           1.9G     0  1.9G   0% /dev/shm\n"
            };
        return {
            .output =
                "Filesystem     1K-blocks     Used Available Use% Mounted on\n"
                "/dev/vda1       81106868 32471044  45281956  42% /\n"
                "tmpfs            2009732        0   2009732   0% /dev/shm\n"
        };
    }

    Shell::Result Shell::makeDirectory(Arguments const& arguments, std::string const&)
    {
        Result result{};
        for (auto const& path : Options{arguments}.paths)
        {
            if (files_->exists(resolved(path)))
            {
                result.output += fmt::format("mkdir: cannot create directory '{}': File exists\n", path);
                result.failed = true;
                continue;
            }
            files_->makeDirectories(resolved(path), clock_());
            changedFiles_ = true;
        }
        return result;
    }

    Shell::Result Shell::remove(Arguments const& arguments, std::string const&)
    {
        const Options options{arguments};
        Result result{};
        for (auto const& path : options.paths)
        {
            const auto target = resolved(path);
            auto const* const node = files_->find(target);
            if (node == nullptr)
            {
                if (!options.has('f'))
                {
                    result.output += fmt::format("rm: cannot remove '{}': No such file or directory\n", path);
                    result.failed = true;
                }
                continue;
            }
            if (node->isDirectory && !options.has('r') && !options.has('R'))
            {
                result.output += fmt::format("rm: cannot remove '{}': Is a directory\n", path);
                result.failed = true;
                continue;
            }
            if (target == "/" || (directory_ + "/").starts_with(target + "/"))
            {
                result.output += fmt::format("rm: refusing to remove '{}'\n", path);
                result.failed = true;
                continue;
            }
            files_->remove(target);
            changedFiles_ = true;
        }
        return result;
    }

    Shell::Result Shell::copyOrMove(Arguments const& arguments, bool isMove)
    {
        const Options options{arguments};
        const std::string name{isMove ? "mv" : "cp"};
        if (options.paths.size() < 2u)
            return {.output = fmt::format("{}: missing file operand\n", name), .failed = true};
        const auto destination = resolved(options.paths.back());
        Result result{};
        for (auto const& path : options.paths | std::views::take(options.paths.size() - 1u))
        {
            const auto source = resolved(path);
            auto const* const node = files_->find(source);
            if (node == nullptr)
            {
                result.output += fmt::format("{}: cannot stat '{}': No such file or directory\n", name, path);
                result.failed = true;
                continue;
            }
            if (!isMove && node->isDirectory && !options.has('r') && !options.has('R') && !options.has('a'))
            {
                result.output += fmt::format("cp: -r not specified; omitting directory '{}'\n", path);
                result.failed = true;
                continue;
            }
            auto const* const existing = files_->find(destination);
            const auto target =
                existing != nullptr && existing->isDirectory ? joinPath(destination, fileName(source)) : destination;
            if ((target + "/").starts_with(source + "/"))
            {
                result.output += fmt::format("{}: '{}' and '{}' overlap\n", name, path, options.paths.back());
                result.failed = true;
                continue;
            }
            auto copied = *node;
            if (isMove)
                files_->remove(source);
            files_->place(target, std::move(copied), clock_());
            changedFiles_ = true;
        }
        return result;
    }

    Shell::Result Shell::copy(Arguments const& arguments, std::string const&)
    {
        return copyOrMove(arguments, false);
    }

    Shell::Result Shell::move(Arguments const& arguments, std::string const&)
    {
        return copyOrMove(arguments, true);
    }

    Shell::Result Shell::touch(Arguments const& arguments, std::string const&)
    {
        for (auto const& path : Options{arguments}.paths)
        {
            if (auto* const node = files_->find(resolved(path)); node != nullptr)
                node->modified = clock_();
            else
                files_->write(resolved(path), {}, clock_());
            changedFiles_ = true;
        }
        return {};
    }

    Shell::Result Shell::find(Arguments const& arguments, std::string const&)
    {
        const auto path =
            arguments.empty() || arguments.front().starts_with('-') ? std::string{"."} : arguments.front();
        const auto valueOf = [&arguments](std::string_view option) -> std::string
        {
            const auto position = std::ranges::find(arguments, option);
            return position == arguments.end() || std::next(position) == arguments.end() ? "" : *std::next(position);
        };
        const auto pattern = valueOf("-name");
        const auto type = valueOf("-type");
        auto const* const start = files_->find(resolved(path));
        if (start == nullptr)
            return {.output = fmt::format("find: '{}': No such file or directory\n", path), .failed = true};
        std::string output{};
        std::function<void(FileNode const&, std::string const&)> visit =
            [&](FileNode const& node, std::string const& shown)
        {
            const auto hasType = type.empty() || (type == "d") == node.isDirectory;
            if (hasType && (pattern.empty() || matchesPattern(pattern, node.name)))
                output += shown + "\n";
            for (auto const& child : node.children)
                visit(child, shown + "/" + child.name);
        };
        visit(*start, path);
        return {.output = std::move(output)};
    }

    Shell::Result Shell::date(Arguments const&, std::string const&)
    {
        return {.output = timeText(clock_(), "{:%a %b %e %H:%M:%S UTC %Y}") + "\n"};
    }

    Shell::Result Shell::uptime(Arguments const&, std::string const&)
    {
        return {
            .output = fmt::format(
                " {} up 41 days,  6:12,  1 user,  load average: 0.08, 0.05, 0.01\n", timeText(clock_(), "{:%H:%M:%S}")
            ),
        };
    }

    Shell::Result Shell::whoAmI(Arguments const&, std::string const&)
    {
        return {.output = account_.user + "\n"};
    }

    Shell::Result Shell::hostName(Arguments const&, std::string const&)
    {
        return {.output = account_.host + "\n"};
    }

    Shell::Result Shell::systemName(Arguments const& arguments, std::string const&)
    {
        if (Options{arguments}.has('a'))
            return {.output = fmt::format("Linux {} 6.12.0-amd64 #1 SMP x86_64 GNU/Linux\n", account_.host)};
        return {.output = Options{arguments}.has('r') ? "6.12.0-amd64\n" : "Linux\n"};
    }

    Shell::Result Shell::showHistory(Arguments const&, std::string const&)
    {
        std::string output{};
        std::size_t number = 1u;
        for (auto const& line : editor_.history())
            output += fmt::format("{:>5}  {}\n", number++, line);
        return {.output = std::move(output)};
    }

    Shell::Result Shell::clearScreen(Arguments const&, std::string const&)
    {
        return {.output = "\x1b[H\x1b[2J\x1b[3J"};
    }

    Shell::Result Shell::help(Arguments const&, std::string const&)
    {
        std::string names{};
        for (auto const& [name, command] : commands())
            names += (names.empty() ? "" : ", ") + name;
        return {
            .output = "This shell is part of the simulated server of the page. It knows these commands:\n" + names +
                "\nPipes, &&, ;, > and >> work too.\n",
        };
    }

    Shell::Result Shell::exit(Arguments const&, std::string const&)
    {
        hasEnded_ = true;
        return {.output = "logout\n"};
    }

    Shell::Result Shell::succeed(Arguments const&, std::string const&)
    {
        return {};
    }
}
