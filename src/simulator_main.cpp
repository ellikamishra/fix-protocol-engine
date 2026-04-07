#include "fix/counterparty_simulator.h"
#include <cstdio>
#include <csignal>
#include <atomic>

static std::atomic<bool> g_running{true};

void signal_handler(int) { g_running = false; }

// ============================================================
// Simulator main: Runs the counterparty simulator on port 9876.
//
// Usage: ./fix_simulator [port]
//
// The simulator:
//   1. Listens for a FIX client connection
//   2. Completes the Logon handshake
//   3. Processes NewOrderSingle → sends ExecutionReport (New + Fill)
//   4. Processes OrderCancelRequest → sends ExecutionReport (Cancelled)
//   5. Processes OrderCancelReplace → sends ExecutionReport (Replaced)
//   6. Handles all session-level messages (Heartbeat, etc.)
// ============================================================
int main(int argc, char* argv[]) {
    int port = 9876;
    if (argc > 1) port = std::atoi(argv[1]);

    std::signal(SIGINT, signal_handler);
    std::signal(SIGPIPE, SIG_IGN);

    fix::SessionConfig config;
    config.sender_comp_id = "EXCHANGE";
    config.target_comp_id = "CLIENT";
    config.fix_version = "FIX.4.2";
    config.heartbeat_interval_sec = 30;

    fix::CounterpartySimulator simulator(config);

    std::fprintf(stderr, "=== FIX Counterparty Simulator ===\n");
    std::fprintf(stderr, "Listening on port %d\n", port);
    std::fprintf(stderr, "SenderCompID: %s, TargetCompID: %s\n",
                 config.sender_comp_id.c_str(), config.target_comp_id.c_str());

    if (!simulator.start(port)) {
        std::fprintf(stderr, "Failed to start simulator\n");
        return 1;
    }

    while (g_running) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
    }

    std::fprintf(stderr, "\nShutting down... Orders=%d Executions=%d\n",
                 simulator.orders_received(), simulator.executions_sent());
    simulator.stop();
    return 0;
}
