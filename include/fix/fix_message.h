#pragma once

#include <string>
#include <vector>
#include <utility>
#include <cstdio>
#include <ctime>
#include "fix_constants.h"

namespace fix {

// ============================================================
// FIXMessageBuilder: Constructs outbound FIX messages.
//
// The builder accumulates tag=value pairs into a body buffer,
// then wraps them with the standard header (8, 9, 35, 49, 56,
// 34, 52) and trailer (10=checksum). The final message is a
// single contiguous string ready to send on the wire.
//
// Unlike the parser, the builder DOES allocate (std::string)
// because outbound message construction is off the critical
// latency path — the hot path is inbound parsing + dispatch.
// ============================================================
class FIXMessageBuilder {
public:
    FIXMessageBuilder() { body_.reserve(512); }

    // Set header fields. Call these before build().
    void set_msg_type(char type) { msg_type_ = type; }
    void set_sender(const std::string& s) { sender_ = s; }
    void set_target(const std::string& t) { target_ = t; }
    void set_seq_num(int seq) { seq_num_ = seq; }
    void set_fix_version(const std::string& v) { fix_version_ = v; }

    // Append a tag=value pair to the body.
    void add_field(int tag_num, const std::string& value) {
        body_ += std::to_string(tag_num);
        body_ += '=';
        body_ += value;
        body_ += SOH;
    }

    void add_field(int tag_num, int value) {
        add_field(tag_num, std::to_string(value));
    }

    void add_field(int tag_num, double value) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.2f", value);
        add_field(tag_num, std::string(buf));
    }

    void add_field(int tag_num, char value) {
        char buf[2] = { value, '\0' };
        add_field(tag_num, std::string(buf));
    }

    // Build the final FIX message with header + body + trailer.
    // Computes BodyLength and CheckSum automatically.
    std::string build() {
        // Construct the inner portion: 35=X|49=...|56=...|34=N|52=time| + body
        std::string inner;
        inner.reserve(256 + body_.size());

        // MsgType
        inner += std::to_string(tag::MsgType) + "=" + msg_type_ + SOH;
        // SenderCompID
        inner += std::to_string(tag::SenderCompID) + "=" + sender_ + SOH;
        // TargetCompID
        inner += std::to_string(tag::TargetCompID) + "=" + target_ + SOH;
        // MsgSeqNum
        inner += std::to_string(tag::MsgSeqNum) + "=" + std::to_string(seq_num_) + SOH;
        // SendingTime
        inner += std::to_string(tag::SendingTime) + "=" + utc_timestamp() + SOH;
        // Body fields
        inner += body_;

        // BeginString + BodyLength
        std::string header;
        header += std::to_string(tag::BeginString) + "=" + fix_version_ + SOH;
        header += std::to_string(tag::BodyLength) + "=" + std::to_string(inner.size()) + SOH;

        std::string msg = header + inner;

        // Checksum: sum of all bytes mod 256
        uint32_t sum = 0;
        for (char c : msg) sum += static_cast<uint8_t>(c);
        char cs[8];
        std::snprintf(cs, sizeof(cs), "%03u", sum % 256);

        msg += std::to_string(tag::CheckSum) + "=" + cs + SOH;

        // Clear for reuse
        body_.clear();
        return msg;
    }

    void reset() {
        body_.clear();
        msg_type_ = '0';
        seq_num_ = 0;
    }

private:
    static std::string utc_timestamp() {
        time_t now = time(nullptr);
        struct tm tm_buf;
        gmtime_r(&now, &tm_buf);
        char buf[24];
        std::strftime(buf, sizeof(buf), "%Y%m%d-%H:%M:%S", &tm_buf);
        return buf;
    }

    std::string body_;
    char msg_type_ = '0';
    std::string sender_;
    std::string target_;
    std::string fix_version_ = "FIX.4.2";
    int seq_num_ = 0;
};

} // namespace fix
