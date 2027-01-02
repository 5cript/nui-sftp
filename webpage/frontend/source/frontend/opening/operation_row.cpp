#include <frontend/opening/operation_row.hpp>

#include <frontend/opening/operation_card.hpp>

#include <nui/event_system/observed_value.hpp>
#include <nui/event_system/observed_value_combinator.hpp>
#include <nui/frontend/attributes.hpp>
#include <nui/frontend/elements.hpp>

#include <fmt/format.h>

#include <cstdint>
#include <string>

namespace NuiSftpPage::Opening
{
    struct OperationRow::Implementation
    {
        OperationCard card{};
        Nui::Observed<bool> isShown{false};
        /**
         * @brief Read out once a transfer is complete. The numbers in between would never end.
         */
        Nui::Observed<std::string> announcement{};
        FileEntry entry{};
    };

    OperationRow::OperationRow()
        : impl_{std::make_unique<Implementation>()}
    {}
    OperationRow::~OperationRow() = default;

    Nui::ElementRenderer OperationRow::operator()()
    {
        using namespace Nui::Elements;
        using namespace Nui::Attributes;
        using Nui::Elements::div;

        // clang-format off
        return div{class_ = "operation"}(
            p{class_ = "visually-hidden", role = "status"}(impl_->announcement),
            div{
                class_ = Nui::observe(impl_->isShown).generate([](bool isShown) -> std::string {
                    return isShown ? "operation__card app-look operation__card--shown" : "operation__card app-look";
                }),
                // It only shows the newest transfer.
                "inert"_attr = true,
                "aria-hidden"_attr = "true"
            }(
                impl_->card()
            )
        );
        // clang-format on
    }

    void OperationRow::start(Shipment const& shipment)
    {
        auto const& entry = shipment.entry;
        impl_->entry = entry;
        impl_->card.show({
            .from = fmt::format("{}/{}", directoryOf(shipment.from), entry.name),
            .into = fmt::format("{}/{}", directoryOf(opposite(shipment.from)), entry.name),
            .size = entry.size,
            .isUpload = shipment.from == Side::Local,
            .fileCount = entry.fileCount,
        });
        impl_->announcement.assignChecked(std::string{});
        impl_->isShown.assignChecked(true);
    }

    void OperationRow::advance(double share, double bytesPerSecond)
    {
        auto const isDone = share >= 1.0;
        auto const& entry = impl_->entry;
        impl_->card.advance(
            isDone ? entry.size : static_cast<std::int64_t>(std::llround(share * static_cast<double>(entry.size))),
            bytesPerSecond
        );
        if (isDone)
            impl_->announcement.assignChecked(fmt::format("The copy of {} is complete.", entry.name));
    }
}
