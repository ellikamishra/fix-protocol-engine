#pragma once

#include <string>
#include <map>
#include <atomic>
#include "fix_engine.h"

namespace fix {

// ============================================================
// CounterpartySimulator: Simulates an exchange / counterparty.
//
// Accepts FIX connections, responds to Logon, and processes:
//   - NewOrderSingle → sends ExecutionReport (New, then Fill)
//   - OrderCancelRequest → sends ExecutionReport (Cancelled)
//   - OrderCancelReplace → sends ExecutionReport (Replaced)
//
// Also supports injecting sequence gaps for testing the
// session layer's gap-fill recovery logic.
// ============================================================
class CounterpartySimulator {
public:
    explicit CounterpartySimulator(const SessionConfig& config);

    // Start the simulator listening on the given port.
    bool start(int port);

    // Stop the simulator.
    void stop();

    // Enable injection of a sequence gap after N messages.
    // This skips `gap_size` sequence numbers to force the
    // client to send a ResendRequest.
    void inject_gap_after(int after_n_messages, int gap_size);

    // Statistics
    int orders_received() const { return orders_received_.load(); }
    int executions_sent() const { return executions_sent_.load(); }

private:
    void on_app_message(const ParsedMessage& msg);
    void handle_new_order(const ParsedMessage& msg);
    void handle_cancel_request(const ParsedMessage& msg);
    void handle_cancel_replace(const ParsedMessage& msg);

    std::string next_order_id();
    std::string next_exec_id();

    FIXEngine engine_;
    SessionConfig config_;

    // Order tracking: ClOrdID -> OrderID
    std::map<std::string, std::string> order_map_;

    int order_id_counter_ = 0;
    int exec_id_counter_ = 0;
    std::atomic<int> orders_received_{0};
    std::atomic<int> executions_sent_{0};

    // Gap injection
    int gap_after_n_ = -1;
    int gap_size_ = 0;
    int message_count_ = 0;
};

} // namespace fix
