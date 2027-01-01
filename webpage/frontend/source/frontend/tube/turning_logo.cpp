#include <frontend/tube/turning_logo.hpp>

#include <frontend/brand_mark.hpp>
#include <frontend/browser.hpp>
#include <frontend/tube/ride.hpp>
#include <frontend/tube/stage.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/val.hpp>

#include <cmath>
#include <optional>
#include <string>

namespace NuiSftpPage::Tube
{
    namespace
    {
        constexpr char const* canvasId = "turning-logo";
        constexpr float pitch = 0.1f;
        /**
         * @brief How far the logo turns to either side, in radians.
         */
        constexpr float widestTurn = 0.62f;
        constexpr float turnsPerSecond = 0.35f;
        constexpr float stillTurn = -0.42f;
    }

    struct TurningLogo::Implementation
    {
        Nui::Observed<bool>& isDark;
        Nui::Observed<bool> isDrawn{false};
        Nui::val element{Nui::val::undefined()};
        std::unique_ptr<Stage> stage{};
        std::optional<Browser::VisibilityObserver> visibilityObserver{};
        Browser::MediaQuery calmQuery;
        Nui::ListenRemover<Nui::Observed<bool>> themeListener;

        explicit Implementation(Nui::Observed<bool>& isDarkTheme)
            : isDark{isDarkTheme}
            , calmQuery{
                  Browser::reducedMotion,
                  [this](bool isCalm)
                  {
                      if (stage)
                          stage->setStill(isCalm);
                  },
              }
            , themeListener{Nui::smartListen(
                  isDarkTheme,
                  [this](bool isDarkNow)
                  {
                      if (stage)
                          stage->setDark(isDarkNow);
                  }
              )}
        {}

        void makeStage()
        {
            stage = std::make_unique<Stage>(Stage::Options{
                .canvasId = canvasId,
                .compose =
                    [this](Stage::Frame const& frame, SceneState& state)
                {
                    auto const turn =
                        calmQuery.matches() ? stillTurn : -widestTurn * std::cos(frame.time * turnsPerSecond);
                    composeLogo(state, {.width = frame.width, .height = frame.height}, pitch, turn);
                },
                .onAvailable =
                    [this](bool isAvailable)
                {
                    show(isAvailable);
                },
                .isDark = isDark.value(),
            });
            show(stage->isAvailable());
            stage->setStill(calmQuery.matches());
        }

        void show(bool isAvailable)
        {
            isDrawn.assignChecked(isAvailable);
            Nui::globalEventContext.executeActiveEventsImmediately();
        }
    };

    TurningLogo::TurningLogo(Nui::Observed<bool>& isDark)
        : impl_{std::make_unique<Implementation>(isDark)}
    {}
    TurningLogo::~TurningLogo() = default;
    TurningLogo::TurningLogo(TurningLogo&&) = default;
    TurningLogo& TurningLogo::operator=(TurningLogo&&) = default;

    Nui::ElementRenderer TurningLogo::operator()()
    {
        using namespace Nui::Attributes;
        using Nui::Elements::canvas;
        using Nui::Elements::div;

        // clang-format off
        return div{
            class_ = Nui::observe(impl_->isDrawn).generate([](bool isDrawn) -> std::string {
                return isDrawn ? "turning-logo turning-logo--drawn" : "turning-logo";
            }),
            "aria-hidden"_attr = "true",
            reference.onMaterialize([impl = impl_.get()](Nui::val element) {
                impl->element = element;
            })
        }(
            brandMarkSvg(),
            canvas{id = canvasId}()
        );
        // clang-format on
    }

    void TurningLogo::start()
    {
        if (impl_->element.isUndefined())
            return;
        impl_->visibilityObserver.emplace(
            impl_->element,
            [impl = impl_.get()](bool isInView)
            {
                if (isInView && !impl->stage)
                    impl->makeStage();
            }
        );
    }
}
