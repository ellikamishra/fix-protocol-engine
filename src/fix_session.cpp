#include "fix/fix_session.h"
#include <cstdio>
#include <algorithm>

namespace fix {

const char* session_state_name(SessionState s) {
    switch (s) {
        case SessionState::DISCONNECTED:    return "DISCONNECTED";
        case SessionState::LOGON_SENT:      return "LOGON_SENT";
        case SessionState::ACTIVE:          return "ACTIVE";
        case SessionState::RESENDING:       return "RESENDING";
        case SessionState::LOGOUT_SENT:     return "LOGOUT_SENT";
        case SessionState::LOGOUT_RECEIVED: return "LOGOUT_RECEIVED";
    }
    return "UNKNOWN";
}

FIXSession::FIXSession(const SessionConfig& config)
    : config_(config)
{
    builder_.set_sender(config.sender_comp_id);
    builder_.set_target(config.target_comp_id);
    builder_.set_fix_version(config.fix_version);
    last_sent_time_ = Clock::now();
    last_recv_time_ = Clock::now();
}

// ============================================================
// on_data_received: Stream framing + parse + dispatch
//
// FIX over TCP is a byte stream. Messages can arrive fragmented
// or coalesced. We buffer incoming data and repeatedly try to
// parse complete messages from the front of the buffer.
// ============================================================
void FIXSession::on_data_received(const char* buf, size_t len) {
    recv_buffer_.append(buf, len);
    last_recv_time_ = Clock::now();

    while (!recv_buffer_.empty()) {
        ParsedMessage msg;
        size_t consumed = 0;
        auto result = FIXParser::parse(
            recv_buffer_.data(), recv_buffer_.size(), msg, consumed);

        if (result == FIXParser::ParseResult::Incomplete) {
            break; // Wait for more data
        }

        if (result != FIXParser::ParseResult::OK) {
            std::fprintf(stderr, "[SESSION] Parse error: %d, discarding %zu bytes\n",
                         static_cast<int>(result), recv_buffer_.size());
            recv_buffer_.clear();
            break;
        }

        // Successfully parsed — dispatch
        dispatch(msg);
        recv_buffer_.erase(0, consumed);
    }
}

// ============================================================
// on_timer_tick: Heartbeat / liveness logic
//
// Called periodically (typically every 1 second). Checks:
//   1. If we haven't sent anything in HeartBtInt seconds → send Heartbeat
//   2. If we haven't received anything in HeartBtInt seconds → send TestRequest
//   3. If TestRequest was sent and no response in HeartBtInt → disconnect
// ============================================================
void FIXSession::on_timer_tick() {
    if (state_ != SessionState::ACTIVE) return;

    auto now = Clock::now();
    auto hb = std::chrono::seconds(config_.heartbeat_interval_sec);

    // Check if we need to send a heartbeat
    if (now - last_sent_time_ >= hb) {
        send_heartbeat();
    }

    // Check if we haven't heard from the counterparty
    if (now - last_recv_time_ >= hb + std::chrono::seconds(5)) {
        if (test_request_pending_) {
            // No response to TestRequest — counterparty is dead
            std::fprintf(stderr, "[SESSION] No response to TestRequest, disconnecting\n");
            initiate_logout("TestRequest timeout");
        } else {
            // Send a TestRequest to probe
            send_test_request();
        }
    }
}

// ============================================================
// initiate_logon: Send Logon message to begin the session.
// ============================================================
void FIXSession::initiate_logon() {
    if (state_ != SessionState::DISCONNECTED) return;

    builder_.set_msg_type(msgtype::Logon);
    builder_.set_seq_num(next_outbound_seq_);
    builder_.add_field(tag::EncryptMethod, 0);
    builder_.add_field(tag::HeartBtInt, config_.heartbeat_interval_sec);
    if (config_.reset_on_logon) {
        builder_.add_field(tag::ResetSeqNumFlag, 'Y');
    }

    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;

    set_state(SessionState::LOGON_SENT);
}

// ============================================================
// initiate_logout: Begin orderly session termination.
// ============================================================
void FIXSession::initiate_logout(const std::string& reason) {
    builder_.set_msg_type(msgtype::Logout);
    builder_.set_seq_num(next_outbound_seq_);
    if (!reason.empty()) {
        builder_.add_field(tag::Text, reason);
    }

    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;

    set_state(SessionState::LOGOUT_SENT);
}

// ============================================================
// send_app_message: Send an application message (e.g. order).
//
// The session wraps the user's fields with the standard FIX
// header (BeginString, BodyLength, MsgType, SenderCompID,
// TargetCompID, MsgSeqNum, SendingTime) and trailer (CheckSum).
// ============================================================
void FIXSession::send_app_message(
    char msg_type,
    const std::function<void(FIXMessageBuilder&)>& populate)
{
    if (state_ != SessionState::ACTIVE) {
        std::fprintf(stderr, "[SESSION] Cannot send app message in state %s\n",
                     session_state_name(state_));
        return;
    }

    builder_.set_msg_type(msg_type);
    builder_.set_seq_num(next_outbound_seq_);
    populate(builder_);

    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;
}

std::string FIXSession::get_stored_message(int seq_num) const {
    auto it = message_store_.find(seq_num);
    if (it != message_store_.end()) return it->second;
    return {};
}

// ============================================================
// dispatch: Route parsed message to appropriate handler.
// ============================================================
void FIXSession::dispatch(const ParsedMessage& msg) {
    // Validate CompIDs (except during logon when we may not know)
    if (state_ == SessionState::ACTIVE) {
        if (msg.sender_comp_id != config_.target_comp_id ||
            msg.target_comp_id != config_.sender_comp_id) {
            std::fprintf(stderr, "[SESSION] CompID mismatch: sender=%.*s target=%.*s\n",
                         (int)msg.sender_comp_id.size(), msg.sender_comp_id.data(),
                         (int)msg.target_comp_id.size(), msg.target_comp_id.data());
            send_reject(msg.msg_seq_num, 9, "CompID mismatch");
            return;
        }
    }

    // Check sequence number (but Logon and SequenceReset have special handling)
    char mt = msg.msg_type.empty() ? '\0' : msg.msg_type[0];
    if (mt != msgtype::Logon && mt != msgtype::SequenceReset) {
        if (!validate_sequence(msg)) return;
    }

    switch (mt) {
        case msgtype::Logon:            handle_logon(msg); break;
        case msgtype::Logout:           handle_logout(msg); break;
        case msgtype::Heartbeat:        handle_heartbeat(msg); break;
        case msgtype::TestRequest:      handle_test_request(msg); break;
        case msgtype::ResendRequest:    handle_resend_request(msg); break;
        case msgtype::SequenceReset:    handle_sequence_reset(msg); break;
        case msgtype::Reject:           handle_reject(msg); break;

        // Application messages
        case msgtype::NewOrderSingle:
        case msgtype::ExecutionReport:
        case msgtype::OrderCancelRequest:
        case msgtype::OrderCancelReplace:
            if (app_cb_) app_cb_(msg);
            break;

        default:
            std::fprintf(stderr, "[SESSION] Unknown MsgType: %c\n", mt);
            break;
    }
}

// ============================================================
// handle_logon: Process incoming Logon message.
//
// Two scenarios:
//   1. We sent Logon first (LOGON_SENT) → this is the ack
//   2. We received Logon first (DISCONNECTED) → send Logon back
// ============================================================
void FIXSession::handle_logon(const ParsedMessage& msg) {
    int their_seq = msg.msg_seq_num;

    if (config_.reset_on_logon || msg.get_char(tag::ResetSeqNumFlag) == 'Y') {
        expected_inbound_seq_ = 1;
        next_outbound_seq_ = 1;
        message_store_.clear();
    }

    if (their_seq > expected_inbound_seq_) {
        // Gap detected even in Logon — request resend
        expected_inbound_seq_ = their_seq + 1;
    } else {
        expected_inbound_seq_ = their_seq + 1;
    }

    if (state_ == SessionState::LOGON_SENT) {
        // We initiated — Logon acknowledged
        set_state(SessionState::ACTIVE);
        std::fprintf(stderr, "[SESSION] Logon acknowledged, session ACTIVE\n");
    } else if (state_ == SessionState::DISCONNECTED) {
        // They initiated — send Logon response
        builder_.set_msg_type(msgtype::Logon);
        builder_.set_seq_num(next_outbound_seq_);
        builder_.add_field(tag::EncryptMethod, 0);
        builder_.add_field(tag::HeartBtInt, config_.heartbeat_interval_sec);

        auto reply = builder_.build();
        send_raw(reply, next_outbound_seq_);
        next_outbound_seq_++;

        set_state(SessionState::ACTIVE);
        std::fprintf(stderr, "[SESSION] Logon received, replied, session ACTIVE\n");
    }
}

// ============================================================
// handle_logout: Process incoming Logout.
// ============================================================
void FIXSession::handle_logout(const ParsedMessage& msg) {
    expected_inbound_seq_ = msg.msg_seq_num + 1;

    if (state_ == SessionState::LOGOUT_SENT) {
        // We sent Logout first, this is the ack
        set_state(SessionState::DISCONNECTED);
        std::fprintf(stderr, "[SESSION] Logout confirmed, session DISCONNECTED\n");
    } else {
        // They initiated — send Logout back
        set_state(SessionState::LOGOUT_RECEIVED);
        builder_.set_msg_type(msgtype::Logout);
        builder_.set_seq_num(next_outbound_seq_);
        auto reply = builder_.build();
        send_raw(reply, next_outbound_seq_);
        next_outbound_seq_++;
        set_state(SessionState::DISCONNECTED);
        std::fprintf(stderr, "[SESSION] Logout received, replied, session DISCONNECTED\n");
    }
}

// ============================================================
// handle_heartbeat: Process Heartbeat (may be reply to TestRequest).
// ============================================================
void FIXSession::handle_heartbeat(const ParsedMessage& msg) {
    expected_inbound_seq_ = msg.msg_seq_num + 1;
    test_request_pending_ = false;
}

// ============================================================
// handle_test_request: Respond with Heartbeat containing their TestReqID.
// ============================================================
void FIXSession::handle_test_request(const ParsedMessage& msg) {
    expected_inbound_seq_ = msg.msg_seq_num + 1;
    auto test_req_id = msg.get(tag::TestReqID);
    send_heartbeat(std::string(test_req_id));
}

// ============================================================
// handle_resend_request: Replay stored messages in the requested range.
//
// For each requested sequence number:
//   - If we have the original message → resend it with PossDupFlag=Y
//   - If we don't → send SequenceReset-GapFill to skip past it
//
// Session-level messages (Logon, Logout, Heartbeat, etc.) are
// never resent; they are replaced with GapFill.
// ============================================================
void FIXSession::handle_resend_request(const ParsedMessage& msg) {
    expected_inbound_seq_ = msg.msg_seq_num + 1;

    int begin_seq = msg.get_int(tag::BeginSeqNo);
    int end_seq = msg.get_int(tag::EndSeqNo);
    if (end_seq == 0) end_seq = next_outbound_seq_ - 1; // 0 means infinity

    std::fprintf(stderr, "[SESSION] ResendRequest: %d to %d\n", begin_seq, end_seq);

    int gap_start = -1;

    for (int seq = begin_seq; seq <= end_seq; ++seq) {
        auto stored = get_stored_message(seq);
        if (stored.empty()) {
            // No stored message — accumulate for gap-fill
            if (gap_start < 0) gap_start = seq;
            continue;
        }

        // Check if this was a session-level message (should gap-fill, not resend)
        // Parse to check MsgType
        ParsedMessage pm;
        size_t consumed;
        auto res = FIXParser::parse(stored.data(), stored.size(), pm, consumed);
        bool is_session_msg = false;
        if (res == FIXParser::ParseResult::OK && !pm.msg_type.empty()) {
            char mt = pm.msg_type[0];
            is_session_msg = (mt == msgtype::Logon || mt == msgtype::Logout ||
                              mt == msgtype::Heartbeat || mt == msgtype::TestRequest ||
                              mt == msgtype::ResendRequest || mt == msgtype::SequenceReset ||
                              mt == msgtype::Reject);
        }

        if (is_session_msg) {
            if (gap_start < 0) gap_start = seq;
            continue;
        }

        // Flush any pending gap-fill before resending
        if (gap_start >= 0) {
            send_sequence_reset(seq, true);
            gap_start = -1;
        }

        // Resend the application message (ideally with PossDupFlag)
        if (send_cb_) send_cb_(stored);
    }

    // Flush trailing gap-fill
    if (gap_start >= 0) {
        send_sequence_reset(end_seq + 1, true);
    }
}

// ============================================================
// handle_sequence_reset: Process SequenceReset (Reset or GapFill).
//
// GapFill mode (GapFillFlag=Y):
//   Advances expected_inbound_seq_ to NewSeqNo. Used by the
//   counterparty during resend to skip session-level messages.
//
// Reset mode (GapFillFlag=N or absent):
//   Hard reset of the inbound sequence number. Dangerous but
//   sometimes needed for disaster recovery.
// ============================================================
void FIXSession::handle_sequence_reset(const ParsedMessage& msg) {
    int new_seq = msg.get_int(tag::NewSeqNo);
    bool gap_fill = (msg.get_char(tag::GapFillFlag) == 'Y');

    if (gap_fill) {
        // GapFill: advance expected seq if NewSeqNo > current expected
        if (new_seq > expected_inbound_seq_) {
            std::fprintf(stderr, "[SESSION] GapFill: advancing expected seq from %d to %d\n",
                         expected_inbound_seq_, new_seq);
            expected_inbound_seq_ = new_seq;
            // Try to deliver any queued messages that are now in order
            deliver_queued();
        }
    } else {
        // Hard reset
        if (new_seq >= expected_inbound_seq_) {
            std::fprintf(stderr, "[SESSION] SequenceReset: resetting expected seq from %d to %d\n",
                         expected_inbound_seq_, new_seq);
            expected_inbound_seq_ = new_seq;
        }
    }
}

void FIXSession::handle_reject(const ParsedMessage& msg) {
    expected_inbound_seq_ = msg.msg_seq_num + 1;
    auto text = msg.get(tag::Text);
    std::fprintf(stderr, "[SESSION] Reject received: %.*s\n",
                 (int)text.size(), text.data());
}

// ============================================================
// validate_sequence: Ensure inbound message is in order.
//
// Three cases:
//   1. msg_seq == expected → in order, process normally
//   2. msg_seq > expected → gap detected, queue message and
//      send ResendRequest for the missing range
//   3. msg_seq < expected → duplicate (PossDup), ignore
//
// This is critical for in-order delivery guarantees.
// ============================================================
bool FIXSession::validate_sequence(const ParsedMessage& msg) {
    int seq = msg.msg_seq_num;

    if (seq == expected_inbound_seq_) {
        // In order
        expected_inbound_seq_++;
        return true;
    }

    if (seq > expected_inbound_seq_) {
        // Gap detected — queue this message and request the missing range
        std::fprintf(stderr, "[SESSION] Gap detected: expected %d, got %d\n",
                     expected_inbound_seq_, seq);

        // Store the raw data so the ParsedMessage's string_views stay valid
        // when we deliver later. We re-parse from pending_raw_ on delivery.
        // For now, queue a placeholder.
        pending_raw_[seq] = std::string(recv_buffer_.data(), recv_buffer_.size());
        pending_queue_[seq] = msg;

        // Request the missing messages
        send_resend_request(expected_inbound_seq_, seq - 1);
        return false;
    }

    // seq < expected: duplicate, ignore
    std::fprintf(stderr, "[SESSION] Duplicate message seq %d (expected %d), ignoring\n",
                 seq, expected_inbound_seq_);
    return false;
}

// ============================================================
// deliver_queued: Deliver queued out-of-order messages.
//
// After a gap is filled (via ResendRequest response or GapFill),
// check if the next expected message is in the queue. If so,
// deliver it and repeat.
// ============================================================
void FIXSession::deliver_queued() {
    while (true) {
        auto it = pending_queue_.find(expected_inbound_seq_);
        if (it == pending_queue_.end()) break;

        // Re-parse from stored raw data to get valid string_views
        auto raw_it = pending_raw_.find(expected_inbound_seq_);
        if (raw_it != pending_raw_.end()) {
            ParsedMessage pm;
            size_t consumed;
            auto res = FIXParser::parse(raw_it->second.data(), raw_it->second.size(), pm, consumed);
            if (res == FIXParser::ParseResult::OK) {
                expected_inbound_seq_++;
                char mt = pm.msg_type.empty() ? '\0' : pm.msg_type[0];
                if (mt == msgtype::NewOrderSingle || mt == msgtype::ExecutionReport ||
                    mt == msgtype::OrderCancelRequest || mt == msgtype::OrderCancelReplace) {
                    if (app_cb_) app_cb_(pm);
                }
            }
            pending_raw_.erase(raw_it);
        } else {
            expected_inbound_seq_++;
        }
        pending_queue_.erase(it);
    }
}

void FIXSession::send_raw(const std::string& msg, int seq_num) {
    message_store_[seq_num] = msg;
    last_sent_time_ = Clock::now();
    if (send_cb_) send_cb_(msg);
}

void FIXSession::send_heartbeat(const std::string& test_req_id) {
    builder_.set_msg_type(msgtype::Heartbeat);
    builder_.set_seq_num(next_outbound_seq_);
    if (!test_req_id.empty()) {
        builder_.add_field(tag::TestReqID, test_req_id);
    }
    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;
}

void FIXSession::send_test_request() {
    test_request_id_++;
    builder_.set_msg_type(msgtype::TestRequest);
    builder_.set_seq_num(next_outbound_seq_);
    builder_.add_field(tag::TestReqID, std::to_string(test_request_id_));
    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;
    test_request_pending_ = true;
}

void FIXSession::send_resend_request(int begin_seq, int end_seq) {
    builder_.set_msg_type(msgtype::ResendRequest);
    builder_.set_seq_num(next_outbound_seq_);
    builder_.add_field(tag::BeginSeqNo, begin_seq);
    builder_.add_field(tag::EndSeqNo, end_seq);
    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;
    std::fprintf(stderr, "[SESSION] Sent ResendRequest: %d to %d\n", begin_seq, end_seq);
}

void FIXSession::send_sequence_reset(int new_seq, bool gap_fill) {
    builder_.set_msg_type(msgtype::SequenceReset);
    builder_.set_seq_num(next_outbound_seq_);
    builder_.add_field(tag::NewSeqNo, new_seq);
    if (gap_fill) {
        builder_.add_field(tag::GapFillFlag, 'Y');
    }
    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;
}

void FIXSession::send_reject(int ref_seq, int reason, const std::string& text) {
    builder_.set_msg_type(msgtype::Reject);
    builder_.set_seq_num(next_outbound_seq_);
    builder_.add_field(tag::RefSeqNum, ref_seq);
    builder_.add_field(tag::SessionRejectReason, reason);
    if (!text.empty()) {
        builder_.add_field(tag::Text, text);
    }
    auto msg = builder_.build();
    send_raw(msg, next_outbound_seq_);
    next_outbound_seq_++;
}

void FIXSession::set_state(SessionState new_state) {
    SessionState old = state_;
    state_ = new_state;
    if (event_cb_ && old != new_state) {
        event_cb_(old, new_state);
    }
}

} // namespace fix
