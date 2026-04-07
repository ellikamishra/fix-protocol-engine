#include "fix/fix_session.h"
#include <cassert>
#include <cstdio>
#include <vector>

using namespace fix;

// ============================================================
// Test: Logon handshake (initiator side)
// ============================================================
void test_logon_initiator() {
    SessionConfig config;
    config.sender_comp_id = "CLIENT";
    config.target_comp_id = "EXCHANGE";
    config.fix_version = "FIX.4.2";
    config.heartbeat_interval_sec = 30;

    FIXSession session(config);

    // Capture outbound messages
    std::vector<std::string> sent;
    session.set_send_callback([&](const std::string& msg) {
        sent.push_back(msg);
    });

    assert(session.state() == SessionState::DISCONNECTED);

    // Initiate logon
    session.initiate_logon();
    assert(session.state() == SessionState::LOGON_SENT);
    assert(sent.size() == 1);

    // Simulate receiving Logon response from counterparty
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::Logon);
    builder.set_sender("EXCHANGE");
    builder.set_target("CLIENT");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(1);
    builder.add_field(tag::EncryptMethod, 0);
    builder.add_field(tag::HeartBtInt, 30);
    auto logon_ack = builder.build();

    session.on_data_received(logon_ack.data(), logon_ack.size());
    assert(session.state() == SessionState::ACTIVE);

    std::printf("  PASS: test_logon_initiator\n");
}

// ============================================================
// Test: Logon handshake (acceptor side)
// ============================================================
void test_logon_acceptor() {
    SessionConfig config;
    config.sender_comp_id = "EXCHANGE";
    config.target_comp_id = "CLIENT";
    config.fix_version = "FIX.4.2";
    config.heartbeat_interval_sec = 30;

    FIXSession session(config);

    std::vector<std::string> sent;
    session.set_send_callback([&](const std::string& msg) {
        sent.push_back(msg);
    });

    // Simulate receiving Logon from initiator
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::Logon);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(1);
    builder.add_field(tag::EncryptMethod, 0);
    builder.add_field(tag::HeartBtInt, 30);
    auto logon = builder.build();

    session.on_data_received(logon.data(), logon.size());

    // Should have sent Logon back and be ACTIVE
    assert(session.state() == SessionState::ACTIVE);
    assert(sent.size() == 1); // Logon response

    std::printf("  PASS: test_logon_acceptor\n");
}

// ============================================================
// Test: Heartbeat response to TestRequest
// ============================================================
void test_heartbeat_response() {
    SessionConfig config;
    config.sender_comp_id = "A";
    config.target_comp_id = "B";
    config.fix_version = "FIX.4.2";

    FIXSession session(config);

    std::vector<std::string> sent;
    session.set_send_callback([&](const std::string& msg) {
        sent.push_back(msg);
    });

    // Fast-forward to ACTIVE state
    session.initiate_logon();

    FIXMessageBuilder b;
    b.set_msg_type(msgtype::Logon);
    b.set_sender("B");
    b.set_target("A");
    b.set_fix_version("FIX.4.2");
    b.set_seq_num(1);
    b.add_field(tag::EncryptMethod, 0);
    b.add_field(tag::HeartBtInt, 30);
    auto logon_ack = b.build();
    session.on_data_received(logon_ack.data(), logon_ack.size());
    assert(session.state() == SessionState::ACTIVE);

    // Now send a TestRequest
    sent.clear();
    FIXMessageBuilder tr;
    tr.set_msg_type(msgtype::TestRequest);
    tr.set_sender("B");
    tr.set_target("A");
    tr.set_fix_version("FIX.4.2");
    tr.set_seq_num(2);
    tr.add_field(tag::TestReqID, "TEST-1");
    auto test_req = tr.build();

    session.on_data_received(test_req.data(), test_req.size());

    // Should have sent a Heartbeat with TestReqID
    assert(sent.size() == 1);

    // Parse the response to verify it's a Heartbeat with matching TestReqID
    ParsedMessage reply;
    size_t consumed;
    auto result = FIXParser::parse(sent[0].data(), sent[0].size(), reply, consumed);
    assert(result == FIXParser::ParseResult::OK);
    assert(reply.msg_type == "0"); // Heartbeat
    assert(reply.get(tag::TestReqID) == "TEST-1");

    std::printf("  PASS: test_heartbeat_response\n");
}

// ============================================================
// Test: Sequence number tracking
// ============================================================
void test_sequence_tracking() {
    SessionConfig config;
    config.sender_comp_id = "A";
    config.target_comp_id = "B";
    config.fix_version = "FIX.4.2";

    FIXSession session(config);
    session.set_send_callback([](const std::string&) {});

    // Logon
    session.initiate_logon();
    FIXMessageBuilder b;
    b.set_msg_type(msgtype::Logon);
    b.set_sender("B");
    b.set_target("A");
    b.set_fix_version("FIX.4.2");
    b.set_seq_num(1);
    b.add_field(tag::EncryptMethod, 0);
    b.add_field(tag::HeartBtInt, 30);
    auto logon_ack = b.build();
    session.on_data_received(logon_ack.data(), logon_ack.size());

    assert(session.next_outbound_seq() == 2); // Sent Logon (seq=1), next is 2
    assert(session.expected_inbound_seq() == 2); // Received Logon (seq=1), expect 2

    // Send an app message
    session.send_app_message(msgtype::NewOrderSingle, [](FIXMessageBuilder& mb) {
        mb.add_field(tag::ClOrdID, "ORD-1");
        mb.add_field(tag::Symbol, "AAPL");
        mb.add_field(tag::Side, side::Buy);
        mb.add_field(tag::OrderQty, 100);
        mb.add_field(tag::OrdType, ordtype::Limit);
        mb.add_field(tag::Price, 150.0);
    });

    assert(session.next_outbound_seq() == 3);

    std::printf("  PASS: test_sequence_tracking\n");
}

// ============================================================
// Test: Gap detection triggers ResendRequest
// ============================================================
void test_gap_detection() {
    SessionConfig config;
    config.sender_comp_id = "A";
    config.target_comp_id = "B";
    config.fix_version = "FIX.4.2";

    FIXSession session(config);

    std::vector<std::string> sent;
    session.set_send_callback([&](const std::string& msg) {
        sent.push_back(msg);
    });

    int app_msgs_received = 0;
    session.set_app_message_callback([&](const ParsedMessage&) {
        app_msgs_received++;
    });

    // Logon
    session.initiate_logon();
    FIXMessageBuilder b;
    b.set_msg_type(msgtype::Logon);
    b.set_sender("B");
    b.set_target("A");
    b.set_fix_version("FIX.4.2");
    b.set_seq_num(1);
    b.add_field(tag::EncryptMethod, 0);
    b.add_field(tag::HeartBtInt, 30);
    auto logon_ack = b.build();
    session.on_data_received(logon_ack.data(), logon_ack.size());
    sent.clear();

    // Send message with seq=5 (gap: expected=2, missing 2,3,4)
    FIXMessageBuilder gapped;
    gapped.set_msg_type(msgtype::ExecutionReport);
    gapped.set_sender("B");
    gapped.set_target("A");
    gapped.set_fix_version("FIX.4.2");
    gapped.set_seq_num(5);
    gapped.add_field(tag::OrderID, "ORD-1");
    gapped.add_field(tag::ExecID, "EXEC-1");
    gapped.add_field(tag::ExecType, ordstatus::New);
    gapped.add_field(tag::OrdStatus, ordstatus::New);
    gapped.add_field(tag::ClOrdID, "ORD-1");
    gapped.add_field(tag::Symbol, "AAPL");
    gapped.add_field(tag::Side, side::Buy);
    gapped.add_field(tag::LeavesQty, 100);
    gapped.add_field(tag::CumQty, 0);
    gapped.add_field(tag::AvgPx, 0.0);
    auto gap_msg = gapped.build();

    session.on_data_received(gap_msg.data(), gap_msg.size());

    // Should have sent a ResendRequest for seqs 2-4
    assert(!sent.empty());
    ParsedMessage resend;
    size_t consumed;
    FIXParser::parse(sent.back().data(), sent.back().size(), resend, consumed);
    assert(resend.msg_type == "2"); // ResendRequest
    assert(resend.get_int(tag::BeginSeqNo) == 2);
    assert(resend.get_int(tag::EndSeqNo) == 4);

    // The app message should NOT have been delivered yet (out of order)
    assert(app_msgs_received == 0);

    std::printf("  PASS: test_gap_detection\n");
}

// ============================================================
// Test: SequenceReset-GapFill resolves gap and delivers queued
// ============================================================
void test_gap_fill_recovery() {
    SessionConfig config;
    config.sender_comp_id = "A";
    config.target_comp_id = "B";
    config.fix_version = "FIX.4.2";

    FIXSession session(config);
    session.set_send_callback([](const std::string&) {});

    int app_msgs_received = 0;
    session.set_app_message_callback([&](const ParsedMessage&) {
        app_msgs_received++;
    });

    // Logon
    session.initiate_logon();
    FIXMessageBuilder b;
    b.set_msg_type(msgtype::Logon);
    b.set_sender("B");
    b.set_target("A");
    b.set_fix_version("FIX.4.2");
    b.set_seq_num(1);
    b.add_field(tag::EncryptMethod, 0);
    b.add_field(tag::HeartBtInt, 30);
    auto logon_ack = b.build();
    session.on_data_received(logon_ack.data(), logon_ack.size());

    // Simulate gap: receive seq=3 (missing seq=2)
    FIXMessageBuilder gapped;
    gapped.set_msg_type(msgtype::ExecutionReport);
    gapped.set_sender("B");
    gapped.set_target("A");
    gapped.set_fix_version("FIX.4.2");
    gapped.set_seq_num(3);
    gapped.add_field(tag::OrderID, "ORD-1");
    gapped.add_field(tag::ExecID, "EXEC-1");
    gapped.add_field(tag::ExecType, ordstatus::New);
    gapped.add_field(tag::OrdStatus, ordstatus::New);
    gapped.add_field(tag::ClOrdID, "ORD-1");
    gapped.add_field(tag::Symbol, "AAPL");
    gapped.add_field(tag::Side, side::Buy);
    gapped.add_field(tag::LeavesQty, 100);
    gapped.add_field(tag::CumQty, 0);
    gapped.add_field(tag::AvgPx, 0.0);
    auto gap_msg = gapped.build();
    session.on_data_received(gap_msg.data(), gap_msg.size());

    assert(app_msgs_received == 0); // Not yet delivered

    // Now send SequenceReset-GapFill to advance past the gap
    FIXMessageBuilder sr;
    sr.set_msg_type(msgtype::SequenceReset);
    sr.set_sender("B");
    sr.set_target("A");
    sr.set_fix_version("FIX.4.2");
    sr.set_seq_num(2);
    sr.add_field(tag::GapFillFlag, 'Y');
    sr.add_field(tag::NewSeqNo, 3); // Skip to seq 3
    auto seq_reset = sr.build();
    session.on_data_received(seq_reset.data(), seq_reset.size());

    // Now the queued message (seq=3) should be delivered
    assert(app_msgs_received == 1);

    std::printf("  PASS: test_gap_fill_recovery\n");
}

// ============================================================
// Test: Logout handshake
// ============================================================
void test_logout() {
    SessionConfig config;
    config.sender_comp_id = "A";
    config.target_comp_id = "B";
    config.fix_version = "FIX.4.2";

    FIXSession session(config);

    std::vector<std::string> sent;
    session.set_send_callback([&](const std::string& msg) {
        sent.push_back(msg);
    });

    // Logon
    session.initiate_logon();
    FIXMessageBuilder b;
    b.set_msg_type(msgtype::Logon);
    b.set_sender("B");
    b.set_target("A");
    b.set_fix_version("FIX.4.2");
    b.set_seq_num(1);
    b.add_field(tag::EncryptMethod, 0);
    b.add_field(tag::HeartBtInt, 30);
    auto logon_ack = b.build();
    session.on_data_received(logon_ack.data(), logon_ack.size());
    assert(session.state() == SessionState::ACTIVE);

    // Initiate logout
    session.initiate_logout("Done");
    assert(session.state() == SessionState::LOGOUT_SENT);

    // Receive logout ack
    FIXMessageBuilder lb;
    lb.set_msg_type(msgtype::Logout);
    lb.set_sender("B");
    lb.set_target("A");
    lb.set_fix_version("FIX.4.2");
    lb.set_seq_num(2);
    auto logout_ack = lb.build();
    session.on_data_received(logout_ack.data(), logout_ack.size());

    assert(session.state() == SessionState::DISCONNECTED);

    std::printf("  PASS: test_logout\n");
}

// ============================================================
// Test: Message store for resend support
// ============================================================
void test_message_store() {
    SessionConfig config;
    config.sender_comp_id = "A";
    config.target_comp_id = "B";
    config.fix_version = "FIX.4.2";

    FIXSession session(config);
    session.set_send_callback([](const std::string&) {});

    // Logon
    session.initiate_logon();
    FIXMessageBuilder b;
    b.set_msg_type(msgtype::Logon);
    b.set_sender("B");
    b.set_target("A");
    b.set_fix_version("FIX.4.2");
    b.set_seq_num(1);
    b.add_field(tag::EncryptMethod, 0);
    b.add_field(tag::HeartBtInt, 30);
    auto logon_ack = b.build();
    session.on_data_received(logon_ack.data(), logon_ack.size());

    // Verify Logon message was stored
    auto stored = session.get_stored_message(1);
    assert(!stored.empty());

    // Parse the stored message to verify it's our Logon
    ParsedMessage pm;
    size_t consumed;
    auto result = FIXParser::parse(stored.data(), stored.size(), pm, consumed);
    assert(result == FIXParser::ParseResult::OK);
    assert(pm.msg_type == "A"); // Logon

    std::printf("  PASS: test_message_store\n");
}

void run_session_tests() {
    std::printf("\n=== Session Tests ===\n");
    test_logon_initiator();
    test_logon_acceptor();
    test_heartbeat_response();
    test_sequence_tracking();
    test_gap_detection();
    test_gap_fill_recovery();
    test_logout();
    test_message_store();
    std::printf("All session tests passed!\n");
}
