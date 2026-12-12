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
     */
    BOOST_DEFINE_ENUM_CLASS(DocumentOpenFailure, NotFound, NotAFile, TooLarge, ReadFailed, UnknownDocument)

    /**
     * @brief Why a save was refused. Vanished and Conflict: the file was deleted or changed since it was opened or
     *        last saved.
     */
    BOOST_DEFINE_ENUM_CLASS(DocumentSaveFailure, UnknownDocument, ReadOnly, Vanished, Conflict, WriteFailed)
}
