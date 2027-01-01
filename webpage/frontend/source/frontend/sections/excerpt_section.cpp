#include <frontend/sections/excerpt_section.hpp>

#include <frontend/segmented.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/event_system/range.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>
#include <nui/frontend/elements/nil.hpp>

#include <algorithm>
#include <iterator>
#include <utility>

namespace NuiSftpPage::Sections
{
    struct ExcerptSection::Implementation
    {
        ExcerptSectionContent content;
        Nui::Observed<int> selected{0};
        /**
         * @brief Whether somebody is about to choose something else. Its picture is not loaded before.
         */
        Nui::Observed<bool> areOthersWanted{false};

        explicit Implementation(ExcerptSectionContent sectionContent)
            : content{std::move(sectionContent)}
        {}

        Nui::ElementRenderer words()
        {
            using namespace Nui::Elements;
            using namespace Nui::Attributes;
            using Nui::Elements::div;

            std::vector<std::string> labels;
            std::ranges::transform(content.choices, std::back_inserter(labels), &ExcerptChoice::label);

            // clang-format off
            return div{class_ = "split__words"}(
                h2{}(content.title),
                div{class_ = "split__paragraphs"}(
                    Nui::range(content.paragraphs),
                    [](long long, std::string const& paragraph) -> Nui::ElementRenderer {
                        return p{}(paragraph);
                    }
                ),
                div{class_ = "conditions conditions--single"}(
                    segmented(content.choiceName, std::move(labels), selected, &areOthersWanted)
                ),
                content.note.empty() ? Nui::ElementRenderer{Nui::nil()}
                                     : Nui::ElementRenderer{p{class_ = "split__note"}(content.note)}
            );
            // clang-format on
        }

        auto choiceRenderer()
        {
            return [this](long long position, ExcerptChoice const& choice) -> Nui::ElementRenderer
            {
                using namespace Nui::Elements;
                using namespace Nui::Attributes;
                using Nui::Elements::div;

                auto const index = static_cast<int>(position);
                // clang-format off
                return div{
                    class_ = Nui::observe(selected).generate([index](int current) -> std::string {
                        return current == index ? "excerpt-stack__choice excerpt-stack__choice--selected"
                                                : "excerpt-stack__choice";
                    }),
                }(
                    div{class_ = "excerpt-stack__picture"}(excerptPicture(choice.excerpt, index == 0 ? nullptr : &areOthersWanted)),
                    p{}(choice.explanation)
                );
                // clang-format on
            };
        }
    };

    ExcerptSection::ExcerptSection(ExcerptSectionContent content)
        : impl_{std::make_unique<Implementation>(std::move(content))}
    {}
    ExcerptSection::~ExcerptSection() = default;
    ExcerptSection::ExcerptSection(ExcerptSection&&) = default;
    ExcerptSection& ExcerptSection::operator=(ExcerptSection&&) = default;

    Nui::ElementRenderer ExcerptSection::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::figure;
        using Nui::Elements::section;

        return section{
            class_ = impl_->content.isMirrored ? "section split split--mirrored" : "section split",
            id = impl_->content.id,
        }(impl_->words(),
            figure{
                class_ = "split__figure excerpt-stack glass"
            }(Nui::range(impl_->content.choices), impl_->choiceRenderer()));
    }
}
