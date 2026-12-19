#include "test_byte_order_mark.hpp"
#include "test_byte_search.hpp"
#include "test_detect.hpp"
#include "test_escape_codec.hpp"
#include "test_hex_rows.hpp"
#include "test_hex_view.hpp"
#include "test_language_match.hpp"
#include "test_line_endings.hpp"
#include "test_open_documents.hpp"
#include "test_raw_text_lines.hpp"
#include "test_raw_text_markers.hpp"
#include "test_terminator_table.hpp"
#include "test_unsaved_sequence.hpp"

#include <gtest/gtest.h>

int main(int argc, char** argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
