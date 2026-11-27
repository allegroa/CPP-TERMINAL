#include "bridge/runtime_m2_wiring.hpp"

#include "core/logger.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"
#include "strategy/strategy_host.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <map>
#include <utility>

namespace cpp_terminal::bridge {

namespace {

std::string format_account_key(const core::AccountKey& key) {
    return key.server + ":" + std::to_string(key.login);
}

struct BackfillTask {
    std::string symbol;
    market::Timeframe tf = market::Timeframe::M1;
    int bar_count = 250;
};

// Stato asincrono per scaricare in sequenza (1 alla volta) lo storico senza saturare il canale DATA
struct SequentialBackfillJob : std::enable_shared_from_this<SequentialBackfillJob> {
    Mt5TcpServer* server = nullptr;
    std::shared_ptr<market::MarketDataStore> market_data;
    strategy::StrategyHost* strategy_host = nullptr;
    core::AccountKey key;
    std::vector<BackfillTask> tasks;
    std::size_t index = 0u;

    void step() {
        if (server == nullptr || !server->is_running() || index >= tasks.size()) {
            return;
        }
        const BackfillTask task = tasks[index++];
        auto self = shared_from_this();
        request_history_bars_async(
            *server,
            market_data,
            key,
            task.symbol,
            task.tf,
            task.bar_count,
            [self]() { self->step(); },
            strategy_host);
    }
};

}  // namespace

std::vector<std::string> resolve_account_symbols(
    const core::AppConfig& config,
    const core::AccountKey& key) {
    for (const auto& acc : config.accounts) {
        const bool server_match = (acc.server == key.server);
        const bool login_match = (acc.login == key.login || acc.login == 0);
        if (server_match && login_match && !acc.symbol_whitelist.empty()) {
            return acc.symbol_whitelist;
        }
    }
    // Default: 20 coppie FX-G8 (ARC-02 / UniverseSelector)
    return {
        "EURUSD", "GBPUSD", "USDJPY", "USDCHF", "AUDUSD",
        "NZDUSD", "USDCAD", "EURGBP", "EURJPY", "EURCHF",
        "EURAUD", "EURNZD", "EURCAD", "GBPJPY", "GBPCHF",
        "GBPAUD", "GBPCAD", "AUDJPY", "AUDCAD", "NZDJPY"
    };
}

void request_history_bars_async(
    Mt5TcpServer& server,
    const std::shared_ptr<market::MarketDataStore>& market_data,
    const core::AccountKey& key,
    const std::string& symbol,
    market::Timeframe tf,
    int count,
    std::function<void()> on_done,
    strategy::StrategyHost* strategy_host) {
    if (symbol.empty() || !server.is_running()) {
        if (on_done) {
            on_done();
        }
        return;
    }

    if (market_data) {
        market_data->ensure_timeframe(key, symbol, tf);
        market_data->begin_backfill(key, symbol, tf);
    }

    const std::string tf_str(market::timeframe_to_string(tf));
    server.send_command(
        key,
        protocol::Channel::Data,
        protocol::MsgType::GetHistoryBars,
        nlohmann::json{{"symbol", symbol}, {"timeframe", tf_str}, {"count", count}},
        [key, symbol, tf, tf_str, market_data, strategy_host, done = std::move(on_done)](
            const protocol::CmdReplyMsg& reply) {
            std::vector<market::Bar> hist;
            if (reply.ok) {
                hist = protocol::decode_history_bars_reply(reply);
            } else {
                spdlog::warn("GET_HISTORY_BARS {} fallito per {} {}: {}",
                             tf_str,
                             format_account_key(key),
                             symbol,
                             reply.err_msg);
            }
            if (market_data) {
                const auto stitched = market_data->complete_backfill(
                    key,
                    symbol,
                    tf,
                    std::move(hist));
                const auto closed_series = market_data->bars(key, symbol, tf, false);
                spdlog::info("Backfill/Stitch {} [{} {}]: serie={} barre, chiuse_live={}",
                             format_account_key(key),
                             symbol,
                             tf_str,
                             market_data->bars(key, symbol, tf, true).size(),
                             stitched.size());
                if (strategy_host != nullptr && !closed_series.empty()) {
                    strategy_host->on_backfill_completed(key, symbol, tf, closed_series);
                }
            }
            if (done) {
                done();
            }
        },
        15000);
}

void ensure_and_backfill_strategy_stream(
    Mt5TcpServer* server,
    const std::shared_ptr<market::MarketDataStore>& market_data,
    strategy::StrategyHost* strategy_host,
    const core::AccountKey& slot_account,
    const std::string& symbol,
    market::Timeframe tf,
    int count) {
    if (symbol.empty() || !market_data) {
        return;
    }

    std::vector<core::AccountKey> targets;
    if (!slot_account.server.empty() && slot_account.login != 0) {
        targets.push_back(slot_account);
    } else if (server != nullptr && server->registry()) {
        for (const auto& acc : server->registry()->snapshot_accounts()) {
            const bool srv_ok = slot_account.server.empty() || (slot_account.server == acc.key.server);
            const bool login_ok = (slot_account.login == 0) || (slot_account.login == acc.key.login);
            if (srv_ok && login_ok) {
                targets.push_back(acc.key);
            }
        }
    }

    for (const auto& target_acc : targets) {
        market_data->ensure_timeframe(target_acc, symbol, tf);
        const auto existing_closed = market_data->bars(target_acc, symbol, tf, false);
        if (existing_closed.size() >= static_cast<std::size_t>(std::max(1, count))) {
            if (strategy_host != nullptr) {
                strategy_host->on_backfill_completed(target_acc, symbol, tf, existing_closed);
            }
            continue;
        }
        if (server != nullptr && server->is_running()) {
            const auto snap = server->registry()->find_account(target_acc);
            if (snap.has_value() && snap->data_connected) {
                request_history_bars_async(
                    *server,
                    market_data,
                    target_acc,
                    symbol,
                    tf,
                    count,
                    nullptr,
                    strategy_host);
            }
        }
    }
}

void install_m2_runtime_hooks(const RuntimeM2Context& ctx) {
    ServerEventHooks hooks;

    hooks.on_authenticated = [srv = &ctx.server,
                              jnl = &ctx.journal,
                              pers = &ctx.persistence,
                              specs = ctx.spec_cache,
                              mds = ctx.market_data,
                              rec = ctx.reconciler,
                              sh = ctx.strategy_host](const std::shared_ptr<Mt5Session>& session) {
        if (!session) {
            return;
        }
        const auto& key = session->account_key();
        const auto& hello = session->hello_info();

        try {
            (void)jnl->upsert_account(key, hello.currency, hello.trade_mode, hello.margin_mode);
        } catch (const std::exception& ex) {
            spdlog::warn("Upsert account su journal.db fallito per {}: {}",
                         format_account_key(key),
                         ex.what());
        }

        if (session->channel() == protocol::Channel::Exec) {
            if (rec != nullptr) {
                rec->reconcile_account(key);
            }
            return;
        }

        if (session->channel() != protocol::Channel::Data) {
            return;
        }

        const auto live_cfg = srv->config_snapshot();
        const auto symbols = resolve_account_symbols(live_cfg, key);
        if (symbols.empty()) {
            return;
        }

        // Costruisce lista deduplicata di backfill: M1 (250) su whitelist + stream richiesti dai bot (300)
        std::map<std::pair<std::string, market::Timeframe>, int> task_map;
        std::vector<BackfillTask> tasks;
        for (const auto& sym : symbols) {
            task_map[{sym, market::Timeframe::M1}] = 250;
            tasks.push_back(BackfillTask{sym, market::Timeframe::M1, 250});
        }
        if (sh != nullptr) {
            for (const auto& [sym, tf] : sh->list_required_streams(key)) {
                auto it = task_map.find({sym, tf});
                if (it != task_map.end()) {
                    it->second = std::max(it->second, 300);
                    for (auto& t : tasks) {
                        if (t.symbol == sym && t.tf == tf) {
                            t.bar_count = it->second;
                            break;
                        }
                    }
                } else {
                    task_map[{sym, tf}] = 300;
                    tasks.push_back(BackfillTask{sym, tf, 300});
                }
            }
        }

        std::vector<std::string> spec_symbols = symbols;
        for (const auto& t : tasks) {
            if (std::find(spec_symbols.begin(), spec_symbols.end(), t.symbol) == spec_symbols.end()) {
                spec_symbols.push_back(t.symbol);
            }
        }

        // 1. Richiedi prima le specifiche contrattuali, poi avvia backfill sequenziale multi-TF
        srv->send_command(
            key,
            protocol::Channel::Data,
            protocol::MsgType::GetSymbolSpecs,
            nlohmann::json{{"symbols", spec_symbols}},
            [srv, key, tasks = std::move(tasks), specs, mds, pers, sh](const protocol::CmdReplyMsg& reply) {
                if (reply.ok) {
                    const auto decoded = protocol::decode_symbol_specs_reply(reply);
                    if (specs) {
                        specs->upsert_batch(key, decoded);
                    }
                    const std::string acc_str = format_account_key(key);
                    for (const auto& sp : decoded) {
                        if (mds && sp.point > 0.0) {
                            mds->set_symbol_point(key, sp.symbol, sp.point);
                        }
                        pers->enqueue_symbol_spec(storage::SymbolSpecRecord{acc_str, sp});
                    }
                    spdlog::info("Specs caricate M2 su {}: {} simboli", acc_str, decoded.size());
                } else {
                    spdlog::warn("GET_SYMBOL_SPECS fallito su {}: {}",
                                 format_account_key(key),
                                 reply.err_msg);
                }

                auto job = std::make_shared<SequentialBackfillJob>();
                job->server = srv;
                job->market_data = mds;
                job->strategy_host = sh;
                job->key = key;
                job->tasks = tasks;
                job->step();
            },
            10000);
    };

    hooks.on_tick = [mds = ctx.market_data, sh = ctx.strategy_host](
                        const core::AccountKey& key,
                        const protocol::TickMsg& tick) {
        std::vector<std::pair<market::Timeframe, market::Bar>> closed_bars;
        if (mds) {
            closed_bars = mds->on_tick(key, tick);
        }
        if (sh != nullptr) {
            sh->on_tick(key, tick);
            for (const auto& [tf, bar] : closed_bars) {
                sh->on_bar_closed(key, tick.symbol, tf, bar);
            }
        }
    };

    hooks.on_ping_pong = [srv = &ctx.server, pers = &ctx.persistence](
                             const core::AccountKey& key,
                             const protocol::PingPongMsg& msg,
                             core::TimestampUs now_us) {
        const auto snap_opt = srv->registry()->find_account(key);
        const std::string acc_str = format_account_key(key);

        storage::ClockSyncRecord csr;
        csr.ts_mono_us = now_us;
        csr.account_key = acc_str;
        csr.ping_last_us = msg.ping_last_us;
        csr.terminal_connected = msg.terminal_connected;
        if (snap_opt.has_value()) {
            csr.rtt_p50_us = snap_opt->rtt_p50_us;
            csr.rtt_p99_us = snap_opt->rtt_p99_us;
            csr.offset_ms = snap_opt->clock_offset_ms;
        }
        pers->enqueue_clock_sync(std::move(csr));

        if (msg.t_pc_send_us > 0 && now_us >= msg.t_pc_send_us && snap_opt.has_value()) {
            storage::LatencyMetricRecord lmr;
            lmr.ts_mono_us = now_us;
            lmr.account_key = acc_str;
            lmr.stage = "BRIDGE_RTT";
            lmr.value_us = now_us - msg.t_pc_send_us;
            lmr.p50_us = snap_opt->rtt_p50_us;
            lmr.p99_us = snap_opt->rtt_p99_us;
            pers->enqueue_latency_metric(std::move(lmr));
        }
    };

    hooks.on_account_snapshot = [pers = &ctx.persistence](
                                    const core::AccountKey& key,
                                    const protocol::AccountSnapshotMsg& snap,
                                    core::TimestampUs now_us) {
        storage::PositionSnapshotRecord rec;
        rec.ts_mono_us = now_us;
        rec.account_key = format_account_key(key);
        rec.balance = snap.balance;
        rec.equity = snap.equity;
        rec.margin = snap.margin;
        rec.free_margin = snap.free_margin;
        rec.margin_level = snap.margin_level;
        pers->enqueue_position_snapshot(std::move(rec));
    };

    hooks.on_cmd_ack = [om = ctx.order_manager](
                           const core::AccountKey& key,
                           const protocol::CmdAckMsg& ack) {
        if (om != nullptr) {
            om->on_cmd_ack(key, ack);
        }
    };

    hooks.on_trade_event = [om = ctx.order_manager, sh = ctx.strategy_host](
                               const core::AccountKey& key,
                               const protocol::TradeEventMsg& ev) {
        if (om != nullptr) {
            om->on_trade_event(key, ev);
        }
        if (sh != nullptr && core::is_managed_magic(ev.magic)) {
            strategy::StrategyOrderUpdate upd;
            upd.strategy_id = core::extract_strategy_id(ev.magic);
            upd.symbol = ev.symbol;
            upd.order_ticket = ev.order_ticket;
            upd.position_id = ev.position_id;
            upd.volume_filled = ev.vol;
            upd.price_fill = ev.price;
            upd.detail = ev.event + (ev.deal_entry.empty() ? std::string{} : (":" + ev.deal_entry));

            if (ev.event == "DEAL_ADD") {
                upd.state = execution::OrderState::Filled;
                if (ev.deal_entry == "OUT" || ev.deal_entry == "OUT_BY" || ev.deal_entry == "INOUT") {
                    upd.has_realized_pnl = true;
                    upd.realized_net_pnl = ev.profit + ev.commission + ev.swap + ev.fee;
                }
            } else if (ev.event == "ORDER_ADD" || ev.event == "ORDER_UPDATE") {
                upd.state = execution::OrderState::Open;
            } else if (ev.event == "ORDER_DELETE") {
                upd.state = execution::OrderState::Canceled;
            } else {
                upd.state = execution::OrderState::Unknown;
            }

            if (om != nullptr) {
                for (const auto& mo : om->all_orders()) {
                    if (mo.magic == ev.magic ||
                        (ev.order_ticket > 0 && mo.order_ticket == ev.order_ticket) ||
                        (ev.position_id > 0 && mo.position_id == ev.position_id)) {
                        upd.client_order_id = mo.client_order_id;
                        upd.side = mo.side;
                        break;
                    }
                }
            }
            sh->on_order_update(key, upd);
        }
    };

    ctx.server.set_event_hooks(std::move(hooks));
}

}  // namespace cpp_terminal::bridge
