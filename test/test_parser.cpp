#include "fix/fix_parser.h"
#include "fix/fix_message.h"
#include <cassert>
#include <cstdio>
#include <cstring>

using namespace fix;

// ============================================================
// Test: Basic NewOrderSingle parse
// ============================================================
void test_parse_new_order_single() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::NewOrderSingle);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(1);
    builder.add_field(tag::ClOrdID, "ORD-001");
    builder.add_field(tag::Symbol, "AAPL");
    builder.add_field(tag::Side, side::Buy);
    builder.add_field(tag::OrderQty, 100);
    builder.add_field(tag::OrdType, ordtype::Limit);
    builder.add_field(tag::Price, 150.25);

    std::string raw = builder.build();

    ParsedMessage msg;
    size_t consumed = 0;
    auto result = FIXParser::parse(raw.data(), raw.size(), msg, consumed);

    assert(result == FIXParser::ParseResult::OK);
    assert(consumed == raw.size());
    assert(msg.msg_type == "D");
    assert(msg.msg_seq_num == 1);
    assert(msg.sender_comp_id == "CLIENT");
    assert(msg.target_comp_id == "EXCHANGE");
    assert(msg.get(tag::ClOrdID) == "ORD-001");
    assert(msg.get(tag::Symbol) == "AAPL");
    assert(msg.get_char(tag::Side) == '1');
    assert(msg.get_int(tag::OrderQty) == 100);
    assert(msg.get_char(tag::OrdType) == '2');
    assert(msg.get_double(tag::Price) == 150.25);

    std::printf("  PASS: test_parse_new_order_single\n");
}

// ============================================================
// Test: ExecutionReport parse
// ============================================================
void test_parse_execution_report() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::ExecutionReport);
    builder.set_sender("EXCHANGE");
    builder.set_target("CLIENT");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(42);
    builder.add_field(tag::OrderID, "ORD-123");
    builder.add_field(tag::ExecID, "EXEC-456");
    builder.add_field(tag::ExecType, ordstatus::Filled);
    builder.add_field(tag::OrdStatus, ordstatus::Filled);
    builder.add_field(tag::ClOrdID, "CLIENT-001");
    builder.add_field(tag::Symbol, "MSFT");
    builder.add_field(tag::Side, side::Sell);
    builder.add_field(tag::LeavesQty, 0);
    builder.add_field(tag::CumQty, 500);
    builder.add_field(tag::AvgPx, 320.50);

    std::string raw = builder.build();

    ParsedMessage msg;
    size_t consumed = 0;
    auto result = FIXParser::parse(raw.data(), raw.size(), msg, consumed);

    assert(result == FIXParser::ParseResult::OK);
    assert(msg.msg_type == "8");
    assert(msg.msg_seq_num == 42);
    assert(msg.get(tag::OrderID) == "ORD-123");
    assert(msg.get_char(tag::ExecType) == '2'); // Filled
    assert(msg.get_int(tag::CumQty) == 500);
    assert(msg.get_double(tag::AvgPx) == 320.50);

    std::printf("  PASS: test_parse_execution_report\n");
}

// ============================================================
// Test: OrderCancelRequest parse
// ============================================================
void test_parse_cancel_request() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::OrderCancelRequest);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.4");
    builder.set_seq_num(5);
    builder.add_field(tag::ClOrdID, "CANCEL-001");
    builder.add_field(tag::OrigClOrdID, "ORD-001");
    builder.add_field(tag::Symbol, "TSLA");
    builder.add_field(tag::Side, side::Buy);
    builder.add_field(tag::OrderQty, 200);

    std::string raw = builder.build();

    ParsedMessage msg;
    size_t consumed = 0;
    auto result = FIXParser::parse(raw.data(), raw.size(), msg, consumed);

    assert(result == FIXParser::ParseResult::OK);
    assert(msg.msg_type == "F");
    assert(msg.begin_string == "FIX.4.4");
    assert(msg.get(tag::OrigClOrdID) == "ORD-001");

    std::printf("  PASS: test_parse_cancel_request\n");
}

// ============================================================
// Test: OrderCancelReplace parse
// ============================================================
void test_parse_cancel_replace() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::OrderCancelReplace);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(10);
    builder.add_field(tag::ClOrdID, "REPLACE-001");
    builder.add_field(tag::OrigClOrdID, "ORD-002");
    builder.add_field(tag::Symbol, "GOOG");
    builder.add_field(tag::Side, side::Sell);
    builder.add_field(tag::OrderQty, 300);
    builder.add_field(tag::OrdType, ordtype::Limit);
    builder.add_field(tag::Price, 2800.00);

    std::string raw = builder.build();

    ParsedMessage msg;
    size_t consumed = 0;
    auto result = FIXParser::parse(raw.data(), raw.size(), msg, consumed);

    assert(result == FIXParser::ParseResult::OK);
    assert(msg.msg_type == "G");
    assert(msg.get(tag::OrigClOrdID) == "ORD-002");
    assert(msg.get_double(tag::Price) == 2800.00);

    std::printf("  PASS: test_parse_cancel_replace\n");
}

// ============================================================
// Test: Checksum validation
// ============================================================
void test_checksum_validation() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::Heartbeat);
    builder.set_sender("A");
    builder.set_target("B");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(1);

    std::string raw = builder.build();

    // Verify valid checksum parses OK
    ParsedMessage msg;
    size_t consumed = 0;
    assert(FIXParser::parse(raw.data(), raw.size(), msg, consumed) == FIXParser::ParseResult::OK);

    // Corrupt a byte in the body and verify checksum fails
    std::string corrupted = raw;
    // Find a byte in the middle and flip it
    size_t mid = corrupted.size() / 2;
    corrupted[mid] ^= 0x01;

    auto result = FIXParser::parse(corrupted.data(), corrupted.size(), msg, consumed);
    // Should fail with either BadChecksum or InvalidFormat
    assert(result != FIXParser::ParseResult::OK);

    std::printf("  PASS: test_checksum_validation\n");
}

// ============================================================
// Test: Incomplete message detection
// ============================================================
void test_incomplete_message() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::NewOrderSingle);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(1);
    builder.add_field(tag::ClOrdID, "ORD-001");

    std::string raw = builder.build();

    // Truncate the message
    std::string truncated = raw.substr(0, raw.size() / 2);

    ParsedMessage msg;
    size_t consumed = 0;
    auto result = FIXParser::parse(truncated.data(), truncated.size(), msg, consumed);
    assert(result == FIXParser::ParseResult::Incomplete);

    std::printf("  PASS: test_incomplete_message\n");
}

// ============================================================
// Test: Logon message
// ============================================================
void test_parse_logon() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::Logon);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(1);
    builder.add_field(tag::EncryptMethod, 0);
    builder.add_field(tag::HeartBtInt, 30);
    builder.add_field(tag::ResetSeqNumFlag, 'Y');

    std::string raw = builder.build();

    ParsedMessage msg;
    size_t consumed = 0;
    auto result = FIXParser::parse(raw.data(), raw.size(), msg, consumed);

    assert(result == FIXParser::ParseResult::OK);
    assert(msg.msg_type == "A");
    assert(msg.get_int(tag::HeartBtInt) == 30);
    assert(msg.get_char(tag::ResetSeqNumFlag) == 'Y');

    std::printf("  PASS: test_parse_logon\n");
}

// ============================================================
// Test: Multiple messages in a single buffer (stream framing)
// ============================================================
void test_stream_framing() {
    FIXMessageBuilder b1;
    b1.set_msg_type(msgtype::Heartbeat);
    b1.set_sender("A");
    b1.set_target("B");
    b1.set_fix_version("FIX.4.2");
    b1.set_seq_num(1);

    FIXMessageBuilder b2;
    b2.set_msg_type(msgtype::Heartbeat);
    b2.set_sender("A");
    b2.set_target("B");
    b2.set_fix_version("FIX.4.2");
    b2.set_seq_num(2);

    std::string combined = b1.build() + b2.build();

    // Parse first message
    ParsedMessage msg;
    size_t consumed = 0;
    auto result = FIXParser::parse(combined.data(), combined.size(), msg, consumed);
    assert(result == FIXParser::ParseResult::OK);
    assert(msg.msg_seq_num == 1);

    // Parse second message from remainder
    size_t remaining = combined.size() - consumed;
    result = FIXParser::parse(combined.data() + consumed, remaining, msg, consumed);
    assert(result == FIXParser::ParseResult::OK);
    assert(msg.msg_seq_num == 2);

    std::printf("  PASS: test_stream_framing\n");
}

// ============================================================
// Test: Zero-copy guarantee (string_views point into buffer)
// ============================================================
void test_zero_copy() {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::NewOrderSingle);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(1);
    builder.add_field(tag::ClOrdID, "ORD-XYZ");
    builder.add_field(tag::Symbol, "AAPL");

    std::string raw = builder.build();

    ParsedMessage msg;
    size_t consumed = 0;
    FIXParser::parse(raw.data(), raw.size(), msg, consumed);

    // Verify string_views point into the original buffer
    auto cl_ord_id = msg.get(tag::ClOrdID);
    assert(cl_ord_id.data() >= raw.data());
    assert(cl_ord_id.data() < raw.data() + raw.size());

    auto symbol = msg.get(tag::Symbol);
    assert(symbol.data() >= raw.data());
    assert(symbol.data() < raw.data() + raw.size());

    std::printf("  PASS: test_zero_copy\n");
}

void run_parser_tests() {
    std::printf("\n=== Parser Tests ===\n");
    test_parse_new_order_single();
    test_parse_execution_report();
    test_parse_cancel_request();
    test_parse_cancel_replace();
    test_checksum_validation();
    test_incomplete_message();
    test_parse_logon();
    test_stream_framing();
    test_zero_copy();
    std::printf("All parser tests passed!\n");
}
