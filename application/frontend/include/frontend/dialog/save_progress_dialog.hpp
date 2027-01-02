#pragma once

#include <ids/ids.hpp>

#include <nui/frontend/element_renderer.hpp>
#include <roar/detail/pimpl_special_functions.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

/**
 * @brief Lists the saves the app's close waits for, each with how far its upload is, and says when it waits for the
 *        running operations to be aborted.
 */
class SaveProgressDialog
{
  public:
    explicit SaveProgressDialog(std::string id);
    ROAR_PIMPL_SPECIAL_FUNCTIONS(SaveProgressDialog);

    Nui::ElementRenderer operator()();

    /**
     * @brief A save the dialog lists.
     */
    struct Save
    {
        Ids::DocumentId id;
        std::string name;
        /** @brief Where it saves to, the local path or user@host:/path. */
        std::string origin;
        /** @brief A reload under way rather than a save: no bytes to show. */
        bool reloading{false};
    };

    /**
     * @brief The user's way out of the dialog.
     */
    enum class Answer
    {
        QuitWithoutWaiting,
        /** @brief Keeps the text of the documents being saved in local backups, then quits. */
        KeepLocalCopyAndQuit,
        /** @brief Also Escape. */
        BackToTheApp
    };

    /**
     * @brief Shows @p saves, each saving or reloading until its first progress. @p onAnswer runs on the user's
     *        answer, not after close() or another open(). Quit Without Waiting leaves the dialog open, for a question.
     * @param abortingOperations It also says that the running operations are being aborted, until abortingDone().
     * @param offerLocalCopy Offers Keep a Local Copy and Quit, which leaves the dialog open while the copies are kept.
     */
    void
    open(std::vector<Save> saves, bool abortingOperations, bool offerLocalCopy, std::function<void(Answer)> onAnswer);

    /**
     * @brief The operations are aborted, the dialog no longer says they are being aborted.
     */
    void abortingDone();

    /**
     * @brief Shows that the upload of the save of @p id sent @p bytesSent of @p bytesTotal.
     */
    void setProgress(Ids::DocumentId const& id, std::uint64_t bytesSent, std::uint64_t bytesTotal);

    /**
     * @brief Shows the save or reload of @p id as done.
     */
    void setDone(Ids::DocumentId const& id);

    /**
     * @brief Closes the dialog without an answer.
     */
    void close();

    /**
     * @brief Whether the dialog is on screen.
     */
    bool isOpen() const;

    /**
     * @brief Draws the user's eye to the open dialog: a pulse, and the focus on Back to the App.
     */
    void drawAttention();

  private:
    struct Implementation;
    std::unique_ptr<Implementation> impl_;
};
