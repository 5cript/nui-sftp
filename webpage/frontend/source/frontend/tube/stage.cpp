#include <frontend/tube/stage.hpp>

#include <frontend/browser.hpp>
#include <frontend/tube/scene.hpp>
#include <frontend/tube/web_context.hpp>

#include <nui/frontend/api/resize_observer.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <emscripten/html5.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace NuiSftpPage::Tube
{
    namespace
    {
        constexpr double highestPixelRatio = 1.75;

        /**
         * @brief What a graphics card has to do, from everything to the least.
         */
        struct Effort
        {
            double resolution;
            float share;
        };
        constexpr std::array<Effort, 4u> efforts{
            Effort{1.0, 1.0f},
            Effort{0.8, 0.8f},
            Effort{0.62, 0.65f},
            Effort{0.48, 0.55f},
        };

        /**
         * @brief Counts slow frames and tells when it is time to ask for less.
         */
        class FrameWatch
        {
          public:
            bool isTooSlow(double milliseconds)
            {
                // A pause between two pictures is not a slow picture.
                if (milliseconds > longestFrame)
                    return false;
                ++frames_;
                if (milliseconds > slowFrame)
                    ++slowFrames_;
                if (frames_ < judgedFrames)
                    return false;
                auto const result = slowFrames_ * 2 > frames_;
                frames_ = 0;
                slowFrames_ = 0;
                return result;
            }

          private:
            static constexpr double longestFrame = 1000.0;
            static constexpr double slowFrame = 26.0;
            static constexpr int judgedFrames = 60;

            int frames_ = 0;
            int slowFrames_ = 0;
        };
    }

    struct Stage::Implementation
    {
        Options options;
        std::string selector;
        Nui::val canvas;
        std::unique_ptr<WebContext> context;
        std::unique_ptr<Scene> scene{};
        SceneState state{};
        FrameWatch frameWatch{};
        std::size_t effort = 0u;
        float time = 0.0f;
        double width = 0.0;
        double height = 0.0;
        double ratio = 1.0;
        std::optional<double> lastPicture{};
        std::optional<int> waitingFrame{};
        bool isDark;
        bool isStill = false;
        bool isVisible = false;
        std::optional<Nui::WebApi::ResizeObserver> sizeObserver{};
        std::optional<Browser::VisibilityObserver> visibilityObserver{};
        std::optional<Browser::EventListener> tabListener{};
        std::optional<Browser::EventListener> fontListener{};

        explicit Implementation(Options stageOptions)
            : options{std::move(stageOptions)}
            , selector{"#" + options.canvasId}
            , canvas{
                  Nui::val::global("document").call<Nui::val>("getElementById", options.canvasId),
              }
            , context{WebContext::create(
                  selector,
                  {
                      .onLost =
                          [this]()
                      {
                          loseContext();
                      },
                      .onRestored =
                          [this]()
                      {
                          makeScene();
                          schedule();
                      },
                  }
              )}
            , isDark{options.isDark}
        {
            if (!context)
                return;
            makeScene();
            if (!scene)
            {
                context.reset();
                return;
            }
            watchPage();
        }

        ~Implementation()
        {
            if (waitingFrame)
                emscripten_cancel_animation_frame(*waitingFrame);
            // The objects of the scene are deleted in their own context.
            if (context)
                context->activate();
            scene.reset();
        }
        Implementation(Implementation const&) = delete;
        Implementation& operator=(Implementation const&) = delete;
        Implementation(Implementation&&) = delete;
        Implementation& operator=(Implementation&&) = delete;

        void makeScene()
        {
            if (context->activate())
                scene = Scene::create();
            options.onAvailable(scene != nullptr);
        }

        void loseContext()
        {
            context->activate();
            scene.reset();
            lastPicture.reset();
            options.onAvailable(false);
        }

        void watchPage()
        {
            sizeObserver.emplace(
                [this](auto const&, auto const&)
                {
                    schedule();
                }
            );
            sizeObserver->observe(canvas);
            visibilityObserver.emplace(
                canvas,
                [this](bool isInView)
                {
                    isVisible = isInView;
                    lastPicture.reset();
                    schedule();
                }
            );
            auto const document = Nui::val::global("document");
            tabListener.emplace(
                document,
                "visibilitychange",
                [this](Nui::val)
                {
                    lastPicture.reset();
                    schedule();
                }
            );
            fontListener.emplace(
                document["fonts"],
                "loadingdone",
                [this](Nui::val)
                {
                    if (scene && context->activate())
                        scene->redrawGlyphs();
                    schedule();
                }
            );
        }

        void schedule()
        {
            if (waitingFrame || !isVisible || !scene || Nui::val::global("document")["hidden"].as<bool>())
                return;
            waitingFrame = emscripten_request_animation_frame(
                [](double now, void* self) -> bool
                {
                    static_cast<Implementation*>(self)->drawFrame(now);
                    return false;
                },
                this
            );
        }

        void fitCanvas()
        {
            width = canvas["clientWidth"].as<double>();
            height = canvas["clientHeight"].as<double>();
            auto const screenRatio = Nui::val::global("devicePixelRatio").as<double>();
            ratio = std::min(screenRatio, highestPixelRatio) * efforts[effort].resolution;
            auto const pixelWidth = std::max(1, static_cast<int>(std::lround(width * ratio)));
            auto const pixelHeight = std::max(1, static_cast<int>(std::lround(height * ratio)));
            // Setting the size clears the canvas, also when it stays the same.
            if (canvas["width"].as<int>() != pixelWidth || canvas["height"].as<int>() != pixelHeight)
            {
                canvas.set("width", pixelWidth);
                canvas.set("height", pixelHeight);
            }
        }

        void drawFrame(double now)
        {
            waitingFrame.reset();
            if (!scene || !isVisible || !context->activate())
                return;

            auto const milliseconds = lastPicture ? now - *lastPicture : 0.0;
            lastPicture = now;
            if (!isStill && effort + 1u < efforts.size() && frameWatch.isTooSlow(milliseconds))
                ++effort;
            fitCanvas();
            if (width < 1.0 || height < 1.0)
                return;

            constexpr double longestStep = 0.05;
            auto const elapsed = static_cast<float>(std::min(milliseconds / 1000.0, longestStep));
            if (!isStill)
                time += elapsed;
            options.compose(
                {
                    .elapsed = elapsed,
                    .time = time,
                    .width = static_cast<float>(width),
                    .height = static_cast<float>(height),
                },
                state
            );
            state.time = time;
            scene->draw(
                state,
                {
                    .width = canvas["width"].as<int>(),
                    .height = canvas["height"].as<int>(),
                    .pixelRatio = static_cast<float>(ratio),
                    .isDark = isDark,
                    .effort = efforts[effort].share,
                }
            );
            if (!isStill)
                schedule();
        }
    };

    Stage::Stage(Options options)
        : impl_{std::make_unique<Implementation>(std::move(options))}
    {}
    Stage::~Stage() = default;

    bool Stage::isAvailable() const
    {
        return impl_->scene != nullptr;
    }

    void Stage::setDark(bool isDark)
    {
        impl_->isDark = isDark;
        impl_->schedule();
    }

    void Stage::setStill(bool isStill)
    {
        impl_->isStill = isStill;
        impl_->lastPicture.reset();
        impl_->schedule();
    }

    void Stage::invalidate()
    {
        impl_->schedule();
    }
}
