#pragma once

#include <nlohmann/json.hpp>
#include <utility/error_message.hpp>
#include <boost/asio.hpp>
#include <spdlog/spdlog.h>

#include <deque>
#include <string>
#include <expected>
#include <functional>
#include <memory>
#include <utility>

#include <cstring>
#include <unistd.h>

/**
 * @brief Shared framing constants and stateless helpers used by both the
 *        boost-async and plain-fd JSON I/O classes.
 *
 *        Frame layout: MAGIC (12 bytes) | body-length LE-u32 (4 bytes) | body
 */
class JsonFraming
{
  public:
    static constexpr std::string_view MAGIC = "JSON_IO_HEAD";
    static constexpr std::size_t frameHeaderSize = 4u + MAGIC.size();

    using ErrorType = std::string;
    using ResultType = std::expected<nlohmann::json, ErrorType>;

    static std::uint32_t readU32LE(const char* buf) noexcept
    {
        return static_cast<std::uint32_t>(static_cast<std::uint8_t>(buf[0])) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(buf[1])) << 8u) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(buf[2])) << 16u) |
            (static_cast<std::uint32_t>(static_cast<std::uint8_t>(buf[3])) << 24u);
    }

    static void writeU32LE(char* buf, std::uint32_t val) noexcept
    {
        buf[0] = static_cast<char>(val & 0xFFu);
        buf[1] = static_cast<char>((val >> 8u) & 0xFFu);
        buf[2] = static_cast<char>((val >> 16u) & 0xFFu);
        buf[3] = static_cast<char>((val >> 24u) & 0xFFu);
    }

    /** @brief Serialise json into a length-framed wire buffer. */
    static std::string buildFrame(nlohmann::json const& json)
    {
        std::string payload = json.dump();
        std::string frame(frameHeaderSize + payload.size(), '\0');
        std::memcpy(frame.data(), MAGIC.data(), MAGIC.size());
        writeU32LE(frame.data() + MAGIC.size(), static_cast<std::uint32_t>(payload.size()));
        std::memcpy(frame.data() + frameHeaderSize, payload.data(), payload.size());
        return frame;
    }

  protected:
    /**
     * @brief Parse all complete frames out of accum, calling onResult for each.
     * @param accum  Accumulation buffer; consumed bytes are erased on success.
     * @return false if a framing or JSON parse error occurred (onResult already
     *         called with the error); true otherwise.
     */
    static bool parseAccum(std::string& accum, std::function<void(ResultType const&)> const& onResult)
    {
        std::string_view view{accum};
        std::size_t totalConsumed = 0;

        while (view.size() >= frameHeaderSize)
        {
            if (!view.starts_with(MAGIC))
            {
                spdlog::error("Invalid frame header, {} byte(s) buffered", view.size());
                onResult(std::unexpected(std::string{"Invalid frame header"}));
                return false;
            }

            std::uint32_t bodyLen = readU32LE(view.data() + MAGIC.size());
            if (view.size() < frameHeaderSize + bodyLen)
                break; // incomplete frame — wait for more data

            std::string_view payload = view.substr(frameHeaderSize, bodyLen);
            view.remove_prefix(frameHeaderSize + bodyLen);
            totalConsumed += frameHeaderSize + bodyLen;
            try
            {
                onResult(nlohmann::json::parse(payload));
            }
            catch (nlohmann::json::parse_error const& exc)
            {
                // Its message quotes the text it stopped at.
                onResult(std::unexpected(fmt::format("JSON parse error at byte {} of {}", exc.byte, bodyLen)));
                return false;
            }
            catch (std::exception const& exc)
            {
                onResult(std::unexpected(fmt::format("JSON parse error: {}", Utility::errorMessage(exc))));
                return false;
            }
        }

        if (totalConsumed == accum.size())
            accum.clear();
        else
            accum.erase(0, totalConsumed);

        return true;
    }
};

// ---------------------------------------------------------------------------

/**
 * @brief Async JSON framing over a pair of boost::asio streams.
 *        Used by the parent process side of ForkPool.
 */
template <typename InputStream, typename OutputStream>
class JsonProcessIo : public JsonFraming
{
  public:
    JsonProcessIo(InputStream input, OutputStream output)
        : input_{std::move(input)}
        , output_{std::move(output)}
        , readBufferCurrent_(4096, '\0')
    {}

    /**
     * @brief Queues a frame and writes it after the ones before it.
     *
     * Call only from within the output stream's executor, which has to be a strand when other threads run it.
     *
     * @param frame The frame from buildFrame.
     * @param onSent Called with the outcome. After a failed write every queued frame fails as well.
     */
    void write(std::string frame, std::function<void(bool)> onSent)
    {
        pendingWrites_.push_back(
            PendingWrite{.frame = std::make_shared<std::string>(std::move(frame)), .onSent = std::move(onSent)}
        );
        // A second async_write on the same stream could interleave with a partially written frame.
        if (pendingWrites_.size() == 1u)
            writeNext();
    }

    void enterReadLoop(std::function<void(ResultType const&)> onResult)
    {
        onResult_ = std::move(onResult);
        readOnce();
    }

    InputStream& input()
    {
        return input_;
    }
    OutputStream& output()
    {
        return output_;
    }

  private:
    struct PendingWrite
    {
        std::shared_ptr<std::string> frame;
        std::function<void(bool)> onSent;
    };

    void writeNext()
    {
        auto frame = pendingWrites_.front().frame;
        boost::asio::async_write(
            output_,
            boost::asio::buffer(*frame),
            [this, frame](boost::system::error_code err, std::size_t)
            {
                if (err)
                {
                    spdlog::debug("Writing a message failed: {}", Utility::errorMessage(err));
                    // The callbacks may own this object, so nothing here is touched after they ran.
                    auto failed = std::exchange(pendingWrites_, {});
                    for (auto& pending : failed)
                        pending.onSent(false);
                    return;
                }
                const auto sent = std::move(pendingWrites_.front().onSent);
                pendingWrites_.pop_front();
                if (!pendingWrites_.empty())
                    writeNext();
                sent(true);
            }
        );
    }

    void readOnce()
    {
        input_.async_read_some(
            boost::asio::buffer(readBufferCurrent_.data(), readBufferCurrent_.size()),
            [this](boost::system::error_code ec, std::size_t bytes_transferred)
            {
                if (ec)
                {
                    spdlog::error("Error reading from input: {}", Utility::errorMessage(ec));
                    onResult_(std::unexpected(Utility::errorMessage(ec)));
                    return;
                }
                readBufferAccum_.append(readBufferCurrent_, 0, bytes_transferred);
                if (!parseAccum(readBufferAccum_, onResult_))
                    return;
                readOnce();
            }
        );
    }

  private:
    InputStream input_;
    OutputStream output_;
    std::string readBufferCurrent_;
    std::string readBufferAccum_;
    std::function<void(ResultType const&)> onResult_{};
    std::deque<PendingWrite> pendingWrites_{};
};

// ---------------------------------------------------------------------------

/**
 * @brief Synchronous JSON framing over plain file descriptors.
 *        Used by the worker process (no boost, no threads).
 *
 *        The caller drives readability via epoll_wait and calls readAvailable()
 *        exactly once per readable event.  writeJson() is a blocking write.
 */
class FdJsonIo : public JsonFraming
{
  public:
    FdJsonIo(int readFd, int writeFd)
        : readFd_{readFd}
        , writeFd_{writeFd}
    {}

    /**
     * @brief Blocking write of a length-framed JSON message.
     * @return true on success, false on I/O error.
     */
    bool writeJson(nlohmann::json const& json)
    {
        std::string frame = buildFrame(json);

        const char* ptr = frame.data();
        std::size_t remaining = frame.size();
        while (remaining > 0)
        {
            ssize_t written = ::write(writeFd_, ptr, remaining);
            if (written > 0)
            {
                ptr += written;
                remaining -= static_cast<std::size_t>(written);
            }
            else if (written == -1 && errno == EINTR)
            {
                /* interrupted — retry */
            }
            else
            {
                return false;
            }
        }
        return true;
    }

    /**
     * @brief Read one batch of available bytes from the read fd and parse any
     *        complete frames, invoking onResult for each.
     *
     *        Must be called at most once per epoll readable event.
     *
     * @return false on EOF or unrecoverable error; true to keep polling.
     */
    bool readAvailable(std::function<void(ResultType const&)> const& onResult)
    {
        char buf[4096];
        ssize_t nread = ::read(readFd_, buf, sizeof(buf));
        if (nread > 0)
        {
            accum_.append(buf, static_cast<std::size_t>(nread));
            return parseAccum(accum_, onResult);
        }
        else if (nread == 0)
        {
            onResult(std::unexpected(std::string{"EOF on IPC pipe"}));
            return false;
        }
        else
        {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
                return true; // spurious wakeup
            onResult(std::unexpected(std::string{std::strerror(errno)}));
            return false;
        }
    }

  private:
    int readFd_;
    int writeFd_;
    std::string accum_;
};
