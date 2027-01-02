#include <frontend/sections/hero.hpp>

#include <frontend/browser.hpp>
#include <frontend/icons.hpp>
#include <frontend/links.hpp>
#include <frontend/opening/excerpts.hpp>
#include <frontend/opening/file_shelves.hpp>
#include <frontend/opening/flat_tube.hpp>
#include <frontend/opening/operation_row.hpp>
#include <frontend/opening/ride_schedule.hpp>
#include <frontend/opening/transfer_runs.hpp>
#include <frontend/tube/ride.hpp>
#include <frontend/tube/stage.hpp>

#include <version.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/api/resize_observer.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/fragment.hpp>
#include <nui/frontend/val.hpp>

#include <emscripten/html5.h>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>

namespace NuiSftpPage::Sections
{
    namespace
    {
        using namespace std::chrono_literals;

        constexpr char const* canvasId = "opening-tube";

        /**
         * @brief How the section is laid out. The style sheet has the same limits.
         */
        constexpr char const* tallLayout = "(max-width: 760px), (max-width: 1000px) and (orientation: portrait)";
        constexpr char const* phoneLayout = "(max-width: 760px)";
        constexpr char const* narrowLayout = "(max-width: 1180px)";

        /**
         * @brief What is said about each excerpt, in the order in which they pass by.
         */
        std::array<std::string, 4u> const& rideTexts()
        {
            static std::array<std::string, 4u> const texts{{
                "Each terminal is a channel of the same SSH connection. The server sets how many can be open.",
                "The file explorer shows one side or two: local files, files on the server, or both next to each "
                "other.",
                "File transfers run on that connection as well, several at a time.",
                "Commands that are needed often can be saved as snippets, with placeholders for the parts that change.",
            }};
            return texts;
        }

        // The progress of the camera at which the first screen has left and the words of the ride are there.
        constexpr float firstScreenGone = 0.085f;
        constexpr float wordsComeFrom = 0.155f;
        constexpr float wordsGoFrom = 0.72f;
        constexpr float wordsTake = 0.045f;

        Nui::ElementRenderer words()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return fragment(
                h1{}("A modern SFTP & FTP workbench"),
                p{class_ = "hero__lead"}(
                    "Terminals and file transfers share one SSH connection, and FTP servers open in the same file view."
                ),
                div{class_ = "hero__actions"}(
                    a{class_ = "button button--action", href = "#download"}(
                        icon(Icon::Download),
                        span{}("Download")
                    ),
                    a{class_ = "button button--glass", href = Links::repository}(
                        icon(Icon::Github),
                        span{}("View source")
                    )
                ),
                p{class_ = "hero__facts"}(
                    fmt::format(
                        "Version {} for Windows, Linux and macOS. Free and open source, MIT license.",
                        VERSION_NON_DIRTY
                    )
                )
            );
            // clang-format on
        }

        Nui::ElementRenderer rideTitle()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "ride__title"}(
                h2{}("Shells and transfers on one connection"),
                p{class_ = "ride__hint"}("These parts of the app can be tried out.")
            );
            // clang-format on
        }

        Nui::ElementRenderer hint()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            return p{class_ = "hero__hint"}(
                span{class_ = "hero__hint-mouse"}(
                    "Files can be dragged to the other side, or sent with a click."
                ),
                span{class_ = "hero__hint-touch"}(
                    "Files can be dragged to the other side, or sent with a tap."
                )
            );
            // clang-format on
        }
    }

    struct Hero::Implementation
    {
        Nui::Observed<bool>& isDark;
        /**
         * @brief Whether scrolling rides through the tube. Without that the section is as high as its content.
         */
        Nui::Observed<bool> isRiding{true};
        Nui::Observed<bool> isDrawn{true};
        Nui::Observed<int> shownText{0};
        bool isCalm = false;
        /**
         * @brief How far the picture is, a share of the way. It follows the page.
         */
        float scrolled = 0.0f;
        /**
         * @brief How far the page is.
         */
        float pageScrolled = 0.0f;
        /**
         * @brief How much higher than the window the first screen is. Its upper end is out of view during the ride.
         */
        float excess = 0.0f;
        float pointerX = 0.0f;
        float pointerY = 0.0f;
        float pointerGoalX = 0.0f;
        float pointerGoalY = 0.0f;
        bool isMeasured = false;
        /**
         * @brief The first picture with the first screen moved aside takes long as well, see Opening::Excerpts.
         */
        unsigned framesToPrepare = 12u;

        Nui::val section{Nui::val::undefined()};
        /**
         * @brief What stays on the screen during the ride.
         */
        Nui::val pinned{Nui::val::undefined()};
        Nui::val canvas{Nui::val::undefined()};
        Nui::val firstScreen{Nui::val::undefined()};
        Nui::val wordsElement{Nui::val::undefined()};
        Nui::val rideElement{Nui::val::undefined()};
        Nui::val rideWords{Nui::val::undefined()};

        Tube::Ride ride{};
        Opening::RideSchedule schedule{Opening::Excerpts::count()};
        Opening::Excerpts excerpts{};
        Opening::OperationRow operation{};
        Opening::FlatTube flatTube{};
        Opening::TransferRuns transfers;
        Opening::FileShelves shelves;
        std::unique_ptr<Tube::Stage> stage{};
        std::optional<int> waitingFrame{};
        std::optional<double> lastFrame{};

        Browser::MediaQuery calmQuery;
        Browser::MediaQuery tallQuery;
        Browser::MediaQuery phoneQuery;
        Browser::MediaQuery narrowQuery;
        std::optional<Nui::WebApi::ResizeObserver> sizeObserver{};
        std::optional<Browser::EventListener> pointerListener{};
        Nui::ListenRemover<Nui::Observed<bool>> themeListener;

        explicit Implementation(Nui::Observed<bool>& isDarkTheme)
            : isDark{isDarkTheme}
            , transfers{{
                  .onProgress =
                      [this](double share, double bytesPerSecond)
                  {
                      operation.advance(share, bytesPerSecond);
                  },
                  .onArrive =
                      [this](Opening::Shipment const& shipment)
                  {
                      shelves.arrive(shipment);
                  },
              }}
            , shelves{
                  [this]()
                  {
                      return transfers.hasRoom();
                  },
                  [this](Opening::Shipment const& shipment)
                  {
                      operation.start(shipment);
                      transfers.add(shipment, isFlying());
                      animate();
                  },
              }
            , calmQuery{
                  Browser::reducedMotion,
                  [this](bool matches)
                  {
                      isCalm = matches;
                      applyMode();
                  },
              }
            , tallQuery{tallLayout, [this](bool) { layOut(); }}
            , phoneQuery{phoneLayout, [this](bool) { layOut(); }}
            , narrowQuery{narrowLayout, [this](bool) { layOut(); }}
            , themeListener{Nui::smartListen(
                  isDarkTheme,
                  [this](bool isDarkNow)
                  {
                      if (stage)
                          stage->setDark(isDarkNow);
                  }
              )}
        {
            isCalm = calmQuery.matches();
            isRiding = !isCalm;
            chooseCapacity();
        }

        ~Implementation()
        {
            if (waitingFrame)
                emscripten_cancel_animation_frame(*waitingFrame);
        }
        Implementation(Implementation const&) = delete;
        Implementation& operator=(Implementation const&) = delete;
        Implementation(Implementation&&) = delete;
        Implementation& operator=(Implementation&&) = delete;

        bool isFlying() const
        {
            return isRiding.value();
        }

        void chooseCapacity()
        {
            constexpr std::size_t wide = 6u;
            constexpr std::size_t narrow = 4u;
            constexpr std::size_t phone = 2u;
            if (phoneQuery.matches())
                shelves.setCapacity(phone);
            else
                shelves.setCapacity(narrowQuery.matches() && !tallQuery.matches() ? narrow : wide);
        }

        void layOut()
        {
            chooseCapacity();
            Nui::globalEventContext.executeActiveEventsImmediately();
            remeasure();
        }

        void start()
        {
            stage = std::make_unique<Tube::Stage>(Tube::Stage::Options{
                .canvasId = canvasId,
                .compose =
                    [this](Tube::Stage::Frame const& frame, Tube::SceneState& state)
                {
                    compose(frame, state);
                },
                .onAvailable =
                    [this](bool isAvailable)
                {
                    isDrawn.assignChecked(isAvailable);
                    applyMode();
                },
                .isDark = isDark.value(),
            });
            isDrawn.assignChecked(stage->isAvailable());
            applyMode();
            watchPage();
            showByItself();
        }

        void applyMode()
        {
            isRiding.assignChecked(!isCalm && isDrawn.value());
            Nui::globalEventContext.executeActiveEventsImmediately();
            if (stage)
                stage->setStill(!isRiding.value());
            if (!isRiding.value())
                resetRide();
            remeasure();
        }

        void watchPage()
        {
            sizeObserver.emplace(
                [this](auto const&, auto const&)
                {
                    remeasure();
                }
            );
            for (
                auto const& element :
                {firstScreen,
                    wordsElement,
                    shelves.element(Opening::Side::Local),
                    shelves.element(Opening::Side::Remote)}
            )
                sizeObserver->observe(element);

            auto const window = Nui::val::global("window");
            pointerListener.emplace(
                window,
                "pointermove",
                [this](Nui::val event)
                {
                    if (event["pointerType"].as<std::string>() != "mouse")
                        return;
                    auto const width = Nui::val::global("innerWidth").as<double>();
                    auto const height = Nui::val::global("innerHeight").as<double>();
                    pointerGoalX = static_cast<float>(event["clientX"].as<double>() / width * 2.0 - 1.0);
                    pointerGoalY = static_cast<float>(1.0 - event["clientY"].as<double>() / height * 2.0);
                }
            );
        }

        // Once, for a visitor who has not touched anything.
        void showByItself()
        {
            Browser::callLater(
                1700ms,
                [this]()
                {
                    constexpr double nearTop = 60.0;
                    auto const isHidden = Nui::val::global("document")["hidden"].as<bool>();
                    if (isCalm || isHidden || Nui::val::global("scrollY").as<double>() > nearTop)
                        return;
                    shelves.sendUnasked("index.html");
                    Nui::globalEventContext.executeActiveEventsImmediately();
                }
            );
        }

        void remeasure()
        {
            isMeasured = false;
            if (!stage)
                return;
            // Right away: without a picture to draw the rest waits, and the sections below have their place already.
            fitHeight();
            if (isDrawn.value())
                stage->invalidate();
            else
                measure();
        }

        // The tube follows the layout of the page: its ends stand above the two sides.
        void measure()
        {
            auto const local = shelves.element(Opening::Side::Local);
            auto const remote = shelves.element(Opening::Side::Remote);
            if (canvas.isUndefined() || local.isUndefined() || remote.isUndefined())
                return;
            isMeasured = true;
            // The first screen is moved aside during the ride.
            auto style = firstScreen["style"];
            auto const transform = style["transform"];
            style.set("transform", std::string{"none"});
            auto const room = Browser::boxOf(firstScreen);
            auto const localBox = Browser::boxOf(local);
            auto const remoteBox = Browser::boxOf(remote);
            auto const wordsBox = Browser::boxOf(wordsElement);
            style.set("transform", transform);

            auto const isTall = tallQuery.matches();
            auto const isPhone = phoneQuery.matches();
            auto const wideRadius = std::clamp(room.height * 0.046, 26.0, 50.0);
            auto const radius = isTall ? (isPhone ? 15.0 : 28.0) : wideRadius;
            // An arrowhead hangs below the end of the tube.
            auto const end = std::min(localBox.top, remoteBox.top) - room.top - (isPhone ? 12.0 : 20.0) - radius * 2.8;
            constexpr double belowNavigation = 96.0;
            auto const top =
                isTall ? wordsBox.bottom() - room.top + (isPhone ? 20.0 : 32.0) + radius : belowNavigation + radius;
            constexpr double shortest = 60.0;
            Tube::Outline const outline{
                .left = static_cast<float>(localBox.middle() - room.left),
                .right = static_cast<float>(remoteBox.middle() - room.left),
                .bottom = static_cast<float>(end),
                .top = static_cast<float>(std::min(top, end - shortest)),
                .radius = static_cast<float>(radius),
            };
            ride.setOutline(
                outline,
                {
                    .width = canvas["clientWidth"].as<float>(),
                    .height = canvas["clientHeight"].as<float>(),
                }
            );
            if (isRiding.value())
                measureRide();
            if (!isDrawn.value())
            {
                flatTube.draw(outline);
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        }

        void measureRide()
        {
            schedule.setWay(Browser::boxOf(section).height - Browser::boxOf(pinned).height);
            excess = std::max(
                0.0f,
                pinned["offsetHeight"].as<float>() -
                    Nui::val::global("document")["documentElement"]["clientHeight"].as<float>()
            );

            // The excerpts have the room between the navigation and the words, in a low window the one beside the
            // words.
            constexpr float navigation = 92.0f;
            constexpr float margin = 16.0f;
            auto const width = canvas["clientWidth"].as<float>();
            auto const wordsLeft = rideWords["offsetLeft"].as<float>();
            auto const wordsTop = rideWords["offsetTop"].as<float>();
            auto const wordsEnd = wordsLeft + rideWords["offsetWidth"].as<float>();
            auto const isBeside = wordsEnd < width * 0.5f;
            // On a very wide window they stay near the words.
            constexpr float widest = 1640.0f;
            auto const narrowestEdge = phoneQuery.matches() ? margin / 2.0f : std::min(wordsLeft, 3.0f * margin);
            auto const edge = std::max(narrowestEdge, (width - widest) / 2.0f);
            auto const left = isBeside ? wordsEnd + 2.0f * margin : edge;
            auto const right = width - (isBeside ? wordsLeft : edge);
            auto const bottom = isBeside ? pinned["offsetHeight"].as<float>() - margin : wordsTop - 1.5f * margin;
            auto const top = excess + navigation;
            excerpts.setRoom({.left = left, .top = top, .width = right - left, .height = bottom - top});
            Nui::globalEventContext.executeActiveEventsImmediately();
        }

        // Nothing is cut off in a low window or with large letters. The ride starts once the first screen was seen.
        void fitHeight()
        {
            constexpr char const* property = "--least-height";
            auto style = section["style"];
            style.call<void>("removeProperty", std::string{property});
            auto const needed = firstScreen["offsetHeight"].as<int>();
            if (needed > Nui::val::global("innerHeight").as<int>())
                style.call<void>("setProperty", std::string{property}, fmt::format("{}px", needed));
        }

        // 1 when the section begins to leave.
        float measureScrolled() const
        {
            auto const track = Browser::boxOf(section);
            auto const room = Browser::boxOf(pinned);
            auto const way = track.height - room.height;
            return way > 0.0 ? static_cast<float>(std::clamp((room.top - track.top) / way, 0.0, 1.0)) : 0.0f;
        }

        void compose(Tube::Stage::Frame const& frame, Tube::SceneState& state)
        {
            Tube::ViewSize const view{.width = frame.width, .height = frame.height};
            if (!isMeasured)
                measure();
            if (isRiding.value())
            {
                follow(frame.elapsed);
                transfers.advance(frame.elapsed);
            }
            auto const progress = schedule.cameraAt(scrolled);
            ride.compose({.progress = progress, .pointerX = pointerX, .pointerY = pointerY}, state);
            // The page decides as well: behind a jump the picture is late, and the next section is there already.
            auto const shown = std::min(wordsShown(progress), wordsShown(schedule.cameraAt(pageScrolled)));
            state.veil = 0.72f * shown;
            state.veilHeight = view.width < 1000.0f ? 0.62f : 0.5f;

            auto const origin = Browser::boxOf(canvas);
            transfers.compose(
                state,
                progress < firstScreenGone,
                [this, &origin](Nui::val const& tile)
                {
                    auto const box = Browser::boxOf(tile);
                    return ride.worldAt(
                        static_cast<float>(box.middle() - origin.left),
                        static_cast<float>(box.top + box.height / 2.0 - origin.top)
                    );
                }
            );
            if (isRiding.value())
            {
                moveFirstScreen(progress);
                moveRideWords(progress, shown);
                auto const shift = moveCanvas(progress);
                excerpts.place(
                    {.passed = schedule.passedAt(scrolled), .opacity = excerptsShown()}, ride, state, view, shift
                );
            }
        }

        void follow(float elapsed)
        {
            // Evens out the steps of a mouse wheel, too short to be felt as a delay.
            constexpr float scrollResponse = 0.06f;
            constexpr float pointerResponse = 0.25f;
            constexpr float done = 0.00005f;
            // In pixels. More than one step of a mouse wheel is behind only after a jump.
            constexpr float longestDelay = 160.0f;
            auto const towards = [elapsed](float value, float goal, float response)
            {
                return goal + (value - goal) * std::exp(-elapsed / response);
            };
            pageScrolled = measureScrolled();
            auto const delay = schedule.shareOf(longestDelay);
            scrolled =
                std::clamp(towards(scrolled, pageScrolled, scrollResponse), pageScrolled - delay, pageScrolled + delay);
            if (std::abs(scrolled - pageScrolled) < done)
                scrolled = pageScrolled;
            pointerX = towards(pointerX, pointerGoalX, pointerResponse);
            pointerY = towards(pointerY, pointerGoalY, pointerResponse);
        }

        static float wordsShown(float progress)
        {
            return Tube::smooth(wordsComeFrom, wordsComeFrom + wordsTake, progress) *
                (1.0f - Tube::smooth(wordsGoFrom, wordsGoFrom + wordsTake, progress));
        }

        // Takes them back where the page is out of the ride already.
        float excerptsShown() const
        {
            auto const passed = schedule.passedAt(pageScrolled);
            auto const count = static_cast<float>(Opening::Excerpts::count());
            return Tube::span(-0.35f, -0.1f, passed) * (1.0f - Tube::span(count + 0.05f, count + 0.3f, passed));
        }

        void moveFirstScreen(float progress)
        {
            auto gone = Tube::span(0.0f, firstScreenGone, progress);
            if (framesToPrepare > 0u)
            {
                // Less than a pixel.
                constexpr float barely = 0.001f;
                --framesToPrepare;
                gone = std::max(gone, barely);
            }
            // A file in the hand would stay in the picture of the ride.
            if (gone > 0.5f)
                shelves.cancelDrag();
            auto style = firstScreen["style"];
            style.set("opacity", fmt::format("{:.3f}", 1.0f - gone));
            style.set("visibility", std::string{gone >= 1.0f ? "hidden" : "visible"});
            style.set(
                "transform",
                gone > 0.0f
                    ? fmt::format(
                          "scale({:.4f}) translate3d({:.2f}%,{:.2f}%,0)", 1.0f + gone * 0.5f, gone * 9.0f, gone * -7.0f
                      )
                    : std::string{"none"}
            );
        }

        // During the ride the middle of the tube is in the middle of the window.
        float moveCanvas(float progress)
        {
            auto const shift = excess / 2.0f * Tube::smooth(firstScreenGone / 2.0f, wordsComeFrom, progress);
            canvas["style"].set(
                "transform", shift > 0.0f ? fmt::format("translate3d(0,{:.1f}px,0)", shift) : std::string{"none"}
            );
            return shift;
        }

        void moveRideWords(float progress, float shown)
        {
            auto style = rideWords["style"];
            style.set("opacity", fmt::format("{:.3f}", shown));
            auto const rise = 1.0f - Tube::smooth(wordsComeFrom, wordsComeFrom + wordsTake, progress);
            style.set("transform", fmt::format("translate3d(0,{:.1f}px,0)", rise * 28.0f));

            auto const last = static_cast<float>(rideTexts().size() - 1u);
            auto const current = static_cast<int>(std::clamp(schedule.passedAt(scrolled), 0.0f, last));
            if (shownText.value() != current)
            {
                shownText = current;
                Nui::globalEventContext.executeActiveEventsImmediately();
            }
        }

        void resetRide()
        {
            scrolled = 0.0f;
            pageScrolled = 0.0f;
            pointerX = 0.0f;
            pointerY = 0.0f;
            for (auto const& element : {firstScreen, rideElement, rideWords, canvas})
            {
                for (auto const* const property : {"opacity", "visibility", "transform"})
                    element["style"].call<void>("removeProperty", std::string{property});
            }
        }

        // While the tube does not move there is no picture to move the transfers along with.
        void animate()
        {
            if (isRiding.value() || waitingFrame)
                return;
            waitingFrame = emscripten_request_animation_frame(
                [](double now, void* self) -> bool
                {
                    static_cast<Implementation*>(self)->advanceAlone(now);
                    return false;
                },
                this
            );
        }

        void advanceAlone(double now)
        {
            constexpr double longestStep = 0.05;
            waitingFrame.reset();
            auto const elapsed = lastFrame ? std::min((now - *lastFrame) / 1000.0, longestStep) : 0.0;
            lastFrame = now;
            transfers.advance(static_cast<float>(elapsed));
            if (transfers.isIdle())
                lastFrame.reset();
            else
                animate();
        }

        static auto keep(Nui::val& element)
        {
            return [&element](Nui::val materialized)
            {
                element = materialized;
            };
        }

        Nui::ElementRenderer firstScreenElement()
        {
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "hero__first-screen", reference.onMaterialize(keep(firstScreen))}(
                div{class_ = "hero__words", reference.onMaterialize(keep(wordsElement))}(words()),
                shelves(Opening::Side::Local),
                div{class_ = "hero__transfer"}(
                    operation(),
                    hint()
                ),
                shelves(Opening::Side::Remote)
            );
            // clang-format on
        }

        Nui::ElementRenderer rideTextList()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            return div{
                class_ = "ride__texts"
            }(Nui::range(rideTexts()),
                [this](long long index, std::string const& text) -> Nui::ElementRenderer
                {
                    return p{
                        class_ = Nui::observe(shownText).generate(
                            [index](int shown) -> std::string
                            {
                                return shown == index ? "ride__text ride__text--shown" : "ride__text";
                            }
                        ),
                    }(text);
                });
        }

        Nui::ElementRenderer flyingRide()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "ride", reference.onMaterialize(keep(rideElement))}(
                excerpts(),
                div{class_ = "ride__words", reference.onMaterialize(keep(rideWords))}(
                    rideTitle(),
                    rideTextList()
                )
            );
            // clang-format on
        }

        // Each text stands above its excerpt.
        Nui::ElementRenderer stillRide()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "ride", reference.onMaterialize(keep(rideElement))}(
                div{class_ = "ride__words", reference.onMaterialize(keep(rideWords))}(rideTitle()),
                div{class_ = "ride__stops"}(
                    Nui::range(rideTexts()),
                    [this](long long index, std::string const& text) -> Nui::ElementRenderer {
                        return div{class_ = "ride__stop"}(
                            p{class_ = "ride__text"}(text),
                            excerpts.still(static_cast<std::size_t>(index))
                        );
                    }
                )
            );
            // clang-format on
        }

        Nui::ElementRenderer rideSection()
        {
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            return div{
                class_ = "ride-host"
            }(Nui::observe(isRiding),
                [this](bool isRidingNow) -> Nui::ElementRenderer
                {
                    return isRidingNow ? flyingRide() : stillRide();
                });
        }
    };

    Hero::Hero(Nui::Observed<bool>& isDark)
        : impl_{std::make_unique<Implementation>(isDark)}
    {}
    Hero::~Hero() = default;

    Nui::ElementRenderer Hero::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::canvas;
        using Nui::Elements::div;
        using Nui::Elements::section;

        // clang-format off
        return section{
            class_ = Nui::observe(impl_->isRiding, impl_->isDrawn).generate([](bool isRiding, bool isDrawn) {
                return fmt::format(
                    "hero {}{}",
                    isRiding ? "hero--riding" : "hero--still",
                    isDrawn ? "" : " hero--flat"
                );
            }),
            id = "top",
            reference.onMaterialize(Implementation::keep(impl_->section))
        }(
            div{class_ = "hero__pinned", reference.onMaterialize(Implementation::keep(impl_->pinned))}(
                canvas{
                    class_ = "hero__canvas",
                    id = canvasId,
                    "aria-hidden"_attr = "true",
                    reference.onMaterialize(Implementation::keep(impl_->canvas))
                }(),
                impl_->flatTube(),
                impl_->firstScreenElement(),
                impl_->rideSection()
            )
        );
        // clang-format on
    }

    void Hero::start()
    {
        impl_->start();
    }
}
