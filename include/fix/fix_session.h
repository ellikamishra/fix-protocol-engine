#pragma once

#include <string>
#include <functional>
#include <map>
#include <deque>
#include <chrono>
#include <mutex>
#include "fix_parser.h"
#include "fix_message.h"

namespace fix {

// ============================================================
// SessionState: FIX session state machine states.
//
//   DISCONNECTED ──Logon──> LOGON_SENT ──LogonAck──> ACTIVE
//   ACTIVE ──Logout──> LOGOUT_SENT ──LogoutAck──> DISCONNECTED
//
// While ACTIVE, the session handles:
//   - Heartbeat / TestRequest for liveness detection
//   - ResendRequest for gap recovery
//   - SequenceReset for gap-fill or hard reset
//   - Application messages (orders, executions)
// ============================================================
enum class SessionState {
    DISCONNECTED,
    LOGON_SENT,
    ACTIVE,
    RESENDING,       // We are resending messages in response to a ResendRequest
    LOGOUT_SENT,
    LOGOUT_RECEIVED
};

const char* session_state_name(SessionState s);

// ============================================================
// SessionConfig: Configuration for a FIX session.
// ============================================================
struct SessionConfig {
    std::string sender_comp_id;
    std::string target_comp_id;
    std::string fix_version = "FIX.4.2";
    int heartbeat_interval_sec = 30;
    bool reset_on_logon = false;
};

// ============================================================
// Callback types for the session layer.
// ============================================================
using SendCallback = std::function<void(const std::string& raw_msg)>;
using AppMessageCallback = std::function<void(const ParsedMessage& msg)>;
using SessionEventCallback = std::function<void(SessionState old_state, SessionState new_state)>;

// ============================================================
// FIXSession: Full session-layer state machine.
//
// Responsibilities:
//   1. Sequence number management (inbound + outbound)
//   2. Logon / Logout handshake
//   3. Heartbeat / TestRequest liveness monitoring
//   4. Gap detection → ResendRequest generation
//   5. ResendRequest handling → replay from message store
//   6. SequenceReset-GapFill handling
//   7. In-order delivery: queues out-of-order app messages
//      and delivers them only when the gap is resolved.
//
// Thread safety: External synchronization required. The engine
// (FIXEngine) serializes access from the network thread.
// ============================================================
class FIXSession {
public:
    explicit FIXSession(const SessionConfig& config);

    // --- Event-driven interface ---

    // Called when raw bytes arrive. Parses and dispatches.
    void on_data_received(const char* buf, size_t len);

    // Called periodically (e.g. every 1s) for heartbeat logic.
    void on_timer_tick();

    // Initiate logon.
    void initiate_logon();

    // Initiate logout.
    void initiate_logout(const std::string& reason = "");

    // Send an application-level message. Session wraps it
    // with header/trailer and manages the sequence number.
    void send_app_message(char msg_type, const std::function<void(FIXMessageBuilder&)>& populate);

    // --- Callbacks ---
    void set_send_callback(SendCallback cb) { send_cb_ = std::move(cb); }
    void set_app_message_callback(AppMessageCallback cb) { app_cb_ = std::move(cb); }
    void set_session_event_callback(SessionEventCallback cb) { event_cb_ = std::move(cb); }

    // --- Accessors ---
    SessionState state() const { return state_; }
    int next_outbound_seq() const { return next_outbound_seq_; }
    int expected_inbound_seq() const { return expected_inbound_seq_; }
    const SessionConfig& config() const { return config_; }

    // --- Message store for resend support ---
    // Returns the stored raw message for a given sequence number.
    std::string get_stored_message(int seq_num) const;

private:
    // Internal dispatch based on MsgType
    void dispatch(const ParsedMessage& msg);

    // Session-level message handlers
    void handle_logon(const ParsedMessage& msg);
    void handle_logout(const ParsedMessage& msg);
    void handle_heartbeat(const ParsedMessage& msg);
    void handle_test_request(const ParsedMessage& msg);
    void handle_resend_request(const ParsedMessage& msg);
    void handle_sequence_reset(const ParsedMessage& msg);
    void handle_reject(const ParsedMessage& msg);

    // Sequence number validation. Returns true if message
    // should be processed; false if it was queued or caused
    // a ResendRequest.
    bool validate_sequence(const ParsedMessage& msg);

    // Deliver any queued messages that are now in order.
    void deliver_queued();

    // Send a raw FIX message and store it.
    void send_raw(const std::string& msg, int seq_num);

    // Build and send a session-level message.
    void send_heartbeat(const std::string& test_req_id = "");
    void send_test_request();
    void send_resend_request(int begin_seq, int end_seq);
    void send_sequence_reset(int new_seq, bool gap_fill);
    void send_reject(int ref_seq, int reason, const std::string& text);

    void set_state(SessionState new_state);

    FIXMessageBuilder builder_;
    SessionConfig config_;
    SessionState state_ = SessionState::DISCONNECTED;

    int next_outbound_seq_ = 1;
    int expected_inbound_seq_ = 1;

    // Receive buffer for stream framing
    std::string recv_buffer_;

    // Message store: seq_num -> raw message (for resend support)
    std::map<int, std::string> message_store_;

    // Queue for out-of-order messages awaiting gap fill
    std::map<int, ParsedMessage> pending_queue_;
    // We need to store the raw data for queued messages so
    // string_views in ParsedMessage remain valid
    std::map<int, std::string> pending_raw_;

    // Heartbeat tracking
    using Clock = std::chrono::steady_clock;
    Clock::time_point last_sent_time_;
    Clock::time_point last_recv_time_;
    bool test_request_pending_ = false;
    int test_request_id_ = 0;

    // Callbacks
    SendCallback send_cb_;
    AppMessageCallback app_cb_;
    SessionEventCallback event_cb_;
};

} // namespace fix
