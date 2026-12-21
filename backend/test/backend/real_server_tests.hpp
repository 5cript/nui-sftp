#pragma once

#include <ssh/sftp_session.hpp>
#include <paths/local_path.hpp>
#include <paths/remote_path.hpp>
#include <utility/node/node.hpp>

#include <nui/utility/scope_exit.hpp>
#include <gtest/gtest.h>

#include <string>
#include <memory>

using namespace std::chrono_literals;
using namespace std::string_literals;

extern std::filesystem::path programDirectory;
extern std::filesystem::path temporaryRoot;

/**
 * @brief A remote path from a test literal, which is known to be valid.
 */
inline Paths::RemotePath remote(std::string_view path)
{
    return Paths::RemotePath::make(path).value();
}

/**
 * @brief A local path below the test directory, which is known to be valid.
 */
inline Paths::LocalPath toLocal(std::filesystem::path const& path)
{
    return Paths::LocalPath::make(path).value();
}

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc23-extensions"
#if __has_warning("-Wc++26-extensions")
#    pragma clang diagnostic ignored "-Wc++26-extensions"
#endif

static const char sftpServer[] = {
#embed "../../../ssh/test/ssh/test_ssh2_servers/dist/sftp.mjs"
    ,
    '\0',
};

static const char privateKey[] = {
#embed "../../../ssh/test/ssh/test_ssh2_servers/key.private"
    ,
    '\0',
};

static const char publicKey[] = {
#embed "../../../ssh/test/ssh/test_ssh2_servers/key.public"
    ,
    '\0',
};

#pragma clang diagnostic pop

class RealServerTests : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        std::ofstream privateKeyFile{isolateDirectory_.path() / "key.private", std::ios_base::binary};
        privateKeyFile.write(privateKey, std::strlen(privateKey));
    }

    static constexpr std::chrono::seconds connectTimeout{5};

    std::pair<std::shared_ptr<SecureShell::Test::NodeProcessResult>, std::thread>
    createServer(std::string const& source)
    {
        std::shared_ptr<SecureShell::Test::NodeProcessResult> result{};
        std::promise<void> processResultAvailable{};
        std::thread processThread{[this, &result, &processResultAvailable, source]() mutable
            {
                result = SecureShell::Test::nodeProcess(pool_.get_executor(), isolateDirectory_, source);
                auto resultShareCopy = result;
                processResultAvailable.set_value();
                if (resultShareCopy->mainModule)
                    resultShareCopy->code = resultShareCopy->wait();
                else
                {
                    // ???
                    throw std::runtime_error("No main module, why");
                }
            }};
        processResultAvailable.get_future().wait();
        if (result->port == 0)
        {
            if (processThread.joinable())
                processThread.join();
            return {nullptr, {}};
        }
        return {result, std::move(processThread)};
    }

    auto getSessionOptions(unsigned short port, std::string const& user = "test", std::string const& host = "127.0.0.1")
    {
        return Persistence::SshSessionOptions{
            .host = host,
            .port = port,
            .users = {Persistence::SshUser{.name = user}},
            .sshOptions = Persistence::SshOptions{
                .knownHostsFile = isolateDirectory_.path() / "known_hosts",
                .strictHostKeyCheck = false,
                .connectTimeoutSeconds = connectTimeout.count(),
            },
        };
    }

    auto makePasswordTestSession(unsigned short port)
    {
        return SecureShell::makeSession(
            getSessionOptions(port),
            +[](char const*, char* buf, std::size_t length, int, int, void*)
            {
                static constexpr std::string_view pw = "test";
                std::strncpy(buf, pw.data(), std::min(pw.size(), length - 1));
                return 0;
            },
            nullptr,
            nullptr,
            nullptr,
            // The mock server, its port is new with every test.
            [](SecureShell::HostKeyQuestion const&)
            {
                return SecureShell::HostKeyAnswer::Once;
            },
            []() {},
            SecureShell::ProxyAccess{
                .environment = [](std::string const&)
                {
                    return std::optional<std::string>{};
                }
            }
        );
    }

    std::pair<std::unique_ptr<SecureShell::Session>, std::shared_ptr<SecureShell::SftpSession>>
    createSftpSession(unsigned short port)
    {
        auto session = makePasswordTestSession(port);
        if (!session.has_value())
            throw std::runtime_error("Failed to create session");

        (*session)->start();
        auto sftpFuture = (*session)->createSftpSession();
        if (sftpFuture.wait_for(10s) != std::future_status::ready)
            throw std::runtime_error("Failed to create sftp session");

        return std::make_pair(std::move(session).value(), sftpFuture.get().value().lock());
    }

  protected:
    /** @brief The test's own directory for its server, removed with the test. temporaryRoot outlives every test. */
    Utility::TemporaryDirectory isolateDirectory_{temporaryRoot};
    boost::asio::thread_pool pool_{1};
    nlohmann::json defaultPackageJson_ = nlohmann::json({
        {"name", "test"},
        {"version", "1.0.0"},
        {"description", "test"},
        {"main", "main.mjs"},
        {
            "dependencies",
            {
                {"ssh2", "1.16.0"},
                {"blessed", "0.1.81"},
                {"nanoid", "5.1.0"},
                {"@xterm/headless", "5.6.0-beta.98"},
                {"minimist", "1.2.8"},
            },
        },
    });
};

#define CREATE_SERVER_AND_JOINER(name) \
    auto [serverStartResult, processThread] = createServer(name); \
    ASSERT_TRUE(serverStartResult); \
    auto joiner = Nui::ScopeExit{[&]() noexcept \
        { \
            serverStartResult->command("exit"); \
            if (processThread.joinable()) \
                processThread.join(); \
        }};