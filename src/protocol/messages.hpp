#pragma once

#include "core/types.hpp"
#include "protocol/frame.hpp"

#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::protocol {

// Genera il commento compatto secondario ("CT" + base36(coid), <= 14 char per limiti broker)
[[nodiscard]] inline std::string format_coid_comment(core::ClientOrderId coid) {
    static constexpr char kBase36Digits[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    if (coid == 0u) {
        return "CT0";
    }
    std::string rev;
    auto v = coid;
    while (v > 0u) {
        rev.push_back(kBase36Digits[v % 36u]);
        v /= 36u;
    }
    std::reverse(rev.begin(), rev.end());
    return "CT" + rev;
}

[[nodiscard]] inline Channel parse_channel(std::string_view s) noexcept {
    if (s == "DATA" || s == "data") return Channel::Data;
    if (s == "EXEC" || s == "exec") return Channel::Exec;
    if (s == "WORKER" || s == "worker") return Channel::Worker;
    return Channel::Ctrl;
}

[[nodiscard]] inline core::TradeMode parse_trade_mode(std::string_view s) noexcept {
    if (s == "LIVE" || s == "live" || s == "REAL") return core::TradeMode::Live;
    return core::TradeMode::Demo;
}

[[nodiscard]] inline std::string_view trade_mode_to_string(core::TradeMode m) noexcept {
    return (m == core::TradeMode::Live) ? "LIVE" : "DEMO";
}

[[nodiscard]] inline core::MarginMode parse_margin_mode(std::string_view s) noexcept {
    if (s == "NETTING" || s == "netting") return core::MarginMode::Netting;
    if (s == "EXCHANGE" || s == "exchange") return core::MarginMode::Exchange;
    return core::MarginMode::Hedging;
}

[[nodiscard]] inline std::string_view margin_mode_to_string(core::MarginMode m) noexcept {
    switch (m) {
        case core::MarginMode::Netting: return "NETTING";
        case core::MarginMode::Exchange: return "EXCHANGE";
        case core::MarginMode::Hedging:
        default: return "HEDGING";
    }
}

struct AuthChallengeMsg {
    std::string nonce_hex;
    std::uint8_t proto_max = 1u;
};

struct HelloMsg {
    std::int64_t login = 0;
    std::string server;
    std::string currency = "EUR";
    std::int32_t leverage = 30;
    core::TradeMode trade_mode = core::TradeMode::Demo;
    core::MarginMode margin_mode = core::MarginMode::Hedging;
    Channel channel = Channel::Data;
    std::string hmac_hex;
    std::uint8_t proto_max = 1u;
    std::uint32_t features = 0u;
    std::int32_t terminal_build = 0;
    std::string ea_version;
    std::string symbol_suffix;
    bool dom_supported = false;
};

struct FailsafePolicyMsg {
    std::int32_t ping_timeout_ms = 5000;
    std::string action = "FREEZE";  // NONE | FREEZE | CLOSE_OWN
};

struct ResumeCursorMsg {
    std::int64_t last_tick_time_msc = 0;
    std::int64_t last_deal_ticket = 0;
};

struct HelloAckMsg {
    bool accepted = false;
    std::string reason;
    std::uint64_t epoch = 1u;
    std::vector<std::string> subscribe_symbols;
    std::int32_t heartbeat_ms = 1000;
    std::int32_t snapshot_ms = 1000;
    FailsafePolicyMsg failsafe;
    ResumeCursorMsg resume_cursor;
    core::TimestampUs clock_sync_t0_us = 0;
    std::uint32_t max_frame_bytes = kDefaultMaxFrameBytes;
};

struct TradeAllowedFlags {
    bool terminal = false;
    bool mql = false;
    bool account = false;
    bool expert = false;

    [[nodiscard]] bool all_allowed() const noexcept {
        return terminal && mql && account && expert;
    }
};

struct PingPongMsg {
    core::TimestampUs t_pc_send_us = 0;
    core::TimestampMs t_srv_msc = 0;
    core::TimestampUs t_pc_recv_us = 0;
    bool terminal_connected = false;
    TradeAllowedFlags trade_allowed;
    std::int64_t ping_last_us = 0;
};

struct TickMsg {
    std::uint16_t sym_id = 0u;
    std::string symbol;
    core::TimestampMs time_msc = 0;
    double bid = 0.0;
    double ask = 0.0;
    double last = 0.0;
    std::int64_t vol = 0;
    std::uint32_t flags = 0u;
    std::uint32_t stream_seq = 0u;
};

struct AccountSnapshotMsg {
    double balance = 0.0;
    double equity = 0.0;
    double margin = 0.0;
    double free_margin = 0.0;
    double margin_level = 0.0;
    core::TimestampMs srv_time_msc = 0;
    std::uint32_t stream_seq = 0u;
};

struct CmdAckMsg {
    std::uint32_t req_id = 0u;
    core::ClientOrderId client_order_id = 0u;
    core::TimestampMs recv_time_msc = 0;
};

struct CmdReplyMsg {
    std::uint32_t req_id = 0u;
    bool ok = false;
    bool dedup_hit = false;
    std::int32_t retcode = 0;
    std::int64_t order_ticket = 0;
    std::int64_t deal_ticket = 0;
    std::int64_t position_id = 0;
    std::int64_t request_id = 0;
    std::string err_msg;
    std::string data_json = "{}";
};

struct PlaceOrderMsg {
    core::ClientOrderId client_order_id = 0u;
    std::uint64_t epoch = 1u;
    core::StrategyId strategy_id = 1u;
    std::string symbol;
    std::string side = "BUY";      // BUY | SELL
    std::string type = "MARKET";   // MARKET | LIMIT | STOP
    std::string filling = "IOC";   // IOC | FOK | RETURN
    std::int32_t deviation_pts = 20;
    double volume = 0.01;
    double price = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    core::TimestampMs expiration_msc = 0;
    std::int64_t magic = 0;
    std::string comment;
    std::int32_t ttl_ms = 5000;
};

struct ModifyPositionMsg {
    core::ClientOrderId client_order_id = 0u;
    std::int64_t position_id = 0;
    std::string symbol;
    std::int64_t magic = 0;
    double sl = 0.0;
    double tp = 0.0;
};

struct ClosePositionMsg {
    core::ClientOrderId client_order_id = 0u;
    std::int64_t position_id = 0;
    std::string symbol;
    std::int64_t magic = 0;
    double volume = 0.0;  // 0 = chiusura integrale
    std::int32_t deviation_pts = 20;
    std::string comment;
};

struct CancelOrderMsg {
    core::ClientOrderId client_order_id = 0u;
    std::int64_t order_ticket = 0;
    std::int64_t magic = 0;
};

struct TradeEventMsg {
    std::string event;       // REQUEST | ORDER_ADD | ORDER_UPDATE | ORDER_DELETE | DEAL_ADD
    std::int64_t position_id = 0;
    std::string deal_entry;  // IN | OUT | INOUT | OUT_BY
    std::string deal_reason;
    std::int64_t order_ticket = 0;
    std::int64_t deal_ticket = 0;
    std::int64_t request_id = 0;
    core::TimestampMs time_msc = 0;
    std::string symbol;
    std::int64_t magic = 0;
    std::string comment;
    double price = 0.0;
    double vol = 0.0;
    double profit = 0.0;
    double commission = 0.0;
    double swap = 0.0;
    double fee = 0.0;
    std::int32_t retcode = 0;
    std::uint32_t stream_seq = 0u;
};

struct OpenPositionInfo {
    std::int64_t ticket = 0;
    std::int64_t position_id = 0;
    std::int64_t magic = 0;
    std::string symbol;
    std::string side = "BUY";
    double volume = 0.0;
    double price_open = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    double profit = 0.0;
    double swap = 0.0;
    core::TimestampMs time_msc = 0;
    std::string comment;
};

struct PendingOrderInfo {
    std::int64_t ticket = 0;
    std::int64_t magic = 0;
    std::string symbol;
    std::string type;
    double volume = 0.0;
    double price_open = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    core::TimestampMs time_msc = 0;
    std::string comment;
};

struct DealInfo {
    std::int64_t ticket = 0;
    std::int64_t order_ticket = 0;
    std::int64_t position_id = 0;
    std::string entry;
    std::string reason;
    double volume = 0.0;
    double price = 0.0;
    double profit = 0.0;
    double commission = 0.0;
    double swap = 0.0;
    double fee = 0.0;
    core::TimestampMs time_msc = 0;
    std::int64_t magic = 0;
    std::string comment;
};

struct OrderCheckResultMsg {
    bool ok = false;
    std::int32_t retcode = 0;
    double balance = 0.0;
    double equity = 0.0;
    double margin = 0.0;
    double free_margin = 0.0;
    double margin_level = 0.0;
    std::string err_msg;
};

}  // namespace cpp_terminal::protocol
