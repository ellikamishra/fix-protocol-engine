#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include "fix_constants.h"

namespace fix {

// ============================================================
// FieldView: A zero-copy view into a single tag=value field.
// Points directly into the original buffer — no allocations.
// ============================================================
struct FieldView {
    int tag;
    std::string_view value;
};

// ============================================================
// ParsedMessage: Zero-allocation parsed FIX message.
//
// Design: Stores up to MAX_FIELDS FieldView entries in a
// fixed-size array on the stack. Each FieldView is a
// (tag, string_view) pair pointing into the original raw
// buffer. No heap allocation occurs during parsing.
//
// Lookup is O(N) linear scan over the field array. For the
// small number of fields in typical FIX messages (10-30),
// this is faster than hash-map lookup due to cache locality.
// ============================================================
struct ParsedMessage {
    static constexpr size_t MAX_FIELDS = 64;

    FieldView fields[MAX_FIELDS];
    size_t field_count = 0;

    // Header fields extracted during parse for fast access
    std::string_view begin_string;
    std::string_view msg_type;
    int msg_seq_num = 0;
    std::string_view sender_comp_id;
    std::string_view target_comp_id;

    // Lookup a field by tag. Returns empty string_view if not found.
    std::string_view get(int tag_num) const {
        for (size_t i = 0; i < field_count; ++i) {
            if (fields[i].tag == tag_num) return fields[i].value;
        }
        return {};
    }

    // Lookup a field as integer. Returns 0 if not found.
    int get_int(int tag_num) const {
        auto v = get(tag_num);
        if (v.empty()) return 0;
        return fast_atoi(v.data(), v.size());
    }

    // Lookup a field as double. Returns 0.0 if not found.
    double get_double(int tag_num) const {
        auto v = get(tag_num);
        if (v.empty()) return 0.0;
        return fast_atof(v.data(), v.size());
    }

    char get_char(int tag_num) const {
        auto v = get(tag_num);
        if (v.empty()) return '\0';
        return v[0];
    }

    void reset() { field_count = 0; msg_seq_num = 0; }

    // Fast integer parsing (no locale, no error checking on hot path)
    static int fast_atoi(const char* s, size_t len) {
        int result = 0;
        bool neg = false;
        size_t i = 0;
        if (len > 0 && s[0] == '-') { neg = true; i = 1; }
        for (; i < len; ++i) {
            result = result * 10 + (s[i] - '0');
        }
        return neg ? -result : result;
    }

    // Fast float parsing (sufficient for price/qty fields)
    static double fast_atof(const char* s, size_t len) {
        double result = 0.0;
        double fraction = 0.0;
        double divisor = 1.0;
        bool neg = false;
        bool after_dot = false;
        size_t i = 0;
        if (len > 0 && s[0] == '-') { neg = true; i = 1; }
        for (; i < len; ++i) {
            if (s[i] == '.') { after_dot = true; continue; }
            if (after_dot) {
                fraction = fraction * 10.0 + (s[i] - '0');
                divisor *= 10.0;
            } else {
                result = result * 10.0 + (s[i] - '0');
            }
        }
        result += fraction / divisor;
        return neg ? -result : result;
    }
};

// ============================================================
// FIXParser: Zero-allocation FIX message parser.
//
// Parses raw FIX bytes (tag=value|SOH format) into a
// ParsedMessage without any heap allocation. Validates
// checksum and body length.
//
// Thread safety: Stateless — safe to share across threads
// as long as each thread uses its own ParsedMessage output.
// ============================================================
class FIXParser {
public:
    enum class ParseResult {
        OK,
        Incomplete,       // Not enough data yet
        InvalidFormat,    // Malformed tag=value
        BadChecksum,      // Checksum mismatch
        BadBodyLength,    // BodyLength mismatch
        TooManyFields     // Exceeded MAX_FIELDS
    };

    // Parse a single FIX message from the buffer.
    // Returns the parse result and sets bytes_consumed to
    // the number of bytes consumed (for framing in a stream).
    //
    // HOT PATH: No allocations, no virtual calls, no exceptions.
    static ParseResult parse(const char* buf, size_t len,
                             ParsedMessage& msg, size_t& bytes_consumed);

    // Compute FIX checksum over a range of bytes.
    static uint8_t compute_checksum(const char* buf, size_t len);

    // Validate that body length matches the declared value.
    static bool validate_body_length(const char* buf, size_t len);
};

} // namespace fix
