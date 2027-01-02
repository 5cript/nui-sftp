#pragma once

#include <shared_data/shared_data.hpp>
#include <utility/describe.hpp>

namespace SharedData
{
    /**
     * @brief Why a document opens read-only: a save would fail or take over another user's file, or the file is
     *        write-protected for its owner.
     */
    BOOST_DEFINE_ENUM_CLASS(DocumentReadOnlyReason, OwnedByAnotherUser, WriteProtected)

    /**
     * @brief Why an open or a reload was refused. UnknownDocument: a reload of a document the store does not know.
     *        NotText: the editor refused a reload whose bytes are not Text mode (until Raw text can take them).
     *        NotConnected: the session of a remote file is gone. StillSaving: a closed document's save to the file did
     *        not end in time. Overlaps: the file is watched or open already, or lies within a watch.
     */
    BOOST_DEFINE_ENUM_CLASS(
        DocumentOpenFailure,
        NotFound,
        NotAFile,
        TooLarge,
        ReadFailed,
        UnknownDocument,
        NotText,
        NotConnected,
        StillSaving,
        Overlaps
    )

    /**
     * @brief Why a save was refused. Vanished: a local file was deleted since it was opened or last saved (a remote
     *        one is written again). Conflict: the file changed since then. NotConnected: the session of a remote
     *        document is gone. Stopped: Stop all, a lost connection or the end of the session stopped it. Save as
     *        alone: TargetExists, a file is at the new path and replacing it was not asked for; NotAFile, something
     *        other than a file is there.
     */
    BOOST_DEFINE_ENUM_CLASS(
        DocumentSaveFailure,
        UnknownDocument,
        ReadOnly,
        Vanished,
        Conflict,
        WriteFailed,
        NotConnected,
        Stopped,
        TargetExists,
        NotAFile
    )
}
