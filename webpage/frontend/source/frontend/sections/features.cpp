#include <frontend/sections/features.hpp>

#include <frontend/screenshot.hpp>
#include <frontend/screenshot_viewer.hpp>

#include <script-nui-components/carousel.hpp>

#include <nui/event_system/listen.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <memory>
#include <string>
#include <vector>

namespace NuiSftpPage::Sections
{
    namespace
    {
        /**
         * @brief The part of a picture a slide shows. The picture is zoom times as wide as its frame.
         */
        struct Crop
        {
            double zoom;
            /**
             * @brief Percent of the picture that is cut off on the left.
             */
            double left;
            /**
             * @brief Percent of the picture that is cut off at the top.
             */
            double top;
        };

        struct Feature
        {
            /**
             * @brief For the feature list.
             */
            std::string name;
            std::string title;
            std::string description;
            std::vector<std::string> facts;
            std::string scene;
            Crop crop;
            /**
             * @brief Closer, the details of the wide crop are too small to read on a phone.
             */
            Crop phoneCrop;
        };

        std::vector<Feature> const& featureList()
        {
            static std::vector<Feature> const features{
                {
                    "Two columns",
                    "Local or remote in both columns",
                    "Each column of the file explorer shows the local computer or the server. Two local columns are "
                    "for sorting local files, two remote ones for doing the same on an SFTP server. Files are dragged "
                    "from one column to the other, or copied and pasted. An FTP session shows the server in one "
                    "column only.",
                    {"Drag and drop", "Icons, tiles or a table"},
                    "two_local",
                    {1.68, 40.2, 8},
                    {2.4, 40.2, 8},
                },
                {
                    "Transfers",
                    "Operation queue",
                    "Several transfers run at the same time, each with its speed and progress. When the connection is "
                    "lost, uploads and downloads wait and continue afterwards. Archives and copies on the server have "
                    "to be started again. A cancelled transfer can keep its partial file and be "
                    "continued later. A limit for the transfer rate is shared by all transfers of a session.",
                    {"Parallel transfers", "Transfer rate limit"},
                    "transfers",
                    {1.9, 0, 63},
                    {2.5, 0, 63},
                },
                {
                    "Shells",
                    "Sessions and login",
                    "Each session has its own tab and holds several terminals. The login uses a key or a password, and "
                    "on Linux and macOS also an SSH agent. The SSH configuration file is read. A lost connection is "
                    "opened again. It can go through a SOCKS5 or HTTP proxy, and on Linux and macOS through jump "
                    "hosts.",
                    {"Multiple terminals", "Proxies and jump hosts"},
                    "session",
                    {1.7, 0, 0},
                    {2.8, 0, 8},
                },
                {
                    "FTP",
                    "FTP and FTPS",
                    "FTP servers open in the same file view, unencrypted or over explicit or implicit TLS. "
                    "Synchronization, file tracking and archives work as they do over SFTP. An FTP session has no "
                    "terminals.",
                    {"Explicit or implicit TLS", "File name character sets"},
                    "ftp",
                    {1.66, 20, 12},
                    {2.3, 29, 23},
                },
                {
                    "Settings",
                    "Inherited settings",
                    "Servers inherit their settings from named defaults and only store what differs. A search finds "
                    "the settings of the defaults and of every server. The layout of the panels can be saved under a "
                    "name and loaded again.",
                    {"Named defaults", "Saved layouts", "12 languages"},
                    "settings",
                    {1.5, 2.15, 4.1},
                    {3, 2.15, 4.1},
                },
                {
                    "Local shells",
                    "Local terminals",
                    "Local shells run next to the remote sessions, with a file view of the local computer. The "
                    "command of the shell can be set, for example bash, zsh or fish. Local shells do not work in the "
                    "Flatpak package.",
                    {"Own session or extra tab", "Dockable panels"},
                    "local",
                    {1.7, 0, 0},
                    {3, 0, 4.5},
                },
            };
            return features;
        }

        std::string cropStyle(Feature const& feature)
        {
            return fmt::format(
                "--wide-zoom: {}; --wide-left: {}; --wide-top: {}; --phone-zoom: {}; --phone-left: {}; --phone-top: {}",
                feature.crop.zoom,
                feature.crop.left,
                feature.crop.top,
                feature.phoneCrop.zoom,
                feature.phoneCrop.left,
                feature.phoneCrop.top
            );
        }

        using Page = std::shared_ptr<Nui::Observed<int>>;

        auto featureLinkRenderer(Page const& page)
        {
            return [page](long long position, Feature const& feature) -> Nui::ElementRenderer
            {
                using namespace Nui::Elements;
                using namespace Nui::Attributes;

                auto const index = static_cast<int>(position);

                return button{
                    class_ = "feature-link",
                    type = "button",
                    "aria-current"_attr = Nui::observe(page).generate(
                        [index](int current) -> std::string
                        {
                            return current == index ? "true" : "false";
                        }
                    ),
                    onClick = [page, index]()
                    {
                        *page = index;
                    },
                }(feature.name);
            };
        }

        Nui::ElementRenderer slideFacts(Feature const& feature)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return ul{
                class_ = "slide__facts"
            }(Nui::range(feature.facts),
                [](long long, std::string const& fact) -> Nui::ElementRenderer
                {
                    return li{}(fact);
                });
        }
    }

    struct Features::Implementation
    {
        Page page{std::make_shared<Nui::Observed<int>>(0)};
        ScreenshotViewer viewer{};
        ScriptNuiComponents::Carousel carousel;
        Nui::val strip{Nui::val::undefined()};
        Nui::ListenRemover<Nui::Observed<int>> pageListener;

        Implementation()
            : carousel{
                  page,
                  [this](int index) -> Nui::ElementRenderer
                  {
                      return slide(index);
                  },
                  static_cast<int>(featureList().size()),
              }
            , pageListener{Nui::smartListen(
                  *page,
                  [this](int index)
                  {
                      showInStrip(index);
                  }
              )}
        {}

        Nui::ElementRenderer slide(int index)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            auto const& list = featureList();
            if (index < 0 || index >= static_cast<int>(list.size()))
                return Nui::nil();
            auto const& feature = list[static_cast<std::size_t>(index)];

            return article{
                class_ = "slide"
            }(div{class_ = "slide__words"}(h3{}(feature.title), p{}(feature.description), slideFacts(feature)),
                button{
                    class_ = "slide__picture",
                    type = "button",
                    style = cropStyle(feature),
                    "aria-label"_attr = fmt::format("Show the whole picture: {}", feature.title),
                    onClick = [this, &feature]()
                    {
                        viewer.open(feature.scene, feature.title);
                    },
                }(screenshot(feature.scene, "")));
        }

        // Scrolls the strip only, scrollIntoView would move the page as well.
        void showInStrip(int index)
        {
            if (strip.isUndefined() || !strip["isConnected"].as<bool>())
                return;
            auto const link = strip["children"][index];
            if (link.isUndefined())
                return;
            auto const left = link["offsetLeft"].as<double>() -
                (strip["clientWidth"].as<double>() - link["offsetWidth"].as<double>()) / 2.0;
            auto target = Nui::val::object();
            target.set("left", left);
            strip.call<void>("scrollTo", target);
        }

        Nui::ElementRenderer stripList()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;

            return nav{
                class_ = "feature-strip",
                "aria-label"_attr = "Features",
                reference.onMaterialize(
                    [this](Nui::val element)
                    {
                        strip = element;
                    }
                ),
            }(Nui::range(featureList()), featureLinkRenderer(page));
        }
    };

    Features::Features()
        : impl_{std::make_unique<Implementation>()}
    {}
    Features::~Features() = default;
    Features::Features(Features&&) = default;
    Features& Features::operator=(Features&&) = default;

    Nui::ElementRenderer Features::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;
        using Nui::Elements::section;

        // clang-format off
        return section{class_ = "section features", id = "features"}(
            div{class_ = "section__head"}(
                h2{}("More in the app")
            ),
            div{class_ = "features__body"}(
                impl_->stripList(),
                div{}(impl_->carousel())
            ),
            impl_->viewer()
        );
        // clang-format on
    }
}
