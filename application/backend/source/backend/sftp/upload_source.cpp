#include <backend/sftp/upload_source.hpp>

#include <algorithm>
#include <ios>
#include <utility>

bool UploadSource::openFile(std::filesystem::path const& path)
{
    content_.reset();
    file_.open(path);
    return file_.is_open();
}

void UploadSource::openContent(Content content)
{
    file_.close();
    content_ = std::move(content);
    position_ = 0;
}

bool UploadSource::isOpen() const
{
    return content_ != nullptr || file_.is_open();
}

std::optional<std::uint64_t> UploadSource::size()
{
    if (content_)
    {
        position_ = 0;
        return content_->size();
    }
    file_.seekg(0, std::ios::end);
    const auto end = file_.tellg();
    file_.seekg(0, std::ios::beg);
    if (!file_.good() || end < 0)
        return std::nullopt;
    return static_cast<std::uint64_t>(end);
}

std::size_t UploadSource::read(std::span<char> into)
{
    if (content_)
    {
        const auto start = std::min<std::uint64_t>(position_, content_->size());
        const auto count = std::min<std::uint64_t>(into.size(), content_->size() - start);
        std::copy_n(content_->data() + start, count, into.data());
        position_ = start + count;
        return static_cast<std::size_t>(count);
    }
    file_.read(into.data(), static_cast<std::streamsize>(into.size()));
    return static_cast<std::size_t>(file_.gcount());
}

void UploadSource::seek(std::uint64_t offset)
{
    if (content_)
    {
        position_ = offset;
        return;
    }
    file_.seekg(static_cast<std::streamoff>(offset));
}

std::error_code UploadSource::lastError() const
{
    if (content_)
        return {};
    return file_.lastError();
}

void UploadSource::close()
{
    content_.reset();
    file_.close();
}
