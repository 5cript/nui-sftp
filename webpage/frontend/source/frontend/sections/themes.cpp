#include <frontend/sections/themes.hpp>

#include <frontend/segmented.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <iterator>
#include <string>
#include <vector>

namespace NuiSftpPage::Sections
{
    namespace
    {
        struct Theme
        {
            std::string name;
            std::string picture;
        };

        std::vector<Theme> const& themeList()
        {
            static std::vector<Theme> const themes{
                {"Base Green", "theme_base_green"},
                {"Blue", "theme_blue"},
                {"Nebula", "theme_nebula"},
                {"Plain", "theme_plain"},
            };
            return themes;
        }

        /**
         * @brief Nebula, the theme of all other pictures on the page.
         */
        constexpr int selectedAtFirst = 2;

        constexpr int pictureWidth = 1900;
        constexpr int pictureHeight = 1000;
        constexpr int borderSteps = 1000;
        constexpr int borderAtFirst = 560;
        constexpr int borderKeyStep = 25;

        Nui::ElementRenderer windowPicture(
            Theme const& theme,
            std::string const& mode,
            Nui::Observed<bool> const& isWanted,
            bool isSelectedAtFirst
        )
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return img{
                class_ = fmt::format("theme-window__{}", mode),
                "loading"_attr = "lazy",
                src = Nui::observe(isWanted).generate(
                    [file = fmt::format("assets/excerpts/{}-{}.webp", theme.picture, mode),
                        isSelectedAtFirst](bool wanted)
                    {
                        return wanted || isSelectedAtFirst ? file : std::string{};
                    }
                ),
                alt = fmt::format("The window of the app in the theme {}, {} mode", theme.name, mode),
                width = pictureWidth,
                height = pictureHeight,
                "decoding"_attr = "async",
                "draggable"_attr = "false",
            }();
        }
    }

    struct Themes::Implementation
    {
        Nui::Observed<int> selected{selectedAtFirst};
        /**
         * @brief Whether somebody is about to choose another theme. Its pictures are not loaded before.
         */
        Nui::Observed<bool> areOthersWanted{false};
        /**
         * @brief Left of it the window is dark, right of it light.
         */
        Nui::Observed<int> border{borderAtFirst};

        // One step of the input is too small for a key, and a larger one would make dragging rough.
        void moveBorder(Nui::WebApi::KeyboardEvent const& event)
        {
            auto const key = event.key();
            auto const isForward = key == "ArrowRight" || key == "ArrowUp";
            if (!isForward && key != "ArrowLeft" && key != "ArrowDown")
                return;
            event.val().call<void>("preventDefault");
            border = std::clamp(border.value() + (isForward ? borderKeyStep : -borderKeyStep), 0, borderSteps);
            event.val()["target"].set("value", std::to_string(border.value()));
        }

        Nui::ElementRenderer words()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            std::vector<std::string> names;
            std::ranges::transform(themeList(), std::back_inserter(names), &Theme::name);

            // clang-format off
            return div{class_ = "split__words"}(
                h2{}("Themes"),
                p{}(
                    "Four themes are included, each with a dark and a light mode. The mode follows the system or is "
                    "set in the app. More themes can be added as CSS files."
                ),
                div{class_ = "conditions conditions--single"}(segmented("Theme", std::move(names), selected, &areOthersWanted))
            );
            // clang-format on
        }

        auto themeRenderer()
        {
            return [this](long long position, Theme const& theme) -> Nui::ElementRenderer
            {
                using namespace Nui::Elements;
                using namespace Nui::Attributes;
                using Nui::Elements::div;

                auto const index = static_cast<int>(position);
                return div{
                    class_ = Nui::observe(selected).generate(
                        [index](int current) -> std::string
                        {
                            return current == index
                                ? "theme-window__theme theme-window__theme--selected"
                                : "theme-window__theme";
                        }
                    ),
                }(windowPicture(theme, "dark", areOthersWanted, index == selectedAtFirst),
                    windowPicture(theme, "light", areOthersWanted, index == selectedAtFirst));
            };
        }

        Nui::ElementRenderer window()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{
                class_ = "theme-window",
                style = Nui::observe(border).generate([](int position) {
                    return fmt::format("--border: {:.1f}%;", 100.0 * position / borderSteps);
                }),
            }(
                div{class_ = "theme-window__themes"}(Nui::range(themeList()), themeRenderer()),
                span{class_ = "theme-window__border", "aria-hidden"_attr = "true"}(),
                input{
                    class_ = "theme-window__handle",
                    type = "range",
                    min = "0",
                    max = std::to_string(borderSteps),
                    value = std::to_string(borderAtFirst),
                    "aria-label"_attr = "Border between the dark and the light mode",
                    "aria-valuetext"_attr = Nui::observe(border).generate([](int position) {
                        return fmt::format("{} percent dark", 100 * position / borderSteps);
                    }),
                    onKeyDown = [this](Nui::WebApi::KeyboardEvent event) {
                        moveBorder(event);
                    },
                    onInput = [this](Nui::val event) {
                        border = static_cast<int>(event["target"]["valueAsNumber"].as<double>());
                    },
                }()
            );
            // clang-format on
        }
    };

    Themes::Themes()
        : impl_{std::make_unique<Implementation>()}
    {}
    Themes::~Themes() = default;
    Themes::Themes(Themes&&) = default;
    Themes& Themes::operator=(Themes&&) = default;

    Nui::ElementRenderer Themes::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::figure;
        using Nui::Elements::section;

        return section{
            class_ = "section split split--mirrored", id = "themes"
        }(impl_->words(), figure{class_ = "split__figure excerpt-stack glass"}(impl_->window()));
    }
}
