#pragma once

#include <shared_data/shared_data.hpp>
#include <utility/enum_string_convert.hpp>
#include <utility/describe.hpp>

namespace SharedData
{
    BOOST_DEFINE_ENUM_CLASS(
        OperationType,
        Scan,
        LocalScan,
        Download,
        BulkDownload,
        Upload,
        BulkUpload,
        Rename,
        Delete,
        BulkDelete,
        LocalDelete,
        LocalCopy,
        LocalMove,
        RemoteCopy,
        RemoteMove,
        ArchiveDownload,
        ArchiveUpload,
        CustomAction
    )

    /**
     * @brief True for a local copy or move.
     */
    inline bool isLocalTransfer(OperationType type)
    {
        return type == OperationType::LocalCopy || type == OperationType::LocalMove;
    }

    /**
     * @brief True for a copy or move within a server.
     */
    inline bool isTransferWithinServer(OperationType type)
    {
        return type == OperationType::RemoteCopy || type == OperationType::RemoteMove;
    }

    /**
     * @brief True for packing into or unpacking from an archive. Nothing continues its partial file, a cancel always
     *        deletes it.
     */
    inline bool isArchiveTransfer(OperationType type)
    {
        return type == OperationType::ArchiveDownload || type == OperationType::ArchiveUpload;
    }

    /**
     * @brief True for a transfer from the server, its partial files are local.
     */
    inline bool isDownload(OperationType type)
    {
        return type == OperationType::Download || type == OperationType::BulkDownload ||
            type == OperationType::ArchiveDownload;
    }

    /**
     * @brief True for the operations of the local operation queue, which runs apart from the sessions.
     */
    inline bool isLocalOperation(OperationType type)
    {
        return type == OperationType::LocalDelete || isLocalTransfer(type);
    }
}