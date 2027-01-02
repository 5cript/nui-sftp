#include <frontend/opening/explorer_excerpt.hpp>

#include <frontend/opening/app_parts.hpp>
#include <frontend/opening/file_entry.hpp>
#include <frontend/opening/file_icon.hpp>

#include <ui5-sap-icons/icons/bookmark.hpp>
#include <ui5-sap-icons/icons/decline.hpp>
#include <ui5-sap-icons/icons/desktop-mobile.hpp>
#include <ui5-sap-icons/icons/documents.hpp>
#include <ui5-sap-icons/icons/download.hpp>
#include <ui5-sap-icons/icons/hide.hpp>
#include <ui5-sap-icons/icons/home.hpp>
#include <ui5-sap-icons/icons/menu.hpp>
#include <ui5-sap-icons/icons/picture.hpp>
#include <ui5-sap-icons/icons/screen-split-one.hpp>
#include <ui5-sap-icons/icons/search.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/api/keyboard_event.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/fragment.hpp>
#include <nui/frontend/val.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace NuiSftpPage::Opening
{
    namespace
    {
        struct Item
        {
            std::string name;
            FileKind kind = FileKind::Folder;
        };
        using Directories = std::map<std::string, std::vector<Item>>;

        constexpr char const* parentName = "..";

        // The files of the walkthrough, see app_demo/demo_data.cpp.
        Directories const& directoriesOf(Side side)
        {
            static Directories const local{
                // With .. no more than eight, see excerpts.css: nothing scrolls in an excerpt.
                {"/home/demo", {{"Documents"}, {"Downloads"}, {"Pictures"}, {"website"}}},
                {"/home/demo/website",
                    {
                        {"blog"},
                        {"css"},
                        {"images"},
                        {"about.html", FileKind::Page},
                        {"index.html", FileKind::Page},
                        {"photos.zip", FileKind::Other},
                        {"tour.mp4", FileKind::Other},
                    }},
                {"/home/demo/website/blog", {{"autumn.html", FileKind::Page}, {"winter.html", FileKind::Page}}},
                {"/home/demo/website/css", {{"main.css", FileKind::Other}, {"print.css", FileKind::Other}}},
                {"/home/demo/website/images",
                    {
                        {"harbour.jpg", FileKind::Other},
                        {"hero.jpg", FileKind::Other},
                        {"logo.svg", FileKind::Other},
                        {"pier.jpg", FileKind::Other},
                    }},
            };
            static Directories const remote{
                {"/var/www", {{"website"}}},
                {"/var/www/website",
                    {
                        {"backups"},
                        {"blog"},
                        {"css"},
                        {"images"},
                        {"about.html", FileKind::Page},
                        {"index.html", FileKind::Page},
                        {"robots.txt", FileKind::Other},
                    }},
                {"/var/www/website/backups",
                    {{"2026-11.tar.gz", FileKind::Other}, {"2026-12.tar.gz", FileKind::Other}}},
                {"/var/www/website/blog", {{"autumn.html", FileKind::Page}, {"guest-book.html", FileKind::Page}}},
                {"/var/www/website/css", {{"main.css", FileKind::Other}}},
                {"/var/www/website/images",
                    {
                        {"hero.jpg", FileKind::Other},
                        {"logo.svg", FileKind::Other},
                        {"pier.jpg", FileKind::Other},
                        {"team.jpg", FileKind::Other},
                    }},
            };
            return side == Side::Local ? local : remote;
        }

        /**
         * @brief One of the two columns.
         */
        struct Column
        {
            Side side;
            Nui::Observed<std::string> path;
            Nui::Observed<std::vector<Item>> items{};
            Nui::Observed<std::optional<int>> selected{};
            Nui::val grid{Nui::val::undefined()};
            bool isTouched = false;

            explicit Column(Side side)
                : side{side}
                , path{directoryOf(side)}
            {
                open(directoryOf(side));
            }

            // Without the .. entry where the small tree ends.
            void open(std::string const& directory)
            {
                auto const& directories = directoriesOf(side);
                auto const found = directories.find(directory);
                std::vector<Item> shown{};
                if (directories.contains(parentOf(directory)))
                    shown.push_back({parentName});
                if (found != directories.end())
                    shown.insert(shown.end(), found->second.begin(), found->second.end());
                selected = std::nullopt;
                path = directory;
                items = std::move(shown);
            }

            static std::string parentOf(std::string const& directory)
            {
                return directory.substr(0u, directory.rfind('/'));
            }

            void select(int index)
            {
                selected.assignChecked(std::optional{index});
            }

            void openItem(int index)
            {
                auto const all = items.value();
                if (index < 0 || index >= static_cast<int>(all.size()))
                    return;
                auto const& item = all[static_cast<std::size_t>(index)];
                if (item.kind != FileKind::Folder)
                    return;
                auto const isParent = item.name == parentName;
                open(isParent ? parentOf(path.value()) : fmt::format("{}/{}", path.value(), item.name));
            }

            void click(int index)
            {
                auto const isSelected = selected.value() == std::optional{index};
                if (isTouched && isSelected)
                    openItem(index);
                else
                    select(index);
            }

            // The width of a tile and the gap behind it, see file_grid.css.
            int tilesPerRow() const
            {
                constexpr int step = 116;
                constexpr int surplus = 6;
                return std::max(1, (grid["clientWidth"].as<int>() - surplus) / step);
            }

            void press(Nui::WebApi::KeyboardEvent const& event)
            {
                // Those belong to the browser.
                if (event.altKey() || event.ctrlKey() || event.metaKey() || event.shiftKey())
                    return;
                auto const key = event.key();
                auto const last = static_cast<int>(items.value().size()) - 1;
                auto const current = selected.value().value_or(0);
                auto const hasSelection = selected.value().has_value();
                auto const moveBy = [&](int distance)
                {
                    select(hasSelection ? std::clamp(current + distance, 0, last) : 0);
                };
                if (key == "ArrowRight")
                    moveBy(1);
                else if (key == "ArrowLeft")
                    moveBy(-1);
                else if (key == "ArrowDown")
                    moveBy(tilesPerRow());
                else if (key == "ArrowUp")
                    moveBy(-tilesPerRow());
                else if (key == "Home")
                    select(0);
                else if (key == "End")
                    select(last);
                else if (key == "Enter" && hasSelection)
                    openItem(current);
                else
                    return;
                event.val().call<void>("preventDefault");
                reveal();
            }

            // Only for the keyboard: the wheel belongs to the page.
            void reveal()
            {
                constexpr int step = 116;
                if (!selected.value())
                    return;
                auto const row = *selected.value() / tilesPerRow();
                auto const top = grid["scrollTop"].as<int>();
                auto const height = grid["clientHeight"].as<int>();
                if (row * step < top)
                    grid.set("scrollTop", row * step);
                else if ((row + 1) * step + 6 > top + height)
                    grid.set("scrollTop", (row + 1) * step + 6 - height);
            }

            std::string idOf(int index) const
            {
                return fmt::format("excerpt-{}-{}", side == Side::Local ? "local" : "remote", index);
            }
        };

        Nui::ElementRenderer head()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "nui-file-grid-head app-part", "aria-hidden"_attr = "true"}(
                div{class_ = "nui-file-grid-head-tools"}(
                    AppParts::iconButton(Ui5Icons::menu()),
                    AppParts::menuButton("New"),
                    AppParts::menuButton("Sort"),
                    AppParts::menuButton("View"),
                    AppParts::iconButton(Ui5Icons::hide()),
                    div{class_ = "nui-file-grid-filter"}(
                        Ui5Icons::search(),
                        span{class_ = "script-nui-text-input app-excerpt__placeholder"}("Search")
                    )
                ),
                div{class_ = "nui-file-grid-head-end"}(AppParts::iconButton(Ui5Icons::screen_split_one()))
            );
            // clang-format on
        }

        Nui::ElementRenderer place(Nui::ElementRenderer icon, std::string const& name)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            return div{
                class_ = "nui-file-grid-places-item"
            }(span{class_ = "nui-file-grid-places-item-icon"}(std::move(icon)), span{}(name));
        }

        Nui::ElementRenderer favorite(std::string const& name)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            // clang-format off
            return div{class_ = "nui-file-grid-places-item"}(
                span{class_ = "nui-file-grid-places-item-icon"}(Ui5Icons::bookmark()),
                span{class_ = "nui-file-grid-places-item-label"}(name),
                span{class_ = "nui-file-grid-places-remove-btn"}(Ui5Icons::decline())
            );
            // clang-format on
        }

        Nui::ElementRenderer places(Side side)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            auto const isLocal = side == Side::Local;
            // clang-format off
            return div{class_ = "nui-file-grid-places app-part", "aria-hidden"_attr = "true"}(
                div{class_ = "nui-file-grid-origin-card nui-file-grid-origin"}(
                    span{class_ = "nui-file-grid-origin-card-kind"}(
                        Nui::range(AppParts::originLabel(side)),
                        [](long long, Nui::ElementRenderer const& part) -> Nui::ElementRenderer {
                            return part;
                        }
                    ),
                    span{class_ = "nui-file-grid-origin-host"}(
                        span{}("demo@"),
                        span{}(isLocal ? "workstation" : "example.com:22")
                    )
                ),
                div{class_ = "nui-file-grid-places-section-header"}("Places"),
                place(Ui5Icons::home(), "Home"),
                place(Ui5Icons::desktop_mobile(), "Desktop"),
                place(Ui5Icons::download(), "Downloads"),
                place(Ui5Icons::documents(), "Documents"),
                isLocal ? place(Ui5Icons::picture(), "Pictures") : Nui::ElementRenderer{Nui::nil()},
                div{class_ = "nui-file-grid-places-section-header"}("Favorites"),
                favorite("website"),
                favorite(isLocal ? "Documents" : "nginx")
            );
            // clang-format on
        }

        Nui::ElementRenderer tile(Column& column, int index, Item const& item)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            // clang-format off
            return div{
                class_ = Nui::observe(column.selected).generate([index](std::optional<int> const& selected) -> std::string {
                    return selected == std::optional{index} ? "nui-file-grid-item-icons selected"
                                                            : "nui-file-grid-item-icons";
                }),
                id = column.idOf(index),
                role = "option",
                "aria-selected"_attr = Nui::observe(column.selected).generate(
                    [index](std::optional<int> const& selected) -> std::string {
                        return selected == std::optional{index} ? "true" : "false";
                    }
                ),
                onClick = [&column, index](Nui::val event) {
                    event.call<void>("stopPropagation");
                    column.click(index);
                },
                "dblclick"_event = [&column, index](Nui::val) {
                    if (!column.isTouched)
                        column.openItem(index);
                }
            }(
                fileIcon(item.kind),
                div{}(item.name)
            );
            // clang-format on
        }

        Nui::ElementRenderer sideOf(Column& column)
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;
            using Nui::Elements::span;

            auto const isLocal = column.side == Side::Local;
            // clang-format off
            return div{
                class_ = isLocal ? "nui-file-grid-side app-excerpt__side"
                                 : "nui-file-grid-side app-excerpt__side app-excerpt__side--remote"
            }(
                head(),
                div{class_ = "nui-file-grid-side-middle"}(
                    places(column.side),
                    div{
                        class_ = "nui-file-grid-icons",
                        role = "listbox",
                        tabIndex = 0,
                        "aria-label"_attr = Nui::observe(column.path).generate([isLocal](std::string const& path) {
                            return fmt::format("{} files, {}", isLocal ? "Local" : "Remote", path);
                        }),
                        "aria-activedescendant"_attr = Nui::observe(column.selected).generate(
                            [&column](std::optional<int> const& selected) -> std::string {
                                return selected ? column.idOf(*selected) : std::string{};
                            }
                        ),
                        reference.onMaterialize([&column](Nui::val element) {
                            column.grid = element;
                        }),
                        "pointerdown"_event = [&column](Nui::val event) {
                            column.isTouched = event["pointerType"].as<std::string>() != "mouse";
                        },
                        onClick = [&column](Nui::val) {
                            column.selected = std::nullopt;
                        },
                        "keydown"_event = [&column](Nui::WebApi::KeyboardEvent event) {
                            column.press(event);
                        }
                    }(
                        div{class_ = "nui-file-grid-icons-grid", role = "presentation"}(
                            Nui::range(column.items),
                            [&column](long long index, Item const& item) -> Nui::ElementRenderer {
                                return tile(column, static_cast<int>(index), item);
                            }
                        )
                    )
                ),
                AppParts::pathBar(column.side, span{}(column.path))
            );
            // clang-format on
        }
    }

    struct ExplorerExcerpt::Implementation
    {
        Column local{Side::Local};
        Column remote{Side::Remote};
    };

    ExplorerExcerpt::ExplorerExcerpt()
        : impl_{std::make_unique<Implementation>()}
    {}
    ExplorerExcerpt::~ExplorerExcerpt() = default;

    Nui::ElementRenderer ExplorerExcerpt::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{class_ = "app-excerpt__panel"}(
            AppParts::tabBar({"File Explorer", "Command History", "Command Snippets"}),
            div{class_ = "app-excerpt__sides"}(
                sideOf(impl_->local),
                sideOf(impl_->remote)
            )
        );
        // clang-format on
    }

    // Nothing in it moves by itself.
    void ExplorerExcerpt::setRunning(bool)
    {}
}
