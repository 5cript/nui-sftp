#include <frontend/opening/transfer_runs.hpp>

#include <nui/event_system/event_context.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <string>
#include <utility>

namespace NuiSftpPage::Opening
{
    namespace
    {
        // The last byte of a burst leaves this much later than the first, see the shader of the bytes.
        constexpr float burstLength = 1.38f;
        // From here on bytes reach the other side.
        constexpr float firstArrival = 0.9f;
        constexpr float arrivalLength = 0.44f;

        struct Run
        {
            Shipment shipment;
            float duration;
            float elapsed = 0.0f;
            unsigned int number;

            float share() const
            {
                return std::min(1.0f, elapsed / duration);
            }
        };

        // A side with less room than before drops tiles.
        bool isOnPage(Nui::val const& tile)
        {
            return !tile.isUndefined() && tile["isConnected"].as<bool>();
        }

        // A large file takes longer, but nobody waits for real.
        float durationOf(FileEntry const& entry, bool isFlying)
        {
            if (!isFlying)
                return 1.4f;
            return std::clamp(2.0f + std::log10(static_cast<float>(entry.size)) * 0.28f, 2.6f, 4.8f);
        }
    }

    struct TransferRuns::Implementation
    {
        Callbacks callbacks;
        std::array<std::optional<Run>, Tube::burstCount> slots{};
        unsigned int started = 0u;
        float flow = 0.0f;

        void finish(std::optional<Run>& slot)
        {
            auto const shipment = std::move(slot->shipment);
            slot.reset();
            auto style = shipment.target()["style"];
            style.call<void>("removeProperty", std::string{"--arrived"});
            callbacks.onArrive(shipment);
        }
    };

    TransferRuns::TransferRuns(Callbacks callbacks)
        : impl_{std::make_unique<Implementation>(Implementation{.callbacks = std::move(callbacks)})}
    {}
    TransferRuns::~TransferRuns() = default;

    bool TransferRuns::hasRoom() const
    {
        return std::ranges::any_of(
            impl_->slots,
            [](auto const& slot)
            {
                return !slot.has_value();
            }
        );
    }

    bool TransferRuns::isIdle() const
    {
        return impl_->flow <= 0.0f &&
            std::ranges::none_of(
                impl_->slots,
                [](auto const& slot)
                {
                    return slot.has_value();
                }
            );
    }

    void TransferRuns::add(Shipment shipment, bool isFlying)
    {
        auto const slot = std::ranges::find_if(
            impl_->slots,
            [](auto const& candidate)
            {
                return !candidate.has_value();
            }
        );
        if (slot == impl_->slots.end())
            return;
        auto const duration = durationOf(shipment.entry, isFlying);
        *slot = Run{.shipment = std::move(shipment), .duration = duration, .number = ++impl_->started};
    }

    void TransferRuns::advance(float elapsed)
    {
        constexpr float fadeIn = 0.5f;
        constexpr float fadeOut = 1.2f;
        auto isRunning = false;
        for (auto& slot : impl_->slots)
        {
            if (!slot)
                continue;
            isRunning = true;
            slot->elapsed += elapsed;
            auto const share = slot->share();
            if (slot->number == impl_->started)
            {
                // No connection is perfectly even.
                auto const unevenness =
                    1.0 + 0.05 * std::sin(slot->elapsed * 5.0f) + 0.03 * std::sin(slot->elapsed * 13.0f);
                auto const speed = static_cast<double>(slot->shipment.entry.size) / slot->duration * unevenness;
                impl_->callbacks.onProgress(share, speed);
            }
            auto const arrived = Tube::span(firstArrival, firstArrival + arrivalLength, share * burstLength);
            slot->shipment.target()["style"].call<void>(
                "setProperty", std::string{"--arrived"}, fmt::format("{:.3f}", arrived)
            );
            if (share >= 1.0f)
                impl_->finish(slot);
        }
        impl_->flow = std::clamp(impl_->flow + (isRunning ? elapsed / fadeIn : -elapsed / fadeOut), 0.0f, 1.0f);
        if (isRunning)
            Nui::globalEventContext.executeActiveEventsImmediately();
    }

    void TransferRuns::compose(
        Tube::SceneState& state,
        bool areTilesShown,
        std::function<Tube::Vector3(Nui::val const&)> const& placeOf
    ) const
    {
        state.flow = impl_->flow;
        for (std::size_t index = 0u; index < impl_->slots.size(); ++index)
        {
            auto const& slot = impl_->slots[index];
            auto& burst = state.bursts[index];
            if (!slot || !areTilesShown || !isOnPage(slot->shipment.source()) || !isOnPage(slot->shipment.target()))
            {
                burst.head = -1.0f;
                continue;
            }
            burst = {
                .from = placeOf(slot->shipment.source()),
                .to = placeOf(slot->shipment.target()),
                .head = slot->share() * burstLength,
                .isUpload = slot->shipment.from == Side::Local,
            };
        }
    }
}
