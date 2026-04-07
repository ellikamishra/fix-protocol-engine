#include "fix/fix_engine.h"
#include <cstdio>
#include <csignal>
#include <atomic>

static std::atomic<bool> g_running{true};
static std::atomic<int> g_exec_count{0};

void signal_handler(int) { g_running = false; }

// ============================================================
// Client main: Connects to the simulator and sends orders.
//
// Usage: ./fix_client [host] [port] [num_orders]
//
// Workflow:
//   1. Connect to simulator and complete Logon
//   2. Send N NewOrderSingle messages
//   3. Send 1 OrderCancelRequest
//   4. Send 1 OrderCancelReplace
//   5. Wait for all ExecutionReports
//   6. Logout and disconnect
// ============================================================
int main(int argc, char* argv[]) {
    std::string host = "127.0.0.1";
    int port = 9876;
    int num_orders = 5;

    if (argc > 1) host = argv[1];
    if (argc > 2) port = std::atoi(argv[2]);
    if (argc > 3) num_orders = std::atoi(argv[3]);

    std::signal(SIGINT, signal_handler);
    std::signal(SIGPIPE, SIG_IGN);

    fix::SessionConfig config;
    config.sender_comp_id = "CLIENT";
    config.target_comp_id = "EXCHANGE";
    config.fix_version = "FIX.4.2";
    config.heartbeat_interval_sec = 30;

    fix::FIXEngine engine(config);

    // Track execution reports
    engine.set_app_callback([](const fix::ParsedMessage& msg) {
        if (msg.msg_type[0] == fix::msgtype::ExecutionReport) {
            g_exec_count++;
            auto exec_type = msg.get_char(fix::tag::ExecType);
            auto cl_ord_id = msg.get(fix::tag::ClOrdID);
            auto order_id = msg.get(fix::tag::OrderID);
            auto symbol = msg.get(fix::tag::Symbol);
            auto status = msg.get_char(fix::tag::OrdStatus);

            const char* status_str = "?";
            switch (status) {
                case fix::ordstatus::New:        status_str = "NEW"; break;
                case fix::ordstatus::Filled:     status_str = "FILLED"; break;
                case fix::ordstatus::Cancelled:  status_str = "CANCELLED"; break;
                case fix::ordstatus::Replaced:   status_str = "REPLACED"; break;
                case fix::ordstatus::Rejected:   status_str = "REJECTED"; break;
            }

            std::fprintf(stderr, "[CLIENT] ExecReport: ClOrdID=%.*s OrderID=%.*s "
                         "Symbol=%.*s Status=%s\n",
                         (int)cl_ord_id.size(), cl_ord_id.data(),
                         (int)order_id.size(), order_id.data(),
                         (int)symbol.size(), symbol.data(),
                         status_str);
        }
    });

    engine.set_event_callback([&](fix::SessionState, fix::SessionState new_s) {
        if (new_s == fix::SessionState::ACTIVE) {
            std::fprintf(stderr, "[CLIENT] Session ACTIVE — sending orders\n");
        }
    });

    std::fprintf(stderr, "=== FIX Client ===\n");
    std::fprintf(stderr, "Connecting to %s:%d\n", host.c_str(), port);

    if (!engine.start_initiator(host, port)) {
        std::fprintf(stderr, "Failed to connect\n");
        return 1;
    }

    // Wait for session to become active
    for (int i = 0; i < 50 && engine.session().state() != fix::SessionState::ACTIVE; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    if (engine.session().state() != fix::SessionState::ACTIVE) {
        std::fprintf(stderr, "Session did not become active\n");
        engine.stop();
        return 1;
    }

    // --- Send NewOrderSingle messages ---
    for (int i = 1; i <= num_orders; ++i) {
        std::string cl_ord_id = "ORD-" + std::to_string(i);
        engine.send(fix::msgtype::NewOrderSingle, [&](fix::FIXMessageBuilder& b) {
            b.add_field(fix::tag::ClOrdID, cl_ord_id);
            b.add_field(fix::tag::Symbol, "AAPL");
            b.add_field(fix::tag::Side, fix::side::Buy);
            b.add_field(fix::tag::OrderQty, 100 * i);
            b.add_field(fix::tag::OrdType, fix::ordtype::Limit);
            b.add_field(fix::tag::Price, 150.25 + i);
            b.add_field(fix::tag::TimeInForce, '0'); // Day
            b.add_field(fix::tag::TransactTime, "20260325-12:00:00");
        });
        std::fprintf(stderr, "[CLIENT] Sent NewOrderSingle: %s\n", cl_ord_id.c_str());
    }

    // --- Send OrderCancelRequest ---
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    engine.send(fix::msgtype::OrderCancelRequest, [&](fix::FIXMessageBuilder& b) {
        b.add_field(fix::tag::ClOrdID, "CANCEL-1");
        b.add_field(fix::tag::OrigClOrdID, "ORD-1");
        b.add_field(fix::tag::Symbol, "AAPL");
        b.add_field(fix::tag::Side, fix::side::Buy);
        b.add_field(fix::tag::OrderQty, 100);
        b.add_field(fix::tag::TransactTime, "20260325-12:00:01");
    });
    std::fprintf(stderr, "[CLIENT] Sent OrderCancelRequest for ORD-1\n");

    // --- Send OrderCancelReplace ---
    engine.send(fix::msgtype::OrderCancelReplace, [&](fix::FIXMessageBuilder& b) {
        b.add_field(fix::tag::ClOrdID, "REPLACE-2");
        b.add_field(fix::tag::OrigClOrdID, "ORD-2");
        b.add_field(fix::tag::Symbol, "AAPL");
        b.add_field(fix::tag::Side, fix::side::Buy);
        b.add_field(fix::tag::OrderQty, 500);
        b.add_field(fix::tag::OrdType, fix::ordtype::Limit);
        b.add_field(fix::tag::Price, 160.00);
        b.add_field(fix::tag::TransactTime, "20260325-12:00:02");
    });
    std::fprintf(stderr, "[CLIENT] Sent OrderCancelReplace for ORD-2\n");

    // Wait for execution reports
    int expected = num_orders * 2 + 2; // 2 per order (New+Fill) + Cancel + Replace
    for (int i = 0; i < 100 && g_exec_count < expected; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    std::fprintf(stderr, "\n=== Results ===\n");
    std::fprintf(stderr, "Orders sent: %d + 1 cancel + 1 replace\n", num_orders);
    std::fprintf(stderr, "Execution reports received: %d (expected %d)\n",
                 g_exec_count.load(), expected);

    engine.stop();
    return 0;
}
