#include <frontend/settings/setting_notice.hpp>
#include <frontend/test_injections.hpp>

#include <script-nui-components/message_strip.hpp>

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <algorithm>
#include <utility>

namespace
{
    Nui::ElementRenderer noticeStrip(
        ScriptNuiComponents::StyleVariant styleVariant,
        Nui::StateTransformer<ScriptNuiComponents::StateTransformers::TextNode> text
    )
    {
        return ScriptNuiComponents::messageStrip({
            .text = std::move(text),
            .styleVariant = styleVariant,
            .attributes = {TEST_ID("setting-notice")
                    TEST_ATTRIBUTE("style", ScriptNuiComponents::toString(styleVariant))},
        });
    }
}

Nui::ElementRenderer settingNotice(Nui::Observed<int>& value, std::vector<SettingNotice> notices)
{
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    std::ranges::sort(
        notices,
        [](SettingNotice const& left, SettingNotice const& right)
        {
            return left.above > right.above;
        }
    );

    // clang-format off
    return div{
        class_ = "settings-notice",
    }(
        observe(value),
        [&value, notices = std::move(notices)]() -> Nui::ElementRenderer
        {
            const auto shown = std::ranges::find_if(
                notices,
                [&value](SettingNotice const& notice)
                {
                    return value.value() > notice.above;
                }
            );
            if (shown == notices.end())
                return Nui::nil();
            return noticeStrip(shown->styleVariant, shown->text());
        }
    );
    // clang-format on
}

Nui::ElementRenderer settingNotice(
    ScriptNuiComponents::StyleVariant styleVariant,
    Nui::StateTransformer<ScriptNuiComponents::StateTransformers::TextNode> text
)
{
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    return div{class_ = "settings-notice"}(noticeStrip(styleVariant, std::move(text)));
}
