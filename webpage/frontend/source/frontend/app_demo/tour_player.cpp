#include <frontend/app_demo/tour_player.hpp>

#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/svg_elements.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/utility/functions.hpp>

#include <fmt/format.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <utility>

namespace NuiSftpPage::AppDemo
{
    namespace
    {
        using namespace std::chrono_literals;
        using Milliseconds = std::chrono::milliseconds;

        constexpr Milliseconds tickDuration = 40ms;
        /** @brief Like the transition of .app-frame__pointer. */
        constexpr Milliseconds moveDuration = 560ms;
        constexpr Milliseconds dragDuration = 900ms;
        constexpr Milliseconds restDuration = 320ms;

        Nui::val support()
        {
            return Nui::val::global("nuiSftpAppFrame");
        }
    }

    TourPlayer::TourPlayer() = default;

    std::string TourPlayer::queryOf(Target const& target)
    {
        return nlohmann::json{
            {"selector", target.selector},
            {"text", target.text},
            {"textIn", target.textIn},
            {"column", target.column},
        }
            .dump();
    }

    TourPlayer::~TourPlayer()
    {
        if (!timer_.isUndefined())
            Nui::val::global("clearInterval")(timer_);
    }

    void TourPlayer::play(Nui::val frame, std::vector<TourAction> actions, OnEnd onEnd)
    {
        stop();
        frame_ = std::move(frame);
        actions_ = std::move(actions);
        onEnd_ = std::move(onEnd);
        index_ = 0u;
        phase_ = Phase::Searching;
        waited_ = 0ms;
        isVisible_ = true;
        timer_ = Nui::val::global("setInterval")(
            Nui::bind(
                [this]()
                {
                    tick();
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            ),
            static_cast<int>(tickDuration.count())
        );
    }

    void TourPlayer::stop()
    {
        if (isPlaying())
            end(Outcome::Stopped);
    }

    bool TourPlayer::isPlaying() const
    {
        return !timer_.isUndefined();
    }

    void TourPlayer::end(Outcome outcome, Target missing)
    {
        Nui::val::global("clearInterval")(timer_);
        timer_ = Nui::val::undefined();
        isVisible_ = false;
        carried_ = "";
        if (const auto callback = std::exchange(onEnd_, {}); callback)
            callback(outcome, missing);
    }

    bool TourPlayer::isThere(Target const& target) const
    {
        return !support().call<Nui::val>("locate", frame_, queryOf(target)).isUndefined();
    }

    bool TourPlayer::moveTo(Target const& target)
    {
        const auto point = support().call<Nui::val>("locate", frame_, queryOf(target));
        if (point.isUndefined())
            return false;
        position_ = fmt::format("translate: {:.1f}px {:.1f}px;", point[0].as<double>(), point[1].as<double>());
        return true;
    }

    void TourPlayer::tick()
    {
        waited_ += tickDuration;
        auto const& action = actions_[index_];
        switch (phase_)
        {
            case Phase::Searching:
                return search(action);
            case Phase::Arriving:
                return waited_ < duration_ ? void() : arrive(action);
            case Phase::Dragging:
                if (waited_ < duration_)
                {
                    support().call<bool>("act", frame_, std::string{"dragOver"}, queryOf(action.destination));
                    return;
                }
                support().call<bool>("act", frame_, std::string{"drop"}, queryOf(action.destination));
                carried_ = "";
                return rest(restDuration);
            case Phase::Typing:
                if (typed_ == action.text.size())
                    return rest(restDuration);
                return support().call<void>("type", frame_, std::string(1u, action.text[typed_++]));
            case Phase::Resting:
                return waited_ < duration_ ? void() : next();
        }
    }

    void TourPlayer::search(TourAction const& action)
    {
        using Kind = TourAction::Kind;
        if (action.kind == Kind::Pause)
            return rest(action.pause);
        const auto isNeedless = std::ranges::any_of(
            action.unless,
            [this](Target const& target)
            {
                return isThere(target);
            }
        );
        if (isNeedless)
            return next();
        if (action.onlyWith && !isThere(*action.onlyWith))
            return waited_ < action.patience ? void() : next();
        if (action.kind == Kind::Interrupt)
        {
            support().call<void>("type", frame_, std::string{"\x03"});
            return rest(restDuration);
        }
        if (action.kind == Kind::Type)
        {
            typed_ = 0u;
            phase_ = Phase::Typing;
            return;
        }
        const auto isGone = action.kind == Kind::WaitUntilGone;
        if (isGone ? isThere(action.target) : !isThere(action.target))
            return waited_ < action.timeout ? void() : end(Outcome::GaveUp, action.target);
        if (isGone || action.kind == Kind::WaitFor)
            return next();
        moveTo(action.target);
        phase_ = Phase::Arriving;
        waited_ = 0ms;
        duration_ = moveDuration;
    }

    void TourPlayer::arrive(TourAction const& action)
    {
        using Kind = TourAction::Kind;
        const auto kind = [&action]() -> std::string
        {
            if (action.kind == Kind::DoubleClick)
                return "doubleClick";
            if (action.kind == Kind::ContextMenu)
                return "contextMenu";
            if (action.kind == Kind::Clear)
                return "clear";
            return action.kind == Kind::Drag ? "dragStart" : "click";
        }();
        if (!support().call<bool>("act", frame_, kind, queryOf(action.target)))
        {
            phase_ = Phase::Searching;
            return;
        }
        if (action.kind != Kind::Drag)
            return rest(restDuration);
        if (!moveTo(action.destination))
            return end(Outcome::GaveUp, action.destination);
        carried_ = action.text;
        phase_ = Phase::Dragging;
        waited_ = 0ms;
        duration_ = dragDuration;
    }

    void TourPlayer::rest(Milliseconds duration)
    {
        phase_ = Phase::Resting;
        waited_ = 0ms;
        duration_ = duration;
    }

    void TourPlayer::next()
    {
        phase_ = Phase::Searching;
        waited_ = 0ms;
        if (++index_ == actions_.size())
            end(Outcome::Finished);
    }

    Nui::ElementRenderer TourPlayer::pointer() const
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;
        namespace Svg = Nui::Elements::Svg;
        namespace SvgA = Nui::Attributes::Svg;

        // clang-format off
        return div{
            class_ = Nui::observe(isVisible_).generate([](bool isVisible) -> std::string {
                return isVisible ? "app-frame__pointer app-frame__pointer--visible" : "app-frame__pointer";
            }),
            style = position_,
            "aria-hidden"_attr = "true"
        }(
            Svg::svg{SvgA::viewBox = "0 0 24 24"}(
                Svg::path{SvgA::d = "M5 2.5v16.2l4.3-4 2.6 6.1 2.9-1.2-2.6-6h5.9z"}()
            ),
            span{class_ = "app-frame__carried"}(carried_)
        );
        // clang-format on
    }
}
