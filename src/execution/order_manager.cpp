#include "execution/order_manager.hpp"

#include "core/logger.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <utility>

namespace cpp_terminal::execution {

namespace {

int state_rank(OrderState s) noexcept {
    switch (s) {
        case OrderState::Created:   return 1;
        case OrderState::Validated: return 2;
        case OrderState::Sent:      return 3;
        case OrderState::CmdAcked:  return 4;
        case OrderState::Mt5Acked:  return 5;
        case OrderState::Open:      return 6;
        case OrderState::Partial:   return 7;
        case OrderState::Unknown:   return 4;
        case OrderState::Filled:
        case OrderState::Canceled:
        case OrderState::Rejected:
        case OrderState::Expired:   return 9;
        default:                    return 0;
    }
}

std::string format_acc(const core::AccountKey& key) {
    return key.server + ":" + std::to_string(key.login);
}

}  // namespace

OrderManager::OrderManager(
    const core::IClock& clock,
    bridge::Mt5TcpServer& server,
    risk::RiskManager& risk,
    storage::IntentJournal& journal,
    storage::PersistenceWriter& persistence,
    std::shared_ptr<market::SymbolSpecCache> spec_cache,
    std::shared_ptr<market::MarketDataStore> market_data)
    : clock_(clock),
      server_(server),
      risk_(risk),
      journal_(journal),
      persistence_(persistence),
      spec_cache_(std::move(spec_cache)),
      market_data_(std::move(market_data)) {}

void OrderManager::load_state_from_journal() {
    if (!journal_.is_open()) {
        return;
    }
    const bool latched = journal_.is_kill_switch_latched();
    risk_.set_kill_switch_latched(latched);
    if (latched) {
        spdlog::critical("Kill Switch LATCHED rilevato da journal.db al bootstrap");
    }

    const auto open_orders = journal_.load_open_orders();
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& rec : open_orders) {
        ManagedOrder mo;
        mo.account_id = rec.account_id;
        mo.client_order_id = rec.client_order_id;
        mo.strategy_id = rec.strategy_id;
        mo.magic = rec.magic;
        mo.symbol = rec.symbol;
        mo.side = rec.side;
        mo.type = rec.type;
        mo.comment = protocol::format_coid_comment(rec.client_order_id);
        mo.volume_req = rec.volume_req;
        mo.volume_filled = rec.volume_filled;
        mo.price_req = rec.price_req;
        mo.price_fill = rec.price_fill;
        mo.sl = rec.sl;
        mo.tp = rec.tp;
        mo.spread_at_entry_pts = rec.spread_at_entry_pts;
        mo.epoch = rec.epoch;
        mo.last_req_id = rec.last_req_id;
        mo.retcode = rec.retcode;
        mo.order_ticket = rec.order_ticket;
        mo.position_id = rec.position_id;
        mo.state = parse_order_state(rec.state);
        mo.t_signal_us = rec.t_signal_us;
        mo.t_risk_ok_us = rec.t_risk_ok_us;
        mo.t_tcp_send_us = rec.t_tcp_send_us;
        mo.t_cmd_ack_us = rec.t_cmd_ack_us;
        mo.t_mt5_ack_us = rec.t_mt5_ack_us;
        mo.t_fill_us = rec.t_fill_us;
        mo.ts_srv_msc = rec.ts_srv_msc;

        if (mo.magic > 0) {
            magic_to_coid_[mo.magic] = mo.client_order_id;
        }
        if (mo.order_ticket > 0) {
            ticket_to_coid_[mo.order_ticket] = mo.client_order_id;
        }
        if (mo.position_id > 0) {
            pos_to_coid_[mo.position_id] = mo.client_order_id;
        }
        orders_[mo.client_order_id] = std::move(mo);
    }
}

std::string OrderManager::resolve_filling_str(const std::optional<market::SymbolSpec>& spec) const {
    if (!spec.has_value()) {
        return "IOC";
    }
    if ((spec->filling_mode & 2) != 0) {
        return "IOC";
    }
    if ((spec->filling_mode & 1) != 0) {
        return "FOK";
    }
    return "RETURN";
}

SubmitResult OrderManager::submit_order(
    const risk::OrderIntent& intent,
    const risk::BrokerPrecheckData& precheck,
    bool manual_trading_allowed) {
    SubmitResult out;

    const auto snap_opt = server_.registry()->find_account(intent.account);
    risk::PreTradeContext ctx;
    if (snap_opt.has_value()) {
        ctx.session = *snap_opt;
    }
    if (spec_cache_) {
        ctx.spec = spec_cache_->get(intent.account, intent.symbol);
    }
    if (market_data_) {
        ctx.latest_tick = market_data_->latest_tick(intent.account, intent.symbol);
    }
    if (!ctx.latest_tick.has_value() && snap_opt.has_value()) {
        if (const auto it = snap_opt->latest_ticks.find(intent.symbol);
            it != snap_opt->latest_ticks.end()) {
            ctx.latest_tick = it->second;
        }
    }
    ctx.broker_check = precheck;
    ctx.current_epoch = server_.epoch();
    ctx.now_mono_us = clock_.monotonic_us();
    ctx.server_time_msc = ctx.latest_tick.has_value() && ctx.latest_tick->time_msc > 0
                              ? ctx.latest_tick->time_msc
                              : (clock_.wall_ms() + (snap_opt ? snap_opt->clock_offset_ms : 0));
    ctx.inflight_orders = inflight_count(intent.account);
    ctx.manual_trading_allowed =
        manual_trading_allowed &&
        !is_global_paused() &&
        is_account_manual_trading_allowed(intent.account);

    out.risk_decision = risk_.evaluate(intent, ctx);
    if (!out.risk_decision.allowed) {
        persistence_.enqueue_risk_event(storage::RiskEventRecord{
            ctx.now_mono_us,
            format_acc(intent.account),
            intent.strategy_id,
            intent.symbol,
            out.risk_decision.rule_id,
            out.risk_decision.reason,
            "WARN"});
        core::log_execution_jsonl(nlohmann::json{
            {"event", "RISK_REJECT"},
            {"account", format_acc(intent.account)},
            {"strategy_id", intent.strategy_id},
            {"symbol", intent.symbol},
            {"rule", out.risk_decision.rule_id},
            {"reason", out.risk_decision.reason}}.dump());
        return out;
    }

    const core::AccountId acc_id = journal_.upsert_account(
        intent.account,
        ctx.session.currency,
        ctx.session.trade_mode,
        ctx.session.margin_mode);
    const core::ClientOrderId coid = journal_.allocate_coid();
    const std::int64_t magic = static_cast<std::int64_t>(core::make_magic32(intent.strategy_id, coid));
    const double entry_px = (intent.price > 0.0)
                                ? intent.price
                                : ((intent.side == "BUY") ? ctx.latest_tick->ask : ctx.latest_tick->bid);

    ManagedOrder mo;
    mo.account_key = intent.account;
    mo.account_id = acc_id;
    mo.client_order_id = coid;
    mo.strategy_id = intent.strategy_id;
    mo.magic = magic;
    mo.symbol = intent.symbol;
    mo.side = intent.side;
    mo.type = intent.type;
    mo.filling = resolve_filling_str(ctx.spec);
    mo.comment = protocol::format_coid_comment(coid);
    mo.volume_req = out.risk_decision.normalized_volume;
    mo.price_req = entry_px;
    mo.sl = intent.sl;
    mo.tp = intent.tp;
    mo.spread_at_entry_pts = out.risk_decision.spread_pts;
    mo.deviation_pts = intent.deviation_pts;
    mo.ttl_ms = intent.ttl_ms;
    mo.epoch = server_.epoch();
    mo.state = OrderState::Validated;
    mo.t_signal_us = ctx.now_mono_us;
    mo.t_risk_ok_us = clock_.monotonic_us();
    mo.ts_srv_msc = ctx.server_time_msc;

    storage::OrderRecord rec;
    rec.client_order_id = mo.client_order_id;
    rec.account_id = mo.account_id;
    rec.strategy_id = mo.strategy_id;
    rec.magic = mo.magic;
    rec.symbol = mo.symbol;
    rec.side = mo.side;
    rec.type = mo.type;
    rec.volume_req = mo.volume_req;
    rec.price_req = mo.price_req;
    rec.sl = mo.sl;
    rec.tp = mo.tp;
    rec.state = std::string(order_state_to_string(mo.state));
    rec.epoch = mo.epoch;
    rec.t_signal_us = mo.t_signal_us;
    rec.t_risk_ok_us = mo.t_risk_ok_us;
    rec.ts_srv_msc = mo.ts_srv_msc;
    rec.spread_at_entry_pts = mo.spread_at_entry_pts;
    journal_.insert_order_intent(rec);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        magic_to_coid_[mo.magic] = coid;
        orders_[coid] = mo;
    }

    risk_.record_order_dispatched(intent.account, intent.strategy_id, mo.t_risk_ok_us);
    emit_execution_jsonl(mo, "ORDER_VALIDATED", "Check pre-trade superati");
    dispatch_place_order(coid, false);

    out.accepted = true;
    out.client_order_id = coid;
    out.initial_state = OrderState::Sent;
    return out;
}

void OrderManager::dispatch_place_order(core::ClientOrderId coid, bool is_retry) {
    protocol::PlaceOrderMsg msg;
    core::AccountKey target_account;
    std::int32_t timeout_ms = command_timeout_ms_;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = orders_.find(coid);
        if (it == orders_.end() || is_terminal_state(it->second.state)) {
            return;
        }
        auto& mo = it->second;
        mo.t_tcp_send_us = clock_.monotonic_us();
        persist_transition_locked(
            mo,
            OrderState::Sent,
            is_retry ? "Reinvio PLACE_ORDER idempotente (stesso COID)" : "Invio PLACE_ORDER");

        target_account = mo.account_key;
        timeout_ms = std::max<std::int32_t>(100, std::min<std::int32_t>(command_timeout_ms_, mo.ttl_ms));
        msg.client_order_id = mo.client_order_id;
        msg.epoch = mo.epoch;
        msg.strategy_id = mo.strategy_id;
        msg.symbol = mo.symbol;
        msg.side = mo.side;
        msg.type = mo.type;
        msg.filling = mo.filling;
        msg.deviation_pts = mo.deviation_pts;
        msg.volume = mo.volume_req;
        msg.price = mo.price_req;
        msg.sl = mo.sl;
        msg.tp = mo.tp;
        msg.magic = mo.magic;
        msg.comment = mo.comment;
        msg.ttl_ms = mo.ttl_ms;
    }

    const std::uint32_t req_id = server_.send_command(
        target_account,
        protocol::Channel::Exec,
        protocol::MsgType::PlaceOrder,
        protocol::to_json(msg),
        [this, coid](const protocol::CmdReplyMsg& rep) {
            on_cmd_reply(coid, rep.req_id, rep);
        },
        timeout_ms);

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (auto it = orders_.find(coid); it != orders_.end()) {
            it->second.last_req_id = req_id;
        }
    }
}

void OrderManager::on_cmd_ack(const core::AccountKey& /*account*/, const protocol::CmdAckMsg& ack) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto it = orders_.find(ack.client_order_id);
    if (it == orders_.end()) {
        return;
    }
    auto& mo = it->second;
    mo.cmd_acked = true;
    mo.t_cmd_ack_us = clock_.monotonic_us();
    if (ack.recv_time_msc > 0) {
        mo.ts_srv_msc = ack.recv_time_msc;
    }
    if (!is_terminal_state(mo.state) && state_rank(OrderState::CmdAcked) > state_rank(mo.state)) {
        persist_transition_locked(mo, OrderState::CmdAcked, "Ricevuto CMD_ACK Fase 1 da EA");
    }
}

void OrderManager::on_cmd_reply(
    core::ClientOrderId coid,
    std::uint32_t /*req_id*/,
    const protocol::CmdReplyMsg& reply) {
    bool schedule_retry = false;
    bool trigger_status_query = false;
    ManagedOrder snapshot_for_log;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = orders_.find(coid);
        if (it == orders_.end()) {
            return;
        }
        auto& mo = it->second;
        if (is_terminal_state(mo.state)) {
            return;
        }

        const auto now_us = clock_.monotonic_us();
        const bool ttl_valid = (now_us - mo.t_signal_us) <= static_cast<core::TimestampUs>(mo.ttl_ms) * 1000LL;
        mo.t_mt5_ack_us = now_us;

        if (reply.request_id > 0) {
            mo.mt5_request_id = reply.request_id;
            mt5_req_to_coid_[reply.request_id] = coid;
        }
        if (reply.order_ticket > 0) {
            mo.order_ticket = reply.order_ticket;
            ticket_to_coid_[reply.order_ticket] = coid;
        }
        if (reply.position_id > 0) {
            mo.position_id = reply.position_id;
            pos_to_coid_[reply.position_id] = coid;
        }
        if (reply.deal_ticket > 0) {
            mo.deal_ticket = reply.deal_ticket;
        }
        if (reply.retcode != 0) {
            mo.retcode = reply.retcode;
        }
        if (!reply.err_msg.empty()) {
            mo.err_msg = reply.err_msg;
        }

        // Caso 1: Timeout o errore di trasporto locale (retcode=0, ok=false)
        if (!reply.ok && reply.retcode == 0) {
            if (!mo.cmd_acked && ttl_valid && mo.transport_retries < 2) {
                ++mo.transport_retries;
                schedule_retry = true;
            } else {
                // Dopo CMD_ACK o oltre TTL: divieto assoluto di retry cieco -> UNKNOWN + GET_CMD_STATUS
                persist_transition_locked(
                    mo,
                    OrderState::Unknown,
                    mo.cmd_acked ? "Timeout post-CMD_ACK: passaggio a UNKNOWN + GET_CMD_STATUS"
                                 : "Timeout trasporto oltre TTL: passaggio a UNKNOWN + GET_CMD_STATUS");
                trigger_status_query = true;
            }
            snapshot_for_log = mo;
        } else {
            const auto cls = (reply.ok && reply.retcode == 0)
                                 ? RetcodeClass::Success
                                 : classify_mt5_retcode(reply.retcode);

            if (cls == RetcodeClass::UncertainTimeout) {
                // TRADE_RETCODE_TIMEOUT (10012): divieto assoluto di retry cieco
                persist_transition_locked(
                    mo,
                    OrderState::Unknown,
                    "Retcode 10012 (TIMEOUT): divieto retry cieco -> UNKNOWN + GET_CMD_STATUS");
                trigger_status_query = true;
            } else if (cls == RetcodeClass::Success) {
                if (mo.deal_ticket > 0 && mo.state != OrderState::Filled) {
                    if (mo.volume_filled <= 0.0) {
                        mo.volume_filled = mo.volume_req;
                    }
                    if (mo.price_fill <= 0.0) {
                        mo.price_fill = mo.price_req;
                    }
                    persist_transition_locked(
                        mo,
                        OrderState::Filled,
                        reply.dedup_hit ? "Eseguito confermato (dedup_hit=true)" : "Eseguito confermato via CMD_REPLY");
                } else if (state_rank(OrderState::Mt5Acked) > state_rank(mo.state)) {
                    persist_transition_locked(mo, OrderState::Mt5Acked, "Accettato da MT5 OrderSendAsync");
                }
            } else if (cls == RetcodeClass::TransientRetryable) {
                if (reply.order_ticket == 0 && reply.deal_ticket == 0 && ttl_valid && mo.transient_retries < 2) {
                    ++mo.transient_retries;
                    schedule_retry = true;
                } else {
                    persist_transition_locked(mo, OrderState::Rejected, "Errore transitorio esaurito/fuori TTL");
                }
            } else {
                persist_transition_locked(mo, OrderState::Rejected, "Rifiuto broker definitivo: " + reply.err_msg);
            }
            snapshot_for_log = mo;
        }
    }

    if (schedule_retry) {
        emit_execution_jsonl(snapshot_for_log, "ORDER_RETRY_SAFE", "Reinvio sicuro stesso COID");
        dispatch_place_order(coid, true);
    } else if (trigger_status_query) {
        emit_execution_jsonl(snapshot_for_log, "ORDER_UNKNOWN", snapshot_for_log.err_msg);
        query_cmd_status(coid);
    } else {
        emit_execution_jsonl(snapshot_for_log, "CMD_REPLY", snapshot_for_log.err_msg);
    }
}

void OrderManager::on_trade_event(const core::AccountKey& account, const protocol::TradeEventMsg& ev) {
    ManagedOrder snapshot_for_log;
    bool found = false;
    bool notify_closed_pnl = false;
    core::StrategyId closed_sid = 1u;
    double closed_net_pnl = 0.0;

    {
        std::lock_guard<std::mutex> lock(mutex_);
        core::ClientOrderId coid = 0u;

        if (ev.request_id > 0) {
            if (const auto it = mt5_req_to_coid_.find(ev.request_id); it != mt5_req_to_coid_.end()) {
                coid = it->second;
            }
        }
        if (coid == 0u && ev.order_ticket > 0) {
            if (const auto it = ticket_to_coid_.find(ev.order_ticket); it != ticket_to_coid_.end()) {
                coid = it->second;
            }
        }
        if (coid == 0u && ev.position_id > 0) {
            if (const auto it = pos_to_coid_.find(ev.position_id); it != pos_to_coid_.end()) {
                coid = it->second;
            }
        }
        if (coid == 0u && core::is_managed_magic(ev.magic)) {
            if (const auto it = magic_to_coid_.find(ev.magic); it != magic_to_coid_.end()) {
                coid = it->second;
            }
        }

        if (ev.event == "DEAL_ADD" && ev.deal_ticket > 0) {
            storage::DealRecord dr;
            dr.ticket = ev.deal_ticket;
            dr.order_ticket = ev.order_ticket;
            dr.position_id = ev.position_id;
            dr.entry = ev.deal_entry;
            dr.reason = ev.deal_reason;
            dr.volume = ev.vol;
            dr.price = ev.price;
            dr.profit = ev.profit;
            dr.commission = ev.commission;
            dr.swap = ev.swap;
            dr.fee = ev.fee;
            dr.time_msc = ev.time_msc;
            dr.magic = ev.magic;
            dr.comment = ev.comment;
            persistence_.enqueue_deal(std::move(dr));
        }

        if (coid == 0u) {
            return;
        }
        auto it = orders_.find(coid);
        if (it == orders_.end()) {
            return;
        }
        found = true;
        auto& mo = it->second;

        if (ev.order_ticket > 0) {
            mo.order_ticket = ev.order_ticket;
            ticket_to_coid_[ev.order_ticket] = coid;
        }
        if (ev.position_id > 0) {
            mo.position_id = ev.position_id;
            pos_to_coid_[ev.position_id] = coid;
        }
        if (ev.time_msc > 0) {
            mo.ts_srv_msc = ev.time_msc;
        }

        if (ev.event == "DEAL_ADD") {
            if (ev.deal_entry == "IN" || ev.deal_entry == "INOUT") {
                mo.deal_ticket = ev.deal_ticket;
                mo.volume_filled += ev.vol;
                if (ev.price > 0.0) {
                    mo.price_fill = ev.price;
                }
                mo.t_fill_us = clock_.monotonic_us();
                const OrderState target =
                    (mo.volume_filled + 1e-9 < mo.volume_req) ? OrderState::Partial : OrderState::Filled;
                if (state_rank(target) >= state_rank(mo.state) || mo.state == OrderState::Unknown) {
                    persist_transition_locked(mo, target, "TRADE_EVENT DEAL_ADD ingresso ricevuto");
                }
            } else if (ev.deal_entry == "OUT" || ev.deal_entry == "OUT_BY") {
                notify_closed_pnl = true;
                closed_sid = mo.strategy_id;
                closed_net_pnl = ev.profit + ev.commission + ev.swap + ev.fee;
            }
        } else if (ev.event == "ORDER_ADD" || ev.event == "ORDER_UPDATE") {
            if (!is_terminal_state(mo.state) && state_rank(OrderState::Open) > state_rank(mo.state)) {
                persist_transition_locked(mo, OrderState::Open, "TRADE_EVENT " + ev.event);
            }
        } else if (ev.event == "ORDER_DELETE") {
            if (!is_terminal_state(mo.state) && mo.deal_ticket == 0) {
                persist_transition_locked(mo, OrderState::Canceled, "TRADE_EVENT ORDER_DELETE");
            }
        }
        snapshot_for_log = mo;
    }

    if (notify_closed_pnl) {
        risk_.record_trade_closed_pnl(account, closed_sid, closed_net_pnl);
    }
    if (found) {
        emit_execution_jsonl(snapshot_for_log, "TRADE_EVENT", ev.event);
    }
}

void OrderManager::query_cmd_status(core::ClientOrderId coid) {
    core::AccountKey target_acc;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto it = orders_.find(coid);
        if (it == orders_.end()) {
            return;
        }
        target_acc = it->second.account_key;
    }

    server_.send_command(
        target_acc,
        protocol::Channel::Exec,
        protocol::MsgType::GetCmdStatus,
        nlohmann::json{{"client_order_id", coid}},
        [this, coid](const protocol::CmdReplyMsg& reply) {
            if (!reply.ok) {
                return;
            }
            std::lock_guard<std::mutex> lock(mutex_);
            auto it = orders_.find(coid);
            if (it == orders_.end() || is_terminal_state(it->second.state)) {
                return;
            }
            auto& mo = it->second;
            if (reply.order_ticket > 0) {
                mo.order_ticket = reply.order_ticket;
                ticket_to_coid_[reply.order_ticket] = coid;
            }
            if (reply.position_id > 0) {
                mo.position_id = reply.position_id;
                pos_to_coid_[reply.position_id] = coid;
            }
            if (reply.deal_ticket > 0) {
                mo.deal_ticket = reply.deal_ticket;
            }
            if (reply.retcode != 0) {
                mo.retcode = reply.retcode;
            }

            if (reply.deal_ticket > 0 || classify_mt5_retcode(reply.retcode) == RetcodeClass::Success) {
                if (mo.volume_filled <= 0.0) {
                    mo.volume_filled = mo.volume_req;
                }
                if (mo.price_fill <= 0.0) {
                    mo.price_fill = mo.price_req;
                }
                persist_transition_locked(
                    mo,
                    reply.deal_ticket > 0 ? OrderState::Filled : OrderState::Mt5Acked,
                    "Risolto da GET_CMD_STATUS su ring dedup EA");
            }
        },
        3000);
}

void OrderManager::reconcile_order_from_broker(
    core::ClientOrderId coid,
    OrderState resolved_state,
    std::int64_t order_ticket,
    std::int64_t position_id,
    double volume_filled,
    double price_fill,
    const std::string& detail) {
    ManagedOrder snapshot;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        auto it = orders_.find(coid);
        if (it == orders_.end()) {
            return;
        }
        auto& mo = it->second;
        if (order_ticket > 0) {
            mo.order_ticket = order_ticket;
            ticket_to_coid_[order_ticket] = coid;
        }
        if (position_id > 0) {
            mo.position_id = position_id;
            pos_to_coid_[position_id] = coid;
        }
        if (volume_filled > 0.0) {
            mo.volume_filled = volume_filled;
        }
        if (price_fill > 0.0) {
            mo.price_fill = price_fill;
        }
        persist_transition_locked(mo, resolved_state, detail);
        snapshot = mo;
    }
    emit_execution_jsonl(snapshot, "RECONCILE_ORDER", detail);
}

void OrderManager::trigger_kill_switch_hard(const std::string& reason) {
    risk_.set_kill_switch_latched(true);
    if (journal_.is_open()) {
        journal_.set_kill_switch_latched(true);
    }

    spdlog::critical("KILL SWITCH HARD LATCHED: {}", reason);
    core::log_execution_jsonl(nlohmann::json{
        {"event", "KILL_SWITCH_HARD"},
        {"reason", reason},
        {"epoch", server_.epoch()}}.dump());
    persistence_.enqueue_alert_outbox(storage::AlertOutboxRecord{
        clock_.wall_ms(),
        "KILL_SWITCH_HARD",
        "CRITICAL",
        nlohmann::json{{"reason", reason}}.dump(),
        "PENDING",
        0,
        ""});

    if (!server_.is_running()) {
        return;
    }

    const auto accounts = server_.registry()->snapshot_accounts();
    for (const auto& acc : accounts) {
        if (!acc.data_connected && !acc.exec_connected) {
            continue;
        }
        const core::AccountKey key = acc.key;
        const auto coid_ref = journal_.is_open() ? journal_.allocate_coid() : 0u;

        // 1. Chiude solo posizioni gestite da CPP-TERMINAL (bit 0x40000000)
        server_.send_command(
            key,
            protocol::Channel::Exec,
            protocol::MsgType::GetOpenPositions,
            nlohmann::json::object(),
            [this, key, coid_ref](const protocol::CmdReplyMsg& rep) {
                if (!rep.ok) {
                    return;
                }
                const auto positions = protocol::decode_open_positions_reply(rep);
                for (const auto& pos : positions) {
                    if (!core::is_managed_magic(pos.magic)) {
                        continue;  // Isolamento assoluto: non tocca mai EA esterni
                    }
                    protocol::ClosePositionMsg close_msg;
                    close_msg.client_order_id = coid_ref;
                    close_msg.position_id = (pos.position_id > 0) ? pos.position_id : pos.ticket;
                    close_msg.symbol = pos.symbol;
                    close_msg.magic = pos.magic;
                    close_msg.volume = pos.volume;
                    close_msg.deviation_pts = 30;
                    close_msg.comment = "CT_KILL";
                    server_.send_command(
                        key,
                        protocol::Channel::Exec,
                        protocol::MsgType::ClosePosition,
                        protocol::to_json(close_msg),
                        nullptr,
                        4000);
                }
            },
            3000);

        // 2. Cancella solo ordini pendenti gestiti da CPP-TERMINAL (bit 0x40000000)
        server_.send_command(
            key,
            protocol::Channel::Exec,
            protocol::MsgType::GetPendingOrders,
            nlohmann::json::object(),
            [this, key, coid_ref](const protocol::CmdReplyMsg& rep) {
                if (!rep.ok) {
                    return;
                }
                const auto pendings = protocol::decode_pending_orders_reply(rep);
                for (const auto& ord : pendings) {
                    if (!core::is_managed_magic(ord.magic)) {
                        continue;
                    }
                    protocol::CancelOrderMsg cancel_msg;
                    cancel_msg.client_order_id = coid_ref;
                    cancel_msg.order_ticket = ord.ticket;
                    cancel_msg.magic = ord.magic;
                    server_.send_command(
                        key,
                        protocol::Channel::Exec,
                        protocol::MsgType::CancelOrder,
                        protocol::to_json(cancel_msg),
                        nullptr,
                        4000);
                }
            },
            3000);
    }
}

void OrderManager::reset_kill_switch() {
    risk_.set_kill_switch_latched(false);
    if (journal_.is_open()) {
        journal_.set_kill_switch_latched(false);
    }
    spdlog::warn("KILL SWITCH sbloccato manualmente dall'utente");
    core::log_execution_jsonl(nlohmann::json{
        {"event", "KILL_SWITCH_RESET"},
        {"epoch", server_.epoch()}}.dump());
}

bool OrderManager::is_kill_switch_latched() const noexcept {
    return risk_.is_kill_switch_latched();
}

void OrderManager::set_global_paused(bool paused) noexcept {
    global_paused_.store(paused, std::memory_order_release);
    spdlog::warn("Stato pausa operativa globale: {}", paused ? "ATTIVA" : "DISATTIVATA");
}

bool OrderManager::is_global_paused() const noexcept {
    return global_paused_.load(std::memory_order_acquire);
}

void OrderManager::set_account_manual_trading(const core::AccountKey& key, bool allowed) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        account_manual_trading_[key] = allowed;
    }
    spdlog::info("Trading manuale account {}:{} -> {}",
                 key.server,
                 key.login,
                 allowed ? "ABILITATO" : "BLOCCATO");
}

bool OrderManager::is_account_manual_trading_allowed(const core::AccountKey& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = account_manual_trading_.find(key);
    return (it != account_manual_trading_.end()) ? it->second : true;
}

std::map<core::AccountKey, bool> OrderManager::account_manual_trading_map() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return account_manual_trading_;
}

bool OrderManager::modify_position(
    const core::AccountKey& key,
    std::int64_t position_id,
    const std::string& symbol,
    std::int64_t magic,
    double new_sl,
    double new_tp,
    std::function<void(const protocol::CmdReplyMsg&)> on_reply) {
    if (!core::is_managed_magic(magic) || position_id <= 0 || new_sl <= 0.0 || is_kill_switch_latched()) {
        spdlog::warn("MODIFY_POSITION rifiutato (isolamento magic={} pos={} sl={} ks={})",
                     magic,
                     position_id,
                     new_sl,
                     is_kill_switch_latched());
        return false;
    }
    if (!server_.is_running()) {
        return false;
    }
    const auto coid_ref = journal_.is_open() ? journal_.allocate_coid() : 0u;
    protocol::ModifyPositionMsg msg;
    msg.client_order_id = coid_ref;
    msg.position_id = position_id;
    msg.symbol = symbol;
    msg.magic = magic;
    msg.sl = new_sl;
    msg.tp = new_tp;

    core::log_execution_jsonl(nlohmann::json{
        {"event", "MODIFY_POSITION"},
        {"account", format_acc(key)},
        {"position_id", position_id},
        {"symbol", symbol},
        {"magic", magic},
        {"sl", new_sl},
        {"tp", new_tp}}.dump());

    const auto req_id = server_.send_command(
        key,
        protocol::Channel::Exec,
        protocol::MsgType::ModifyPosition,
        protocol::to_json(msg),
        std::move(on_reply),
        3000);
    return req_id > 0u;
}

bool OrderManager::close_position(
    const core::AccountKey& key,
    std::int64_t position_id,
    const std::string& symbol,
    std::int64_t magic,
    double volume,
    std::function<void(const protocol::CmdReplyMsg&)> on_reply) {
    if (!core::is_managed_magic(magic) || position_id <= 0 || volume < 0.0) {
        spdlog::warn("CLOSE_POSITION rifiutato (isolamento magic={} pos={} vol={})",
                     magic,
                     position_id,
                     volume);
        return false;
    }
    if (!server_.is_running()) {
        return false;
    }
    const auto coid_ref = journal_.is_open() ? journal_.allocate_coid() : 0u;
    protocol::ClosePositionMsg msg;
    msg.client_order_id = coid_ref;
    msg.position_id = position_id;
    msg.symbol = symbol;
    msg.magic = magic;
    msg.volume = volume;
    msg.deviation_pts = 30;
    msg.comment = "CT_CLOSE";

    core::log_execution_jsonl(nlohmann::json{
        {"event", "CLOSE_POSITION"},
        {"account", format_acc(key)},
        {"position_id", position_id},
        {"symbol", symbol},
        {"magic", magic},
        {"volume", volume}}.dump());

    const auto req_id = server_.send_command(
        key,
        protocol::Channel::Exec,
        protocol::MsgType::ClosePosition,
        protocol::to_json(msg),
        std::move(on_reply),
        4000);
    return req_id > 0u;
}

bool OrderManager::cancel_order(
    const core::AccountKey& key,
    std::int64_t order_ticket,
    std::int64_t magic,
    std::function<void(const protocol::CmdReplyMsg&)> on_reply) {
    if (!core::is_managed_magic(magic) || order_ticket <= 0) {
        spdlog::warn("CANCEL_ORDER rifiutato (isolamento magic={} ticket={})", magic, order_ticket);
        return false;
    }
    if (!server_.is_running()) {
        return false;
    }
    const auto coid_ref = journal_.is_open() ? journal_.allocate_coid() : 0u;
    protocol::CancelOrderMsg msg;
    msg.client_order_id = coid_ref;
    msg.order_ticket = order_ticket;
    msg.magic = magic;

    core::log_execution_jsonl(nlohmann::json{
        {"event", "CANCEL_ORDER"},
        {"account", format_acc(key)},
        {"order_ticket", order_ticket},
        {"magic", magic}}.dump());

    const auto req_id = server_.send_command(
        key,
        protocol::Channel::Exec,
        protocol::MsgType::CancelOrder,
        protocol::to_json(msg),
        std::move(on_reply),
        4000);
    return req_id > 0u;
}

void OrderManager::request_order_precheck(
    const risk::OrderIntent& intent,
    std::function<void(const risk::BrokerPrecheckData&)> on_done) {
    if (!on_done) {
        return;
    }
    if (!server_.is_running()) {
        risk::BrokerPrecheckData err;
        err.has_order_check = true;
        err.order_check_ok = false;
        err.order_check_err = "Server TCP non attivo";
        on_done(err);
        return;
    }

    const auto snap_opt = server_.registry()->find_account(intent.account);
    const auto spec = spec_cache_ ? spec_cache_->get(intent.account, intent.symbol) : std::nullopt;
    auto latest_tick = market_data_ ? market_data_->latest_tick(intent.account, intent.symbol) : std::nullopt;
    if (!latest_tick.has_value() && snap_opt.has_value()) {
        if (const auto it = snap_opt->latest_ticks.find(intent.symbol); it != snap_opt->latest_ticks.end()) {
            latest_tick = it->second;
        }
    }

    double px = intent.price;
    if (px <= 0.0 && latest_tick.has_value()) {
        px = (intent.side == "BUY") ? latest_tick->ask : latest_tick->bid;
    }

    protocol::PlaceOrderMsg msg;
    msg.client_order_id = 0u;
    msg.epoch = server_.epoch();
    msg.strategy_id = intent.strategy_id;
    msg.symbol = intent.symbol;
    msg.side = intent.side;
    msg.type = intent.type;
    msg.filling = resolve_filling_str(spec);
    msg.deviation_pts = intent.deviation_pts;
    msg.volume = spec.has_value() ? spec->normalize_volume(intent.volume) : intent.volume;
    msg.price = px;
    msg.sl = intent.sl;
    msg.tp = intent.tp;
    msg.magic = static_cast<std::int64_t>(core::make_magic32(intent.strategy_id, 1u));
    msg.comment = "CT_CHK";
    msg.ttl_ms = intent.ttl_ms;

    server_.send_command(
        intent.account,
        protocol::Channel::Exec,
        protocol::MsgType::CheckOrder,
        protocol::to_json(msg),
        [cb = std::move(on_done)](const protocol::CmdReplyMsg& reply) {
            risk::BrokerPrecheckData data;
            data.has_order_check = true;
            if (!reply.ok && (reply.data_json.empty() || reply.data_json == "{}")) {
                data.order_check_ok = false;
                data.order_check_retcode = reply.retcode;
                data.order_check_err = reply.err_msg.empty() ? "Timeout OrderCheck MT5" : reply.err_msg;
            } else {
                const auto chk = protocol::decode_order_check_reply(reply);
                data.order_check_ok = chk.ok;
                data.order_check_retcode = chk.retcode;
                data.order_check_err = chk.err_msg.empty() ? reply.err_msg : chk.err_msg;
                if (chk.margin > 0.0) {
                    data.exact_margin_req = chk.margin;
                }
            }
            cb(data);
        },
        3000);
}

std::optional<ManagedOrder> OrderManager::get_order(core::ClientOrderId coid) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = orders_.find(coid);
    if (it == orders_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::vector<ManagedOrder> OrderManager::all_orders() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ManagedOrder> out;
    out.reserve(orders_.size());
    for (const auto& [id, ord] : orders_) {
        (void)id;
        out.push_back(ord);
    }
    return out;
}

std::vector<ManagedOrder> OrderManager::unknown_orders_for(const core::AccountKey& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ManagedOrder> out;
    for (const auto& [id, ord] : orders_) {
        (void)id;
        if (ord.account_key == key && ord.state == OrderState::Unknown) {
            out.push_back(ord);
        }
    }
    return out;
}

std::int32_t OrderManager::inflight_count(const core::AccountKey& key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::int32_t cnt = 0;
    for (const auto& [id, ord] : orders_) {
        (void)id;
        if (ord.account_key == key && is_inflight_state(ord.state)) {
            ++cnt;
        }
    }
    return cnt;
}

void OrderManager::persist_transition_locked(
    ManagedOrder& order,
    OrderState new_state,
    const std::string& detail) {
    order.state = new_state;
    if (journal_.is_open()) {
        try {
            journal_.update_order_state(
                order.client_order_id,
                std::string(order_state_to_string(new_state)),
                order.retcode,
                order.order_ticket,
                order.position_id,
                order.volume_filled,
                order.price_fill,
                clock_.monotonic_us(),
                order.ts_srv_msc,
                detail);
        } catch (const std::exception& ex) {
            spdlog::warn("Persistenza ordine COID={} su journal.db fallita: {}",
                         order.client_order_id,
                         ex.what());
        }
    }
}

void OrderManager::emit_execution_jsonl(
    const ManagedOrder& order,
    const char* event_name,
    const std::string& detail) const {
    core::log_execution_jsonl(nlohmann::json{
        {"event", event_name},
        {"coid", order.client_order_id},
        {"account", format_acc(order.account_key)},
        {"strategy_id", order.strategy_id},
        {"magic", order.magic},
        {"symbol", order.symbol},
        {"side", order.side},
        {"state", order_state_to_string(order.state)},
        {"retcode", order.retcode},
        {"order_ticket", order.order_ticket},
        {"position_id", order.position_id},
        {"volume_req", order.volume_req},
        {"volume_filled", order.volume_filled},
        {"detail", detail}}.dump());
}

}  // namespace cpp_terminal::execution
