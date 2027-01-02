#include <frontend/opening/terminal_screen.hpp>

#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/fragment.hpp>
#include <nui/frontend/elements/text.hpp>

namespace NuiSftpPage::Opening
{
    namespace
    {
        Nui::ElementRenderer promptText(Prompt const& prompt)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            // clang-format off
            return fragment(
                span{class_ = "terminal-screen__account"}(prompt.account),
                span{}(":"),
                span{class_ = "terminal-screen__directory"}(prompt.directory),
                span{}("$ ")
            );
            // clang-format on
        }
    }

    Nui::ElementRenderer terminalScreen(
        Prompt const& prompt,
        Nui::Observed<std::vector<TerminalLine>>& lines,
        Nui::Observed<std::string>& typed
    )
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::span;

        // clang-format off
        return span{class_ = "terminal-screen"}(
            span{class_ = "terminal-screen__lines"}(
                Nui::range(lines),
                [prompt](long long, TerminalLine const& line) -> Nui::ElementRenderer {
                    if (line.isCommand)
                        return span{class_ = "terminal-screen__line"}(promptText(prompt), span{}(line.text));
                    return span{class_ = "terminal-screen__line"}(
                        span{}(line.text),
                        span{class_ = "terminal-screen__directory"}(line.directoryName)
                    );
                }
            ),
            span{class_ = "terminal-screen__line terminal-screen__line--current"}(
                promptText(prompt),
                span{}(typed),
                span{class_ = "terminal-screen__cursor"}()
            )
        );
        // clang-format on
    }
}
