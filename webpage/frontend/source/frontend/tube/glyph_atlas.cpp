#include <frontend/tube/glyph_atlas.hpp>

#include <nui/frontend/val.hpp>

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace NuiSftpPage::Tube
{
    namespace
    {
        constexpr std::string_view digits = "0123456789ABCDEF";
        constexpr int digitWidth = 64;
        constexpr int atlasHeight = 128;
        constexpr int atlasWidth = digitWidth * static_cast<int>(digits.size());
        constexpr std::size_t channels = 4u;

        Nui::val drawnDigits()
        {
            auto canvas = Nui::val::global("document").call<Nui::val>("createElement", std::string{"canvas"});
            canvas.set("width", atlasWidth);
            canvas.set("height", atlasHeight);

            auto context = canvas.call<Nui::val>("getContext", std::string{"2d"});
            context.set("fillStyle", std::string{"#fff"});
            context.set("font", std::string{R"(700 96px "JetBrains Mono", monospace)"});
            context.set("textAlign", std::string{"center"});
            context.set("textBaseline", std::string{"middle"});
            for (std::size_t index = 0u; index < digits.size(); ++index)
            {
                context.call<void>(
                    "fillText",
                    std::string{digits[index]},
                    (static_cast<double>(index) + 0.5) * digitWidth,
                    atlasHeight / 2.0 + 4.0
                );
            }
            return context.call<Nui::val>("getImageData", 0, 0, atlasWidth, atlasHeight)["data"];
        }

        // Only the coverage, and upside down: OpenGL starts at the lower edge.
        std::vector<std::uint8_t> coverage()
        {
            auto const pixels = emscripten::convertJSArrayToNumberVector<std::uint8_t>(drawnDigits());
            std::vector<std::uint8_t> result;
            result.reserve(pixels.size() / channels);
            for (int row = atlasHeight - 1; row >= 0; --row)
            {
                for (int column = 0; column < atlasWidth; ++column)
                    result.push_back(pixels[static_cast<std::size_t>(row * atlasWidth + column) * channels + 3u]);
            }
            return result;
        }
    }

    GlyphAtlas::GlyphAtlas()
        : texture_{makeTexture()}
    {
        bind();
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        redraw();
    }

    void GlyphAtlas::redraw()
    {
        bind();
        auto const pixels = coverage();
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, atlasWidth, atlasHeight, 0, GL_RED, GL_UNSIGNED_BYTE, pixels.data());
        glGenerateMipmap(GL_TEXTURE_2D);
    }

    void GlyphAtlas::bind() const
    {
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, texture_.name());
    }
}
