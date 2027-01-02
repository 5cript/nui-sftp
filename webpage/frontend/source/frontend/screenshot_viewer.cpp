#include <frontend/screenshot_viewer.hpp>

#include <frontend/icons.hpp>
#include <frontend/screenshot.hpp>

#include <nui/event_system/event_context.hpp>
#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>
#include <nui/frontend/val.hpp>

#include <optional>

namespace NuiSftpPage
{
    namespace
    {
        struct Scene
        {
            std::string name;
            std::string description;
        };
    }

    struct ScreenshotViewer::Implementation
    {
        Nui::Observed<std::optional<Scene>> scene{};
        Nui::val dialogElement{Nui::val::undefined()};

        void close()
        {
            dialogElement.call<void>("close");
        }
    };

    ScreenshotViewer::ScreenshotViewer()
        : impl_{std::make_unique<Implementation>()}
    {}
    ScreenshotViewer::~ScreenshotViewer() = default;
    ScreenshotViewer::ScreenshotViewer(ScreenshotViewer&&) = default;
    ScreenshotViewer& ScreenshotViewer::operator=(ScreenshotViewer&&) = default;

    void ScreenshotViewer::open(std::string const& name, std::string const& description)
    {
        impl_->scene = Scene{.name = name, .description = description};
        Nui::globalEventContext.executeActiveEventsImmediately();
        impl_->dialogElement.call<void>("showModal");
    }

    Nui::ElementRenderer ScreenshotViewer::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        return dialog{
            class_ = "viewer",
            "aria-label"_attr = "Screenshot",
            onClick =
                [impl = impl_.get()]()
            {
                impl->close();
            },
            reference.onMaterialize(
                [impl = impl_.get()](Nui::val element)
                {
                    impl->dialogElement = element;
                }
            ),
        }(button{class_ = "icon-button viewer__close", type = "button", "aria-label"_attr = "Close"}(icon(Icon::Close)),
            div{
                class_ = "viewer__picture"
            }(Nui::observe(impl_->scene),
                [](std::optional<Scene> const& scene) -> Nui::ElementRenderer
                {
                    if (!scene)
                        return Nui::nil();
                    return figure{}(screenshot(scene->name, scene->description), figcaption{}(scene->description));
                }));
    }
}
