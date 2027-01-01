#include <frontend/sections/walkthrough.hpp>

#include <frontend/app_demo/app_bridge.hpp>
#include <frontend/app_demo/tour.hpp>
#include <frontend/app_demo/tour_player.hpp>
#include <frontend/app_demo/window_layout.hpp>
#include <frontend/browser.hpp>
#include <frontend/icons.hpp>
#include <frontend/screenshot.hpp>

#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/utility/functions.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

namespace NuiSftpPage::Sections
{
    namespace
    {
        using namespace std::chrono_literals;

        enum class Stage
        {
            /** @brief Only a picture, nothing was loaded. */
            Picture,
            Loading,
            Running,
            Failed,
        };

        /** @brief Below this the app would be drawn too small to use, see walkthrough.css. */
        constexpr char const* wideQuery = "(min-width: 1280px)";

        /** @brief Above the steps once the section has the window for itself, the bar of the page is away then. */
        constexpr double upperMargin = 12.0;
        constexpr double lowerMargin = 12.0;
        /** @brief The border of .app-frame on both sides. */
        constexpr double borders = 2.0;

        constexpr std::chrono::milliseconds pollInterval{120};
        /** @brief Without a new byte for this long the download counts as failed. */
        constexpr std::chrono::milliseconds longestStall = 30s;
        /** @brief A slow computer needs a while to start the module after its last byte. */
        constexpr std::chrono::milliseconds longestStart = 90s;
        constexpr int downloaded = 99;
        constexpr int complete = 100;

        Nui::val support()
        {
            return Nui::val::global("nuiSftpAppFrame");
        }

        Nui::val browserWindow()
        {
            return Nui::val::global("window");
        }

        void update()
        {
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        void focus(Nui::val const& element)
        {
            auto options = Nui::val::object();
            options.set("preventScroll", true);
            element.call<void>("focus", options);
        }

        std::string sizeText(double bytes)
        {
            return fmt::format("Start (about {:.0f} MB)", std::max(1.0, bytes / 1.0e6));
        }

        std::string countText(std::ptrdiff_t done, std::size_t all)
        {
            return fmt::format("{} of {} done", done, all);
        }

        std::string queryOf(AppDemo::Target const& target)
        {
            return AppDemo::TourPlayer::queryOf(target);
        }

        /** @brief A picture of the app at the size of a tablet or of a phone, in one of the two themes. */
        Nui::ElementRenderer stepImage(AppDemo::TourStep const& step, std::string const& mode)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            // Made by take_app_pictures.mjs, two pixels for every one of the app.
            constexpr int pixelWidth = 2240;
            constexpr int pixelHeight = 1440;
            constexpr int phonePixelWidth = 1040;
            constexpr int phonePixelHeight = 1560;
            constexpr char const* base = NUI_SFTP_WEBPAGE_SCREENSHOT_BASE;

            // clang-format off
            return picture{class_ = fmt::format("screenshot__image screenshot__image--{}", mode)}(
                source{
                    "media"_attr = "(max-width: 640px)",
                    "srcset"_attr = fmt::format("{}/walkthrough-{}-phone-{}.webp", base, step.name, mode),
                    width = phonePixelWidth,
                    height = phonePixelHeight,
                }(),
                img{
                    // Before src, or the browser loads the hidden picture as well.
                    "loading"_attr = "lazy",
                    src = fmt::format("{}/walkthrough-{}-{}.webp", base, step.name, mode),
                    alt = step.pictureDescription,
                    width = pixelWidth,
                    height = pixelHeight,
                    "decoding"_attr = "async",
                    "draggable"_attr = "false",
                }()
            );
            // clang-format on
        }

        Nui::ElementRenderer stepPicture(AppDemo::TourStep const& step)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            return span{class_ = "screenshot"}(stepImage(step, "dark"), stepImage(step, "light"));
        }

        /** @brief What a visitor reads when the pointer did not find something. */
        std::string noticeFor(AppDemo::Target const& missing)
        {
            if (missing.text.empty())
                return "The demonstration stopped: a part of the window that this step needs is missing.";
            if (missing.column < 0)
                return fmt::format("The demonstration stopped: \"{}\" is missing in the window.", missing.text);
            return fmt::format(
                "The demonstration stopped: \"{}\" is missing in the {} column.",
                missing.text,
                missing.column == 0 ? "left" : "right"
            );
        }
    }

    struct Walkthrough::Implementation
    {
        Nui::Observed<bool> const* isDark;
        std::vector<AppDemo::TourStep> steps{AppDemo::tourSteps()};
        std::vector<Nui::Observed<bool>> isDone = std::vector<Nui::Observed<bool>>(steps.size());
        Nui::Observed<std::size_t> current{0u};
        Nui::Observed<std::string> doneCount{countText(0, steps.size())};
        /** @brief The step the pointer shows, the number of steps when it shows none. */
        Nui::Observed<std::size_t> showing{steps.size()};
        Nui::Observed<Stage> stage{Stage::Picture};
        Nui::Observed<std::string> startText{"Start"};
        Nui::Observed<int> loaded{0};
        /** @brief Why the pointer stopped, empty most of the time. */
        Nui::Observed<std::string> notice{};
        Nui::Observed<std::string> windowSize{};
        Nui::Observed<std::string> scaling{};
        /** @brief The steps are as wide as the window below them. */
        Nui::Observed<std::string> controlsSize{};
        Nui::Observed<std::string> layoutName{};
        double explorerShare{0.6};
        /** @brief The simulated server saw the step while the pointer showed it. */
        bool wasReached{false};
        bool isLayoutPicked{false};
        /** @brief Counts the starts, answers of an earlier one are ignored. */
        unsigned attempt{0u};
        std::chrono::milliseconds sinceProgress{0};

        Nui::val frame{Nui::val::undefined()};
        Nui::val live{Nui::val::undefined()};
        Nui::val controls{Nui::val::undefined()};
        Nui::val appWindow{Nui::val::undefined()};
        Nui::val startButton{Nui::val::undefined()};
        Nui::val loadingStatus{Nui::val::undefined()};
        Nui::val showButton{Nui::val::undefined()};
        Browser::Timer focusLater{};
        Nui::val resizeObserver{Nui::val::undefined()};
        Nui::val poll{Nui::val::undefined()};
        std::unique_ptr<AppDemo::AppBridge> bridge{};
        AppDemo::TourPlayer player{};
        Browser::MediaQuery isWide{
            wideQuery,
            [this](bool matches)
            {
                if (matches)
                    askForSize();
            },
        };
        Browser::EventListener windowResized{
            browserWindow(),
            "resize",
            [this](Nui::val)
            {
                placeWindow();
                update();
            },
        };
        Nui::ListenRemover<Nui::Observed<bool>> themeListener{};

        explicit Implementation(Nui::Observed<bool> const& pageIsDark)
            : isDark{&pageIsDark}
            , themeListener{Nui::smartListen(
                  *isDark,
                  [this](bool)
                  {
                      followTheme();
                      return true;
                  }
              )}
        {
            if (isWide.matches())
                askForSize();
        }

        ~Implementation()
        {
            stopPolling();
            if (!resizeObserver.isUndefined())
                resizeObserver.call<void>("disconnect");
        }

        void askForSize()
        {
            if (startText.value() != "Start")
                return;
            support()
                .call<Nui::val>("transferSize")
                .call<Nui::val>(
                    "then",
                    Nui::bind(
                        [this](Nui::val bytes)
                        {
                            startText = sizeText(bytes.as<double>());
                            update();
                        },
                        std::placeholders::_1
                    ),
                    // Without a size the button only says Start.
                    Nui::bind([](Nui::val) {}, std::placeholders::_1)
                );
        }

        /** @brief Follows the width of the page and the height of the steps, the window gets what is left. */
        void watchSize()
        {
            resizeObserver =
                Nui::val::global("ResizeObserver")
                    .new_(
                        Nui::bind(
                            [this](Nui::val)
                            {
                                placeWindow();
                                update();
                            },
                            std::placeholders::_1
                        )
                    );
            resizeObserver.call<void>("observe", controls);
        }

        void placeWindow()
        {
            if (live.isUndefined() || controls.isUndefined())
                return;
            const auto width = live["clientWidth"].as<double>() - borders;
            if (width <= 0.0)
                return;
            const auto height = browserWindow()["innerHeight"].as<double>() - upperMargin - lowerMargin - borders -
                controls["offsetHeight"].as<double>();
            const auto placed = AppDemo::placeWindow(width, height);
            explorerShare = placed.layout.explorerShare;
            layoutName.assignChecked(placed.layout.name);
            windowSize.assignChecked(
                fmt::format(
                    "width: {:.2f}px; height: {:.2f}px;",
                    placed.layout.width * placed.scale,
                    placed.layout.height * placed.scale
                )
            );
            controlsSize.assignChecked(fmt::format("width: {:.2f}px;", placed.layout.width * placed.scale + borders));
            scaling.assignChecked(
                fmt::format(
                    "width: {}px; height: {}px; scale: {:.5f};", placed.layout.width, placed.layout.height, placed.scale
                )
            );
        }

        void start()
        {
            if (stage.value() == Stage::Loading)
                return;
            player.stop();
            stopPolling();
            bridge.reset();
            loaded = 0;
            notice = "";
            sinceProgress = 0ms;
            isLayoutPicked = false;
            stage = Stage::Loading;
            const auto started = ++attempt;
            const auto isCurrent = [this, started]()
            {
                return started == attempt && stage.value() == Stage::Loading;
            };
            poll = Nui::val::global("setInterval")(
                Nui::bind(
                    [this]()
                    {
                        checkProgress();
                        update();
                    }
                ),
                static_cast<int>(pollInterval.count())
            );
            const auto startsDark = isDark->value();
            support()
                .call<Nui::val>("openApplication", frame)
                .call<Nui::val>(
                    "then",
                    Nui::bind(
                        [this, startsDark, isCurrent](Nui::val languages)
                        {
                            if (isCurrent())
                                connect(languages.as<std::string>(), startsDark);
                        },
                        std::placeholders::_1
                    ),
                    Nui::bind(
                        [this, isCurrent](Nui::val)
                        {
                            if (!isCurrent())
                                return;
                            fail();
                            update();
                        },
                        std::placeholders::_1
                    )
                );
        }

        void stopPolling()
        {
            if (!poll.isUndefined())
                Nui::val::global("clearInterval")(std::exchange(poll, Nui::val::undefined()));
        }

        void fail()
        {
            stopPolling();
            const auto hasFocus = isFocusInWindow();
            stage = Stage::Failed;
            update();
            if (hasFocus)
                focus(startButton);
        }

        bool isFocusInWindow() const
        {
            return appWindow.call<bool>("contains", Nui::val::global("document")["activeElement"]);
        }

        void connect(std::string languages, bool startsDark)
        {
            bridge = std::make_unique<AppDemo::AppBridge>(
                frame,
                std::move(languages),
                AppDemo::AppBridge::Appearance{.isDark = startsDark, .explorerShare = explorerShare},
                AppDemo::AppBridge::Callbacks{
                    .reached = [this](AppDemo::Milestone milestone)
                    {
                        reached(milestone);
                        update();
                    },
                }
            );
            support().call<void>(
                "watchInput",
                frame,
                Nui::bind(
                    [this]()
                    {
                        player.stop();
                        update();
                    }
                ),
                Nui::bind(
                    [this]()
                    {
                        focus(showButton);
                    }
                )
            );
        }

        void checkProgress()
        {
            const auto progress = bridge ? static_cast<int>(support().call<double>("progress", frame)) : 0;
            sinceProgress = progress == loaded.value() ? sinceProgress + pollInterval : 0ms;
            if (progress < 0 || sinceProgress > (progress == downloaded ? longestStart : longestStall))
                return fail();
            loaded = std::min(progress, downloaded);
            if (progress != complete || !pickLayout())
                return;
            stopPolling();
            const auto hasFocus = isFocusInWindow();
            stage = Stage::Running;
            followTheme();
            update();
            if (hasFocus)
                focus(showButton);
        }

        /**
         * @brief Selects the layout of this page in the toolbar, still behind the picture. The app starts with its
         *        default layout.
         *
         * @return True once it is selected.
         */
        bool pickLayout()
        {
            if (isLayoutPicked)
                return true;
            const std::string click{"click"};
            isLayoutPicked = support().call<bool>("act", frame, click, queryOf(AppDemo::layoutOption()));
            if (!isLayoutPicked)
                support().call<bool>("act", frame, click, queryOf(AppDemo::layoutSelect()));
            return false;
        }

        void followTheme()
        {
            if (stage.value() != Stage::Running)
                return;
            const std::string wanted{isDark->value() ? "dark" : "light"};
            if (support().call<std::string>("mode", frame) != wanted)
                support().call<void>("switchMode", frame);
        }

        void reached(AppDemo::Milestone milestone)
        {
            for (std::size_t index = 0u; index != steps.size(); ++index)
            {
                if (steps[index].milestone != milestone)
                    continue;
                wasReached = wasReached || showing.value() == index;
                if (isDone[index].value())
                    continue;
                isDone[index] = true;
                doneCount = countText(
                    std::ranges::count_if(
                        isDone,
                        [](auto const& done)
                        {
                            return done.value();
                        }
                    ),
                    steps.size()
                );
                // What was just done by hand leads on to the next step, a pointer that is at work is not overtaken.
                if (current.value() == index && !player.isPlaying())
                    selectNext();
            }
        }

        void select(std::size_t index)
        {
            notice = "";
            current = index;
        }

        void selectNext()
        {
            for (std::size_t offset = 1u; offset != steps.size(); ++offset)
            {
                const auto index = (current.value() + offset) % steps.size();
                if (!isDone[index].value())
                    return select(index);
            }
        }

        /**
         * @brief Scrolls so that the steps and the window are visible. In a low browser window the steps stay at the
         * top and cover the upper end of the app.
         */
        void bringIntoView()
        {
            const auto innerHeight = browserWindow()["innerHeight"].as<double>();
            const auto top = Browser::boxOf(live).top;
            const auto shown = Browser::boxOf(appWindow);
            const auto lowest = innerHeight - lowerMargin;
            if (top >= upperMargin && shown.bottom() <= lowest)
                return;
            browserWindow().call<void>("scrollBy", 0.0, top - upperMargin);
        }

        void show(std::size_t index)
        {
            if (stage.value() != Stage::Running)
                return;
            if (showing.value() == index)
                return player.stop();
            bringIntoView();
            auto actions = AppDemo::completeActions(steps[index]);
            if (!bridge->isTerminalBusy())
                std::erase_if(
                    actions,
                    [](AppDemo::TourAction const& action)
                    {
                        return action.kind == AppDemo::TourAction::Kind::Interrupt;
                    }
                );
            // The page scrolls to the window first, a focused element in it would stop that.
            actions.insert(
                actions.begin(), {.kind = AppDemo::TourAction::Kind::Pause, .pause = std::chrono::milliseconds{600}}
            );
            notice = "";
            player.play(
                frame,
                std::move(actions),
                [this, index](AppDemo::TourPlayer::Outcome outcome, AppDemo::Target const& missing)
                {
                    ended(index, outcome, missing);
                }
            );
            wasReached = false;
            showing = index;
        }

        void ended(std::size_t index, AppDemo::TourPlayer::Outcome outcome, AppDemo::Target const& missing)
        {
            using Outcome = AppDemo::TourPlayer::Outcome;
            showing = steps.size();
            if (outcome == Outcome::GaveUp)
                notice = noticeFor(missing);
            else if (outcome == Outcome::Finished && !wasReached && !isDone[index].value())
                notice = noticeFor({});
            if (outcome == Outcome::Finished && current.value() == index && isDone[index].value())
                selectNext();
            // The terminal keeps the Tab key, so the keyboard could not get on to the next step.
            if (outcome != Outcome::Stopped && isFocusInWindow())
                focusLater.start(
                    0ms,
                    [this]()
                    {
                        focus(showButton);
                    }
                );
        }

        Nui::ElementRenderer stepButton(std::size_t index);
        Nui::ElementRenderer stepPanel(std::size_t index);
        Nui::ElementRenderer stepText(std::size_t index);
        Nui::ElementRenderer window();
        Nui::ElementRenderer coverControls();
        Nui::ElementRenderer pictures();
    };

    Walkthrough::Walkthrough(Nui::Observed<bool> const& isDark)
        : impl_{std::make_unique<Implementation>(isDark)}
    {}
    Walkthrough::~Walkthrough() = default;

    void Walkthrough::start()
    {
        impl_->placeWindow();
        update();
    }

    Nui::ElementRenderer Walkthrough::Implementation::stepButton(std::size_t index)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        // clang-format off
        return li{
            class_ = Nui::observe(current, isDone[index]).generate([index](std::size_t shown, bool done) {
                return fmt::format(
                    "walkthrough__step{}{}",
                    shown == index ? " walkthrough__step--current" : "",
                    done ? " walkthrough__step--done" : ""
                );
            })
        }(
            button{
                type = "button",
                "aria-pressed"_attr = Nui::observe(current).generate([index](std::size_t shown) -> std::string {
                    return shown == index ? "true" : "false";
                }),
                onClick = [this, index]() {
                    select(index);
                }
            }(
                span{class_ = "walkthrough__number"}(
                    Nui::observe(isDone[index]),
                    [this, index]() -> Nui::ElementRenderer {
                        if (isDone[index].value())
                            return icon(Icon::Check);
                        return span{}(fmt::format("{}", index + 1u));
                    }
                ),
                span{}(steps[index].title),
                span{class_ = "visually-hidden"}(
                    Nui::observe(isDone[index]).generate([](bool done) -> std::string {
                        return done ? "done" : "";
                    })
                )
            )
        );
        // clang-format on
    }

    Nui::ElementRenderer Walkthrough::Implementation::stepText(std::size_t index)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        if (notice.value().empty())
            return div{}(h3{}(steps[index].title), p{}(steps[index].text));
        // clang-format off
        return div{class_ = "walkthrough__notice"}(
            p{}(notice.value()),
            button{
                class_ = "button button--glass",
                type = "button",
                onClick = [this]() {
                    start();
                    update();
                    focus(showButton);
                }
            }("Reset the window")
        );
        // clang-format on
    }

    Nui::ElementRenderer Walkthrough::Implementation::stepPanel(std::size_t index)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        // clang-format off
        return div{class_ = "walkthrough__panel"}(
            div{class_ = "walkthrough__text"}(
                Nui::observe(notice),
                [this, index]() -> Nui::ElementRenderer {
                    return stepText(index);
                }
            ),
            span{class_ = "walkthrough__done-count"}(doneCount),
            button{
                class_ = "button button--action walkthrough__show",
                type = "button",
                reference.onMaterialize([this](Nui::val element) {
                    showButton = element;
                }),
                disabled = Nui::observe(stage).generate([](Stage shown) {
                    return shown == Stage::Loading;
                }),
                onClick = [this, index]() {
                    if (stage.value() == Stage::Running)
                        return show(index);
                    bringIntoView();
                    start();
                }
            }(
                Nui::observe(stage, showing).generate([index](Stage shownStage, std::size_t shown) -> std::string {
                    if (shownStage != Stage::Running)
                        return "Start";
                    return shown == index ? "Stop" : fmt::format("Show step {}", index + 1u);
                })
            )
        );
        // clang-format on
    }

    Nui::ElementRenderer Walkthrough::Implementation::coverControls()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        const auto shownStage = stage.value();
        if (shownStage == Stage::Running)
            return Nui::nil();

        // clang-format off
        if (shownStage == Stage::Loading)
            return div{
                class_ = "walkthrough__loading glass",
                role = "status",
                "tabindex"_attr = "-1",
                // The button that started it is gone, the focus stays in the section.
                reference.onMaterialize([this](Nui::val element) {
                    loadingStatus = element;
                })
            }(
                span{}(Nui::observe(loaded).generate([](int percent) -> std::string {
                    return percent < downloaded ? fmt::format("Loading {} %", percent) : "Starting the app";
                })),
                div{class_ = "walkthrough__progress"}(
                    div{style = Nui::observe(loaded).generate([](int percent) {
                        return fmt::format("width: {}%;", percent);
                    })}()
                )
            );
        const auto hasFailed = shownStage == Stage::Failed;
        return div{class_ = "walkthrough__start"}(
            hasFailed
                ? p{class_ = "glass", role = "alert"}("The app could not be loaded.")
                : Nui::ElementRenderer{Nui::nil()},
            button{
                class_ = "button button--action",
                type = "button",
                reference.onMaterialize([this](Nui::val element) {
                    startButton = element;
                }),
                onClick = [this]() {
                    bringIntoView();
                    start();
                    update();
                    focus(loadingStatus);
                }
            }(hasFailed ? Nui::ElementRenderer{span{}("Try again")} : Nui::ElementRenderer{span{}(startText)}),
            hasFailed
                ? Nui::ElementRenderer{Nui::nil()}
                : p{class_ = "glass"}("Each of the six steps can be done by hand, or a pointer shows it.")
        );
        // clang-format on
    }

    Nui::ElementRenderer Walkthrough::Implementation::window()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{class_ = "walkthrough__window"}(
            div{
                class_ = "app-frame",
                style = windowSize,
                reference.onMaterialize([this](Nui::val element) {
                    appWindow = element;
                })
            }(
                div{class_ = "app-frame__scaled", style = scaling}(
                    iframe{
                        "title"_attr = "NuiSftp with a simulated server",
                        "tabindex"_attr = Nui::observe(stage).generate([](Stage shown) -> std::string {
                            return shown == Stage::Running ? "0" : "-1";
                        }),
                        reference.onMaterialize([this](Nui::val element) {
                            frame = element;
                        })
                    }(),
                    player.pointer()
                ),
                div{
                    class_ = Nui::observe(stage).generate([](Stage shown) -> std::string {
                        return shown == Stage::Running ? "app-frame__cover app-frame__cover--gone"
                                                       : "app-frame__cover";
                    })
                }(
                    div{class_ = "app-frame__picture"}(
                        Nui::observe(layoutName),
                        [this]() -> Nui::ElementRenderer {
                            if (layoutName.value().empty())
                                return Nui::nil();
                            return screenshot(
                                "walkthrough-window-" + layoutName.value(),
                                "The window of the app with a session on demo-server."
                            );
                        }
                    ),
                    div{class_ = "app-frame__controls"}(
                        Nui::observe(stage),
                        [this]() -> Nui::ElementRenderer {
                            return coverControls();
                        }
                    )
                )
            ),
            p{
                class_ = "walkthrough__hint"
            }("The F6 key moves the keyboard focus from the window to the steps.")
        );
        // clang-format on
    }

    Nui::ElementRenderer Walkthrough::Implementation::pictures()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        std::vector<Nui::ElementRenderer> items{};
        for (auto const& step : steps)
        {
            // clang-format off
            items.push_back(
                li{}(
                    h3{}(step.title),
                    p{}(step.text),
                    stepPicture(step)
                )
            );
            // clang-format on
        }
        return ol{class_ = "walkthrough__pictures"}(std::move(items));
    }

    Nui::ElementRenderer Walkthrough::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::section;

        std::vector<Nui::ElementRenderer> stepButtons{};
        for (std::size_t index = 0u; index != impl_->steps.size(); ++index)
            stepButtons.push_back(impl_->stepButton(index));

        // clang-format off
        return section{class_ = "section walkthrough", id = "walkthrough"}(
            div{class_ = "section__head"}(
                h2{}("A session, step by step"),
                p{class_ = "walkthrough__about"}(
                    "This is the frontend of the app, running in this page. The server behind it is simulated, and "
                    "nothing is sent anywhere."
                )
            ),
            div{
                class_ = "walkthrough__live",
                "data-needs-screen"_attr = "true",
                reference.onMaterialize([this](Nui::val element) {
                    impl_->live = element;
                })
            }(
                div{
                    class_ = "walkthrough__controls",
                    style = impl_->controlsSize,
                    reference.onMaterialize([this](Nui::val element) {
                        impl_->controls = element;
                        impl_->watchSize();
                    })
                }(
                    ol{class_ = "walkthrough__steps"}(std::move(stepButtons)),
                    div{
                        class_ = "walkthrough__current",
                        "aria-live"_attr = "polite"
                    }(
                        Nui::observe(impl_->current),
                        [this]() -> Nui::ElementRenderer {
                            return impl_->stepPanel(impl_->current.value());
                        }
                    )
                ),
                impl_->window()
            ),
            impl_->pictures()
        );
        // clang-format on
    }
}
