#pragma once

#include <nui/frontend/element_renderer.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace NuiSftpPage::Opening
{
    struct Operation
    {
        std::string from;
        std::string into;
        std::int64_t size = 1;
        bool isUpload = true;
        /**
         * @brief More than one for a folder.
         */
        int fileCount = 1;
    };

    /**
     * @brief One operation in the queue of the app, with the progress bar of the app.
     */
    class OperationCard
    {
      public:
        enum class State
        {
            Running,
            Completed,
            Canceled
        };

        explicit OperationCard(Operation operation = {});
        ~OperationCard();
        OperationCard(OperationCard const&) = delete;
        OperationCard& operator=(OperationCard const&) = delete;
        OperationCard(OperationCard&&) = delete;
        OperationCard& operator=(OperationCard&&) = delete;

        /**
         * @param onAction Called for its button, which cancels a running operation and removes an ended one. Without
         * it the card has no controls for a keyboard or a screen reader.
         */
        Nui::ElementRenderer operator()(std::function<void()> onAction = {});

        /**
         * @brief Shows another operation from its start.
         */
        void show(Operation operation);

        /**
         * @brief Completes the operation once all of its bytes are there.
         */
        void advance(std::int64_t bytes, double bytesPerSecond);

        void cancel();

        State state() const;
        std::int64_t bytes() const;
        Operation const& operation() const;

      private:
        struct Implementation;
        std::unique_ptr<Implementation> impl_;
    };
}
