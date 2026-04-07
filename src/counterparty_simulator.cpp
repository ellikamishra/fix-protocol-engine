#include "fix/counterparty_simulator.h"
#include <cstdio>

namespace fix {

CounterpartySimulator::CounterpartySimulator(const SessionConfig& config)
    : engine_(config), config_(config)
{
    engine_.set_app_callback([this](const ParsedMessage& msg) {
        on_app_message(msg);
    });

    engine_.set_event_callback([](SessionState old_s, SessionState new_s) {
        std::fprintf(stderr, "[SIMULATOR] State: %s -> %s\n",
                     session_state_name(old_s), session_state_name(new_s));
    });
}

bool CounterpartySimulator::start(int port) {
    return engine_.start_acceptor(port);
}

void CounterpartySimulator::stop() {
    engine_.stop();
}

void CounterpartySimulator::inject_gap_after(int after_n_messages, int gap_size) {
    gap_after_n_ = after_n_messages;
    gap_size_ = gap_size;
}

// ============================================================
// on_app_message: Route application messages to handlers.
//
// The simulator acts as an exchange: it receives orders and
// sends back execution reports.
// ============================================================
void CounterpartySimulator::on_app_message(const ParsedMessage& msg) {
    if (msg.msg_type.empty()) return;

    char mt = msg.msg_type[0];
    switch (mt) {
        case msgtype::NewOrderSingle:    handle_new_order(msg); break;
        case msgtype::OrderCancelRequest: handle_cancel_request(msg); break;
        case msgtype::OrderCancelReplace: handle_cancel_replace(msg); break;
        default:
            std::fprintf(stderr, "[SIMULATOR] Unexpected MsgType: %c\n", mt);
            break;
    }

    message_count_++;
}

// ============================================================
// handle_new_order: Process NewOrderSingle (MsgType=D).
//
// Sends two ExecutionReports:
//   1. ExecType=New (order acknowledged)
//   2. ExecType=Fill (order fully filled)
//
// This simulates immediate fill behavior (like a market order).
// ============================================================
void CounterpartySimulator::handle_new_order(const ParsedMessage& msg) {
    orders_received_++;

    auto cl_ord_id = std::string(msg.get(tag::ClOrdID));
    auto symbol = std::string(msg.get(tag::Symbol));
    auto side = msg.get_char(tag::Side);
    auto qty = msg.get_int(tag::OrderQty);
    auto price = msg.get_double(tag::Price);
    auto ord_type = msg.get_char(tag::OrdType);

    std::string order_id = next_order_id();
    order_map_[cl_ord_id] = order_id;

    std::fprintf(stderr, "[SIMULATOR] NewOrder: ClOrdID=%s Symbol=%s Side=%c Qty=%d Price=%.2f\n",
                 cl_ord_id.c_str(), symbol.c_str(), side, qty, price);

    // Send ExecutionReport: New
    engine_.send(msgtype::ExecutionReport, [&](FIXMessageBuilder& b) {
        b.add_field(tag::OrderID, order_id);
        b.add_field(tag::ExecID, next_exec_id());
        b.add_field(tag::ExecType, ordstatus::New);
        b.add_field(tag::OrdStatus, ordstatus::New);
        b.add_field(tag::ClOrdID, cl_ord_id);
        b.add_field(tag::Symbol, symbol);
        b.add_field(tag::Side, side);
        b.add_field(tag::OrderQty, qty);
        b.add_field(tag::LeavesQty, qty);
        b.add_field(tag::CumQty, 0);
        b.add_field(tag::AvgPx, 0.0);
    });
    executions_sent_++;

    // Send ExecutionReport: Fill
    double fill_price = (ord_type == ordtype::Market) ? 100.00 : price;
    engine_.send(msgtype::ExecutionReport, [&](FIXMessageBuilder& b) {
        b.add_field(tag::OrderID, order_id);
        b.add_field(tag::ExecID, next_exec_id());
        b.add_field(tag::ExecType, ordstatus::Filled);
        b.add_field(tag::OrdStatus, ordstatus::Filled);
        b.add_field(tag::ClOrdID, cl_ord_id);
        b.add_field(tag::Symbol, symbol);
        b.add_field(tag::Side, side);
        b.add_field(tag::OrderQty, qty);
        b.add_field(tag::LeavesQty, 0);
        b.add_field(tag::CumQty, qty);
        b.add_field(tag::AvgPx, fill_price);
    });
    executions_sent_++;
}

// ============================================================
// handle_cancel_request: Process OrderCancelRequest (MsgType=F).
//
// Sends ExecutionReport with ExecType=Cancelled.
// ============================================================
void CounterpartySimulator::handle_cancel_request(const ParsedMessage& msg) {
    orders_received_++;

    auto cl_ord_id = std::string(msg.get(tag::ClOrdID));
    auto orig_cl_ord_id = std::string(msg.get(tag::OrigClOrdID));
    auto symbol = std::string(msg.get(tag::Symbol));
    auto side = msg.get_char(tag::Side);

    auto it = order_map_.find(orig_cl_ord_id);
    std::string order_id = (it != order_map_.end()) ? it->second : "UNKNOWN";

    std::fprintf(stderr, "[SIMULATOR] CancelRequest: OrigClOrdID=%s\n", orig_cl_ord_id.c_str());

    engine_.send(msgtype::ExecutionReport, [&](FIXMessageBuilder& b) {
        b.add_field(tag::OrderID, order_id);
        b.add_field(tag::ExecID, next_exec_id());
        b.add_field(tag::ExecType, ordstatus::Cancelled);
        b.add_field(tag::OrdStatus, ordstatus::Cancelled);
        b.add_field(tag::ClOrdID, cl_ord_id);
        b.add_field(tag::OrigClOrdID, orig_cl_ord_id);
        b.add_field(tag::Symbol, symbol);
        b.add_field(tag::Side, side);
        b.add_field(tag::LeavesQty, 0);
        b.add_field(tag::CumQty, 0);
        b.add_field(tag::AvgPx, 0.0);
    });
    executions_sent_++;
}

// ============================================================
// handle_cancel_replace: Process OrderCancelReplace (MsgType=G).
//
// Sends ExecutionReport with ExecType=Replaced and updated fields.
// ============================================================
void CounterpartySimulator::handle_cancel_replace(const ParsedMessage& msg) {
    orders_received_++;

    auto cl_ord_id = std::string(msg.get(tag::ClOrdID));
    auto orig_cl_ord_id = std::string(msg.get(tag::OrigClOrdID));
    auto symbol = std::string(msg.get(tag::Symbol));
    auto side = msg.get_char(tag::Side);
    auto new_qty = msg.get_int(tag::OrderQty);
    auto new_price = msg.get_double(tag::Price);

    auto it = order_map_.find(orig_cl_ord_id);
    std::string order_id = (it != order_map_.end()) ? it->second : "UNKNOWN";
    order_map_[cl_ord_id] = order_id; // Update mapping

    std::fprintf(stderr, "[SIMULATOR] CancelReplace: OrigClOrdID=%s NewQty=%d NewPrice=%.2f\n",
                 orig_cl_ord_id.c_str(), new_qty, new_price);

    engine_.send(msgtype::ExecutionReport, [&](FIXMessageBuilder& b) {
        b.add_field(tag::OrderID, order_id);
        b.add_field(tag::ExecID, next_exec_id());
        b.add_field(tag::ExecType, ordstatus::Replaced);
        b.add_field(tag::OrdStatus, ordstatus::Replaced);
        b.add_field(tag::ClOrdID, cl_ord_id);
        b.add_field(tag::OrigClOrdID, orig_cl_ord_id);
        b.add_field(tag::Symbol, symbol);
        b.add_field(tag::Side, side);
        b.add_field(tag::OrderQty, new_qty);
        b.add_field(tag::Price, new_price);
        b.add_field(tag::LeavesQty, new_qty);
        b.add_field(tag::CumQty, 0);
        b.add_field(tag::AvgPx, 0.0);
    });
    executions_sent_++;
}

std::string CounterpartySimulator::next_order_id() {
    return "ORD" + std::to_string(++order_id_counter_);
}

std::string CounterpartySimulator::next_exec_id() {
    return "EXEC" + std::to_string(++exec_id_counter_);
}

} // namespace fix
