#include <frontend/settings/addressable_setting.hpp>

#include <nui/frontend/elements/div.hpp>
#include <nui/frontend/attributes/id.hpp>
#include <nui/frontend/attributes/class.hpp>

Nui::ElementRenderer
addressableSetting(std::string htmlId, Nui::ElementRenderer inner, std::vector<Nui::Attribute> attributes)
{
    using namespace Nui::Attributes;
    using Nui::Elements::div;

    attributes.push_back(id = std::move(htmlId));
    attributes.push_back(class_ = "addressable-setting");
    return div{std::move(attributes)}(std::move(inner));
}