#pragma once

#include <frontend/excerpt.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <memory>
#include <string>
#include <vector>

namespace NuiSftpPage::Sections
{
    /**
     * @brief One of the pictures of an ExcerptSection.
     */
    struct ExcerptChoice
    {
        std::string label;
        /**
         * @brief Stands below the picture.
         */
        std::string explanation;
        Excerpt excerpt;
    };

    struct ExcerptSectionContent
    {
        std::string id;
        std::string title;
        std::vector<std::string> paragraphs;
        std::string note;
        /**
         * @brief What the buttons choose, for assistive technology.
         */
        std::string choiceName;
        std::vector<ExcerptChoice> choices;
        /**
         * @brief The picture stands left of the words.
         */
        bool isMirrored;
    };

    /**
     * @brief Words beside real pictures of the app, with buttons to change the picture.
     */
    class ExcerptSection
    {
      public:
        explicit ExcerptSection(ExcerptSectionContent content);
        ~ExcerptSection();
        ExcerptSection(ExcerptSection const&) = delete;
        ExcerptSection& operator=(ExcerptSection const&) = delete;
        ExcerptSection(ExcerptSection&&);
        ExcerptSection& operator=(ExcerptSection&&);

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
