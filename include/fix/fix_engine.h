#pragma once

#include <string>
#include <thread>
#include <atomic>
#include <functional>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include "fix_session.h"

namespace fix {

// ============================================================
// FIXEngine: TCP transport + session management.
//
// Provides two modes of operation:
//   - Acceptor: listens on a port, accepts one connection
//   - Initiator: connects to a remote host:port
//
// The engine owns the network I/O thread and feeds data into
// the FIXSession. It also runs the heartbeat timer.
//
// Architecture:
//   Network Thread ──read()──> recv buffer ──> FIXSession.on_data_received()
//                                                   │
//                                          dispatch to app callback
//                                                   │
//   FIXSession.send() ──> send_cb_ ──> write() to socket
// ============================================================
class FIXEngine {
public:
    explicit FIXEngine(const SessionConfig& config);
    ~FIXEngine();

    // Set the callback for application messages.
    void set_app_callback(AppMessageCallback cb);

    // Set the callback for session state changes.
    void set_event_callback(SessionEventCallback cb);

    // Start as acceptor (server).
    bool start_acceptor(int port);

    // Start as initiator (client).
    bool start_initiator(const std::string& host, int port);

    // Send an application message through the session.
    void send(char msg_type, const std::function<void(FIXMessageBuilder&)>& populate);

    // Graceful shutdown.
    void stop();

    // Access the session for state queries.
    FIXSession& session() { return session_; }
    const FIXSession& session() const { return session_; }

    bool is_running() const { return running_.load(); }

private:
    void io_loop();
    void timer_loop();

    SessionConfig config_;
    FIXSession session_;
    int listen_fd_ = -1;
    int conn_fd_ = -1;
    std::atomic<bool> running_{false};
    std::thread io_thread_;
    std::thread timer_thread_;
};

} // namespace fix
