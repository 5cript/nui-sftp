#include <frontend/scroll_memory.hpp>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>

namespace NuiSftpPage
{
    namespace
    {
        bool isReturning()
        {
            auto const entries =
                Nui::val::global("performance").call<Nui::val>("getEntriesByType", std::string{"navigation"});
            if (entries["length"].as<int>() == 0)
                return false;
            return entries[0]["type"].as<std::string>() != "navigate";
        }

        Nui::val sections()
        {
            return Nui::val::global("document").call<Nui::val>("querySelectorAll", std::string{"main > *"});
        }

        Browser::Place currentPlace()
        {
            auto const all = sections();
            auto place = Browser::Place{.section = 0, .offset = Nui::val::global("window")["scrollY"].as<double>()};
            for (int index = 0; index < all["length"].as<int>(); ++index)
            {
                auto const top = Browser::boxOf(all[index]).top;
                if (top > 0.0)
                    break;
                place = {.section = index, .offset = -top};
            }
            return place;
        }

        double now()
        {
            return Nui::val::global("performance").call<double>("now");
        }

        double windowWidth()
        {
            return Nui::val::global("window")["innerWidth"].as<double>();
        }

        void goTo(Browser::Place const& place)
        {
            auto const section = sections()[place.section];
            if (section.isUndefined())
                return;
            auto const box = Browser::boxOf(section);
            auto options = Nui::val::object();
            options.set(
                "top", Nui::val::global("window")["scrollY"].as<double>() + box.top + std::min(place.offset, box.height)
            );
            options.set("behavior", std::string{"instant"});
            Nui::val::global("window").call<void>("scrollTo", options);
        }

        /**
         * @return The section in the address, null without one.
         */
        Nui::val addressedSection()
        {
            auto const hash = Nui::val::global("location")["hash"].as<std::string>();
            if (hash.empty())
                return Nui::val::null();
            return Nui::val::global("document").call<Nui::val>("getElementById", hash.substr(1u));
        }

        // A click on a link gets here as well. The browser goes to the same place then.
        void goToAddress()
        {
            auto const section = addressedSection();
            if (section.isNull())
                Nui::val::global("window").call<void>("scrollTo", 0, 0);
            else
                section.call<void>("scrollIntoView");
        }

        void jumpToAddress()
        {
            auto const section = addressedSection();
            if (section.isNull())
                return;
            auto options = Nui::val::object();
            options.set("behavior", std::string{"instant"});
            section.call<void>("scrollIntoView", options);
        }
    }

    ScrollMemory::ScrollMemory()
        : leaving_{
              Nui::val::global("window"),
              "pagehide",
              [](Nui::val)
              {
                  Browser::storePlace(currentPlace());
              }
          }
        , goingBack_{
              Nui::val::global("window"),
              "popstate",
              [](Nui::val)
              {
                  goToAddress();
              }
          }
        , scrolled_{
              Nui::val::global("document"),
              "scrollend",
              [this](Nui::val)
              {
                  place_ = currentPlace();
              }
          }
        , resized_{
              Nui::val::global("window"),
              "resize",
              [this](Nui::val)
              {
                  onResize();
              }
          }
        , heights_{[this](auto const&, auto const&)
              {
                  goAgain();
              }}
    {
        Nui::val::global("history").set("scrollRestoration", std::string{"manual"});
        for (auto const* const event : {"wheel", "touchstart", "mousedown", "keydown"})
        {
            used_.push_back(
                std::make_unique<Browser::EventListener>(
                    Nui::val::global("window"),
                    event,
                    [this](Nui::val)
                    {
                        goThere_ = {};
                    }
                )
            );
        }
    }

    void ScrollMemory::start()
    {
        constexpr double untilEverythingIsLoaded = 10000.0;
        width_ = windowWidth();
        auto const place = isReturning() ? Browser::storedPlace() : std::nullopt;
        if (place)
            hold(
                [place = *place]()
                {
                    goTo(place);
                },
                untilEverythingIsLoaded
            );
        else
            hold(jumpToAddress, untilEverythingIsLoaded);
        place_ = currentPlace();
        heights_.observe(Nui::val::global("document").call<Nui::val>("querySelector", std::string{"main"}));
    }

    void ScrollMemory::hold(std::function<void()> goThere, double milliseconds)
    {
        goThere_ = std::move(goThere);
        heldUntil_ = now() + milliseconds;
        goThere_();
    }

    void ScrollMemory::goAgain()
    {
        if (goThere_ && now() < heldUntil_)
            goThere_();
    }

    void ScrollMemory::onResize()
    {
        constexpr double untilLaidOut = 1500.0;
        // Only the width moves the sections. The height also changes with the bars of a phone.
        if (windowWidth() == width_)
            return;
        width_ = windowWidth();
        hold(
            [place = place_]()
            {
                goTo(place);
            },
            untilLaidOut
        );
    }
}
