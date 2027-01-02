#include <frontend/sections/downloads.hpp>

#include <frontend/copy_row.hpp>
#include <frontend/icons.hpp>
#include <frontend/links.hpp>

#include <version.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/svg_attributes.hpp>
#include <nui/frontend/svg_elements.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <string>
#include <string_view>
#include <vector>

namespace NuiSftpPage::Sections
{
    namespace
    {
        struct Package
        {
            /**
             * @brief The file name, {} stands for the version.
             */
            std::string file;
            std::string kind;
        };

        struct Command
        {
            std::string text;
            std::string source;
        };

        struct Platform
        {
            std::string name;
            Icon icon;
            std::string requirement;
            std::string description;
            /**
             * @brief The download button takes the first one.
             */
            std::vector<Package> packages;
            std::vector<Command> commands;
        };

        constexpr int windowsIndex = 0;
        constexpr int linuxIndex = 1;
        constexpr int macosIndex = 2;

        std::vector<Platform> const& platformList()
        {
            static std::vector<Platform> const platforms{
                {
                    .name = "Windows",
                    .icon = Icon::Windows,
                    .requirement = "Windows 10 or 11, x86_64",
                    .description = "The installer adds a Start menu entry and upgrades in place. The portable zip "
                                   "runs from any folder. SSH agents, ProxyJump and ProxyCommand need Linux or macOS.",
                    .packages =
                        {{"nui-sftp-windows-x86_64_{}-setup.exe", "Installer"},
                            {"nui-sftp-windows-x86_64_{}.zip", "Portable"}},
                    .commands = {},
                },
                {
                    .name = "Linux",
                    .icon = Icon::Linux,
                    .requirement = "x86_64, AppImage with glibc 2.35 or newer",
                    .description = "The app is in the AUR and on Flathub. The AppImage has to be made executable "
                                   "before it runs. Local "
                                   "shells do not work inside the Flatpak sandbox. A nixpkgs package is planned.",
                    .packages = {{"nui-sftp-appimage-x86_64_{}.AppImage", "AppImage"}},
                    .commands =
                        {{"yay -S nui-sftp", "AUR"}, {"flatpak install flathub org.nuicpp.nui_sftp", "Flathub"}},
                },
                {
                    .name = "macOS",
                    .icon = Icon::Apple,
                    .requirement = "macOS 15.2 or newer, Apple Silicon",
                    .description = "The app is not signed with an Apple Developer ID, so macOS blocks the first start. "
                                   "Open Anyway under System Settings > Privacy & Security allows it, or this "
                                   "command once the app is in Applications.",
                    .packages = {{"nui-sftp-macos-arm64_{}.dmg", "Disk image"}},
                    .commands = {
                        {"xattr -dr com.apple.quarantine /Applications/nui-sftp.app", "Instead of Open Anyway"}
                    },
                },
            };
            return platforms;
        }

        int platformOfUserAgent(std::string_view userAgent)
        {
            auto const contains = [userAgent](std::string_view part)
            {
                return userAgent.find(part) != std::string_view::npos;
            };
            if (contains("Macintosh") || contains("iPhone") || contains("iPad"))
                return macosIndex;
            if (contains("Linux") && !contains("Android"))
                return linuxIndex;
            return windowsIndex;
        }

        int detectedPlatform()
        {
            return platformOfUserAgent(Nui::val::global("navigator")["userAgent"].as<std::string>());
        }

        std::string fileName(Package const& package)
        {
            return fmt::format(fmt::runtime(package.file), VERSION_NON_DIRTY);
        }

        std::string downloadLink(Package const& package)
        {
            return fmt::format("{}/v{}/{}", Links::downloads, VERSION_NON_DIRTY, fileName(package));
        }

        Nui::ElementRenderer packageList(Platform const& platform)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            return ul{
                class_ = "platform__packages"
            }(Nui::range(platform.packages),
                [](long long, Package const& package) -> Nui::ElementRenderer
                {
                    return li{}(
                        a{href = downloadLink(package)}(Nui::Elements::code{}(fileName(package)), span{}(package.kind))
                    );
                });
        }

        Nui::ElementRenderer commandList(Platform const& platform)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            if (platform.commands.empty())
                return Nui::nil();

            return div{
                class_ = "platform__commands"
            }(Nui::range(platform.commands),
                [](long long, Command const& command) -> Nui::ElementRenderer
                {
                    return copyRow(command.text, command.source);
                });
        }

        Nui::ElementRenderer platformDetails(Platform const& platform)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "platform__details"}(
                div{class_ = "platform__words"}(
                    p{}(platform.description),
                    a{class_ = "button button--action", href = downloadLink(platform.packages.front())}(
                        icon(Icon::Download),
                        span{}(fmt::format("Download for {}", platform.name))
                    )
                ),
                div{class_ = "platform__ways"}(
                    packageList(platform),
                    commandList(platform)
                )
            );
            // clang-format on
        }

        // The arrow of the logo that points down. The stylesheet stretches the shaft and moves the head with it.
        Nui::ElementRenderer stretchingArrow()
        {
            namespace SvgElements = Nui::Elements::Svg;
            namespace SvgAttributes = Nui::Attributes::Svg;
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "stretching-arrow", "aria-hidden"_attr = "true"}(
                span{class_ = "stretching-arrow__shaft"}(),
                span{class_ = "stretching-arrow__head"}(
                    SvgElements::svg{SvgAttributes::viewBox = "0 0 200 124"}(
                        SvgElements::path{
                            SvgAttributes::class_ = "stretching-arrow__glass",
                            SvgAttributes::d = "M58 0V2H3L100 121L197 2H142V0Z",
                        }(),
                        SvgElements::path{
                            SvgAttributes::class_ = "stretching-arrow__edge",
                            SvgAttributes::d = "M58 0V2H3L100 121L197 2H142V0",
                        }()
                    )
                )
            );
            // clang-format on
        }

        Nui::ElementRenderer platformName(Platform const& platform)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::span;

            return span{class_ = "platform__name"}(icon(platform.icon), span{}(platform.name));
        }
    }

    struct Downloads::Implementation
    {
        Nui::Observed<int> selected{detectedPlatform()};

        Nui::ElementRenderer tab(int index)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return button{
                class_ = "platform-tabs__tab",
                type = "button",
                "aria-pressed"_attr = Nui::observe(selected).generate(
                    [index](int current) -> std::string
                    {
                        return current == index ? "true" : "false";
                    }
                ),
                onClick = [this, index]()
                {
                    selected = index;
                },
            }(platformName(platformList()[static_cast<std::size_t>(index)]));
        }

        Nui::ElementRenderer panel(int index)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            auto const& platform = platformList()[static_cast<std::size_t>(index)];

            // On wide screens hidden panels keep their place, so the page below does not move.
            return div{
                class_ = Nui::observe(selected).generate(
                    [index](int current) -> std::string
                    {
                        return current == index ? "platform platform--selected" : "platform";
                    }
                ),
            }(p{class_ = "platform__requirement"}(platform.requirement), platformDetails(platform));
        }

        Nui::ElementRenderer platformPanel()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{class_ = "platform-panel glass"}(
                div{class_ = "platform-tabs", role = "group", "aria-label"_attr = "Platform"}(
                    tab(windowsIndex), tab(linuxIndex), tab(macosIndex)
                ),
                div{class_ = "platform-panel__stack"}(
                    panel(windowsIndex), panel(linuxIndex), panel(macosIndex)
                )
            );
            // clang-format on
        }
    };

    Downloads::Downloads()
        : impl_{std::make_unique<Implementation>()}
    {}
    Downloads::~Downloads() = default;
    Downloads::Downloads(Downloads&&) = default;
    Downloads& Downloads::operator=(Downloads&&) = default;

    Nui::ElementRenderer Downloads::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::section;
        using Nui::Elements::span;

        // clang-format off
        return section{class_ = "section downloads", id = "download"}(
            stretchingArrow(),
            div{class_ = "section__head"}(
                h2{}("Windows, Linux and macOS"),
                p{}(
                    span{}(fmt::format("Version {}. ", VERSION_NON_DIRTY)),
                    a{href = Links::releases}("All files and the changelog"),
                    span{}(" are on GitHub.")
                )
            ),
            impl_->platformPanel()
        );
        // clang-format on
    }
}
