#include <nui-file-explorer/side/tile_size_stepper.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace NuiFileExplorer
{
    namespace
    {
        /**
         * @brief Edge length of the square drawn for the size at @p index, growing with the size.
         */
        constexpr unsigned int squareEdge(std::size_t index)
        {
            return 8u + 2u * static_cast<unsigned int>(index);
        }

        std::optional<std::string> nameOf(Texts::ViewMenu const& texts, TileSize size)
        {
            const auto index = static_cast<std::size_t>(size);
            if (index >= texts.tileSizeNames.size())
                return std::nullopt;
            return texts.tileSizeNames[index];
        }

        /**
         * @brief The name of @p size, marked when it is the default, for tooltips and screen readers.
         */
        std::string describedNameOf(Texts::ViewMenu const& texts, TileSize size)
        {
            const auto name = nameOf(texts, size).value_or(std::string{"?"});
            if (size == SharedData::defaultFileGridTileSize)
                return fmt::format("{} ({})", name, texts.defaultTileSize);
            return name;
        }
    }

    Nui::ElementRenderer tileSizeStepper(TileSizeStepperOptions options)
    {
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        auto shared = std::make_shared<TileSizeStepperOptions>(std::move(options));

        const auto pick = [shared](TileSize size)
        {
            shared->onPick(size);
            globalEventContext.executeActiveEventsImmediately();
        };

        const auto stepButton = [pick](
                                    std::string symbol,
                                    std::string const& label,
                                    std::string className,
                                    std::optional<TileSize> target
                                ) -> ElementRenderer
        {
            // clang-format off
            return button{
                class_ = fmt::format("nui-file-grid-tile-size-step {}", className),
                "aria-label"_attr = label,
                Nui::Attributes::title = label,
                "disabled"_prop = !target.has_value(),
                onClick = [pick, target]() {
                    if (target)
                        pick(*target);
                },
            }(std::move(symbol));
            // clang-format on
        };

        // clang-format off
        return div{
            class_ = "nui-file-grid-tile-size"
        }(
            observe(shared->tileSize),
            [shared, pick, stepButton]() -> ElementRenderer {
                auto const& texts = shared->texts;
                const auto current = shared->tileSize.value();

                std::vector<ElementRenderer> squares;
                squares.reserve(tileSizeCount);
                for (std::size_t index = 0u; index < tileSizeCount; ++index)
                {
                    const auto size = static_cast<TileSize>(index);
                    const auto edge = squareEdge(index);
                    squares.push_back(button{
                        class_ = fmt::format(
                            "nui-file-grid-tile-size-square{}{}",
                            size == current ? " current" : "",
                            size == SharedData::defaultFileGridTileSize ? " default" : ""
                        ),
                        "aria-label"_attr = describedNameOf(texts, size),
                        "aria-pressed"_attr = size == current ? "true" : "false",
                        Nui::Attributes::title = describedNameOf(texts, size),
                        onClick = [pick, size]() {
                            pick(size);
                        },
                    }(
                        span{
                            style = fmt::format("width: {}px; height: {}px;", edge, edge),
                        }()
                    ));
                }

                return fragment(
                    div{
                        class_ = "nui-file-grid-tile-size-caption"
                    }(fmt::format("{}: {}", texts.tileSize, nameOf(texts, current).value_or(std::string{"?"}))),
                    div{
                        class_ = "nui-file-grid-tile-size-row"
                    }(
                        stepButton("−", texts.smallerTiles, "smaller", smallerTileSize(current)),
                        div{
                            class_ = "nui-file-grid-tile-size-squares"
                        }(
                            Nui::range(std::move(squares)),
                            [](long long, auto const& square) -> ElementRenderer {
                                return square;
                            }
                        ),
                        stepButton("+", texts.largerTiles, "larger", largerTileSize(current))
                    )
                );
            }
        );
        // clang-format on
    }
}
