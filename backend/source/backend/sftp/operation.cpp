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

Operation::KeptPartialFiles Operation::partialFilesOthersWrote(WrittenFiles::Turns const& turns)
{
    KeptPartialFiles written{};
    for (auto const& turn : turns)
    {
        if (!turn->othersWrote())
            continue;
        if (turn->destination().server.empty())
            written.local.push_back(Paths::nativeFromUtf8(turn->partialFile()));
        else if (auto remote = Paths::RemotePath::make(turn->partialFile()); remote)
            written.remote.push_back(*std::move(remote));
    }
    return written;
}

Operation::ReplaceRule Operation::replaceRuleFor(
    bool mayOverwrite,
    std::optional<SharedData::ComparedState> const& comparedDestination
) const
{
    ReplaceRule rule{.mayReplace = mayOverwrite, .expected = comparedDestination};
    if (mayOverwrite || !fileLine_.overwritesAwaited || !turn_)
        return rule;
    const auto arrived = turn_->arrivedState();
    rule.mayReplace = arrived.has_value();
    if (!comparedDestination)
    {
        rule.expected = arrived;
        rule.onlyAwaited = arrived.has_value();
    }
    return rule;
}

Operation::Error Operation::ReplaceRule::explain(Error error) const
{
    if (onlyAwaited && error.type == ErrorType::ChangedSinceCompare)
        return Error{.type = ErrorType::FileExists};
    return error;
}
