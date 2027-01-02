#pragma once

#include <frontend/opening/file_shelves.hpp>

#include <nui/frontend/element_renderer.hpp>

#include <memory>

namespace NuiSftpPage::Opening
{
    /**
     * @brief One row of the operation queue of the app, with the progress bar of the app. Shows the newest transfer.
     */
    class OperationRow
    {
      public:
        OperationRow();
        ~OperationRow();
        OperationRow(OperationRow const&) = delete;
        OperationRow& operator=(OperationRow const&) = delete;
        OperationRow(OperationRow&&) = delete;
        OperationRow& operator=(OperationRow&&) = delete;

        Nui::ElementRenderer operator()();

        /**
         * @brief Shows another transfer from its start.
         */
        void start(Shipment const& shipment);

        /**
         * @param share How much has arrived, 0 to 1.
         * @param bytesPerSecond The speed right now.
         */
        void advance(double share, double bytesPerSecond);

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
