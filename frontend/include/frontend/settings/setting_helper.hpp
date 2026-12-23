#pragma once

#include <frontend/settings/atomic_setting/setting.hpp>

template <bool Disengageable, typename ValueType>
void assignIfValid(
    typename Setting<Disengageable, ValueType>::OutfacingValueType& toSet,
    Setting<Disengageable, ValueType> const& setting
)
{
    if (setting.valueIsValid())
        toSet = setting.value();
}

/**
 * @brief The value of the setting, or the saved one while the input is invalid.
 */
template <bool Disengageable, typename ValueType>
typename Setting<Disengageable, ValueType>::OutfacingValueType validValueOr(
    Setting<Disengageable, ValueType> const& setting,
    typename Setting<Disengageable, ValueType>::OutfacingValueType const& saved
)
{
    return setting.valueIsValid() ? setting.value() : saved;
}
