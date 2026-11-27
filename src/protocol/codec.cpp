#include "protocol/codec.hpp"

#include "protocol/hmac_auth.hpp"

#include <array>
#include <cstring>
#include <stdexcept>

namespace cpp_terminal::protocol {

namespace {

template <typename T>
T opt_val(const nlohmann::json& j, const char* key, T fallback) {
    if (j.contains(key) && !j.at(key).is_null()) {
        return j.at(key).get<T>();
    }
    return fallback;
}

}  // namespace

nlohmann::json to_json(const AuthChallengeMsg& m) {
    return nlohmann::json{
        {"nonce_hex", m.nonce_hex},
        {"proto_max", m.proto_max}};
}

nlohmann::json to_json(const HelloMsg& m) {
    return nlohmann::json{
        {"login", m.login},
        {"server", m.server},
        {"currency", m.currency},
        {"leverage", m.leverage},
        {"trade_mode", trade_mode_to_string(m.trade_mode)},
        {"margin_mode", margin_mode_to_string(m.margin_mode)},
        {"channel", channel_to_string(m.channel)},
        {"hmac", m.hmac_hex},
        {"proto_max", m.proto_max},
        {"features", m.features},
        {"terminal_build", m.terminal_build},
        {"ea_version", m.ea_version},
        {"symbol_suffix", m.symbol_suffix},
        {"dom_supported", m.dom_supported}};
}

nlohmann::json to_json(const HelloAckMsg& m) {
    return nlohmann::json{
        {"accepted", m.accepted},
        {"reason", m.reason},
        {"epoch", m.epoch},
        {"subscribe_symbols", m.subscribe_symbols},
        {"heartbeat_ms", m.heartbeat_ms},
        {"snapshot_ms", m.snapshot_ms},
        {"failsafe", {
            {"ping_timeout_ms", m.failsafe.ping_timeout_ms},
            {"action", m.failsafe.action}
        }},
        {"resume_cursor", {
            {"last_tick_time_msc", m.resume_cursor.last_tick_time_msc},
            {"last_deal_ticket", m.resume_cursor.last_deal_ticket}
        }},
        {"clock_sync_t0", m.clock_sync_t0_us},
        {"max_frame_bytes", m.max_frame_bytes}};
}

nlohmann::json to_json(const PingPongMsg& m) {
    return nlohmann::json{
        {"t_pc_send", m.t_pc_send_us},
        {"t_srv", m.t_srv_msc},
        {"t_pc_recv", m.t_pc_recv_us},
        {"terminal_connected", m.terminal_connected},
        {"trade_allowed", {
            {"terminal", m.trade_allowed.terminal},
            {"mql", m.trade_allowed.mql},
            {"account", m.trade_allowed.account},
            {"expert", m.trade_allowed.expert}
        }},
        {"ping_last_us", m.ping_last_us}};
}

nlohmann::json to_json(const TickMsg& m) {
    return nlohmann::json{
        {"sym_id", m.sym_id},
        {"symbol", m.symbol},
        {"time_msc", m.time_msc},
        {"bid", m.bid},
        {"ask", m.ask},
        {"last", m.last},
        {"vol", m.vol},
        {"flags", m.flags},
        {"stream_seq", m.stream_seq}};
}

nlohmann::json to_json(const AccountSnapshotMsg& m) {
    return nlohmann::json{
        {"balance", m.balance},
        {"equity", m.equity},
        {"margin", m.margin},
        {"free_margin", m.free_margin},
        {"margin_level", m.margin_level},
        {"srv_time_msc", m.srv_time_msc},
        {"stream_seq", m.stream_seq}};
}

nlohmann::json to_json(const CmdAckMsg& m) {
    return nlohmann::json{
        {"req_id", m.req_id},
        {"client_order_id", m.client_order_id},
        {"recv_time_msc", m.recv_time_msc}};
}

nlohmann::json to_json(const CmdReplyMsg& m) {
    nlohmann::json parsed_data = nlohmann::json::object();
    if (!m.data_json.empty()) {
        parsed_data = nlohmann::json::parse(m.data_json, nullptr, false);
        if (parsed_data.is_discarded()) {
            parsed_data = nlohmann::json::object();
        }
    }
    return nlohmann::json{
        {"req_id", m.req_id},
        {"ok", m.ok},
        {"dedup_hit", m.dedup_hit},
        {"retcode", m.retcode},
        {"order_ticket", m.order_ticket},
        {"deal_ticket", m.deal_ticket},
        {"position_id", m.position_id},
        {"request_id", m.request_id},
        {"err_msg", m.err_msg},
        {"data", parsed_data}};
}

AuthChallengeMsg decode_auth_challenge(const nlohmann::json& j) {
    AuthChallengeMsg m;
    m.nonce_hex = opt_val<std::string>(j, "nonce_hex", "");
    m.proto_max = static_cast<std::uint8_t>(opt_val<int>(j, "proto_max", 1));
    return m;
}

HelloMsg decode_hello(const nlohmann::json& j) {
    HelloMsg m;
    m.login = opt_val<std::int64_t>(j, "login", 0);
    m.server = opt_val<std::string>(j, "server", "");
    m.currency = opt_val<std::string>(j, "currency", "EUR");
    m.leverage = opt_val<std::int32_t>(j, "leverage", 30);
    m.trade_mode = parse_trade_mode(opt_val<std::string>(j, "trade_mode", "DEMO"));
    m.margin_mode = parse_margin_mode(opt_val<std::string>(j, "margin_mode", "HEDGING"));
    m.channel = parse_channel(opt_val<std::string>(j, "channel", "DATA"));
    m.hmac_hex = opt_val<std::string>(j, "hmac", "");
    m.proto_max = static_cast<std::uint8_t>(opt_val<int>(j, "proto_max", 1));
    m.features = opt_val<std::uint32_t>(j, "features", 0u);
    m.terminal_build = opt_val<std::int32_t>(j, "terminal_build", 0);
    m.ea_version = opt_val<std::string>(j, "ea_version", "");
    m.symbol_suffix = opt_val<std::string>(j, "symbol_suffix", "");
    m.dom_supported = opt_val<bool>(j, "dom_supported", false);
    return m;
}

HelloAckMsg decode_hello_ack(const nlohmann::json& j) {
    HelloAckMsg m;
    m.accepted = opt_val<bool>(j, "accepted", false);
    m.reason = opt_val<std::string>(j, "reason", "");
    m.epoch = opt_val<std::uint64_t>(j, "epoch", 1u);
    if (j.contains("subscribe_symbols") && j.at("subscribe_symbols").is_array()) {
        m.subscribe_symbols = j.at("subscribe_symbols").get<std::vector<std::string>>();
    }
    m.heartbeat_ms = opt_val<std::int32_t>(j, "heartbeat_ms", 1000);
    m.snapshot_ms = opt_val<std::int32_t>(j, "snapshot_ms", 1000);
    if (j.contains("failsafe") && j.at("failsafe").is_object()) {
        const auto& fs = j.at("failsafe");
        m.failsafe.ping_timeout_ms = opt_val<std::int32_t>(fs, "ping_timeout_ms", 5000);
        m.failsafe.action = opt_val<std::string>(fs, "action", "FREEZE");
    }
    if (j.contains("resume_cursor") && j.at("resume_cursor").is_object()) {
        const auto& rc = j.at("resume_cursor");
        m.resume_cursor.last_tick_time_msc = opt_val<std::int64_t>(rc, "last_tick_time_msc", 0);
        m.resume_cursor.last_deal_ticket = opt_val<std::int64_t>(rc, "last_deal_ticket", 0);
    }
    m.clock_sync_t0_us = opt_val<core::TimestampUs>(j, "clock_sync_t0", 0);
    m.max_frame_bytes = opt_val<std::uint32_t>(j, "max_frame_bytes", kDefaultMaxFrameBytes);
    return m;
}

PingPongMsg decode_ping_pong(const nlohmann::json& j) {
    PingPongMsg m;
    m.t_pc_send_us = opt_val<core::TimestampUs>(j, "t_pc_send", 0);
    m.t_srv_msc = opt_val<core::TimestampMs>(j, "t_srv", 0);
    m.t_pc_recv_us = opt_val<core::TimestampUs>(j, "t_pc_recv", 0);
    m.terminal_connected = opt_val<bool>(j, "terminal_connected", false);
    if (j.contains("trade_allowed") && j.at("trade_allowed").is_object()) {
        const auto& ta = j.at("trade_allowed");
        m.trade_allowed.terminal = opt_val<bool>(ta, "terminal", false);
        m.trade_allowed.mql = opt_val<bool>(ta, "mql", false);
        m.trade_allowed.account = opt_val<bool>(ta, "account", false);
        m.trade_allowed.expert = opt_val<bool>(ta, "expert", false);
    }
    m.ping_last_us = opt_val<std::int64_t>(j, "ping_last_us", 0);
    return m;
}

TickMsg decode_tick(const nlohmann::json& j) {
    TickMsg m;
    m.sym_id = opt_val<std::uint16_t>(j, "sym_id", 0u);
    m.symbol = opt_val<std::string>(j, "symbol", "");
    m.time_msc = opt_val<core::TimestampMs>(j, "time_msc", 0);
    m.bid = opt_val<double>(j, "bid", 0.0);
    m.ask = opt_val<double>(j, "ask", 0.0);
    m.last = opt_val<double>(j, "last", 0.0);
    m.vol = opt_val<std::int64_t>(j, "vol", 0);
    m.flags = opt_val<std::uint32_t>(j, "flags", 0u);
    m.stream_seq = opt_val<std::uint32_t>(j, "stream_seq", 0u);
    return m;
}

AccountSnapshotMsg decode_account_snapshot(const nlohmann::json& j) {
    AccountSnapshotMsg m;
    m.balance = opt_val<double>(j, "balance", 0.0);
    m.equity = opt_val<double>(j, "equity", 0.0);
    m.margin = opt_val<double>(j, "margin", 0.0);
    m.free_margin = opt_val<double>(j, "free_margin", 0.0);
    m.margin_level = opt_val<double>(j, "margin_level", 0.0);
    m.srv_time_msc = opt_val<core::TimestampMs>(j, "srv_time_msc", 0);
    m.stream_seq = opt_val<std::uint32_t>(j, "stream_seq", 0u);
    return m;
}

CmdAckMsg decode_cmd_ack(const nlohmann::json& j) {
    CmdAckMsg m;
    m.req_id = opt_val<std::uint32_t>(j, "req_id", 0u);
    m.client_order_id = opt_val<core::ClientOrderId>(j, "client_order_id", 0u);
    m.recv_time_msc = opt_val<core::TimestampMs>(j, "recv_time_msc", 0);
    return m;
}

CmdReplyMsg decode_cmd_reply(const nlohmann::json& j) {
    CmdReplyMsg m;
    m.req_id = opt_val<std::uint32_t>(j, "req_id", 0u);
    m.ok = opt_val<bool>(j, "ok", false);
    m.dedup_hit = opt_val<bool>(j, "dedup_hit", false);
    m.retcode = opt_val<std::int32_t>(j, "retcode", 0);
    m.order_ticket = opt_val<std::int64_t>(j, "order_ticket", 0);
    m.deal_ticket = opt_val<std::int64_t>(j, "deal_ticket", 0);
    m.position_id = opt_val<std::int64_t>(j, "position_id", 0);
    m.request_id = opt_val<std::int64_t>(j, "request_id", 0);
    m.err_msg = opt_val<std::string>(j, "err_msg", "");
    if (j.contains("data")) {
        m.data_json = j.at("data").dump();
    }
    return m;
}

nlohmann::json to_json(const market::SymbolSpec& s) {
    return nlohmann::json{
        {"symbol", s.symbol},
        {"digits", s.digits},
        {"point", s.point},
        {"tick_size", s.tick_size},
        {"tick_value", s.tick_value},
        {"contract_size", s.contract_size},
        {"volume_min", s.volume_min},
        {"volume_max", s.volume_max},
        {"volume_step", s.volume_step},
        {"volume_limit", s.volume_limit},
        {"stops_level", s.stops_level},
        {"freeze_level", s.freeze_level},
        {"filling_mode", s.filling_mode},
        {"trade_mode", s.trade_mode},
        {"currency_base", s.currency_base},
        {"currency_profit", s.currency_profit},
        {"currency_margin", s.currency_margin},
        {"swap_long", s.swap_long},
        {"swap_short", s.swap_short},
        {"updated_at_msc", s.updated_at_msc}};
}

market::SymbolSpec decode_symbol_spec(const nlohmann::json& j) {
    market::SymbolSpec s;
    s.symbol = opt_val<std::string>(j, "symbol", "");
    s.digits = opt_val<std::int32_t>(j, "digits", 5);
    s.point = opt_val<double>(j, "point", 0.00001);
    s.tick_size = opt_val<double>(j, "tick_size", s.point);
    s.tick_value = opt_val<double>(j, "tick_value", 1.0);
    s.contract_size = opt_val<double>(j, "contract_size", 100000.0);
    s.volume_min = opt_val<double>(j, "volume_min", 0.01);
    s.volume_max = opt_val<double>(j, "volume_max", 100.0);
    s.volume_step = opt_val<double>(j, "volume_step", 0.01);
    s.volume_limit = opt_val<double>(j, "volume_limit", 0.0);
    s.stops_level = opt_val<std::int32_t>(j, "stops_level", 0);
    s.freeze_level = opt_val<std::int32_t>(j, "freeze_level", 0);
    s.filling_mode = opt_val<std::int32_t>(j, "filling_mode", 0);
    s.trade_mode = opt_val<std::int32_t>(j, "trade_mode", 4);
    s.currency_base = opt_val<std::string>(j, "currency_base", "");
    s.currency_profit = opt_val<std::string>(j, "currency_profit", "");
    s.currency_margin = opt_val<std::string>(j, "currency_margin", "");
    s.swap_long = opt_val<double>(j, "swap_long", 0.0);
    s.swap_short = opt_val<double>(j, "swap_short", 0.0);
    s.updated_at_msc = opt_val<core::TimestampMs>(j, "updated_at_msc", 0);
    return s;
}

std::vector<market::SymbolSpec> decode_symbol_specs_reply(const CmdReplyMsg& reply) {
    std::vector<market::SymbolSpec> out;
    if (!reply.ok || reply.data_json.empty()) {
        return out;
    }
    const auto data = nlohmann::json::parse(reply.data_json, nullptr, false);
    if (data.is_discarded() || !data.contains("specs") || !data.at("specs").is_array()) {
        return out;
    }
    for (const auto& item : data.at("specs")) {
        if (item.is_object()) {
            out.push_back(decode_symbol_spec(item));
        }
    }
    return out;
}

nlohmann::json to_json(const market::Bar& b) {
    return nlohmann::json{
        {"open_time_msc", b.open_time_msc},
        {"open", b.open},
        {"high", b.high},
        {"low", b.low},
        {"close", b.close},
        {"tick_volume", b.tick_volume},
        {"real_volume", b.real_volume},
        {"spread_pts", b.spread_pts},
        {"is_closed", b.is_closed}};
}

market::Bar decode_bar(const nlohmann::json& j) {
    market::Bar b;
    b.open_time_msc = opt_val<core::TimestampMs>(j, "open_time_msc", 0);
    b.open = opt_val<double>(j, "open", 0.0);
    b.high = opt_val<double>(j, "high", 0.0);
    b.low = opt_val<double>(j, "low", 0.0);
    b.close = opt_val<double>(j, "close", 0.0);
    b.tick_volume = opt_val<std::int64_t>(j, "tick_volume", 0);
    b.real_volume = opt_val<std::int64_t>(j, "real_volume", 0);
    b.spread_pts = opt_val<double>(j, "spread_pts", 0.0);
    b.is_closed = opt_val<bool>(j, "is_closed", true);
    return b;
}

std::vector<market::Bar> decode_history_bars_reply(const CmdReplyMsg& reply) {
    std::vector<market::Bar> out;
    if (!reply.ok || reply.data_json.empty()) {
        return out;
    }
    const auto data = nlohmann::json::parse(reply.data_json, nullptr, false);
    if (data.is_discarded() || !data.contains("bars") || !data.at("bars").is_array()) {
        return out;
    }
    out.reserve(data.at("bars").size());
    for (const auto& item : data.at("bars")) {
        if (item.is_object()) {
            out.push_back(decode_bar(item));
        }
    }
    return out;
}

nlohmann::json to_json(const PlaceOrderMsg& m) {
    return nlohmann::json{
        {"client_order_id", m.client_order_id},
        {"epoch", m.epoch},
        {"strategy_id", m.strategy_id},
        {"symbol", m.symbol},
        {"side", m.side},
        {"type", m.type},
        {"filling", m.filling},
        {"deviation_pts", m.deviation_pts},
        {"volume", m.volume},
        {"price", m.price},
        {"sl", m.sl},
        {"tp", m.tp},
        {"expiration_msc", m.expiration_msc},
        {"magic32", m.magic},
        {"comment", m.comment},
        {"ttl_ms", m.ttl_ms}};
}

PlaceOrderMsg decode_place_order(const nlohmann::json& j) {
    PlaceOrderMsg m;
    m.client_order_id = opt_val<core::ClientOrderId>(j, "client_order_id", 0u);
    m.epoch = opt_val<std::uint64_t>(j, "epoch", 1u);
    m.strategy_id = opt_val<core::StrategyId>(j, "strategy_id", 1u);
    m.symbol = opt_val<std::string>(j, "symbol", "");
    m.side = opt_val<std::string>(j, "side", "BUY");
    m.type = opt_val<std::string>(j, "type", "MARKET");
    m.filling = opt_val<std::string>(j, "filling", "IOC");
    m.deviation_pts = opt_val<std::int32_t>(j, "deviation_pts", 20);
    m.volume = opt_val<double>(j, "volume", 0.0);
    m.price = opt_val<double>(j, "price", 0.0);
    m.sl = opt_val<double>(j, "sl", 0.0);
    m.tp = opt_val<double>(j, "tp", 0.0);
    m.expiration_msc = opt_val<core::TimestampMs>(j, "expiration_msc", 0);
    m.magic = opt_val<std::int64_t>(j, "magic32", 0);
    m.comment = opt_val<std::string>(j, "comment", "");
    m.ttl_ms = opt_val<std::int32_t>(j, "ttl_ms", 5000);
    return m;
}

nlohmann::json to_json(const ModifyPositionMsg& m) {
    return nlohmann::json{
        {"client_order_id", m.client_order_id},
        {"position_id", m.position_id},
        {"symbol", m.symbol},
        {"magic32", m.magic},
        {"sl", m.sl},
        {"tp", m.tp}};
}

nlohmann::json to_json(const ClosePositionMsg& m) {
    return nlohmann::json{
        {"client_order_id", m.client_order_id},
        {"position_id", m.position_id},
        {"symbol", m.symbol},
        {"magic32", m.magic},
        {"volume", m.volume},
        {"deviation_pts", m.deviation_pts},
        {"comment", m.comment}};
}

nlohmann::json to_json(const CancelOrderMsg& m) {
    return nlohmann::json{
        {"client_order_id", m.client_order_id},
        {"order_ticket", m.order_ticket},
        {"magic32", m.magic}};
}

nlohmann::json to_json(const TradeEventMsg& m) {
    return nlohmann::json{
        {"event", m.event},
        {"position_id", m.position_id},
        {"deal_entry", m.deal_entry},
        {"deal_reason", m.deal_reason},
        {"order_ticket", m.order_ticket},
        {"deal_ticket", m.deal_ticket},
        {"request_id", m.request_id},
        {"time_msc", m.time_msc},
        {"symbol", m.symbol},
        {"magic", m.magic},
        {"comment", m.comment},
        {"price", m.price},
        {"vol", m.vol},
        {"profit", m.profit},
        {"commission", m.commission},
        {"swap", m.swap},
        {"fee", m.fee},
        {"retcode", m.retcode},
        {"stream_seq", m.stream_seq}};
}

TradeEventMsg decode_trade_event(const nlohmann::json& j) {
    TradeEventMsg m;
    m.event = opt_val<std::string>(j, "event", "");
    m.position_id = opt_val<std::int64_t>(j, "position_id", 0);
    m.deal_entry = opt_val<std::string>(j, "deal_entry", "");
    m.deal_reason = opt_val<std::string>(j, "deal_reason", "");
    m.order_ticket = opt_val<std::int64_t>(j, "order_ticket", 0);
    m.deal_ticket = opt_val<std::int64_t>(j, "deal_ticket", 0);
    m.request_id = opt_val<std::int64_t>(j, "request_id", 0);
    m.time_msc = opt_val<core::TimestampMs>(j, "time_msc", 0);
    m.symbol = opt_val<std::string>(j, "symbol", "");
    m.magic = opt_val<std::int64_t>(j, "magic", 0);
    m.comment = opt_val<std::string>(j, "comment", "");
    m.price = opt_val<double>(j, "price", 0.0);
    m.vol = opt_val<double>(j, "vol", 0.0);
    m.profit = opt_val<double>(j, "profit", 0.0);
    m.commission = opt_val<double>(j, "commission", 0.0);
    m.swap = opt_val<double>(j, "swap", 0.0);
    m.fee = opt_val<double>(j, "fee", 0.0);
    m.retcode = opt_val<std::int32_t>(j, "retcode", 0);
    m.stream_seq = opt_val<std::uint32_t>(j, "stream_seq", 0u);
    return m;
}

std::vector<OpenPositionInfo> decode_open_positions_reply(const CmdReplyMsg& reply) {
    std::vector<OpenPositionInfo> out;
    if (!reply.ok || reply.data_json.empty()) {
        return out;
    }
    const auto data = nlohmann::json::parse(reply.data_json, nullptr, false);
    if (data.is_discarded() || !data.contains("positions") || !data.at("positions").is_array()) {
        return out;
    }
    for (const auto& item : data.at("positions")) {
        if (!item.is_object()) {
            continue;
        }
        OpenPositionInfo p;
        p.ticket = opt_val<std::int64_t>(item, "ticket", 0);
        p.position_id = opt_val<std::int64_t>(item, "position_id", p.ticket);
        p.magic = opt_val<std::int64_t>(item, "magic", 0);
        p.symbol = opt_val<std::string>(item, "symbol", "");
        p.side = opt_val<std::string>(item, "side", "BUY");
        p.volume = opt_val<double>(item, "volume", 0.0);
        p.price_open = opt_val<double>(item, "price_open", 0.0);
        p.sl = opt_val<double>(item, "sl", 0.0);
        p.tp = opt_val<double>(item, "tp", 0.0);
        p.profit = opt_val<double>(item, "profit", 0.0);
        p.swap = opt_val<double>(item, "swap", 0.0);
        p.time_msc = opt_val<core::TimestampMs>(item, "time_msc", 0);
        p.comment = opt_val<std::string>(item, "comment", "");
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<PendingOrderInfo> decode_pending_orders_reply(const CmdReplyMsg& reply) {
    std::vector<PendingOrderInfo> out;
    if (!reply.ok || reply.data_json.empty()) {
        return out;
    }
    const auto data = nlohmann::json::parse(reply.data_json, nullptr, false);
    if (data.is_discarded() || !data.contains("orders") || !data.at("orders").is_array()) {
        return out;
    }
    for (const auto& item : data.at("orders")) {
        if (!item.is_object()) {
            continue;
        }
        PendingOrderInfo o;
        o.ticket = opt_val<std::int64_t>(item, "ticket", 0);
        o.magic = opt_val<std::int64_t>(item, "magic", 0);
        o.symbol = opt_val<std::string>(item, "symbol", "");
        o.type = opt_val<std::string>(item, "type", "");
        o.volume = opt_val<double>(item, "volume", 0.0);
        o.price_open = opt_val<double>(item, "price_open", 0.0);
        o.sl = opt_val<double>(item, "sl", 0.0);
        o.tp = opt_val<double>(item, "tp", 0.0);
        o.time_msc = opt_val<core::TimestampMs>(item, "time_msc", 0);
        o.comment = opt_val<std::string>(item, "comment", "");
        out.push_back(std::move(o));
    }
    return out;
}

std::vector<DealInfo> decode_deals_reply(const CmdReplyMsg& reply) {
    std::vector<DealInfo> out;
    if (!reply.ok || reply.data_json.empty()) {
        return out;
    }
    const auto data = nlohmann::json::parse(reply.data_json, nullptr, false);
    if (data.is_discarded() || !data.contains("deals") || !data.at("deals").is_array()) {
        return out;
    }
    for (const auto& item : data.at("deals")) {
        if (!item.is_object()) {
            continue;
        }
        DealInfo d;
        d.ticket = opt_val<std::int64_t>(item, "ticket", 0);
        d.order_ticket = opt_val<std::int64_t>(item, "order_ticket", 0);
        d.position_id = opt_val<std::int64_t>(item, "position_id", 0);
        d.entry = opt_val<std::string>(item, "entry", "");
        d.reason = opt_val<std::string>(item, "reason", "");
        d.volume = opt_val<double>(item, "volume", 0.0);
        d.price = opt_val<double>(item, "price", 0.0);
        d.profit = opt_val<double>(item, "profit", 0.0);
        d.commission = opt_val<double>(item, "commission", 0.0);
        d.swap = opt_val<double>(item, "swap", 0.0);
        d.fee = opt_val<double>(item, "fee", 0.0);
        d.time_msc = opt_val<core::TimestampMs>(item, "time_msc", 0);
        d.magic = opt_val<std::int64_t>(item, "magic", 0);
        d.comment = opt_val<std::string>(item, "comment", "");
        out.push_back(std::move(d));
    }
    return out;
}

OrderCheckResultMsg decode_order_check_reply(const CmdReplyMsg& reply) {
    OrderCheckResultMsg res;
    res.ok = reply.ok;
    res.retcode = reply.retcode;
    res.err_msg = reply.err_msg;
    if (!reply.data_json.empty()) {
        const auto data = nlohmann::json::parse(reply.data_json, nullptr, false);
        if (!data.is_discarded() && data.is_object()) {
            res.retcode = opt_val<std::int32_t>(data, "retcode", res.retcode);
            res.balance = opt_val<double>(data, "balance", 0.0);
            res.equity = opt_val<double>(data, "equity", 0.0);
            res.margin = opt_val<double>(data, "margin", 0.0);
            res.free_margin = opt_val<double>(data, "free_margin", 0.0);
            res.margin_level = opt_val<double>(data, "margin_level", 0.0);
            res.err_msg = opt_val<std::string>(data, "comment", res.err_msg);
        }
    }
    return res;
}

std::vector<std::uint8_t> build_wire_frame(
    MsgType msg_type,
    Channel channel,
    std::uint16_t flags,
    std::uint8_t epoch_lo,
    std::uint32_t seq_or_req_id,
    std::string_view payload) {
    FrameHeader hdr;
    hdr.magic = kFrameMagic;
    hdr.version = kProtocolVersion;
    hdr.msg_type = static_cast<std::uint8_t>(msg_type);
    hdr.flags = flags;
    hdr.channel = static_cast<std::uint8_t>(channel);
    hdr.epoch_lo = epoch_lo;
    hdr.seq_or_req_id = seq_or_req_id;
    hdr.payload_len = static_cast<std::uint32_t>(payload.size());

    std::vector<std::uint8_t> frame(kHeaderSizeBytes + payload.size());
    encode_header(hdr, std::span<std::uint8_t, kHeaderSizeBytes>(frame.data(), kHeaderSizeBytes));
    if (!payload.empty()) {
        std::memcpy(frame.data() + kHeaderSizeBytes, payload.data(), payload.size());
    }
    return frame;
}

std::vector<std::uint8_t> build_json_frame(
    MsgType msg_type,
    Channel channel,
    std::uint16_t flags,
    std::uint8_t epoch_lo,
    std::uint32_t seq_or_req_id,
    const nlohmann::json& payload) {
    const std::string dumped = payload.dump();
    return build_wire_frame(
        msg_type,
        channel,
        static_cast<std::uint16_t>(flags & ~kFlagBinary),
        epoch_lo,
        seq_or_req_id,
        dumped);
}

std::vector<std::vector<std::uint8_t>> build_chunked_json_frames(
    MsgType msg_type,
    Channel channel,
    std::uint16_t flags,
    std::uint8_t epoch_lo,
    std::uint32_t seq_or_req_id,
    const nlohmann::json& payload,
    std::uint32_t max_frame_bytes) {
    const std::string dumped = payload.dump();
    const std::size_t chunk_limit =
        (max_frame_bytes > 0u) ? static_cast<std::size_t>(max_frame_bytes) : kDefaultMaxFrameBytes;
    const std::uint16_t base_flags =
        static_cast<std::uint16_t>(flags & ~(kFlagBinary | kFlagChunkCont | kFlagChunkLast));

    std::vector<std::vector<std::uint8_t>> frames;
    if (dumped.size() <= chunk_limit) {
        frames.push_back(build_wire_frame(
            msg_type,
            channel,
            base_flags,
            epoch_lo,
            seq_or_req_id,
            dumped));
        return frames;
    }

    const std::size_t chunk_count = (dumped.size() + chunk_limit - 1u) / chunk_limit;
    frames.reserve(chunk_count);
    std::size_t offset = 0u;
    while (offset < dumped.size()) {
        const std::size_t take = std::min(chunk_limit, dumped.size() - offset);
        const bool is_last = (offset + take) >= dumped.size();
        const std::uint16_t chunk_flags = static_cast<std::uint16_t>(
            base_flags | (is_last ? kFlagChunkLast : kFlagChunkCont));
        frames.push_back(build_wire_frame(
            msg_type,
            channel,
            chunk_flags,
            epoch_lo,
            seq_or_req_id,
            std::string_view(dumped.data() + offset, take)));
        offset += take;
    }
    return frames;
}

FrameStreamParser::FrameStreamParser(
    std::uint32_t max_frame_bytes,
    std::size_t max_assembled_bytes)
    : max_frame_bytes_(max_frame_bytes),
      max_assembled_bytes_(max_assembled_bytes) {}

void FrameStreamParser::feed(std::span<const std::uint8_t> bytes) {
    if (!bytes.empty()) {
        rx_buf_.insert(rx_buf_.end(), bytes.begin(), bytes.end());
    }
}

bool FrameStreamParser::next_message(DecodedMessage& out, std::string& error_out) {
    error_out.clear();

    while (rx_buf_.size() >= kHeaderSizeBytes) {
        // Resync byte-by-byte sul magic little-endian 0x5443 ('C', 'T' in memoria)
        if (rx_buf_[0] != 0x43u || rx_buf_[1] != 0x54u) {
            std::size_t found_pos = rx_buf_.size();
            for (std::size_t i = 1u; i + 1u < rx_buf_.size(); ++i) {
                if (rx_buf_[i] == 0x43u && rx_buf_[i + 1u] == 0x54u) {
                    found_pos = i;
                    break;
                }
            }
            if (found_pos == rx_buf_.size()) {
                // Conserva l'ultimo byte solo se potrebbe iniziare un magic (0x43)
                const bool keep_last = (rx_buf_.back() == 0x43u);
                const std::size_t drop = keep_last ? (rx_buf_.size() - 1u) : rx_buf_.size();
                rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + static_cast<std::ptrdiff_t>(drop));
                ++resync_events_;
                return false;
            }
            rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + static_cast<std::ptrdiff_t>(found_pos));
            ++resync_events_;
            if (rx_buf_.size() < kHeaderSizeBytes) {
                return false;
            }
        }

        FrameHeader hdr;
        const auto status = decode_header(
            std::span<const std::uint8_t, kHeaderSizeBytes>(rx_buf_.data(), kHeaderSizeBytes),
            hdr,
            max_frame_bytes_);

        if (status == FrameDecodeStatus::UnsupportedVersion) {
            error_out = "Versione protocollo non supportata";
            return false;
        }
        if (status == FrameDecodeStatus::PayloadTooLarge) {
            error_out = "Frame scartato: payload_len supera max_frame_bytes";
            return false;
        }
        if (status != FrameDecodeStatus::Ok) {
            rx_buf_.erase(rx_buf_.begin());
            ++resync_events_;
            continue;
        }

        const std::size_t total_frame_bytes = kHeaderSizeBytes + static_cast<std::size_t>(hdr.payload_len);
        if (rx_buf_.size() < total_frame_bytes) {
            return false;
        }

        std::vector<std::uint8_t> payload(
            rx_buf_.begin() + static_cast<std::ptrdiff_t>(kHeaderSizeBytes),
            rx_buf_.begin() + static_cast<std::ptrdiff_t>(total_frame_bytes));
        rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + static_cast<std::ptrdiff_t>(total_frame_bytes));
        ++frames_decoded_;

        const bool is_chunk_cont = (hdr.flags & kFlagChunkCont) != 0u;
        const bool is_chunk_last = (hdr.flags & kFlagChunkLast) != 0u;

        if (!is_chunk_cont && !is_chunk_last) {
            out.header = hdr;
            out.payload = std::move(payload);
            return true;
        }

        const ChunkKey key{hdr.channel, hdr.msg_type, hdr.seq_or_req_id};
        auto& acc = chunk_buffers_[key];
        if (acc.size() + payload.size() > max_assembled_bytes_) {
            chunk_buffers_.erase(key);
            error_out = "Dimensione chunk riassemblato oltre il limite consentito";
            return false;
        }
        acc.insert(acc.end(), payload.begin(), payload.end());

        if (is_chunk_last) {
            out.header = hdr;
            out.header.flags = static_cast<std::uint16_t>(hdr.flags & ~(kFlagChunkCont | kFlagChunkLast));
            out.header.payload_len = static_cast<std::uint32_t>(acc.size());
            out.payload = std::move(acc);
            chunk_buffers_.erase(key);
            return true;
        }
    }

    return false;
}

}  // namespace cpp_terminal::protocol
