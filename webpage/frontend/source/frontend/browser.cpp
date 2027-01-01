#include <frontend/browser.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/frontend/utility/functions.hpp>

#include <utility>

namespace NuiSftpPage::Browser
{
    namespace
    {
        // Set by static/source/preferences.js, which may not have been loaded.
        Nui::val preferences()
        {
            return Nui::val::global("nuiSftpPreferences");
        }

        Nui::val toVal(std::optional<std::string> const& value)
        {
            return value ? Nui::val{*value} : Nui::val::null();
        }
    }

    std::optional<std::string> stored(std::string const& key)
    {
        if (preferences().isUndefined())
            return std::nullopt;
        auto const value = preferences().call<Nui::val>("read", key);
        if (value.isNull() || value.isUndefined())
            return std::nullopt;
        return value.as<std::string>();
    }

    void store(std::string const& key, std::optional<std::string> const& value)
    {
        if (!preferences().isUndefined())
            preferences().call<void>("write", key, toVal(value));
    }

    std::optional<Place> storedPlace()
    {
        if (preferences().isUndefined())
            return std::nullopt;
        auto const place = preferences().call<Nui::val>("readPlace");
        if (place.isNull() || !place["section"].isNumber() || !place["offset"].isNumber())
            return std::nullopt;
        return Place{.section = place["section"].as<int>(), .offset = place["offset"].as<double>()};
    }

    void storePlace(Place const& place)
    {
        if (preferences().isUndefined())
            return;
        auto value = Nui::val::object();
        value.set("section", place.section);
        value.set("offset", place.offset);
        preferences().call<void>("writePlace", value);
    }

    void applyTheme(std::optional<std::string> const& theme)
    {
        if (!preferences().isUndefined())
            preferences().call<void>("applyTheme", toVal(theme));
    }

    void hidePopover(std::string const& id)
    {
        auto const popover = Nui::val::global("document").call<Nui::val>("getElementById", id);
        if (!popover.isNull())
            popover.call<void>("hidePopover");
    }

    MediaQuery::MediaQuery(std::string const& query, std::function<void(bool)> onChange)
        : list_{Nui::val::global("window").call<Nui::val>("matchMedia", query)}
        , listener_{Nui::bind(
              [onChange = std::move(onChange)](Nui::val event)
              {
                  onChange(event["matches"].as<bool>());
                  Nui::globalEventContext.executeActiveEventsImmediately();
              },
              std::placeholders::_1
          )}
    {
        list_.call<void>("addEventListener", std::string{"change"}, listener_);
    }

    MediaQuery::~MediaQuery()
    {
        list_.call<void>("removeEventListener", std::string{"change"}, listener_);
    }

    bool MediaQuery::matches() const
    {
        return list_["matches"].as<bool>();
    }

    EventListener::EventListener(
        Nui::val target,
        std::string event,
        std::function<void(Nui::val)> callback,
        bool isPassive
    )
        : target_{std::move(target)}
        , event_{std::move(event)}
        , listener_{Nui::bind(std::move(callback), std::placeholders::_1)}
    {
        auto options = Nui::val::object();
        options.set("passive", isPassive);
        target_.call<void>("addEventListener", event_, listener_, options);
    }

    EventListener::~EventListener()
    {
        target_.call<void>("removeEventListener", event_, listener_);
    }

    VisibilityObserver::VisibilityObserver(Nui::val const& element, std::function<void(bool)> onChange)
        : observer_{Nui::val::global("IntersectionObserver")
                  .new_(
                      Nui::bind(
                          [onChange = std::move(onChange)](Nui::val entries)
                          {
                              auto const newest = entries["length"].as<int>() - 1;
                              onChange(entries[newest]["isIntersecting"].as<bool>());
                          },
                          std::placeholders::_1
                      )
                  )}
    {
        observer_.call<void>("observe", element);
    }

    VisibilityObserver::~VisibilityObserver()
    {
        observer_.call<void>("disconnect");
    }

    Box boxOf(Nui::val const& element)
    {
        auto const box = element.call<Nui::val>("getBoundingClientRect");
        return {
            .left = box["left"].as<double>(),
            .top = box["top"].as<double>(),
            .width = box["width"].as<double>(),
            .height = box["height"].as<double>(),
        };
    }

    void callLater(std::chrono::milliseconds delay, std::function<void()> callback)
    {
        Nui::val::global("window").call<void>(
            "setTimeout", Nui::bind(std::move(callback)), static_cast<int>(delay.count())
        );
    }

    void Timer::start(std::chrono::milliseconds delay, std::function<void()> callback)
    {
        waiting_ = std::make_shared<std::function<void()>>(std::move(callback));
        callLater(
            delay,
            [this, weak = std::weak_ptr{waiting_}]()
            {
                auto const current = weak.lock();
                if (!current)
                    return;
                waiting_.reset();
                (*current)();
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        );
    }

    void Timer::stop()
    {
        waiting_.reset();
    }

    bool Timer::isWaiting() const
    {
        return waiting_ != nullptr;
    }
}
