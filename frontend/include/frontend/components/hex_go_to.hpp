#pragma once

#include <frontend/documents/document_store.hpp>
#include <ids/ids.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <cstddef>
#include <functional>
#include <memory>

namespace Components
{
    /**
     * @brief The Go to offset field of the Hex view: takes an offset in hex after 0x or in decimal, Enter goes there.
     */
    class HexGoTo
    {
      public:
        /**
         * @param onGo Called with the offset to put the cursor at, after the field closed.
         * @param onClose Called when the field closes by Escape, to give the focus back.
         */
        HexGoTo(
            Documents::DocumentStore* store,
            Ids::DocumentId id,
            std::function<void(std::size_t)> onGo,
            std::function<void()> onClose
        );
        ROAR_PIMPL_SPECIAL_FUNCTIONS(HexGoTo);

        /**
         * @brief Shows the field, empty, and focuses it.
         */
        void open();

        /**
         * @brief Hides the field.
         */
        void close();

        Nui::ElementRenderer operator()();

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
