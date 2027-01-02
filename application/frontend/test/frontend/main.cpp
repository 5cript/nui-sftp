#include "test_attention_state.hpp"
#include "test_cancel_all.hpp"
#include "test_close_tab_rules.hpp"
#include "test_dialog_key_rules.hpp"
#include "test_document_origin.hpp"
#include "test_drop_handler.hpp"
#include "test_drop_text.hpp"
#include "test_file_tracking_texts.hpp"
#include "test_in_flight_row_list.hpp"
#include "test_in_flight_rows.hpp"
#include "test_item_names.hpp"
#include "test_item_order.hpp"
#include "test_numbered_saves.hpp"
#include "test_operation_list.hpp"
#include "test_copy_candidates.hpp"
#include "test_overwrite_decisions.hpp"
#include "test_pending_selection.hpp"
#include "test_problem_list.hpp"
#include "test_proxy_notices.hpp"
#include "test_reconnect_cycle.hpp"
#include "test_save_failure.hpp"
#include "test_selection_model.hpp"
#include "test_session_part.hpp"
#include "test_side_columns.hpp"
#include "test_side_paths.hpp"
#include "test_tile_size.hpp"
#include "test_tracking_model.hpp"
#include "test_transfer_candidates.hpp"
#include "test_transfer_limit.hpp"
#include "test_transfer_target.hpp"

#include <gtest/gtest.h>

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
