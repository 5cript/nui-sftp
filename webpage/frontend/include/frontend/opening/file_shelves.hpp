#pragma once

#include <frontend/opening/file_entry.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <nui/frontend/val.hpp>

#include <functional>
#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief A file that was sent: the entry and its tiles on both sides.
     */
    struct Shipment
    {
        FileEntry entry;
        Side from;
        /**
         * @brief The elements of the two tiles. They are made anew when the layout of the page changes.
         */
        std::function<Nui::val()> source;
        std::function<Nui::val()> target;
    };

    /**
     * @brief The two sides of a file explorer, small. A file can be dragged to the other side or sent with a click.
     *
     * What happens on the way is up to the callback. The tile on the other side stays faint until arrive() is called.
     */
    class FileShelves
    {
      public:
        /**
         * @param onSend Called for a file the visitor sends. Returns false when it cannot leave now.
         */
        explicit FileShelves(std::function<bool()> canSend, std::function<void(Shipment)> onSend);
        ~FileShelves();
        FileShelves(FileShelves const&) = delete;
        FileShelves& operator=(FileShelves const&) = delete;
        FileShelves(FileShelves&&) = delete;
        FileShelves& operator=(FileShelves&&) = delete;

        Nui::ElementRenderer operator()(Side side);

        /**
         * @brief How many tiles one side has room for. The newest copies stay when it changes.
         */
        void setCapacity(std::size_t capacity);

        /**
         * @brief Puts a file that is dragged back, nothing is sent.
         */
        void cancelDrag();

        /**
         * @brief Sends a local file without a visitor. Does nothing once a visitor has sent one.
         */
        void sendUnasked(std::string const& name);

        /**
         * @brief The file is complete on the other side.
         */
        void arrive(Shipment const& shipment);

        /**
         * @brief The element of one side, undefined before it is shown.
         */
        Nui::val element(Side side) const;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
