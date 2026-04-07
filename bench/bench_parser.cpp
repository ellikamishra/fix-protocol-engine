#include "fix/fix_parser.h"
#include "fix/fix_message.h"
#include <chrono>
#include <cstdio>
#include <vector>
#include <numeric>
#include <algorithm>

using namespace fix;
using Clock = std::chrono::high_resolution_clock;

// ============================================================
// Benchmark: Zero-Allocation Parser Latency
//
// Measures:
//   1. Single-message parse latency (median, p99, p999)
//   2. Sustained throughput (messages/sec)
//   3. Round-trip: build message → parse → extract fields
//
// All measurements use high_resolution_clock. Messages are
// pre-built to isolate parser performance from builder cost.
// ============================================================

// Build a realistic NewOrderSingle message
static std::string build_nos_message(int seq_num) {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::NewOrderSingle);
    builder.set_sender("CLIENT");
    builder.set_target("EXCHANGE");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(seq_num);
    builder.add_field(tag::ClOrdID, "ORD-" + std::to_string(seq_num));
    builder.add_field(tag::Symbol, "AAPL");
    builder.add_field(tag::Side, side::Buy);
    builder.add_field(tag::OrderQty, 100);
    builder.add_field(tag::OrdType, ordtype::Limit);
    builder.add_field(tag::Price, 150.25);
    builder.add_field(tag::TimeInForce, '0');
    builder.add_field(tag::TransactTime, "20260325-12:00:00");
    builder.add_field(tag::Account, "ACCT001");
    return builder.build();
}

// Build a realistic ExecutionReport message
static std::string build_exec_report(int seq_num) {
    FIXMessageBuilder builder;
    builder.set_msg_type(msgtype::ExecutionReport);
    builder.set_sender("EXCHANGE");
    builder.set_target("CLIENT");
    builder.set_fix_version("FIX.4.2");
    builder.set_seq_num(seq_num);
    builder.add_field(tag::OrderID, "ORD-" + std::to_string(seq_num));
    builder.add_field(tag::ExecID, "EXEC-" + std::to_string(seq_num));
    builder.add_field(tag::ExecType, ordstatus::Filled);
    builder.add_field(tag::OrdStatus, ordstatus::Filled);
    builder.add_field(tag::ClOrdID, "ORD-" + std::to_string(seq_num));
    builder.add_field(tag::Symbol, "AAPL");
    builder.add_field(tag::Side, side::Buy);
    builder.add_field(tag::OrderQty, 100);
    builder.add_field(tag::LeavesQty, 0);
    builder.add_field(tag::CumQty, 100);
    builder.add_field(tag::AvgPx, 150.25);
    return builder.build();
}

static void benchmark_parse_latency(const std::vector<std::string>& messages, const char* label) {
    const int iterations = static_cast<int>(messages.size());
    std::vector<int64_t> latencies(iterations);

    ParsedMessage msg;
    size_t consumed;

    // Warmup
    for (int i = 0; i < std::min(1000, iterations); ++i) {
        FIXParser::parse(messages[i].data(), messages[i].size(), msg, consumed);
    }

    // Measure
    for (int i = 0; i < iterations; ++i) {
        auto start = Clock::now();
        auto result = FIXParser::parse(messages[i].data(), messages[i].size(), msg, consumed);
        auto end = Clock::now();

        if (result != FIXParser::ParseResult::OK) {
            std::fprintf(stderr, "Parse failed at iteration %d\n", i);
            return;
        }

        latencies[i] = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
    }

    std::sort(latencies.begin(), latencies.end());

    double avg = std::accumulate(latencies.begin(), latencies.end(), 0.0) / iterations;
    int64_t median = latencies[iterations / 2];
    int64_t p99 = latencies[static_cast<int>(iterations * 0.99)];
    int64_t p999 = latencies[static_cast<int>(iterations * 0.999)];
    int64_t min_val = latencies.front();
    int64_t max_val = latencies.back();

    std::printf("\n--- %s (%d iterations) ---\n", label, iterations);
    std::printf("  Message size:  %zu bytes\n", messages[0].size());
    std::printf("  Min:           %lld ns\n", (long long)min_val);
    std::printf("  Avg:           %.0f ns\n", avg);
    std::printf("  Median (p50):  %lld ns\n", (long long)median);
    std::printf("  p99:           %lld ns\n", (long long)p99);
    std::printf("  p999:          %lld ns\n", (long long)p999);
    std::printf("  Max:           %lld ns\n", (long long)max_val);
    std::printf("  Throughput:    %.2f M msg/sec\n", 1000.0 / avg);
}

static void benchmark_roundtrip() {
    const int iterations = 100000;
    std::vector<int64_t> latencies(iterations);

    // Round-trip: build → serialize → parse → extract fields
    for (int i = 0; i < iterations; ++i) {
        auto start = Clock::now();

        // Build
        FIXMessageBuilder builder;
        builder.set_msg_type(msgtype::NewOrderSingle);
        builder.set_sender("CLIENT");
        builder.set_target("EXCHANGE");
        builder.set_fix_version("FIX.4.2");
        builder.set_seq_num(i + 1);
        builder.add_field(tag::ClOrdID, "ORD-1");
        builder.add_field(tag::Symbol, "AAPL");
        builder.add_field(tag::Side, side::Buy);
        builder.add_field(tag::OrderQty, 100);
        builder.add_field(tag::OrdType, ordtype::Limit);
        builder.add_field(tag::Price, 150.25);
        auto raw = builder.build();

        // Parse
        ParsedMessage msg;
        size_t consumed;
        FIXParser::parse(raw.data(), raw.size(), msg, consumed);

        // Extract key fields (simulate dispatch)
        volatile auto sym = msg.get(tag::Symbol);
        volatile auto qty = msg.get_int(tag::OrderQty);
        volatile auto px = msg.get_double(tag::Price);
        (void)sym; (void)qty; (void)px;

        auto end = Clock::now();
        latencies[i] = std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count();
    }

    std::sort(latencies.begin(), latencies.end());
    double avg = std::accumulate(latencies.begin(), latencies.end(), 0.0) / iterations;
    int64_t median = latencies[iterations / 2];
    int64_t p99 = latencies[static_cast<int>(iterations * 0.99)];

    std::printf("\n--- Round-Trip: Build+Parse+Extract (%d iterations) ---\n", iterations);
    std::printf("  Avg:           %.0f ns\n", avg);
    std::printf("  Median (p50):  %lld ns\n", (long long)median);
    std::printf("  p99:           %lld ns\n", (long long)p99);
    std::printf("  Throughput:    %.2f M msg/sec\n", 1000.0 / avg);
}

static void benchmark_sustained_throughput() {
    // Pre-build messages
    const int batch_size = 1000000;
    auto msg_template = build_nos_message(1);

    ParsedMessage msg;
    size_t consumed;

    auto start = Clock::now();
    for (int i = 0; i < batch_size; ++i) {
        FIXParser::parse(msg_template.data(), msg_template.size(), msg, consumed);
    }
    auto end = Clock::now();

    double elapsed_ms = std::chrono::duration_cast<std::chrono::microseconds>(end - start).count() / 1000.0;
    double msgs_per_sec = batch_size / (elapsed_ms / 1000.0);

    std::printf("\n--- Sustained Parse Throughput ---\n");
    std::printf("  Messages:      %d\n", batch_size);
    std::printf("  Elapsed:       %.2f ms\n", elapsed_ms);
    std::printf("  Throughput:    %.2f M msg/sec\n", msgs_per_sec / 1e6);
    std::printf("  Avg latency:   %.0f ns/msg\n", elapsed_ms * 1e6 / batch_size);
}

int main() {
    std::printf("============================================\n");
    std::printf("  FIX Parser Benchmark Suite\n");
    std::printf("============================================\n");

    // Pre-build message corpus
    const int corpus_size = 100000;
    std::vector<std::string> nos_messages(corpus_size);
    std::vector<std::string> exec_messages(corpus_size);

    for (int i = 0; i < corpus_size; ++i) {
        nos_messages[i] = build_nos_message(i + 1);
        exec_messages[i] = build_exec_report(i + 1);
    }

    benchmark_parse_latency(nos_messages, "NewOrderSingle Parse");
    benchmark_parse_latency(exec_messages, "ExecutionReport Parse");
    benchmark_roundtrip();
    benchmark_sustained_throughput();

    std::printf("\n============================================\n");
    std::printf("  Benchmark Complete\n");
    std::printf("============================================\n");
    return 0;
}
