#include <frontend/settings/queue_options.hpp>

#include <frontend/settings/nullopt_reset.hpp>
#include <frontend/settings/setting_helper.hpp>
#include <frontend/session_components/operation_queue/transfer_limit.hpp>

#include <nui/frontend/elements.hpp>
#include <nui/frontend/attributes.hpp>

QueueOptions::QueueOptions(SettingFactory const& factory, std::function<void()> const& onChange)
    : GroupKeys{factory.eventContext()}
    , factory_{factory.forGroup(groupKey)}
    , autoRemoveCompletedOperations{
          factory_.identity({"queueOptions", "autoRemoveCompletedOperations"}),
          onChange,
          valueReset(autoRemoveCompletedOperations, onChange, false),
      }
    , startInPausedState{
          factory_.identity({"queueOptions", "startInPausedState"}),
          onChange,
          valueReset(startInPausedState, onChange, true),
      }
    , liveQueuePageSize{
          factory_.identity({"queueOptions", "liveQueuePageSize"}),
          onChange,
          valueReset(liveQueuePageSize, onChange, 200),
          NumberSetting<int, true>::ConstructionArgs{
              .minValue = 1,
              .maxValue = 1000,
          },
      }
    , transferLimitEnabled{
          factory_.identity({"queueOptions", "transferLimitEnabled"}),
          onChange,
          valueReset(transferLimitEnabled, onChange, false),
      }
    , downloadLimitKibibytesPerSecond{
          factory_.identity({"queueOptions", "downloadLimitKibibytesPerSecond"}),
          onChange,
          valueReset(downloadLimitKibibytesPerSecond, onChange, TransferLimit::noLimit),
          NumberSetting<int, true>::ConstructionArgs{
              .minValue = TransferLimit::minimumRate,
              .maxValue = TransferLimit::maximumRate,
              .validOutsideRange = TransferLimit::noLimit,
          },
      }
    , uploadLimitKibibytesPerSecond{
          factory_.identity({"queueOptions", "uploadLimitKibibytesPerSecond"}),
          onChange,
          valueReset(uploadLimitKibibytesPerSecond, onChange, TransferLimit::noLimit),
          NumberSetting<int, true>::ConstructionArgs{
              .minValue = TransferLimit::minimumRate,
              .maxValue = TransferLimit::maximumRate,
              .validOutsideRange = TransferLimit::noLimit,
          },
      }
{}

void QueueOptions::applyToState(Persistence::QueueOptions& state) const
{
    assignIfValid(state.autoRemoveCompletedOperations, autoRemoveCompletedOperations);
    assignIfValid(state.startInPausedState, startInPausedState);
    assignIfValid(state.liveQueuePageSize, liveQueuePageSize);
    assignIfValid(state.transferLimitEnabled, transferLimitEnabled);
    assignIfValid(state.downloadLimitKibibytesPerSecond, downloadLimitKibibytesPerSecond);
    assignIfValid(state.uploadLimitKibibytesPerSecond, uploadLimitKibibytesPerSecond);
}

void QueueOptions::loadFromState(Persistence::QueueOptions const& state)
{
    autoRemoveCompletedOperations.value(state.autoRemoveCompletedOperations);
    startInPausedState.value(state.startInPausedState);
    liveQueuePageSize.value(state.liveQueuePageSize);
    transferLimitEnabled.value(state.transferLimitEnabled);
    downloadLimitKibibytesPerSecond.value(state.downloadLimitKibibytesPerSecond);
    uploadLimitKibibytesPerSecond.value(state.uploadLimitKibibytesPerSecond);
}

void QueueOptions::assumeDefaultsFrom(Persistence::QueueOptions const& state)
{
    autoRemoveCompletedOperations.inherit(state.autoRemoveCompletedOperations);
    startInPausedState.inherit(state.startInPausedState);
    liveQueuePageSize.inherit(state.liveQueuePageSize);
    transferLimitEnabled.inherit(state.transferLimitEnabled);
    downloadLimitKibibytesPerSecond.inherit(state.downloadLimitKibibytesPerSecond);
    uploadLimitKibibytesPerSecond.inherit(state.uploadLimitKibibytesPerSecond);
}

Nui::ElementRenderer QueueOptions::render()
{
    using namespace Nui::Elements;

    return fragment(
        autoRemoveCompletedOperations(),
        startInPausedState(),
        liveQueuePageSize(),
        transferLimitEnabled(),
        downloadLimitKibibytesPerSecond(),
        uploadLimitKibibytesPerSecond()
    );
}