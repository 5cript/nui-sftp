#include <utility/output_credit.hpp>

#include <algorithm>

namespace Utility
{
    OutputCredit::OutputCredit(std::size_t limit) noexcept
        : limit_{limit}
        , outstanding_{0u}
    {}

    std::size_t OutputCredit::available() const noexcept
    {
        const auto waiting = outstanding_.load(std::memory_order_acquire);
        return waiting < limit_ ? limit_ - waiting : 0u;
    }

    std::size_t OutputCredit::outstanding() const noexcept
    {
        return outstanding_.load(std::memory_order_acquire);
    }

    void OutputCredit::spend(std::size_t bytes) noexcept
    {
        outstanding_.fetch_add(bytes, std::memory_order_acq_rel);
    }

    void OutputCredit::acknowledge(std::size_t bytes) noexcept
    {
        auto waiting = outstanding_.load(std::memory_order_acquire);
        while (!outstanding_.compare_exchange_weak(
            waiting, waiting - std::min(waiting, bytes), std::memory_order_acq_rel, std::memory_order_acquire
        ))
        {}
    }
}
