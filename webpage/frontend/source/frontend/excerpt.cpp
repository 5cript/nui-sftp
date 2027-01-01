#include <frontend/excerpt.hpp>

#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

namespace NuiSftpPage
{
    namespace
    {
        Nui::Attribute source(std::string const& file, Nui::Observed<bool> const* isWanted)
        {
            using Nui::Attributes::src;

            if (isWanted == nullptr)
                return src = file;
            return src = Nui::observe(*isWanted).generate(
                       [file](bool wanted)
                       {
                           return wanted ? file : std::string{};
                       }
                   );
        }

        Nui::ElementRenderer
        picture(Excerpt const& excerpt, std::string const& mode, Nui::Observed<bool> const* isWanted)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return img{
                class_ = fmt::format("screenshot__image screenshot__image--{}", mode),
                // Before src, or the browser loads the hidden picture as well.
                "loading"_attr = "lazy",
                source(fmt::format("assets/excerpts/{}-{}.webp", excerpt.name, mode), isWanted),
                alt = excerpt.description,
                width = excerpt.width,
                height = excerpt.height,
                "decoding"_attr = "async",
                "draggable"_attr = "false",
            }();
        }
    }

    Nui::ElementRenderer excerptPicture(Excerpt const& excerpt, Nui::Observed<bool> const* isWanted)
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        return span{
            class_ = "screenshot excerpt"
        }(picture(excerpt, "dark", isWanted), picture(excerpt, "light", isWanted));
    }
}
