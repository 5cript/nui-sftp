#include <nui-file-explorer/file_grid.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/api/dom_rect.hpp>

#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/api/console.hpp>

#include <fmt/format.h>

#include <algorithm>
#include <optional>
#include <string>

using namespace std::string_literals;

namespace NuiFileExplorer
{
    struct FileGrid::Implementation
    {
        Side leftSide;
        std::optional<Side> rightSide;

        bool swapSides{false};
        std::function<void(bool)> onSidesSwapped{};
        /**
         * @brief Width of the left column in percent, once the user dragged the divider.
         */
        std::optional<double> leftColumnPercent{};
        std::weak_ptr<Nui::Dom::BasicElement> grabber{};
        std::weak_ptr<Nui::Dom::BasicElement> grid{};
        std::weak_ptr<Nui::Dom::BasicElement> divider{};
        bool dragging{false};
        Nui::WebApi::AbortController mouseMoveAbort{};
        Nui::WebApi::AbortController mouseUpAbort{};

        bool checkReferencesForGrab()
        {
            auto grabElement = grabber.lock();
            auto gridElement = grid.lock();
            auto dividerElement = divider.lock();
            if (!grabElement || !gridElement || !dividerElement)
                return false;
            return true;
        }

        Implementation(
            SideSettings const& leftSettings,
            std::unique_ptr<ISideModel> leftModel,
            SideSettings const& rightSettings,
            std::unique_ptr<ISideModel> rightModel
        )
            : leftSide{leftSettings, std::move(leftModel)}
            , rightSide{std::make_optional<Side>(rightSettings, std::move(rightModel))}
        {}

        Implementation(SideSettings const& leftSettings, std::unique_ptr<ISideModel> leftModel)
            : leftSide{leftSettings, std::move(leftModel)}
            , rightSide{std::nullopt}
        {}

        Side* findSide(SideId const& id)
        {
            for (auto* side : {&leftSide, rightSide ? &*rightSide : nullptr})
            {
                if (side && side->identity().id == id)
                    return side;
            }
            return nullptr;
        }

        std::function<Side*(SideId const&)> sideFinder()
        {
            return [this](SideId const& id)
            {
                return findSide(id);
            };
        }

        std::string gridColumns() const
        {
            if (!rightSide)
                return "grid-template-columns: 1fr";
            if (!leftColumnPercent)
                return "grid-template-columns: 1fr 1fr";
            return fmt::format("grid-template-columns: {}% {}%", *leftColumnPercent, 100. - *leftColumnPercent);
        }

        std::optional<std::string> dividerLeft() const
        {
            if (!leftColumnPercent)
                return std::nullopt;
            return fmt::format("left: {}%", *leftColumnPercent);
        }

        /**
         * @brief Moves the rendered columns, divider and grabber to leftColumnPercent.
         */
        void applyColumnSplit() const
        {
            if (!leftColumnPercent)
                return;
            const auto percent = fmt::format("{}%", *leftColumnPercent);
            if (auto element = grid.lock(); element)
                element->val()["style"].set(
                    "gridTemplateColumns", fmt::format("{} {}%", percent, 100. - *leftColumnPercent)
                );
            for (auto const& weakElement : {divider, grabber})
            {
                if (auto element = weakElement.lock(); element)
                    element->val()["style"].set("left", percent);
            }
        }

        /**
         * @brief Shows the sides in swapped columns or not, each side keeps the width the user dragged it to. The
         * columns follow on the next sync of events, the sides are not rendered again.
         */
        void showSwapped(bool doSwap)
        {
            if (doSwap != swapSides && leftColumnPercent)
            {
                leftColumnPercent = 100. - *leftColumnPercent;
                applyColumnSplit();
            }
            swapSides = doSwap;
            leftSide.displayedOnLeft(!doSwap);
            if (rightSide)
                rightSide->displayedOnLeft(doSwap);
        }

        /**
         * @brief The user picked the origin of the other side in the origin menu of a side.
         */
        void swapByUser()
        {
            showSwapped(!swapSides);
            if (onSidesSwapped)
                onSidesSwapped(swapSides);
        }
    };

    FileGrid::FileGrid(
        SideSettings const& leftSettings,
        SideSettings const& rightSettings,
        std::unique_ptr<ISideModel> leftModel,
        std::unique_ptr<ISideModel> rightModel
    )
        : impl_(
              std::make_unique<Implementation>(leftSettings, std::move(leftModel), rightSettings, std::move(rightModel))
          )
    {
        impl_->leftSide.initialize(&impl_->rightSide.value(), impl_->sideFinder());
        impl_->rightSide->initialize(&impl_->leftSide, impl_->sideFinder());
        impl_->showSwapped(false);

        const auto swapByUser = [impl = impl_.get()]()
        {
            impl->swapByUser();
        };
        impl_->leftSide.onSwapRequested(swapByUser);
        impl_->rightSide->onSwapRequested(swapByUser);
    }
    FileGrid::FileGrid(SideSettings const& leftSettings, std::unique_ptr<ISideModel> leftModel)
        : impl_(std::make_unique<Implementation>(leftSettings, std::move(leftModel)))
    {
        impl_->leftSide.initialize(nullptr, impl_->sideFinder());
    }
    FileGrid::~FileGrid()
    {
        if (moveDetector_.wasMoved())
            return;

        impl_->mouseUpAbort.abort();
        impl_->mouseMoveAbort.abort();
    }
    FileGrid::FileGrid(FileGrid&&) = default;
    FileGrid& FileGrid::operator=(FileGrid&&) = default;

    Side& FileGrid::leftSide()
    {
        return impl_->leftSide;
    }
    Side* FileGrid::rightSide()
    {
        return impl_->rightSide ? &impl_->rightSide.value() : nullptr;
    }

    Side* FileGrid::findSide(SideId const& id)
    {
        return impl_->findSide(id);
    }

    void FileGrid::onUneventfulClick()
    {
        impl_->leftSide.onUneventfulClick();
        if (impl_->rightSide)
            impl_->rightSide->onUneventfulClick();
    }

    void FileGrid::closeMenus()
    {
        impl_->leftSide.closeMenus();
        if (impl_->rightSide)
            impl_->rightSide->closeMenus();
    }

    void FileGrid::swapSides(bool doSwap)
    {
        impl_->showSwapped(doSwap);
        Nui::globalEventContext.executeActiveEventsImmediately();
    }

    bool FileGrid::sidesSwapped() const
    {
        return impl_->swapSides;
    }

    void FileGrid::onSidesSwapped(std::function<void(bool)> callback)
    {
        impl_->onSidesSwapped = std::move(callback);
    }

    void FileGrid::texts(Texts const& value)
    {
        impl_->leftSide.texts(value);
        if (impl_->rightSide)
            impl_->rightSide->texts(value);
    }

    ISideModel& FileGrid::leftModel()
    {
        return impl_->leftSide.model();
    }
    ISideModel* FileGrid::rightModel()
    {
        return impl_->rightSide ? &impl_->rightSide->model() : nullptr;
    }

    Nui::ElementRenderer FileGrid::operator()(std::vector<Nui::Attribute>&& attributes)
    {
        using namespace std::string_literals;
        using namespace Nui;
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        attributes.emplace_back(
            onClick =
                [this](Nui::val)
            {
                onUneventfulClick();
            }
        );
        attributes.emplace_back(class_ = "nui-file-grid nui-file-grid-background");

        impl_->mouseUpAbort.abort();
        impl_->mouseMoveAbort.abort();
        impl_->dragging = false;

        impl_->checkReferencesForGrab();

        auto* left = &impl_->leftSide;
        auto* right = impl_->rightSide ? &impl_->rightSide.value() : nullptr;

        // clang-format off
        return div {
            std::move(attributes)
        }(
            div{
                class_ = "nui-file-grid-content",
                style = impl_->gridColumns(),
                reference = [this](std::weak_ptr<Nui::Dom::BasicElement> elem) {
                    impl_->grid = elem;
                }
            }(
                (*left)(),
                right ? (*right)() : Nui::nil(),
                right ? div{
                    class_ = "nui-file-grid-divider",
                    style = impl_->dividerLeft(),
                    reference = [this](std::weak_ptr<Nui::Dom::BasicElement> elem) {
                        impl_->divider = elem;
                    }
                }() : Nui::nil(),
                right ? div{
                    class_ = "nui-file-grid-grabber",
                    style = impl_->dividerLeft(),
                    reference = [this](std::weak_ptr<Nui::Dom::BasicElement> elem) {
                        impl_->grabber = elem;

                        // A grabber rendered again replaces the listeners of the one before.
                        impl_->mouseMoveAbort.abort();
                        impl_->mouseUpAbort.abort();

                        auto options = Nui::val::object();
                        impl_->mouseMoveAbort = {};
                        options.set("signal", impl_->mouseMoveAbort.signal().val());

                        Nui::val::global("window").call<void>(
                            "addEventListener",
                            "mousemove"s,
                            Nui::bind(
                                [this](Nui::val rawEvent)
                                {
                                    Nui::WebApi::MouseEvent event{std::move(rawEvent)};
                                    if (!impl_->checkReferencesForGrab())
                                        return;

                                    if (!impl_->dragging)
                                        return;

                                    auto grid = impl_->grid.lock();
                                    const auto rect = Nui::WebApi::DomRect{grid->val().call<Nui::val>("getBoundingClientRect")};
                                    const auto x = event.clientX() - rect.left();
                                    impl_->leftColumnPercent = std::max(10., std::min(90., (x / rect.width()) * 100.));
                                    impl_->applyColumnSplit();
                                },
                                std::placeholders::_1
                            ),
                            options
                        );

                        auto options2 = Nui::val::object();
                        impl_->mouseUpAbort = {};
                        options2.set("signal", impl_->mouseUpAbort.signal().val());

                        Nui::val::global("window").call<void>(
                            "addEventListener",
                            "mouseup"s,
                            Nui::bind(
                                [this](Nui::val)
                                {
                                    if (!impl_->checkReferencesForGrab())
                                        return;
                                    impl_->dragging = false;
                                },
                                std::placeholders::_1
                            ),
                            options2
                        );
                    },
                    !("mousedown"_event = [this](Nui::WebApi::MouseEvent) {
                        impl_->dragging = true;
                    })
                }() : Nui::nil()
            )
        );
        // clang-format on
    }
}