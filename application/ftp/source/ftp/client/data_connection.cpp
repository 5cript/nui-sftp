#include <ftp/client/data_connection.hpp>
#include <ftp/client/without_throwing.hpp>
#include <ftp/protocol/reply_parsers.hpp>
#include <log/log.hpp>
#include <proxy/tunnel.hpp>
#include "client_support.hpp"

#include <boost/asio/cancel_after.hpp>
#include <boost/asio/co_spawn.hpp>
#include <boost/asio/error.hpp>
#include <boost/asio/ip/address.hpp>
#include <boost/asio/ip/address_v4.hpp>
#include <boost/asio/ssl/error.hpp>
#include <boost/asio/this_coro.hpp>
#include <boost/asio/use_awaitable.hpp>
#include <fmt/format.h>
#include <openssl/ssl.h>

#include <algorithm>
#include <chrono>
#include <optional>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>

namespace FileTransferProtocol
{
    namespace
    {
        namespace asio = boost::asio;
        using RemoteIo::RemoteErrorKind;
        using Detail::errorOf;
        using Detail::isCancelled;
        using Detail::proxyErrorOf;
        using Detail::throughProxy;
        using Detail::useTuple;

        RemoteIo::RemoteError cancelled()
        {
            return errorOf(RemoteErrorKind::Cancelled, "The data connection was closed");
        }

        /**
         * @brief Makes the TLS stream over @p socket from @p handle, with an input buffer of @p inputBufferSize where
         *        Asio takes one: it does since 1.38.2, Boost 1.90 brings 1.38.0.
         */
        template <typename StreamT>
        void emplaceTls(
            std::optional<StreamT>& tls,
            asio::ip::tcp::socket& socket,
            SSL* handle,
            [[maybe_unused]] std::size_t inputBufferSize
        )
        {
            if constexpr (std::is_constructible_v<StreamT, asio::ip::tcp::socket&, SSL*, std::size_t>)
                tls.emplace(socket, handle, inputBufferSize);
            else
                tls.emplace(socket, handle);
        }

        /**
         * @brief @p error, or an error for a TLS operation on @p handle that moved @p moved bytes without one because
         *        the stream failed before. OpenSSL 4 answers such an operation with SSL_ERROR_SSL and an empty error
         *        queue, which Asio completes as success; OpenSSL 3 answers a read behind a fatal alert with the end
         *        of the stream. A failed stream is in its handshake again, where no data ends.
         */
        boost::system::error_code failedStreamAsError(boost::system::error_code error, std::size_t moved, SSL* handle)
        {
            if (moved > 0u || SSL_in_init(handle) != 1)
                return error;
            if (error && error != asio::error::eof && error != asio::ssl::error::stream_truncated)
                return error;
            return asio::ssl::error::unspecified_system_error;
        }

        /**
         * @brief A failed EPSV that PASV may replace: the server refused or garbled it, or its port could not be
         *        connected, while the control connection is fine. A proxy that took no connection
         *        (@p reachedNoProxy) or refused the tunnel or its login is not EPSV's fault.
         */
        bool passiveMayFollow(ControlConnection const& control, RemoteIo::RemoteError const& error, bool reachedNoProxy)
        {
            return control.state() == ControlState::Open && !reachedNoProxy &&
                error.kind != RemoteErrorKind::Cancelled && error.kind != RemoteErrorKind::ProxyRefused &&
                error.kind != RemoteErrorKind::ProxyAuthenticationFailed;
        }

        /**
         * @brief The server is known to have an IPv6 address: the control peer's, through a proxy the target's when
         *        it is an address. A target given by name leaves it open.
         */
        bool serverIsIpv6(ControlConnection const& control)
        {
            auto const& tunnel = control.tunnel();
            if (!tunnel)
                return control.remoteEndpoint().address().is_v6();
            boost::system::error_code error{};
            const auto address = asio::ip::make_address(tunnel->target.host, error);
            return !error && address.is_v6();
        }

        /**
         * @brief Why the TCP connect of a data connection failed, naming the proxy it went to.
         */
        RemoteIo::RemoteError connectFailure(
            boost::system::error_code error,
            std::chrono::milliseconds timeout,
            std::optional<ProxyTunnel> const& tunnel
        )
        {
            auto failure = error == asio::error::operation_aborted
                ? errorOf(RemoteErrorKind::TimedOut, fmt::format("No data connection within {} ms", timeout.count()))
                : errorOf(
                      RemoteErrorKind::NoConnection,
                      fmt::format("Could not open the data connection: {}", error.message())
                  );
            failure.isOfTransferOnly = true;
            if (!tunnel)
                return failure;
            return throughProxy(std::move(failure), tunnel->route);
        }
    }

    bool PassiveChoice::extendedPassiveFailed() const
    {
        return extendedPassiveFailed_.load(std::memory_order_relaxed);
    }

    void PassiveChoice::rememberExtendedPassiveFailed()
    {
        extendedPassiveFailed_.store(true, std::memory_order_relaxed);
    }

    std::chrono::milliseconds uploadEndTimeout(DataConnectionOptions const& options, bool throughProxy)
    {
        if (!throughProxy)
            return options.inactivityTimeout;
        return std::max(options.inactivityTimeout, options.proxiedUploadEndTimeout);
    }

    DataConnection::DataConnection(Private, asio::strand<asio::any_io_executor> strand, DataConnectionOptions options)
        : options_{std::move(options)}
        , strand_{std::move(strand)}
        , socket_{strand_}
    {}

    DataConnection::~DataConnection() = default;

    asio::awaitable<std::expected<std::shared_ptr<DataConnection>, RemoteIo::RemoteError>> DataConnection::open(
        std::shared_ptr<ControlConnection> control,
        DataConnectionOptions options,
        std::shared_ptr<PassiveChoice> choice
    )
    {
        const bool ipv6 = serverIsIpv6(*control);
        const auto mode = options.extendedPassive;
        auto data = std::make_shared<DataConnection>(Private{}, control->strand(), options);

        const bool extendedFailedBefore = choice && choice->extendedPassiveFailed();
        bool extendedFailed = false;
        if (mode == ExtendedPassive::Always || (mode == ExtendedPassive::Automatic && (ipv6 || !extendedFailedBefore)))
        {
            auto extended = co_await data->openExtended(*control);
            if (extended)
                co_return data;
            if (mode == ExtendedPassive::Always || ipv6 ||
                !passiveMayFollow(*control, extended.error(), data->reachedNoProxy_))
                co_return std::unexpected(std::move(extended).error());
            extendedFailed = true;
            Log::debug("FTP: EPSV did not give a data connection, trying PASV");
        }
        if (ipv6)
            co_return std::unexpected(
                errorOf(RemoteErrorKind::Unsupported, "PASV cannot name an IPv6 address, EPSV is needed")
            );
        auto passive = co_await data->openPassive(*control);
        if (!passive)
            co_return std::unexpected(std::move(passive).error());
        // Only a PASV that worked where EPSV did not says that EPSV is at fault.
        if (extendedFailed && choice)
        {
            choice->rememberExtendedPassiveFailed();
            Log::debug("FTP: PASV gave the data connection EPSV did not, PASV from now on");
        }
        co_return data;
    }

    asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    DataConnection::openExtended(ControlConnection& control)
    {
        const auto reply = co_await control.execute(Command{.verb = Verb::ExtendedPassive});
        if (isCancelled(co_await asio::this_coro::cancellation_state))
            co_return std::unexpected(cancelled());
        if (!reply)
            co_return std::unexpected(reply.error());
        const auto port = parseExtendedPassiveReply(*reply);
        if (!port)
            co_return std::unexpected(port.error());
        co_return co_await connectTo(control, std::nullopt, *port);
    }

    asio::awaitable<std::expected<void, RemoteIo::RemoteError>>
    DataConnection::openPassive(ControlConnection& control)
    {
        const auto reply = co_await control.execute(Command{.verb = Verb::Passive});
        if (isCancelled(co_await asio::this_coro::cancellation_state))
            co_return std::unexpected(cancelled());
        if (!reply)
            co_return std::unexpected(reply.error());
        const auto announced = parsePassiveReply(*reply);
        if (!announced)
            co_return std::unexpected(announced.error());
        // RFC 2577 4: the announced address could be another host, the control peer is the one the user chose.
        auto trusted = options_.trustPassiveAddress
            ? std::optional<asio::ip::address>{asio::ip::address_v4{announced->address}}
            : std::nullopt;
        co_return co_await connectTo(control, std::move(trusted), announced->port);
    }

    asio::awaitable<std::expected<void, RemoteIo::RemoteError>> DataConnection::connectTo(
        ControlConnection const& control,
        std::optional<asio::ip::address> trustedAddress,
        std::uint16_t port
    )
    {
        const auto tunnel = control.tunnel();
        throughProxy_ = tunnel.has_value();
        const auto deadline = Proxy::Clock::now() + options_.connectTimeout;
        // Through a proxy the socket goes where the control connection's did, the tunnel leads to the server.
        const auto endpoint = tunnel
            ? control.remoteEndpoint()
            : asio::ip::tcp::endpoint{trustedAddress.value_or(control.remoteEndpoint().address()), port};
        boost::system::error_code ignored{};
        socket_.close(ignored);
        const auto [error] =
            co_await socket_.async_connect(endpoint, asio::cancel_after(options_.connectTimeout, useTuple));
        if (isCancelled(co_await asio::this_coro::cancellation_state) || closed_)
            co_return std::unexpected(cancelled());
        if (error)
        {
            reachedNoProxy_ = tunnel.has_value();
            co_return std::unexpected(connectFailure(error, options_.connectTimeout, tunnel));
        }
        if (tunnel)
        {
            const Proxy::Target target{
                .host = trustedAddress ? trustedAddress->to_string() : tunnel->target.host, .port = port
            };
            const auto handshaken = co_await Proxy::handshake(socket_, tunnel->route, target, deadline);
            if (isCancelled(co_await asio::this_coro::cancellation_state) || closed_)
                co_return std::unexpected(cancelled());
            if (!handshaken)
            {
                socket_.close(ignored);
                co_return std::unexpected(proxyErrorOf(handshaken.error(), tunnel->route));
            }
        }
        remote_ = endpoint;
        boost::system::error_code localError{};
        local_ = socket_.local_endpoint(localError);
        boost::system::error_code noDelay{};
        socket_.set_option(asio::ip::tcp::no_delay{true}, noDelay);
        co_return std::expected<void, RemoteIo::RemoteError>{};
    }

    asio::awaitable<std::expected<void, RemoteIo::RemoteError>> DataConnection::secure(
        TlsConnectionSettings settings,
        std::optional<SslSessionHandle> session,
        Sha256Digest controlCertificate
    )
    {
        auto handle = makeTlsHandle(settings);
        if (!handle)
            co_return std::unexpected(asNoSecureConnection(std::move(handle).error()));
        if (session && SSL_set_session(handle->get(), session->get()) != 1)
            co_return std::unexpected(
                errorOf(RemoteErrorKind::NoSecureConnection, "The data connection cannot take the control session")
            );
        // The stream takes the handle over.
        emplaceTls(tls_, socket_, handle->release(), options_.tlsInputBufferSize);
        const auto [error] = co_await tls_->async_handshake(
            asio::ssl::stream_base::client, asio::cancel_after(options_.connectTimeout, useTuple)
        );
        if (isCancelled(co_await asio::this_coro::cancellation_state) || closed_)
            co_return std::unexpected(cancelled());
        if (error)
        {
            auto failure = handshakeError(tls_->native_handle(), error, error == asio::error::operation_aborted);
            failure.kind = RemoteErrorKind::NoSecureConnection;
            failure.message = fmt::format("Data connection: {}", failure.message);
            co_return std::unexpected(std::move(failure));
        }
        resumed_ = SSL_session_reused(tls_->native_handle()) == 1;
        // A resumed session was trusted with the control connection; anything else has to show its certificate.
        if (!resumed_ && peerCertificateDigest(tls_->native_handle()) != controlCertificate)
            co_return std::unexpected(errorOf(
                RemoteErrorKind::NoSecureConnection,
                "The data connection presented another certificate than the control connection"
            ));
        secured_ = true;
        co_return std::expected<void, RemoteIo::RemoteError>{};
    }

    asio::awaitable<std::expected<std::size_t, RemoteIo::RemoteError>>
    DataConnection::readSome(asio::mutable_buffer buffer)
    {
        if (closed_ || awaitsAnswer_)
            co_return std::unexpected(cancelled());
        const auto token = asio::cancel_after(options_.inactivityTimeout, useTuple);
        reading_ = true;
        const auto [readError, size] =
            tls_ ? co_await tls_->async_read_some(buffer, token) : co_await socket_.async_read_some(buffer, token);
        reading_ = false;
        const auto error = tls_ ? failedStreamAsError(readError, size, tls_->native_handle()) : readError;
        const bool cancelledRead = isCancelled(co_await asio::this_coro::cancellation_state);
        const bool ended = error == asio::error::eof || error == asio::ssl::error::stream_truncated;
        // A server that let the inactivity timeout pass had its time for the handshake.
        const bool timedOut = error == asio::error::operation_aborted && !cancelledRead && !closed_;
        if (!error || ended || timedOut)
            answered_ = true;
        if (awaitsAnswer_)
        {
            closeAnsweredOrWait();
            co_return std::unexpected(cancelled());
        }
        if (cancelledRead || closed_)
            co_return std::unexpected(cancelled());
        if (!error)
            co_return size;
        if (ended)
        {
            if (error == asio::ssl::error::stream_truncated)
                endedWithoutCloseNotify_ = true;
            co_return std::size_t{0u};
        }
        co_return std::unexpected(transferError(error, timedOut, "Reading"));
    }

    asio::awaitable<std::expected<void, RemoteIo::RemoteError>> DataConnection::writeAll(asio::const_buffer buffer)
    {
        if (closed_)
            co_return std::unexpected(cancelled());
        // The inactivity timeout limits each piece, a slow link may take longer for the whole buffer.
        while (buffer.size() > 0u)
        {
            writeStarted_ = true;
            const auto token = asio::cancel_after(options_.inactivityTimeout, useTuple);
            const auto [writeError, size] = tls_ ? co_await tls_->async_write_some(buffer, token)
                                                 : co_await socket_.async_write_some(buffer, token);
            const auto error = tls_ ? failedStreamAsError(writeError, size, tls_->native_handle()) : writeError;
            if (isCancelled(co_await asio::this_coro::cancellation_state) || closed_)
                co_return std::unexpected(cancelled());
            if (error)
                co_return std::unexpected(transferError(error, error == asio::error::operation_aborted, "Writing"));
            buffer += size;
        }
        co_return std::expected<void, RemoteIo::RemoteError>{};
    }

    asio::awaitable<void> DataConnection::finishDownload()
    {
        if (tls_ && !endedWithoutCloseNotify_ && !closed_)
        {
            // The server's close_notify came, the shutdown only sends ours.
            SSL_set_shutdown(tls_->native_handle(), SSL_RECEIVED_SHUTDOWN);
            co_await tls_->async_shutdown(asio::cancel_after(options_.closeNotifyTimeout, useTuple));
        }
        // Nothing is awaited behind the shutdown, so a cancel that came with it needs no way out of its own.
        close();
    }

    asio::awaitable<boost::system::error_code>
    DataConnection::shutDownTls(std::chrono::steady_clock::time_point deadline)
    {
        const auto left =
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
        const auto [error] = co_await tls_->async_shutdown(asio::cancel_after(left, useTuple));
        co_return failedStreamAsError(error, 0u, tls_->native_handle());
    }

    asio::awaitable<std::expected<void, RemoteIo::RemoteError>> DataConnection::finishUpload()
    {
        if (closed_)
            co_return std::unexpected(cancelled());
        // The proxy holds nothing back of an upload that wrote nothing.
        const auto deadline =
            std::chrono::steady_clock::now() + uploadEndTimeout(options_, throughProxy_ && writeStarted_);
        if (tls_)
        {
            // The server's close_notify counts as received, so this only sends ours.
            SSL_set_shutdown(tls_->native_handle(), SSL_RECEIVED_SHUTDOWN);
            auto error = co_await shutDownTls(deadline);
            if (!error && !isCancelled(co_await asio::this_coro::cancellation_state) && !closed_)
            {
                // IIS answers neither the close_notify nor the upload before the FIN.
                boost::system::error_code ignored{};
                socket_.shutdown(asio::ip::tcp::socket::shutdown_send, ignored);
                // Now waits for the server's close_notify, which it sends once it took everything.
                SSL_set_shutdown(tls_->native_handle(), SSL_SENT_SHUTDOWN);
                error = co_await shutDownTls(deadline);
            }
            if (isCancelled(co_await asio::this_coro::cancellation_state) || closed_)
                co_return std::unexpected(cancelled());
            close();
            if (error == asio::error::operation_aborted)
                co_return std::unexpected(
                    errorOf(RemoteErrorKind::TimedOut, "The server did not end the upload's TLS in time")
                );
            // A server that closes the socket behind its reply took the bytes as well.
            if (error && error != asio::error::eof && error != asio::ssl::error::stream_truncated)
                co_return std::unexpected(transferError(error, false, "Ending"));
            co_return std::expected<void, RemoteIo::RemoteError>{};
        }

        // Closing before the server took the bytes can reset the connection on Windows, which loses them.
        boost::system::error_code ignored{};
        socket_.shutdown(asio::ip::tcp::socket::shutdown_send, ignored);
        boost::system::error_code error{};
        while (!error && std::chrono::steady_clock::now() < deadline)
        {
            const auto left =
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            const auto [readError, size] =
                co_await socket_.async_read_some(asio::buffer(drainBuffer_), asio::cancel_after(left, useTuple));
            error = readError;
        }
        if (isCancelled(co_await asio::this_coro::cancellation_state) || closed_)
            co_return std::unexpected(cancelled());
        close();
        if (error == asio::error::eof)
            co_return std::expected<void, RemoteIo::RemoteError>{};
        // No error left the loop at its deadline.
        if (!error || error == asio::error::operation_aborted)
            co_return std::unexpected(
                errorOf(RemoteErrorKind::TimedOut, "The server did not end the upload's data connection in time")
            );
        co_return std::unexpected(transferError(error, false, "Ending"));
    }

    void DataConnection::closeOnceAnswered()
    {
        if (!serverMayBeInHandshake())
        {
            closeCut();
            return;
        }
        if (awaitsAnswer_)
            return;
        awaitsAnswer_ = true;
        // A read under way ends with the answer and closes then.
        if (!reading_)
            closeAnsweredOrWait();
    }

    void DataConnection::closeAnsweredOrWait()
    {
        if (closed_)
            return;
        if (answered_)
        {
            closeCut();
            return;
        }
        asio::co_spawn(
            strand_,
            [self = shared_from_this()]()
            {
                return Detail::withoutThrowing(self->awaitAnswer());
            },
            Detail::endingOnException(
                "The wait for the answer on a data connection",
                [self = shared_from_this()]()
                {
                    self->close();
                }
            )
        );
    }

    asio::awaitable<void> DataConnection::awaitAnswer()
    {
        // Only a secured connection gets here.
        std::ignore = co_await tls_->async_read_some(
            asio::buffer(drainBuffer_), asio::cancel_after(options_.inactivityTimeout, useTuple)
        );
        closeCut();
    }

    void DataConnection::closeCut()
    {
        if (tls_)
            reset();
        else
            close();
    }

    void DataConnection::close()
    {
        closed_ = true;
        boost::system::error_code ignored{};
        socket_.close(ignored);
    }

    void DataConnection::reset()
    {
        closed_ = true;
        boost::system::error_code ignored{};
        socket_.set_option(asio::socket_base::linger{true, 0}, ignored);
        socket_.close(ignored);
    }

    bool DataConnection::secured() const
    {
        return secured_;
    }

    bool DataConnection::endedWithoutCloseNotify() const
    {
        return endedWithoutCloseNotify_;
    }

    bool DataConnection::resumed() const
    {
        return resumed_;
    }

    bool DataConnection::serverMayBeInHandshake() const
    {
        return secured_ && !answered_ && !writeStarted_ && !closed_;
    }

    asio::ip::tcp::endpoint DataConnection::remoteEndpoint() const
    {
        return remote_;
    }

    asio::ip::tcp::endpoint DataConnection::localEndpoint() const
    {
        return local_;
    }

    RemoteIo::RemoteError
    DataConnection::transferError(boost::system::error_code error, bool timedOut, std::string_view operation) const
    {
        if (timedOut)
            return errorOf(
                RemoteErrorKind::TimedOut, fmt::format("No data moved for {} ms", options_.inactivityTimeout.count())
            );
        return errorOf(
            RemoteErrorKind::ConnectionLost,
            fmt::format("{} the data connection failed: {}", operation, error.message())
        );
    }
}
