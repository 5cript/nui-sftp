#include <frontend/page_frame.hpp>

#include <frontend/brand_mark.hpp>
#include <frontend/browser.hpp>
#include <frontend/sections/archive.hpp>
#include <frontend/sections/app_window.hpp>
#include <frontend/sections/downloads.hpp>
#include <frontend/sections/excerpt_contents.hpp>
#include <frontend/sections/excerpt_section.hpp>
#include <frontend/sections/features.hpp>
#include <frontend/sections/file_tracking.hpp>
#include <frontend/sections/footer.hpp>
#include <frontend/sections/hero.hpp>
#include <frontend/sections/nav_bar.hpp>
#include <frontend/sections/open_source.hpp>
#include <frontend/sections/server_copy.hpp>
#include <frontend/sections/themes.hpp>
#include <frontend/theme_switch.hpp>
#ifdef NUI_SFTP_WEBPAGE_APP
#    include <frontend/sections/walkthrough.hpp>
#endif

#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/val.hpp>

#include <memory>
#include <string>
#include <vector>

namespace NuiSftpPage
{
    struct PageFrame::Implementation
    {
        ThemeSwitch themeSwitch{};
        Sections::NavBar navBar{themeSwitch};
        Sections::ServerCopy serverCopy{};
        Sections::ExcerptSection synchronization{Sections::synchronizationContent()};
        Sections::ExcerptSection editor{Sections::editorContent()};
        Sections::Archive archive{};
        Sections::ExcerptSection trust{Sections::trustContent()};
        Sections::ExcerptSection snippets{Sections::snippetContent()};
        Sections::Themes themes{};
        Sections::Hero hero{themeSwitch.isDark()};
#ifdef NUI_SFTP_WEBPAGE_APP
        Sections::Walkthrough walkthrough{themeSwitch.isDark()};
#endif
        Sections::Features features{};
        Sections::Downloads downloads{};
        Sections::OpenSource openSource{themeSwitch.isDark()};
        std::vector<std::unique_ptr<Browser::VisibilityObserver>> animatedParts{};

        void pauseOutOfView()
        {
            auto const parts =
                Nui::val::global("document").call<Nui::val>("querySelectorAll", std::string{".hero, .split__figure"});
            for (int index = 0; index < parts["length"].as<int>(); ++index)
            {
                auto const part = parts[index];
                animatedParts.push_back(
                    std::make_unique<Browser::VisibilityObserver>(
                        part,
                        [part](bool isInView)
                        {
                            part.call<void>("toggleAttribute", std::string{"data-out-of-view"}, !isInView);
                        }
                    )
                );
            }
        }
    };

    PageFrame::PageFrame()
        : impl_{std::make_unique<Implementation>()}
    {}
    PageFrame::~PageFrame() = default;
    PageFrame::PageFrame(PageFrame&&) = default;
    PageFrame& PageFrame::operator=(PageFrame&&) = default;

    Nui::ElementRenderer PageFrame::render()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return body{}(
            div{class_ = "backdrop"}(brandMarkSvg()),
            impl_->navBar(),
            main_{}(
                impl_->hero(),
                Sections::appWindow(),
#ifdef NUI_SFTP_WEBPAGE_APP
                impl_->walkthrough(),
#endif
                impl_->serverCopy(),
                impl_->synchronization(),
                impl_->editor(),
                Sections::fileTracking(),
                impl_->archive(),
                impl_->trust(),
                impl_->snippets(),
                impl_->themes(),
                impl_->features(),
                impl_->downloads(),
                impl_->openSource()
            ),
            Sections::footer()
        );
        // clang-format on
    }

    void PageFrame::start()
    {
        impl_->navBar.start();
        impl_->hero.start();
#ifdef NUI_SFTP_WEBPAGE_APP
        impl_->walkthrough.start();
#endif
        impl_->openSource.start();
        impl_->pauseOutOfView();
    }
}
