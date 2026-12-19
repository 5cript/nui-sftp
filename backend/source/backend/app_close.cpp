#include <backend/app_close.hpp>

#include <log/log.hpp>

#include <utility>

AppClose::AppClose(Callbacks callbacks)
    : callbacks_{std::move(callbacks)}
    , mutex_{}
    , attached_{false}
    , unansweredSince_{}
{}

bool AppClose::closeRequested(Clock::time_point now)
{
    {
        std::scoped_lock lock{mutex_};
        if (!attached_)
            return true;
        if (unansweredSince_ && now - *unansweredSince_ >= unansweredLimit)
        {
            Log::warn("The frontend did not answer the last close request, the app closes without asking");
            return true;
        }
        if (!unansweredSince_)
            unansweredSince_ = now;
    }
    callbacks_.askFrontend();
    return false;
}

void AppClose::attach()
{
    std::scoped_lock lock{mutex_};
    attached_ = true;
    unansweredSince_.reset();
}

void AppClose::asking()
{
    std::scoped_lock lock{mutex_};
    unansweredSince_.reset();
}

void AppClose::close()
{
    {
        std::scoped_lock lock{mutex_};
        unansweredSince_.reset();
    }
    callbacks_.terminate();
}
