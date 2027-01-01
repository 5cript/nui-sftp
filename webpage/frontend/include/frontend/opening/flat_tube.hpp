#pragma once

#include <frontend/tube/ride.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief The tube as a drawing, for browsers without WebGL 2.
     */
    class FlatTube
    {
      public:
        FlatTube();
        ~FlatTube();
        FlatTube(FlatTube const&) = delete;
        FlatTube& operator=(FlatTube const&) = delete;
        FlatTube(FlatTube&&) = delete;
        FlatTube& operator=(FlatTube&&) = delete;

        Nui::ElementRenderer operator()();

        void draw(Tube::Outline const& outline);

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
