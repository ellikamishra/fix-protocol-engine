#include "fix/fix_parser.h"
#include <cstdio>

namespace fix {

// ============================================================
// FIXParser::parse — Zero-allocation hot-path parser
//
// Algorithm:
//   1. Scan for "8=FIX..." to find message start
//   2. Extract BodyLength from tag 9
//   3. Verify we have enough bytes (header + body + trailer)
//   4. Iterate through tag=value|SOH pairs:
//      a. Read digits until '=' → that's the tag number
//      b. Read bytes until SOH → that's the value
//      c. Store as FieldView pointing into original buffer
//   5. Validate checksum (sum of all bytes before 10= mod 256)
//
// Zero-allocation guarantee: All FieldView.value members are
// std::string_view pointing into the caller's buffer. The
// ParsedMessage.fields[] array is stack-allocated. No new/malloc.
// ============================================================
FIXParser::ParseResult FIXParser::parse(
    const char* buf, size_t len,
    ParsedMessage& msg, size_t& bytes_consumed)
{
    msg.reset();
    bytes_consumed = 0;

    if (len < 20) return ParseResult::Incomplete; // Minimum viable FIX msg

    // --- Step 1: Find "8=FIX" ---
    const char* p = buf;
    const char* end = buf + len;

    // Expect "8=FIX.x.y<SOH>"
    if (p[0] != '8' || p[1] != '=') return ParseResult::InvalidFormat;

    // Read BeginString value
    const char* val_start = p + 2;
    const char* soh = static_cast<const char*>(memchr(val_start, SOH, end - val_start));
    if (!soh) return ParseResult::Incomplete;
    msg.begin_string = std::string_view(val_start, soh - val_start);
    msg.fields[msg.field_count++] = { tag::BeginString, msg.begin_string };
    p = soh + 1;

    // --- Step 2: Read BodyLength (tag 9) ---
    if (p >= end || p[0] != '9' || p[1] != '=') return ParseResult::InvalidFormat;
    val_start = p + 2;
    soh = static_cast<const char*>(memchr(val_start, SOH, end - val_start));
    if (!soh) return ParseResult::Incomplete;
    int body_length = ParsedMessage::fast_atoi(val_start, soh - val_start);
    msg.fields[msg.field_count++] = { tag::BodyLength, std::string_view(val_start, soh - val_start) };
    p = soh + 1;

    const char* body_start = p; // Body starts right after BodyLength SOH

    // --- Step 3: Check we have enough data ---
    // Total message = header + body + "10=XXX<SOH>" (7 bytes for trailer)
    // Body ends at body_start + body_length
    const char* body_end = body_start + body_length;
    if (body_end + 7 > end) return ParseResult::Incomplete;

    // --- Step 4: Parse all tag=value pairs in the body ---
    while (p < body_end) {
        if (msg.field_count >= ParsedMessage::MAX_FIELDS) {
            return ParseResult::TooManyFields;
        }

        // Read tag number (digits until '=')
        int tag_num = 0;
        while (p < body_end && *p != '=') {
            tag_num = tag_num * 10 + (*p - '0');
            ++p;
        }
        if (p >= body_end) break;
        ++p; // skip '='

        // Read value (bytes until SOH)
        val_start = p;
        while (p < end && *p != SOH) ++p;
        if (p >= end) return ParseResult::Incomplete;

        std::string_view val(val_start, p - val_start);
        msg.fields[msg.field_count++] = { tag_num, val };

        // Extract commonly-needed header fields for fast access
        switch (tag_num) {
            case tag::MsgType:      msg.msg_type = val; break;
            case tag::MsgSeqNum:    msg.msg_seq_num = ParsedMessage::fast_atoi(val.data(), val.size()); break;
            case tag::SenderCompID: msg.sender_comp_id = val; break;
            case tag::TargetCompID: msg.target_comp_id = val; break;
        }

        ++p; // skip SOH
    }

    // --- Step 5: Parse and validate checksum ---
    // Expect "10=XXX<SOH>" at body_end
    p = body_end;
    if (p + 2 >= end && (p[0] != '1' || p[1] != '0' || p[2] != '=')) {
        return ParseResult::InvalidFormat;
    }
    // Find the checksum value
    val_start = p + 3; // skip "10="
    soh = static_cast<const char*>(memchr(val_start, SOH, end - val_start));
    if (!soh) return ParseResult::Incomplete;

    int declared_checksum = ParsedMessage::fast_atoi(val_start, soh - val_start);
    int computed_checksum = compute_checksum(buf, body_end - buf);

    if (declared_checksum != computed_checksum) {
        return ParseResult::BadChecksum;
    }

    // --- Step 6: Validate body length ---
    if (static_cast<int>(body_end - body_start) != body_length) {
        return ParseResult::BadBodyLength;
    }

    bytes_consumed = (soh + 1) - buf;
    return ParseResult::OK;
}

uint8_t FIXParser::compute_checksum(const char* buf, size_t len) {
    uint32_t sum = 0;
    for (size_t i = 0; i < len; ++i) {
        sum += static_cast<uint8_t>(buf[i]);
    }
    return static_cast<uint8_t>(sum % 256);
}

} // namespace fix
