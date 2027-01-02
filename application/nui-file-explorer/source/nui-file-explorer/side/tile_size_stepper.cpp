#include <nui-file-explorer/side/tile_size_stepper.hpp>
#include <nui-file-explorer/tile_size_name.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

#include <functional>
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

        /**
         * @brief Shown where a name is missing, which only a size outside the enum can cause.
         */
        constexpr char const* unknownName = "?";
    }

    Nui::ElementRenderer tileSizeStepper(TileSizeStepperOptions options)
    {
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::span;

        const auto shared = std::make_shared<TileSizeStepperOptions>(std::move(options));
        auto const& texts = shared->texts;

        const auto pick = [shared](std::optional<TileSize> size)
        {
            if (!size)
                return;
            shared->onPick(*size);
            globalEventContext.executeActiveEventsImmediately();
        };

        // The buttons stay in place while the size changes, so a focused button keeps its focus.
        const auto stepButton =
            [shared, pick](
                std::string symbol,
                std::string const& label,
                std::string className,
                std::function<std::optional<TileSize>(TileSize)> step
            ) -> ElementRenderer
        {
            // clang-format off
            return button{
                class_ = fmt::format("nui-file-grid-tile-size-step {}", className),
                "aria-label"_attr = label,
                Nui::Attributes::title = label,
                "disabled"_prop = observe(shared->tileSize).generate([shared, step]() {
                    return !step(shared->tileSize.value()).has_value();
                }),
                onClick = [shared, pick, step]() {
                    pick(step(shared->tileSize.value()));
                },
            }(std::move(symbol));
            // clang-format on
        };

        std::vector<ElementRenderer> squares;
        squares.reserve(tileSizeCount);
        for (std::size_t index = 0u; index < tileSizeCount; ++index)
        {
            const auto size = static_cast<TileSize>(index);
            const auto edge = squareEdge(index);
            const auto name = describedTileSizeName(texts, size).value_or(unknownName);
            // clang-format off
            squares.push_back(button{
                class_ = observe(shared->tileSize).generate([shared, size]() {
                    return fmt::format(
                        "nui-file-grid-tile-size-square{}{}",
                        size == shared->tileSize.value() ? " current" : "",
                        size == SharedData::defaultFileGridTileSize ? " default" : ""
                    );
                }),
                "aria-label"_attr = name,
                "aria-pressed"_attr = observe(shared->tileSize).generate([shared, size]() -> std::string {
                    return size == shared->tileSize.value() ? "true" : "false";
                }),
                Nui::Attributes::title = name,
                onClick = [pick, size]() {
                    pick(size);
                },
            }(
                span{
                    style = fmt::format("width: {}px; height: {}px;", edge, edge),
                }()
            ));
            // clang-format on
        }

        // clang-format off
        return div{
            class_ = "nui-file-grid-tile-size"
        }(
            div{
                class_ = "nui-file-grid-tile-size-caption"
            }(
                observe(shared->tileSize),
                [shared]() -> ElementRenderer {
                    auto const& texts = shared->texts;
                    return text{fmt::format(
                        "{}: {}",
                        texts.tileSize,
                        tileSizeName(texts, shared->tileSize.value()).value_or(unknownName)
                    )}();
                }
            ),
            div{
                class_ = "nui-file-grid-tile-size-row"
            }(
                stepButton("−", texts.smallerTiles, "smaller", &smallerTileSize),
                div{
                    class_ = "nui-file-grid-tile-size-squares"
                }(
                    Nui::range(std::move(squares)),
                    [](long long, auto const& square) -> ElementRenderer {
                        return square;
                    }
                ),
                stepButton("+", texts.largerTiles, "larger", &largerTileSize)
            )
        );
        // clang-format on
    }
}
