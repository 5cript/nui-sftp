#include <backend/sftp/operation.hpp>
#include <paths/native.hpp>

#include <algorithm>
#include <iterator>

Operation::KeptPartialFiles Operation::partialFilesIn(WrittenFiles const& files, std::string const& server)
{
    KeptPartialFiles written{};
    std::ranges::transform(files.partialFiles({}), std::back_inserter(written.local), Paths::nativeFromUtf8);
    if (server.empty())
        return written;
    for (auto const& path : files.partialFiles(server))
    {
        if (auto remote = Paths::RemotePath::make(path); remote)
            written.remote.push_back(*std::move(remote));
    }
    return written;
}
