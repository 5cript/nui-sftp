#include <utility/output_acknowledger.hpp>

#include <algorithm>
#include <utility>

namespace Utility
{
    OutputReceipt::OutputReceipt(std::weak_ptr<OutputAcknowledger> owner, std::size_t bytes)
        : owner_{std::move(owner)}
        , bytes_{bytes}
    {}

    OutputReceipt::~OutputReceipt()
    {
        complete();
    }

    OutputReceipt::OutputReceipt(OutputReceipt&& other) noexcept
        : owner_{std::move(other.owner_)}
        , bytes_{std::exchange(other.bytes_, 0u)}
    {}

    OutputReceipt& OutputReceipt::operator=(OutputReceipt&& other) noexcept
    {
        if (this == &other)
            return *this;
        complete();
        owner_ = std::move(other.owner_);
        bytes_ = std::exchange(other.bytes_, 0u);
        return *this;
    }

    void OutputReceipt::complete()
    {
        const auto bytes = std::exchange(bytes_, 0u);
        if (bytes == 0u)
            return;
        if (const auto owner = owner_.lock())
            owner->processed(bytes);
    }

    std::size_t OutputReceipt::bytes() const noexcept
    {
        return bytes_;
    }

    OutputAcknowledger::OutputAcknowledger(std::function<void(std::size_t)> acknowledge, std::size_t batch)
        : acknowledge_{std::move(acknowledge)}
        , batch_{batch}
    {}

    std::shared_ptr<OutputAcknowledger>
    OutputAcknowledger::create(std::function<void(std::size_t)> acknowledge, std::size_t batch)
    {
        return std::shared_ptr<OutputAcknowledger>{new OutputAcknowledger{std::move(acknowledge), batch}};
    }

    OutputReceipt OutputAcknowledger::receive(std::size_t bytes)
    {
        unprocessed_ += bytes;
        return OutputReceipt{weak_from_this(), bytes};
    }

    std::size_t OutputAcknowledger::unprocessed() const noexcept
    {
        return unprocessed_;
    }

    void OutputAcknowledger::processed(std::size_t bytes)
    {
        unprocessed_ -= std::min(unprocessed_, bytes);
        collected_ += bytes;
        if (collected_ < batch_ && unprocessed_ != 0u)
            return;
        if (acknowledge_)
            acknowledge_(std::exchange(collected_, 0u));
    }
}
