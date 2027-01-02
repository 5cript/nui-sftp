#pragma once

#include <frontend/settings/search/setting_factory.hpp>
#include <frontend/settings/group_keys.hpp>
#include <frontend/settings/atomic_setting/bool_setting.hpp>
#include <frontend/settings/atomic_setting/combo_setting.hpp>
#include <frontend/settings/atomic_setting/text_setting.hpp>
#include <frontend/settings/atomic_setting/number_setting.hpp>
#include <frontend/settings/atomic_setting/path_setting.hpp>

#include <persistence/state/sftp_options.hpp>

#include <functional>

struct SftpOptions : public GroupKeys
{
  private:
    /**
     * @brief Creates the identities of the settings below.
     */
    SettingFactory factory_;

    /**
     * @brief Creates the identities of the download options.
     */
    SettingFactory downloadFactory_;

    /**
     * @brief Creates the identities of the upload options.
     */
    SettingFactory uploadFactory_;

  public:
    struct DownloadOptions
    {
        TextSetting<true> tempFileSuffix;
        BoolSetting<true> mayOverwrite;
        BoolSetting<true> tryContinue;
        BoolSetting<true> inheritPermissions;
        NumberSetting<unsigned short, true> customFilePermissions;
        NumberSetting<unsigned short, true> customDirectoryPermissions;
        BoolSetting<true> reserveSpace;
        BoolSetting<true> doCleanup;
        BoolSetting<true> markAsDownloaded;
        ComboSetting<Persistence::SymlinkHandling, std::string, true> symlinkHandling;
        BoolSetting<true> failFast;
    };
    struct UploadOptions
    {
        TextSetting<true> tempFileSuffix;
        BoolSetting<true> mayOverwrite;
        BoolSetting<true> tryContinue;
        BoolSetting<true> inheritPermissions;
        NumberSetting<unsigned short, true> customFilePermissions;
        NumberSetting<unsigned short, true> customDirectoryPermissions;
        ComboSetting<Persistence::SymlinkHandling, std::string, true> symlinkHandling;
        BoolSetting<true> failFast;
    };
    DownloadOptions downloadOptions;
    UploadOptions uploadOptions;
    PathSetting<true> defaultDirectory;
    Nui::Observed<bool> downloadOptionsEngaged{factory_.eventContext(), false};
    Nui::Observed<bool> uploadOptionsEngaged{factory_.eventContext(), false};

    // How many parallel transfers are allowed?
    NumberSetting<int, true> concurrency;
    // How many of those a single bulk transfer may occupy.
    NumberSetting<int, true> bulkConcurrency;
    NumberSetting<int, true> operationTimeoutSeconds;
    BoolSetting<true> readUserDirectories;

    SftpOptions(SettingFactory const& factory, std::function<void()> const& onChange);

    void applyToState(Persistence::SftpOptions& state) const;
    void loadFromState(Persistence::SftpOptions const& state, bool loadRefs);
    void assumeDefaultsFrom(Persistence::SftpOptions const& state);
    Nui::ElementRenderer render();

  private:
    std::function<void()> onChange_;
    /** @brief The doCleanup of the upload options as loaded: no setting anymore, saved back for older versions. */
    std::optional<bool> legacyUploadDoCleanup_{};
};