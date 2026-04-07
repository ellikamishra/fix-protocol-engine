#include "fix/fix_engine.h"
#include <cstring>
#include <cstdio>
#include <poll.h>
#include <errno.h>

namespace fix {

FIXEngine::FIXEngine(const SessionConfig& config)
    : config_(config), session_(config)
{
    // Wire the session's send callback to write to our socket
    session_.set_send_callback([this](const std::string& raw_msg) {
        if (conn_fd_ >= 0) {
            // Write the entire message atomically
            size_t total = 0;
            while (total < raw_msg.size()) {
                ssize_t n = ::write(conn_fd_, raw_msg.data() + total, raw_msg.size() - total);
                if (n <= 0) {
                    if (errno == EINTR) continue;
                    std::fprintf(stderr, "[ENGINE] Write error: %s\n", strerror(errno));
                    return;
                }
                total += n;
            }
        }
    });
}

FIXEngine::~FIXEngine() {
    stop();
}

void FIXEngine::set_app_callback(AppMessageCallback cb) {
    session_.set_app_message_callback(std::move(cb));
}

void FIXEngine::set_event_callback(SessionEventCallback cb) {
    session_.set_session_event_callback(std::move(cb));
}

// ============================================================
// start_acceptor: Listen on a port and accept one connection.
//
// Creates a TCP socket, binds, listens, accepts the first
// connection, then starts the I/O and timer threads.
// ============================================================
bool FIXEngine::start_acceptor(int port) {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) {
        std::fprintf(stderr, "[ENGINE] socket() failed: %s\n", strerror(errno));
        return false;
    }

    int opt = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port);

    if (::bind(listen_fd_, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        std::fprintf(stderr, "[ENGINE] bind() failed: %s\n", strerror(errno));
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    if (::listen(listen_fd_, 1) < 0) {
        std::fprintf(stderr, "[ENGINE] listen() failed: %s\n", strerror(errno));
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    std::fprintf(stderr, "[ENGINE] Listening on port %d...\n", port);

    // Accept in a blocking call (simple single-connection model)
    conn_fd_ = ::accept(listen_fd_, nullptr, nullptr);
    if (conn_fd_ < 0) {
        std::fprintf(stderr, "[ENGINE] accept() failed: %s\n", strerror(errno));
        ::close(listen_fd_);
        listen_fd_ = -1;
        return false;
    }

    // Disable Nagle for low latency
    int flag = 1;
    setsockopt(conn_fd_, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    std::fprintf(stderr, "[ENGINE] Client connected\n");

    running_ = true;
    io_thread_ = std::thread(&FIXEngine::io_loop, this);
    timer_thread_ = std::thread(&FIXEngine::timer_loop, this);
    return true;
}

// ============================================================
// start_initiator: Connect to a remote host:port.
// ============================================================
bool FIXEngine::start_initiator(const std::string& host, int port) {
    conn_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (conn_fd_ < 0) {
        std::fprintf(stderr, "[ENGINE] socket() failed: %s\n", strerror(errno));
        return false;
    }

    struct sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, host.c_str(), &addr.sin_addr);

    if (::connect(conn_fd_, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        std::fprintf(stderr, "[ENGINE] connect() to %s:%d failed: %s\n",
                     host.c_str(), port, strerror(errno));
        ::close(conn_fd_);
        conn_fd_ = -1;
        return false;
    }

    // Disable Nagle
    int flag = 1;
    setsockopt(conn_fd_, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    std::fprintf(stderr, "[ENGINE] Connected to %s:%d\n", host.c_str(), port);

    running_ = true;
    io_thread_ = std::thread(&FIXEngine::io_loop, this);
    timer_thread_ = std::thread(&FIXEngine::timer_loop, this);

    // Initiate logon
    session_.initiate_logon();

    return true;
}

void FIXEngine::send(char msg_type, const std::function<void(FIXMessageBuilder&)>& populate) {
    session_.send_app_message(msg_type, populate);
}

void FIXEngine::stop() {
    if (!running_) return;

    if (session_.state() == SessionState::ACTIVE) {
        session_.initiate_logout("Shutdown");
    }

    running_ = false;

    // Close sockets to unblock poll()
    if (conn_fd_ >= 0) { ::close(conn_fd_); conn_fd_ = -1; }
    if (listen_fd_ >= 0) { ::close(listen_fd_); listen_fd_ = -1; }

    if (io_thread_.joinable()) io_thread_.join();
    if (timer_thread_.joinable()) timer_thread_.join();
}

// ============================================================
// io_loop: Read from socket and feed into session.
//
// Uses poll() with 100ms timeout to allow clean shutdown.
// Reads into a stack-allocated buffer — no heap allocation
// on the read path.
// ============================================================
void FIXEngine::io_loop() {
    char buf[8192];
    struct pollfd pfd;
    pfd.fd = conn_fd_;
    pfd.events = POLLIN;

    while (running_) {
        int ret = ::poll(&pfd, 1, 100); // 100ms timeout
        if (ret < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ret == 0) continue; // timeout

        if (pfd.revents & POLLIN) {
            ssize_t n = ::read(conn_fd_, buf, sizeof(buf));
            if (n <= 0) {
                if (n == 0) {
                    std::fprintf(stderr, "[ENGINE] Connection closed by peer\n");
                } else {
                    std::fprintf(stderr, "[ENGINE] Read error: %s\n", strerror(errno));
                }
                running_ = false;
                break;
            }
            session_.on_data_received(buf, n);
        }

        if (pfd.revents & (POLLERR | POLLHUP)) {
            std::fprintf(stderr, "[ENGINE] Connection error/hangup\n");
            running_ = false;
            break;
        }
    }
}

void FIXEngine::timer_loop() {
    while (running_) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        if (running_) {
            session_.on_timer_tick();
        }
    }
}

} // namespace fix
