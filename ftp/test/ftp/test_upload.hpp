#pragma once

#include "test_download.hpp"

#include <ftp/client/transfer.hpp>

#include <boost/asio/experimental/promise.hpp>
#include <boost/asio/experimental/use_promise.hpp>
#include <gtest/gtest.h>

#include <algorithm>
#include <future>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace FileTransferProtocol::Test
{
    namespace
    {
        using UploadOutcome = std::expected<UploadResult, RemoteIo::RemoteError>;

        asio::awaitable<UploadOutcome> uploadAll(
            TransferSession session,
            UploadRequest request,
            std::string content,
            TransferOptions options,
            std::size_t chunkSize
        )
        {
            auto started = co_await Upload::start(std::move(session), std::move(request), options);
            if (!started)
                co_return std::unexpected(std::move(started).error());
            auto const upload = std::move(started).value();
            for (std::size_t offset = 0u; offset < content.size(); offset += chunkSize)
            {
                const auto size = std::min(chunkSize, content.size() - offset);
                if (auto written = co_await upload->write(asio::buffer(content.data() + offset, size)); !written)
                    co_return std::unexpected(std::move(written).error());
            }
            co_return co_await upload->finish();
        }

        /**
         * @brief Writes @p content again and again until a write fails, at most @p rounds times. How much the sockets
         *        take before a write waits differs per system.
         */
        asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
        writeUntilItFails(std::shared_ptr<Upload> upload, std::string const& content, std::size_t rounds)
        {
            std::expected<void, RemoteIo::RemoteError> written{};
            for (std::size_t round = 0u; round < rounds && written; ++round)
                written = co_await upload->write(asio::buffer(content));
            co_return written;
        }

        /**
         * @brief EPSV with @p plan behind it, then @p verb @p path answered by @p preliminary.
         */
        Script& storeWith(Script& script, DataPlan plan, std::string_view preliminary, std::string verb = "STOR")
        {
            return script.expect("EPSV").passive(std::move(plan)).expect(std::move(verb), "file").reply(preliminary);
        }

        std::optional<std::string> uploadedContent(std::vector<TranscriptEntry> const& transcript)
        {
            return detailOf(transcript, TranscriptEntry::Kind::DataUploaded);
        }
    }

    class UploadTests : public DownloadTlsTests
    {
      protected:
        UploadOutcome upload(
            std::shared_ptr<ControlConnection> const& connection,
            UploadRequest request,
            std::string content,
            std::optional<TlsConnectionSettings> tls = std::nullopt,
            TransferOptions options = quickTransferOptions(),
            std::size_t chunkSize = 64u * 1024u
        )
        {
            TransferSession session{
                .control = connection,
                .passiveChoice = std::make_shared<PassiveChoice>(),
                .tls = std::move(tls),
            };
            return run(
                connection,
                [session = std::move(session),
                    request = std::move(request),
                    content = std::move(content),
                    options,
                    chunkSize]() -> asio::awaitable<UploadOutcome>
                {
                    co_return co_await uploadAll(session, request, content, options, chunkSize);
                }
            );
        }

        /**
         * @brief What the server took, once the client is gone.
         */
        std::optional<std::string> uploadedAfterDisconnect(std::shared_ptr<ControlConnection> const& connection)
        {
            connection->close();
            EXPECT_TRUE(server_->waitUntilDisconnected());
            return uploadedContent(server_->transcript());
        }

        void expectUploadError(UploadOutcome const& result, RemoteIo::RemoteErrorKind kind)
        {
            ASSERT_FALSE(result) << "uploaded " << result->bytes << " bytes";
            EXPECT_EQ(result.error().kind, kind) << result.error().toString();
        }

        /**
         * @brief An upload of @p content to "file" that has to have @p expected bytes.
         */
        UploadOutcome uploadExpecting(
            std::shared_ptr<ControlConnection> const& connection,
            std::string content,
            std::uint64_t expected
        )
        {
            const TransferSession session{.control = connection, .passiveChoice = std::make_shared<PassiveChoice>()};
            return run(
                connection,
                [session, content = std::move(content), expected]() -> asio::awaitable<UploadOutcome>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    upload->expectBytes(expected);
                    if (!content.empty())
                    {
                        if (auto written = co_await upload->write(asio::buffer(content)); !written)
                            co_return std::unexpected(std::move(written).error());
                    }
                    co_return co_await upload->finish();
                }
            );
        }

        /**
         * @brief A TLS upload of "file" that is aborted before its first byte and finished then.
         */
        UploadOutcome abortBeforeTheFirstByte(
            std::shared_ptr<ControlConnection> const& connection,
            TlsConnectionSettings const& tls,
            TransferOptions options = quickTransferOptions()
        )
        {
            const TransferSession session{
                .control = connection,
                .passiveChoice = std::make_shared<PassiveChoice>(),
                .tls = tls,
            };
            return run(
                connection,
                [session, options]() -> asio::awaitable<UploadOutcome>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, options);
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    upload->abort();
                    co_return co_await upload->finish();
                }
            );
        }
    };

    TEST_F(UploadTests, StoresTheFile)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1u << 20u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const std::string content(300u * 1024u, 's');
        const auto result = upload(connection, {.path = "file"}, content);
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->bytes, content.size());
        EXPECT_EQ(result->finalReply.code, 226);
        EXPECT_EQ(uploadedAfterDisconnect(connection), content);
    }

    TEST_F(UploadTests, OffsetSendsRestJustBeforeStore)
    {
        Script script{};
        script.reply("220 Ready")
            .expect("EPSV")
            .passive(DataPlan{}.expectUpload(1024u))
            .expect("REST", "5")
            .reply("350 Restart position accepted (5).")
            .expect("STOR", "file")
            .reply("150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "file", .offset = 5u}, "the rest");
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(uploadedAfterDisconnect(connection), std::optional<std::string>{"the rest"});
    }

    TEST_F(UploadTests, AppendSendsAppeWithoutRest)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.", "APPE")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "file", .mode = UploadMode::Append, .offset = 5u}, "more");
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(uploadedAfterDisconnect(connection), std::optional<std::string>{"more"});
    }

    TEST_F(UploadTests, AppendRefusedForItsTypeOrStructureFailsAndKeepsTheLogin)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}, "555 Requested action not taken: type or stru mismatch.", "APPE")
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "file", .mode = UploadMode::Append, .offset = 5u}, "more");
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().kind, RemoteIo::RemoteErrorKind::Failure) << result.error().toString();
        EXPECT_EQ(result.error().protocolCode, 555);
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, RefusedStoreLeavesTheControlConnectionUsable)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}, "553 Could not create file.").expect("NOOP").reply("200 Fine").expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        expectUploadError(upload(connection, {.path = "file"}, "x"), RemoteIo::RemoteErrorKind::PermissionDenied);
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, MissingFinalReplyFailsTheUploadAsTimedOut)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.").beginData().awaitData().stall();
        const auto connection = plainConnection(std::move(script));
        auto options = quickTransferOptions();
        options.finalReplyTimeout = 300ms;
        // The server may have taken the file or not, no success says more than is known.
        expectUploadError(
            upload(connection, {.path = "file"}, "content", std::nullopt, options), RemoteIo::RemoteErrorKind::TimedOut
        );
        EXPECT_EQ(stateOf(connection), ControlState::Dead);
    }

    TEST_F(UploadTests, ControlEndedByTheServerAfterTheDataLeavesItToTheSize)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .closeControl();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "file"}, "content");
        ASSERT_NO_FATAL_FAILURE(expectUploadError(result, RemoteIo::RemoteErrorKind::TimedOut));
        EXPECT_TRUE(result.error().message.contains("closed the control connection")) << result.error().toString();
    }

    TEST_F(UploadTests, NegativeFinalReplyFails)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("552 Exceeded storage allocation.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "file"}, "content");
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().protocolCode, 552);
    }

    TEST_F(UploadTests, RefusalWhileWritingIsTheServersReason)
    {
        // The server took nothing and refused, the writes behind its close fail.
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}, "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("552 Exceeded storage allocation.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "file"}, std::string(8u << 20u, 'x'));
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().protocolCode, 552) << result.error().toString();
    }

    TEST_F(UploadTests, RefusalBehindTheBrokenDataIsTheServersReason)
    {
        // The delay lets the broken data connection reach the client before the refusal does.
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.reset(), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .delay(200ms)
            .reply("552 Exceeded storage allocation.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        auto options = quickTransferOptions();
        options.refusalWait = 5s;
        const auto result = upload(connection, {.path = "file"}, std::string(8u << 20u, 'x'), std::nullopt, options);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().protocolCode, 552) << result.error().toString();
    }

    TEST_F(UploadTests, ConfirmedUploadWhoseDataEndFailedIsComplete)
    {
        // The server took everything and says so, then resets the data connection instead of closing it.
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u).reset(), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "file"}, "content");
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->bytes, 7u);
        EXPECT_EQ(result->finalReply.code, 226);
        EXPECT_EQ(uploadedAfterDisconnect(connection), std::optional<std::string>{"content"});
    }

    TEST_F(UploadTests, CancelledWriteAbortsTheUpload)
    {
        // No plan begins and nothing reads the data, so the writes wait for the cancel once the sockets are full.
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}, "150 Ok to send data.")
            .abortSequence(AbortReplies::ProftpdPlainLike)
            .expect("PWD")
            .reply(currentDirectory)
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const TransferSession session{.control = connection, .passiveChoice = std::make_shared<PassiveChoice>()};
        const auto written =
            run(connection,
                [connection, session]() -> asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    const std::string content(32u << 20u, 'c');
                    const auto [exception, result] = co_await asio::co_spawn(
                        connection->strand(),
                        writeUntilItFails(*started, content, 16u),
                        asio::cancel_after(300ms, asio::as_tuple(asio::use_awaitable))
                    );
                    if (exception)
                        std::rethrow_exception(exception);
                    co_return result;
                });
        ASSERT_FALSE(written);
        EXPECT_EQ(written.error().kind, RemoteIo::RemoteErrorKind::Cancelled) << written.error().toString();
        EXPECT_EQ(commandsAfterDisconnect(connection), (std::vector<std::string>{"EPSV", "STOR file", "ABOR", "PWD"}));
    }

    TEST_F(UploadTests, DroppedUploadResetsItsData)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("426 Connection closed; transfer aborted.")
            .checkpoint("refused")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const TransferSession session{.control = connection, .passiveChoice = std::make_shared<PassiveChoice>()};
        const auto written =
            run(connection,
                [session]() -> asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    co_return co_await (*started)->write(asio::buffer(std::string_view{"partial"}));
                });
        ASSERT_TRUE(written) << written.error().toString();
        ASSERT_TRUE(server_->waitForCheckpoint("refused"));
        connection->close();
        EXPECT_TRUE(server_->waitUntilDisconnected());
        EXPECT_EQ(
            detailOf(server_->transcript(), TranscriptEntry::Kind::DataEnded), std::optional<std::string>{"reset"}
        );
    }

    TEST_F(UploadTests, AbortedUploadIsNotCompleteEvenWithA226)
    {
        // vsftpd takes a cut upload for a complete one and keeps the partial file.
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .abortSequence(AbortReplies::FinalOnly)
            .expect("PWD")
            .reply(currentDirectory)
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const TransferSession session{.control = connection, .passiveChoice = std::make_shared<PassiveChoice>()};
        const auto finished =
            run(connection,
                [session]() -> asio::awaitable<UploadOutcome>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    if (auto written = co_await upload->write(asio::buffer(std::string_view{"partial"})); !written)
                        co_return std::unexpected(std::move(written).error());
                    upload->abort();
                    co_return co_await upload->finish();
                });
        ASSERT_FALSE(finished);
        EXPECT_EQ(finished.error().kind, RemoteIo::RemoteErrorKind::Cancelled) << finished.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, AnUploadShortOfItsExpectedBytesIsAbortedAsTruncated)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .abortSequence(AbortReplies::FinalOnly)
            .expect("PWD")
            .reply(currentDirectory)
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto finished = uploadExpecting(connection, "partial", 8u);
        ASSERT_FALSE(finished) << "a cut upload completed";
        EXPECT_EQ(finished.error().kind, RemoteIo::RemoteErrorKind::Truncated) << finished.error().toString();
        EXPECT_TRUE(finished.error().message.contains("7 of 8 bytes")) << finished.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, AnUploadOfItsExpectedBytesCompletes)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto finished = uploadExpecting(connection, "content", 7u);
        ASSERT_TRUE(finished) << finished.error().toString();
        EXPECT_EQ(finished->bytes, 7u);
        EXPECT_EQ(uploadedAfterDisconnect(connection).value_or(""), "content");
    }

    TEST_F(UploadTests, AnUploadOfNoBytesThatExpectsNoneCompletes)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto finished = uploadExpecting(connection, "", 0u);
        ASSERT_TRUE(finished) << finished.error().toString();
        EXPECT_EQ(finished->bytes, 0u);
        EXPECT_EQ(uploadedAfterDisconnect(connection).value_or(""), "");
    }

    TEST_F(UploadTests, AbortDuringTheWaitForTheFinalReplyIsNotComplete)
    {
        // The server has the whole file and says so behind the abort.
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .checkpoint("data ended")
            .awaitRelease("aborted")
            .abortSequence(AbortReplies::FinalOnly)
            .expect("PWD")
            .reply(currentDirectory)
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const TransferSession session{.control = connection, .passiveChoice = std::make_shared<PassiveChoice>()};
        const auto started =
            run(connection,
                [session]() -> asio::awaitable<std::expected<std::shared_ptr<Upload>, RemoteIo::RemoteError>>
                {
                    auto upload = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!upload)
                        co_return upload;
                    if (auto written = co_await (*upload)->write(asio::buffer(std::string_view{"content"})); !written)
                        co_return std::unexpected(std::move(written).error());
                    co_return upload;
                });
        ASSERT_TRUE(started) << started.error().toString();
        auto const upload = *started;
        auto finishing = asio::co_spawn(connection->strand(), upload->finish(), asio::use_future);
        // The server ended its side of the data, the 226 stays out until the abort ran.
        ASSERT_TRUE(server_->waitForCheckpoint("data ended"));
        run(connection,
            [upload]() -> asio::awaitable<void>
            {
                upload->abort();
                co_return;
            });
        server_->release("aborted");
        ASSERT_EQ(finishing.wait_for(20s), std::future_status::ready);
        expectUploadError(finishing.get(), RemoteIo::RemoteErrorKind::Cancelled);
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, PathThatCannotBeSentSendsNoRest)
    {
        Script script{};
        script.reply("220 Ready").expect("NOOP").reply("200 Fine").expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        const auto result = upload(connection, {.path = "a\nb", .offset = 5u}, "x");
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().wrapperError, RemoteIo::WrapperErrors::InvalidPath) << result.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, ResetDataAbortsTheTransfer)
    {
        Script script{};
        script.reply("220 Ready");
        storeWith(script, DataPlan{}.reset(), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .abortSequence(AbortReplies::ProftpdPlainLike)
            .expect("PWD")
            .reply(currentDirectory)
            .expectDisconnect();
        const auto connection = plainConnection(std::move(script));
        expectUploadError(
            upload(connection, {.path = "file"}, std::string(1u << 20u, 'x')), RemoteIo::RemoteErrorKind::ConnectionLost
        );
    }

    TEST_F(UploadTests, TlsUploadResumesTheControlSession)
    {
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls({.requireResumption = true}).expectUpload(1u << 20u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const std::string content(200u * 1024u, 't');
        const auto result = upload(connection, {.path = "file"}, content, tls);
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_TRUE(result->resumedSession);
        EXPECT_EQ(uploadedAfterDisconnect(connection), content);
    }

    TEST_F(UploadTests, TlsUploadAbortedBeforeItsFirstByteEndsCleanlyWithoutAbort)
    {
        // The server may still be in the data handshake, which a reset would fail.
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(0u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        expectUploadError(abortBeforeTheFirstByte(connection, tls), RemoteIo::RemoteErrorKind::Cancelled);
        expectReply(execute(connection, command(Verb::Noop)), 200);
        EXPECT_EQ(dataEndAfterDisconnect(connection), std::optional<std::string>{"end of stream"});
    }

    TEST_F(UploadTests, TlsUploadCancelledBehindItsHandshakeEndsCleanly)
    {
        // The 150 stays out, so the start waits with its data handshake done until the cancel.
        auto script = securedPrefix();
        script.expect("EPSV")
            .passive(DataPlan{}.tls().expectUpload(0u))
            .expect("STOR", "file")
            .beginData()
            .awaitData()
            .reply("150 Ok to send data.")
            .reply("226 Transfer complete.")
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const TransferSession session{
            .control = connection,
            .passiveChoice = std::make_shared<PassiveChoice>(),
            .tls = tls,
        };
        const auto started =
            run(connection,
                [connection, session]() -> asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
                {
                    auto [exception, result] = co_await asio::co_spawn(
                        connection->strand(),
                        Upload::start(session, {.path = "file"}, quickTransferOptions()),
                        asio::cancel_after(300ms, asio::as_tuple(asio::use_awaitable))
                    );
                    if (exception)
                        std::rethrow_exception(exception);
                    co_return result.transform([](std::shared_ptr<Upload> const&) {});
                });
        ASSERT_FALSE(started);
        EXPECT_EQ(started.error().kind, RemoteIo::RemoteErrorKind::Cancelled) << started.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
        EXPECT_EQ(dataEndAfterDisconnect(connection), std::optional<std::string>{"end of stream"});
    }

    TEST_F(UploadTests, TlsUploadAbortedBeforeItsFirstByteLimitsTheFinalReply)
    {
        // Nothing aborts the transfer behind the clean end, which would end the wait for a reply that never comes.
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(0u), "150 Ok to send data.").beginData().awaitData().stall();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        auto options = quickTransferOptions();
        options.finalReplyTimeout = 300ms;
        expectUploadError(abortBeforeTheFirstByte(connection, tls, options), RemoteIo::RemoteErrorKind::Cancelled);
        const auto reply = execute(connection, command(Verb::Noop));
        ASSERT_FALSE(reply);
        EXPECT_EQ(reply.error().kind, RemoteIo::RemoteErrorKind::TimedOut) << reply.error().toString();
        EXPECT_EQ(stateOf(connection), ControlState::Dead);
    }

    TEST_F(UploadTests, TlsUploadAbortedWhileItsDataEndsIsResetAndNotComplete)
    {
        // The server took the empty upload by then, its 226 does not complete the aborted one.
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(0u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const TransferSession session{
            .control = connection,
            .passiveChoice = std::make_shared<PassiveChoice>(),
            .tls = tls,
        };
        const auto finished =
            run(connection,
                [connection, session]() -> asio::awaitable<UploadOutcome>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    // On its strand finish() runs up to sending its close_notify, the abort comes into it.
                    auto finishing =
                        asio::co_spawn(connection->strand(), upload->finish(), asio::experimental::use_promise);
                    upload->abort();
                    auto [exception, result] = co_await finishing(asio::as_tuple(asio::use_awaitable));
                    if (exception)
                        std::rethrow_exception(exception);
                    co_return result;
                });
        expectUploadError(finished, RemoteIo::RemoteErrorKind::Cancelled);
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, TlsUploadAbortedBehindItsDataIsEndedByTheResetAlone)
    {
        // The server reads on when the reset comes. An ABOR beside it can crash proftpd, which ends the login.
        const std::string content(4096u, 'c');
        auto const arrived = std::make_shared<std::promise<void>>();
        auto arrival = arrived->get_future();
        auto script = securedPrefix();
        storeWith(
            script,
            DataPlan{}.tls().expectUpload(
                1u << 20u,
                [arrived, missing = content.size()](std::string_view bytes) mutable
                {
                    missing -= bytes.size();
                    if (missing == 0u)
                        arrived->set_value();
                }
            ),
            "150 Ok to send data."
        )
            .beginData()
            .awaitData()
            .reply("426 Transfer aborted. Data connection closed")
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const TransferSession session{
            .control = connection,
            .passiveChoice = std::make_shared<PassiveChoice>(),
            .tls = tls,
        };
        auto const upload =
            run(connection,
                [session, content]() -> asio::awaitable<std::shared_ptr<Upload>>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started || !co_await (*started)->write(asio::buffer(content)))
                        co_return nullptr;
                    co_return std::move(started).value();
                });
        ASSERT_TRUE(upload);
        ASSERT_EQ(arrival.wait_for(20s), std::future_status::ready);
        const auto finished =
            run(connection,
                [upload]() -> asio::awaitable<UploadOutcome>
                {
                    upload->abort();
                    co_return co_await upload->finish();
                });
        expectUploadError(finished, RemoteIo::RemoteErrorKind::Cancelled);
        expectReply(execute(connection, command(Verb::Noop)), 200);
        EXPECT_EQ(dataEndAfterDisconnect(connection), std::optional<std::string>{"reset"});
    }

    TEST_F(UploadTests, TlsUploadTheServerDoesNotEndByItselfIsAbortedLater)
    {
        // The server does not look at its data connection, so it misses the reset.
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().hold(), "150 Ok to send data.")
            .beginData()
            .abortSequence(AbortReplies::ProftpdTlsLike)
            .stopData()
            .expect("PWD")
            .reply(currentDirectory)
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls, quickAbortOptions());
        const TransferSession session{
            .control = connection,
            .passiveChoice = std::make_shared<PassiveChoice>(),
            .tls = tls,
        };
        const auto finished =
            run(connection,
                [session]() -> asio::awaitable<UploadOutcome>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    const std::string content(4096u, 'c');
                    if (auto written = co_await upload->write(asio::buffer(content)); !written)
                        co_return std::unexpected(std::move(written).error());
                    upload->abort();
                    co_return co_await upload->finish();
                });
        expectUploadError(finished, RemoteIo::RemoteErrorKind::Cancelled);
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, TlsUploadCancelledWithItsFirstPieceIsReset)
    {
        // A clean end behind bytes that went out would make the server take the cut file for a complete one.
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(1u << 20u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("426 Transfer aborted. Data connection closed")
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const TransferSession session{
            .control = connection,
            .passiveChoice = std::make_shared<PassiveChoice>(),
            .tls = tls,
        };
        const auto written =
            run(connection,
                [connection, session]() -> asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
                {
                    auto started = co_await Upload::start(session, {.path = "file"}, quickTransferOptions());
                    if (!started)
                        co_return std::unexpected(std::move(started).error());
                    auto const upload = std::move(started).value();
                    const std::string content(4096u, 'c');
                    // On its strand the write runs up to its wait for the first piece, the cancel comes before it
                    // learns how that piece went.
                    auto writing = asio::co_spawn(
                        connection->strand(), upload->write(asio::buffer(content)), asio::experimental::use_promise
                    );
                    writing.cancel();
                    auto [exception, result] = co_await writing(asio::as_tuple(asio::use_awaitable));
                    if (exception)
                        std::rethrow_exception(exception);
                    co_return result;
                });
        ASSERT_FALSE(written);
        EXPECT_EQ(written.error().kind, RemoteIo::RemoteErrorKind::Cancelled) << written.error().toString();
        expectReply(execute(connection, command(Verb::Noop)), 200);
        EXPECT_EQ(dataEndAfterDisconnect(connection), std::optional<std::string>{"reset"});
    }

    TEST_F(UploadTests, TlsUploadRefusedForSessionReuseIsNoSecureConnection)
    {
        // The bytes went out before the refusal came, they prove no session reuse either.
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls({.refuseResumption = true}).expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("522 SSL connection failed: session reuse required")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        expectUploadError(
            upload(connection, {.path = "file"}, "content", tls), RemoteIo::RemoteErrorKind::NoSecureConnection
        );
        EXPECT_EQ(stateOf(connection), ControlState::Closed);
    }

    TEST_F(UploadTests, TlsUploadWhoseServerEndsWithoutCloseNotifyIsComplete)
    {
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls({.closeWithoutCloseNotify = true}).expectUpload(1024u), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const auto result = upload(connection, {.path = "file"}, "content", tls);
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(uploadedAfterDisconnect(connection), std::optional<std::string>{"content"});
    }

    TEST_F(UploadTests, ConfirmedTlsUploadWhoseEndTheServerResetIsComplete)
    {
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(1024u).awaitShutdown().reset(), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("226 Transfer complete.")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const auto result = upload(connection, {.path = "file"}, "content", tls);
        ASSERT_TRUE(result) << result.error().toString();
        EXPECT_EQ(result->bytes, 7u);
        EXPECT_EQ(uploadedAfterDisconnect(connection), std::optional<std::string>{"content"});
    }

    TEST_F(UploadTests, RefusedTlsUploadWhoseEndTheServerResetIsTheServersReason)
    {
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(1024u).awaitShutdown().reset(), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .reply("552 Exceeded storage allocation.")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const auto result = upload(connection, {.path = "file"}, "content", tls);
        ASSERT_FALSE(result);
        EXPECT_EQ(result.error().protocolCode, 552) << result.error().toString();
    }

    TEST_F(UploadTests, UnconfirmedTlsUploadWhoseEndTheServerResetIsNotComplete)
    {
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(1024u).awaitShutdown().reset(), "150 Ok to send data.")
            .beginData()
            .awaitData()
            .abortSequence(AbortReplies::ProftpdTlsLike)
            .expect("PWD")
            .reply(currentDirectory)
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls, quickAbortOptions());
        auto options = quickTransferOptions();
        options.refusalWait = 300ms;
        expectUploadError(
            upload(connection, {.path = "file"}, "content", tls, options), RemoteIo::RemoteErrorKind::ConnectionLost
        );
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }

    TEST_F(UploadTests, TlsUploadAbortedBehindItsShutdownIsNotComplete)
    {
        // The server took the whole file by then, its 226 does not complete the aborted upload.
        auto script = securedPrefix();
        storeWith(script, DataPlan{}.tls().expectUpload(1024u).awaitShutdown().hold(), "150 Ok to send data.")
            .beginData()
            .awaitRelease("aborted")
            .stopData()
            .reply("226 Transfer complete.")
            .expect("NOOP")
            .reply("200 Fine")
            .expectDisconnect();
        const auto tls = settings();
        const auto connection = securedWith(std::move(script), tls);
        const TransferSession session{
            .control = connection,
            .passiveChoice = std::make_shared<PassiveChoice>(),
            .tls = tls,
        };
        auto options = quickTransferOptions();
        options.data.inactivityTimeout = 20s;
        const auto started =
            run(connection,
                [session, options]() -> asio::awaitable<std::expected<std::shared_ptr<Upload>, RemoteIo::RemoteError>>
                {
                    auto upload = co_await Upload::start(session, {.path = "file"}, options);
                    if (!upload)
                        co_return upload;
                    if (auto written = co_await (*upload)->write(asio::buffer(std::string_view{"content"})); !written)
                        co_return std::unexpected(std::move(written).error());
                    co_return upload;
                });
        ASSERT_TRUE(started) << started.error().toString();
        auto const upload = *started;
        auto finishing = asio::co_spawn(connection->strand(), upload->finish(), asio::use_future);
        EXPECT_TRUE(server_->waitForTranscriptEntry(TranscriptEntry::Kind::DataShutDown));
        run(connection,
            [upload]() -> asio::awaitable<void>
            {
                upload->abort();
                co_return;
            });
        server_->release("aborted");
        ASSERT_EQ(finishing.wait_for(20s), std::future_status::ready);
        expectUploadError(finishing.get(), RemoteIo::RemoteErrorKind::Cancelled);
        expectReply(execute(connection, command(Verb::Noop)), 200);
    }
}
