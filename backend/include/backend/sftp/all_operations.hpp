#include <backend/sftp/operation.hpp>
#include <backend/sftp/download_operation.hpp>
#include <backend/sftp/upload_operation.hpp>
#include <backend/sftp/delete_operation.hpp>
#include <backend/sftp/local_delete_operation.hpp>
#include <backend/sftp/remote_copy_operation.hpp>
#include <backend/sftp/rename_operation.hpp>
#include <backend/sftp/scan_operation.hpp>
#include <backend/sftp/bulk_download_operation.hpp>
#include <backend/sftp/bulk_upload_operation.hpp>
#include <backend/sftp/local_scan_operation.hpp>
#include <backend/sftp/archive_download_operation.hpp>
#include <backend/sftp/archive_upload_operation.hpp>

template <typename FunctionT>
auto Operation::visit(FunctionT&& func) const
{
    using enum SharedData::OperationType;
    switch (type())
    {
        case Download:
        {
            return func(static_cast<DownloadOperation const&>(*this));
        }
        case Upload:
        {
            return func(static_cast<UploadOperation const&>(*this));
        }
        case Scan:
        {
            return func(static_cast<ScanOperation const&>(*this));
        }
        case LocalScan:
        {
            return func(static_cast<LocalScanOperation const&>(*this));
        }
        case BulkDownload:
        {
            return func(static_cast<BulkDownloadOperation const&>(*this));
        }
        case BulkUpload:
        {
            return func(static_cast<BulkUploadOperation const&>(*this));
        }
        case Delete:
        {
            return func(static_cast<DeleteOperation const&>(*this));
        }
        case Rename:
        {
            return func(static_cast<RenameOperation const&>(*this));
        }
        case RemoteCopy:
        case RemoteMove:
        {
            return func(static_cast<RemoteCopyOperation const&>(*this));
        }
        case LocalDelete:
        {
            return func(static_cast<LocalDeleteOperation const&>(*this));
        }
        case ArchiveDownload:
        {
            return func(static_cast<ArchiveDownloadOperation const&>(*this));
        }
        case ArchiveUpload:
        {
            return func(static_cast<ArchiveUploadOperation const&>(*this));
        }
        default:
        {
            Log::error("Operation: Unknown operation type: {}", static_cast<int>(type()));
            return func(std::nullopt);
        }
    }
}