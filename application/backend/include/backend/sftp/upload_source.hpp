#pragma once

#include <utility/shared_input_file_stream.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <system_error>

/**
 * @brief What an UploadOperation reads the bytes it sends from: a local file, or content it was handed.
 */
class UploadSource
{
  public:
    /**
     * @brief Bytes to upload. Nobody changes them while an upload reads them.
     */
    using Content = std::shared_ptr<std::string const>;

    UploadSource() = default;
    ~UploadSource() = default;
    UploadSource(UploadSource const&) = delete;
    UploadSource& operator=(UploadSource const&) = delete;
    UploadSource(UploadSource&&) = delete;
    UploadSource& operator=(UploadSource&&) = delete;

    /**
     * @brief Reads the local file at @p path from its start, see Utility::SharedInputFileStream.
     * @return Whether it is open.
     */
    bool openFile(std::filesystem::path const& path);

    /**
     * @brief Reads @p content from its start.
     */
    void openContent(Content content);

    bool isOpen() const;

    /**
     * @brief How many bytes it has, the next read starts at the beginning again. Nothing when the file cannot tell.
     */
    std::optional<std::uint64_t> size();

    /**
     * @brief Reads into @p into from where the last read ended.
     * @return How many bytes it read, fewer than @p into holds only at the end or when reading failed, see
     *         lastError().
     */
    std::size_t read(std::span<char> into);

    /**
     * @brief The next read starts @p offset bytes from the beginning.
     */
    void seek(std::uint64_t offset);

    /**
     * @brief Why the last open or read of the file failed, empty for content.
     */
    std::error_code lastError() const;

    void close();

  private:
    Utility::SharedInputFileStream file_{};
    Content content_{};
    /** @brief Where the next read of content_ starts. */
    std::uint64_t position_{0};
};
