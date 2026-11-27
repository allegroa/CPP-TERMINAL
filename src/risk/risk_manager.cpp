#include "risk/risk_manager.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

namespace cpp_terminal::risk {

namespace {

int parse_hhmm_minutes(const std::string& hhmm) noexcept {
    const auto colon = hhmm.find(':');
    if (colon == std::string::npos || colon == 0u || colon + 1u >= hhmm.size()) {
        return -1;
    }
    const auto parse_part = [&](std::size_t begin, std::size_t end) noexcept -> int {
        if (end <= begin || (end - begin) > 2u) {
            return -1;
        }
        int val = 0;
        for (std::size_t i = begin; i < end; ++i) {
            const unsigned char ch = static_cast<unsigned char>(hhmm[i]);
            if (ch < '0' || ch > '9') {
                return -1;
            }
            val = val * 10 + static_cast<int>(ch - '0');
        }
        return val;
    };
    const int h = parse_part(0u, colon);
    const int m = parse_part(colon + 1u, hhmm.size());
    if (h < 0 || h > 23 || m < 0 || m > 59) {
        return -1;
    }
    return h * 60 + m;
}

std::string resolve_base_ccy(const market::SymbolSpec& spec, const std::string& sym) {
    if (!spec.currency_base.empty()) {
        return spec.currency_base;
    }
    if (sym.size() >= 6u) {
        return sym.substr(0u, 3u);
    }
    return sym;
}

std::string resolve_quote_ccy(const market::SymbolSpec& spec, const std::string& sym) {
    if (!spec.currency_profit.empty()) {
        return spec.currency_profit;
    }
    if (sym.size() == 6u) {
        return sym.substr(3u, 3u);
    }
    return {};
}

RiskDecision reject(const char* rule_id, std::string reason) {
    RiskDecision d;
    d.allowed = false;
    d.rule_id = rule_id;
    d.reason = std::move(reason);
    return d;
}

}  // namespace

RiskManager::RiskManager(core::AppConfig config)
    : config_(std::move(config)) {}

void RiskManager::update_config(core::AppConfig config) {
    std::lock_guard<std::mutex> lock(mutex_);
    config_ = std::move(config);
}

void RiskManager::set_news_calendar(
    std::shared_ptr<const NewsCalendar> calendar,
    std::int32_t pre_minutes,
    std::int32_t post_minutes) {
    std::lock_guard<std::mutex> lock(mutex_);
    news_calendar_ = std::move(calendar);
    news_pre_minutes_ = pre_minutes;
    news_post_minutes_ = post_minutes;
}

void RiskManager::set_kill_switch_latched(bool latched) noexcept {
    kill_switch_latched_.store(latched, std::memory_order_release);
}

bool RiskManager::is_kill_switch_latched() const noexcept {
    return kill_switch_latched_.load(std::memory_order_acquire);
}

bool RiskManager::is_in_rollover_blackout(
    core::TimestampMs server_time_msc,
    const core::RolloverBlackoutConfig& blackout) noexcept {
    if (server_time_msc <= 0) {
        return false;
    }
    const int start_min = parse_hhmm_minutes(blackout.start);
    const int end_min = parse_hhmm_minutes(blackout.end);
    if (start_min < 0 || end_min < 0 || start_min == end_min) {
        return false;
    }
    const std::int64_t total_minutes = (server_time_msc / 60000LL) % 1440LL;
    const int cur_min = static_cast<int>(total_minutes >= 0 ? total_minutes : (total_minutes + 1440LL));

    if (start_min < end_min) {
        return cur_min >= start_min && cur_min <= end_min;
    }
    // Finestra a cavallo di mezzanotte (es. 23:55 -> 00:10)
    return cur_min >= start_min || cur_min <= end_min;
}

const core::AccountConfig* RiskManager::find_account_config_locked(const core::AccountKey& key) const {
    for (const auto& acc : config_.accounts) {
        const bool srv_ok = (acc.server == key.server);
        const bool login_ok = (acc.login == key.login || acc.login == 0);
        if (srv_ok && login_ok) {
            return &acc;
        }
    }
    return nullptr;
}

RiskDecision RiskManager::evaluate(
    const OrderIntent& intent,
    const PreTradeContext& ctx) {
    // R00: Kill Switch latched blocca ogni nuovo ingresso
    if (kill_switch_latched_.load(std::memory_order_acquire)) {
        return reject("R00_KILL_SWITCH", "Kill Switch latched attivo");
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const core::AccountConfig* acc_cfg = find_account_config_locked(intent.account);

    // R01: Sessione MT5 READY, terminale connesso, tutti i flag trade_allowed e account abilitato
    if (ctx.session.health != bridge::SessionHealth::Ready ||
        !ctx.session.data_connected ||
        !ctx.session.exec_connected ||
        !ctx.session.terminal_connected ||
        !ctx.session.trade_allowed_flags.all_allowed() ||
        !ctx.session.trading_allowed ||
        !ctx.manual_trading_allowed) {
        return reject("R01_SESSION_READY", "Sessione MT5 non pronta o AutoTrading/account disabilitati");
    }
    if (acc_cfg != nullptr) {
        if (!acc_cfg->enabled || !acc_cfg->trading_enabled) {
            return reject("R01_SESSION_READY", "Account disabilitato o trading_enabled=false");
        }
        if (!acc_cfg->managed_strategy_ids.empty() &&
            std::find(acc_cfg->managed_strategy_ids.begin(),
                      acc_cfg->managed_strategy_ids.end(),
                      intent.strategy_id) == acc_cfg->managed_strategy_ids.end()) {
            return reject("R01_SESSION_READY", "strategy_id non autorizzato su questo account");
        }
    }

    // R02: Default Live in sola lettura se allow_live_trading=false
    if (ctx.session.trade_mode == core::TradeMode::Live && !config_.security.allow_live_trading) {
        return reject("R02_LIVE_LOCK", "Trading LIVE bloccato (allow_live_trading=false)");
    }

    // R03: Simbolo autorizzato in symbol_whitelist
    if (acc_cfg != nullptr && !acc_cfg->symbol_whitelist.empty()) {
        const auto& wl = acc_cfg->symbol_whitelist;
        if (std::find(wl.begin(), wl.end(), intent.symbol) == wl.end()) {
            return reject("R03_SYMBOL_WHITELIST", "Simbolo '" + intent.symbol + "' non in whitelist");
        }
    }

    if (!ctx.spec.has_value()) {
        return reject("R15_SYMBOL_TRADABLE", "Specifiche simbolo assenti in SymbolSpecCache");
    }
    const auto& spec = *ctx.spec;

    // R15: Simbolo tradabile (disabled=0, longonly=1, shortonly=2, closeonly=3, full=4) e mercato aperto
    if (!ctx.market_open || spec.trade_mode == 0 || spec.trade_mode == 3) {
        return reject("R15_SYMBOL_TRADABLE", "Mercato chiuso o simbolo non tradabile");
    }
    if (spec.trade_mode == 1 && intent.side != "BUY") {
        return reject("R15_SYMBOL_TRADABLE", "Simbolo in modalita' LONG_ONLY");
    }
    if (spec.trade_mode == 2 && intent.side != "SELL") {
        return reject("R15_SYMBOL_TRADABLE", "Simbolo in modalita' SHORT_ONLY");
    }

    // R14: Feed tick valido e non stantio (tick_age_ms)
    if (!ctx.latest_tick.has_value() || ctx.latest_tick->bid <= 0.0 || ctx.latest_tick->ask < ctx.latest_tick->bid) {
        return reject("R14_TICK_AGE", "Quotazione tick assente o invalida");
    }
    if (ctx.server_time_msc > 0 && ctx.latest_tick->time_msc > 0) {
        const auto tick_age_ms = std::max<core::TimestampMs>(0, ctx.server_time_msc - ctx.latest_tick->time_msc);
        if (tick_age_ms > config_.risk.max_tick_age_ms) {
            return reject("R14_TICK_AGE", "Feed tick stantio oltre max_tick_age_ms");
        }
    }

    // R04: Spread <= max_spread_pts
    const double spread_pts = spec.spread_points(ctx.latest_tick->bid, ctx.latest_tick->ask);
    if (spread_pts > ctx.max_spread_pts) {
        return reject("R04_MAX_SPREAD", "Spread superiore alla soglia max_spread_pts");
    }

    // R13: Stop Loss broker-side OBBLIGATORIO
    if (!std::isfinite(intent.sl) || intent.sl <= 0.0) {
        return reject("R13_MANDATORY_SL", "SL obbligatorio mancante o non valido");
    }

    // R05: Direzione SL/TP, SYMBOL_TRADE_STOPS_LEVEL e FREEZE_LEVEL
    const double market_entry = (intent.side == "BUY") ? ctx.latest_tick->ask : ctx.latest_tick->bid;
    const double entry_px = (intent.price > 0.0) ? intent.price : market_entry;
    if (intent.side == "BUY") {
        if (intent.sl >= entry_px || (intent.tp > 0.0 && intent.tp <= entry_px)) {
            return reject("R05_STOPS_FREEZE_LEVEL", "Livelli SL/TP incoerenti per BUY");
        }
    } else {
        if (intent.sl <= entry_px || (intent.tp > 0.0 && intent.tp >= entry_px)) {
            return reject("R05_STOPS_FREEZE_LEVEL", "Livelli SL/TP incoerenti per SELL");
        }
    }
    const double min_stop_dist = static_cast<double>(std::max(0, spec.stops_level)) * spec.point - 1e-12;
    if (min_stop_dist > 0.0) {
        if (std::abs(entry_px - intent.sl) < min_stop_dist ||
            (intent.tp > 0.0 && std::abs(intent.tp - entry_px) < min_stop_dist)) {
            return reject("R05_STOPS_FREEZE_LEVEL", "Distanza SL/TP inferiore a STOPS_LEVEL broker");
        }
    }
    if (intent.type != "MARKET" && spec.freeze_level > 0) {
        const double freeze_dist = static_cast<double>(spec.freeze_level) * spec.point - 1e-12;
        if (std::abs(market_entry - entry_px) < freeze_dist) {
            return reject("R05_STOPS_FREEZE_LEVEL", "Prezzo pendente dentro FREEZE_LEVEL broker");
        }
    }

    // Normalizzazione volume e verifica limiti
    const double norm_vol = spec.normalize_volume(intent.volume);
    if (norm_vol <= 0.0) {
        return reject("R07_MAX_RISK_PER_TRADE", "Volume normalizzato nullo o invalido");
    }

    const double equity = ctx.session.equity;
    if (!std::isfinite(equity) || equity <= 0.0) {
        return reject("R06_MAX_MARGIN_USAGE", "Equity conto non positiva o non disponibile");
    }

    // R06: Utilizzo margine post-trade <= max_margin_usage_pct
    const double est_margin = ctx.broker_check.exact_margin_req.has_value()
                                  ? std::max(0.0, *ctx.broker_check.exact_margin_req)
                                  : ((norm_vol * std::max(1.0, spec.contract_size) * entry_px) /
                                     static_cast<double>(std::max<std::int32_t>(1, ctx.session.leverage)));
    const double post_margin = std::max(0.0, ctx.session.margin) + est_margin;
    const double post_margin_usage_pct = (post_margin / equity) * 100.0;
    if (post_margin_usage_pct > config_.risk.max_margin_usage_pct) {
        return reject("R06_MAX_MARGIN_USAGE", "Utilizzo margine post-trade oltre max_margin_usage_pct");
    }

    // R11: Margin level corrente e post-trade >= min_margin_level_pct
    if (ctx.session.margin > 0.0 && ctx.session.margin_level < config_.risk.min_margin_level_pct) {
        return reject("R11_MIN_MARGIN_LEVEL", "Margin level attuale sotto min_margin_level_pct");
    }
    if (post_margin > 0.0 && ((equity / post_margin) * 100.0) < config_.risk.min_margin_level_pct) {
        return reject("R11_MIN_MARGIN_LEVEL", "Margin level post-trade sotto min_margin_level_pct");
    }

    // R07: Rischio monetario al SL <= max_risk_per_trade_pct
    const double sl_loss_ccy = ctx.broker_check.exact_sl_loss_ccy.has_value()
                                   ? std::abs(*ctx.broker_check.exact_sl_loss_ccy)
                                   : ((std::abs(entry_px - intent.sl) / std::max(1e-12, spec.tick_size)) *
                                      std::max(1e-9, spec.tick_value) * norm_vol);
    const double est_risk_pct = (sl_loss_ccy / equity) * 100.0;
    if (est_risk_pct > config_.risk.max_risk_per_trade_pct) {
        return reject("R07_MAX_RISK_PER_TRADE", "Rischio monetario SL superiore a max_risk_per_trade_pct");
    }

    // R08: Drawdown giornaliero su equity ancorato all'orario server
    if (ctx.server_time_msc > 0) {
        const std::int64_t srv_day = ctx.server_time_msc / 86400000LL;
        auto& anchor = daily_anchors_[intent.account];
        const double ref_eq = std::max(ctx.session.balance, equity);
        if (anchor.server_day != srv_day) {
            anchor.server_day = srv_day;
            anchor.equity_high_water = ref_eq;
        } else {
            anchor.equity_high_water = std::max(anchor.equity_high_water, ref_eq);
        }
        if (anchor.equity_high_water > 0.0 && equity < anchor.equity_high_water) {
            const double daily_dd_pct = ((anchor.equity_high_water - equity) / anchor.equity_high_water) * 100.0;
            if (daily_dd_pct >= config_.risk.max_daily_dd_pct) {
                return reject("R08_DAILY_DD", "Drawdown giornaliero su equity oltre max_daily_dd_pct");
            }
        }
    }

    // R09: Circuit breaker SL consecutivi per (account, strategy)
    const StrategyKey skey{intent.account, intent.strategy_id};
    if (const auto sit = consecutive_sl_.find(skey);
        sit != consecutive_sl_.end() && sit->second >= config_.risk.max_consecutive_sl) {
        return reject("R09_CONSECUTIVE_SL", "Circuit breaker attivo per SL consecutivi");
    }

    // R10: Rate-limiter ordini/minuto per (account, strategy)
    if (auto rit = recent_orders_.find(skey); rit != recent_orders_.end()) {
        auto& q = rit->second;
        while (!q.empty() && (ctx.now_mono_us - q.front()) > 60000000LL) {
            q.pop_front();
        }
        if (static_cast<std::int32_t>(q.size()) >= config_.risk.max_orders_per_minute) {
            return reject("R10_RATE_LIMIT", "Superato limite ordini al minuto");
        }
    }

    // R12: Esito OrderCheck broker-side
    if (ctx.require_broker_order_check && !ctx.broker_check.has_order_check) {
        return reject("R12_BROKER_ORDER_CHECK", "Pre-check OrderCheck obbligatorio mancante");
    }
    if (ctx.broker_check.has_order_check && !ctx.broker_check.order_check_ok) {
        return reject("R12_BROKER_ORDER_CHECK",
                      "OrderCheck broker rifiutato (" + ctx.broker_check.order_check_err + ")");
    }

    // R16: Esposizione massima per valuta / asset
    const std::string target_base = resolve_base_ccy(spec, intent.symbol);
    const std::string target_quote = resolve_quote_ccy(spec, intent.symbol);
    double exposed_lots = norm_vol;
    for (const auto& pos : ctx.open_positions) {
        const bool same_sym = (pos.symbol == intent.symbol);
        const bool match_base = !target_base.empty() && pos.symbol.find(target_base) != std::string::npos;
        const bool match_quote = !target_quote.empty() && pos.symbol.find(target_quote) != std::string::npos;
        if (same_sym || match_base || match_quote) {
            exposed_lots += std::max(0.0, pos.volume);
        }
    }
    if (exposed_lots > config_.risk.max_ccy_exposure_lots + 1e-9) {
        return reject("R16_CCY_EXPOSURE", "Esposizione cumulativa in lotti oltre max_ccy_exposure_lots");
    }

    // R17: Rollover blackout (orario server), epoch valido e inflight massimo per account
    if (is_in_rollover_blackout(ctx.server_time_msc, config_.risk.rollover_blackout_server)) {
        return reject("R17_BLACKOUT_EPOCH_INFLIGHT", "Finestra blackout rollover server attiva");
    }
    if (ctx.current_epoch == 0u) {
        return reject("R17_BLACKOUT_EPOCH_INFLIGHT", "Epoch engine non valido");
    }
    if (ctx.inflight_orders >= config_.risk.max_inflight_per_account) {
        return reject("R17_BLACKOUT_EPOCH_INFLIGHT", "Raggiunto max_inflight_per_account");
    }

    // R19: Blackout calendario economico news locale (se configurato)
    if (news_calendar_ && ctx.server_time_msc > 0) {
        if (const auto ev = news_calendar_->is_blackout(
                ctx.server_time_msc,
                target_base,
                target_quote,
                news_pre_minutes_,
                news_post_minutes_);
            ev.has_value()) {
            return reject("R19_NEWS_BLACKOUT", "Blackout calendario news attivo: " + ev->title);
        }
    }

    // R18: Policy Netting — una sola strategy_id attiva per simbolo su conti NETTING/EXCHANGE
    if (ctx.session.margin_mode != core::MarginMode::Hedging) {
        for (const auto& pos : ctx.open_positions) {
            if (pos.symbol == intent.symbol && core::is_managed_magic(pos.magic)) {
                const core::StrategyId owner_sid = core::extract_strategy_id(pos.magic);
                if (owner_sid != 0u && owner_sid != intent.strategy_id) {
                    return reject("R18_NETTING_STRATEGY_CONFLICT",
                                  "Conto NETTING: simbolo gia' gestito da altra strategy_id");
                }
            }
        }
    }

    RiskDecision ok;
    ok.allowed = true;
    ok.rule_id = "OK";
    ok.normalized_volume = norm_vol;
    ok.estimated_risk_pct = est_risk_pct;
    ok.estimated_margin_usage_pct = post_margin_usage_pct;
    ok.spread_pts = spread_pts;
    return ok;
}

void RiskManager::record_order_dispatched(
    const core::AccountKey& account,
    core::StrategyId strategy_id,
    core::TimestampUs now_mono_us) {
    std::lock_guard<std::mutex> lock(mutex_);
    auto& q = recent_orders_[StrategyKey{account, strategy_id}];
    q.push_back(now_mono_us);
    while (!q.empty() && (now_mono_us - q.front()) > 60000000LL) {
        q.pop_front();
    }
}

void RiskManager::record_trade_closed_pnl(
    const core::AccountKey& account,
    core::StrategyId strategy_id,
    double net_pnl) {
    std::lock_guard<std::mutex> lock(mutex_);
    const StrategyKey skey{account, strategy_id};
    if (net_pnl < 0.0) {
        ++consecutive_sl_[skey];
    } else if (net_pnl > 0.0) {
        consecutive_sl_[skey] = 0;
    }
}

std::int32_t RiskManager::consecutive_losses(
    const core::AccountKey& account,
    core::StrategyId strategy_id) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = consecutive_sl_.find(StrategyKey{account, strategy_id});
    return (it != consecutive_sl_.end()) ? it->second : 0;
}

}  // namespace cpp_terminal::risk
