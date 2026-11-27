#include "strategy/strategy_host.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <exception>
#include <set>
#include <utility>

namespace cpp_terminal::strategy {

StrategyHost::StrategyHost(const core::IClock& clock, bridge::IBrokerAdapter& broker)
    : clock_(clock), broker_(broker) {}

bool StrategyHost::account_matches(
    const core::AccountKey& slot_acc,
    const core::AccountKey& event_acc) noexcept {
    if (!slot_acc.server.empty() && slot_acc.server != event_acc.server) {
        return false;
    }
    return (slot_acc.login == 0 || slot_acc.login == event_acc.login);
}

StrategyContext StrategyHost::make_context(const StrategySlot& slot) const noexcept {
    const core::AccountKey eff_acc =
        (!slot.account.server.empty() || slot.account.login != 0)
            ? slot.account
            : slot.last_active_account.value_or(slot.account);
    return StrategyContext{
        clock_,
        broker_,
        eff_acc,
        slot.impl->strategy_id(),
        slot.symbol,
        slot.timeframe};
}

StrategyInfo StrategyHost::to_info(core::StrategyId id, const StrategySlot& slot) {
    StrategyInfo info;
    info.strategy_id = id;
    info.type_key = slot.impl->type_key();
    info.name = slot.impl->name();
    info.label = slot.label.empty() ? info.name : slot.label;
    info.account = slot.account;
    info.symbol = slot.symbol;
    info.timeframe = slot.timeframe;
    info.enabled = slot.enabled;
    info.warmup_bars_fed = slot.warmup_bars_fed;
    info.params_json = slot.params_json;
    info.metrics = slot.metrics;
    info.last_error = slot.last_error;
    return info;
}

bool StrategyHost::register_strategy(
    std::unique_ptr<IStrategy> strat,
    core::AccountKey account,
    std::string symbol,
    market::Timeframe tf,
    const nlohmann::json& params,
    bool enabled,
    std::string& err_out,
    std::string label) {
    if (!strat) {
        err_out = "Strategia nulla";
        return false;
    }
    const core::StrategyId sid = strat->strategy_id();
    if (sid < core::kMinStrategyId || sid > core::kMaxStrategyId) {
        err_out = "strategy_id fuori intervallo 1..1023";
        return false;
    }

    const nlohmann::json resolved = params.is_object() ? params : strat->default_params();
    if (!strat->validate_params(resolved, err_out)) {
        return false;
    }

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    if (slots_.contains(sid)) {
        err_out = "strategy_id gia' registrato in StrategyHost";
        return false;
    }

    StrategySlot slot;
    slot.impl = std::move(strat);
    slot.account = std::move(account);
    slot.symbol = std::move(symbol);
    slot.timeframe = tf;
    slot.enabled = enabled;
    slot.label = std::move(label);
    slot.params_json = resolved;

    try {
        auto ctx = make_context(slot);
        slot.impl->on_init(ctx, slot.params_json);
    } catch (const std::exception& ex) {
        err_out = ex.what();
        return false;
    }

    slots_.emplace(sid, std::move(slot));
    const auto& stored = slots_.at(sid);
    spdlog::info("Strategia registrata: id={} type={} symbol={} tf={} enabled={}",
                 sid,
                 stored.impl->type_key(),
                 stored.symbol,
                 market::timeframe_to_string(stored.timeframe),
                 enabled);
    return true;
}

bool StrategyHost::update_strategy(
    core::StrategyId id,
    std::unique_ptr<IStrategy> replacement_if_type_changed,
    core::AccountKey new_account,
    std::string new_symbol,
    market::Timeframe new_tf,
    const nlohmann::json& new_params,
    bool new_enabled,
    std::string new_label,
    bool& stream_changed_out,
    std::string& err_out) {
    stream_changed_out = false;
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        err_out = "strategy_id non trovato";
        return false;
    }

    auto& slot = it->second;
    const bool type_changed =
        (replacement_if_type_changed != nullptr) &&
        (replacement_if_type_changed->type_key() != slot.impl->type_key());
    if (type_changed && replacement_if_type_changed->strategy_id() != id) {
        err_out = "strategy_id della strategia sostitutiva non coerente";
        return false;
    }

    IStrategy* validator = type_changed ? replacement_if_type_changed.get() : slot.impl.get();
    const nlohmann::json resolved_params =
        new_params.is_object() ? new_params : validator->default_params();
    if (!validator->validate_params(resolved_params, err_out)) {
        return false;
    }

    const bool stream_changed =
        type_changed ||
        (new_account != slot.account) ||
        (new_symbol != slot.symbol) ||
        (new_tf != slot.timeframe);

    if (type_changed || stream_changed) {
        StrategySlot next_slot;
        next_slot.impl = type_changed ? std::move(replacement_if_type_changed) : std::move(slot.impl);
        next_slot.account = std::move(new_account);
        next_slot.symbol = std::move(new_symbol);
        next_slot.timeframe = new_tf;
        next_slot.enabled = new_enabled;
        next_slot.label = std::move(new_label);
        next_slot.warmup_bars_fed = 0u;
        next_slot.params_json = resolved_params;
        next_slot.metrics = slot.metrics;

        try {
            auto ctx = make_context(next_slot);
            next_slot.impl->on_init(ctx, next_slot.params_json);
        } catch (const std::exception& ex) {
            err_out = ex.what();
            if (!type_changed) {
                slot.impl = std::move(next_slot.impl);
            }
            return false;
        }
        slot = std::move(next_slot);
    } else {
        auto ctx = make_context(slot);
        if (!slot.impl->on_config_reload(ctx, resolved_params, err_out)) {
            slot.last_error = err_out;
            return false;
        }
        slot.params_json = resolved_params;
        slot.enabled = new_enabled;
        slot.label = std::move(new_label);
        slot.last_error.clear();
    }

    stream_changed_out = stream_changed;
    spdlog::info("Strategia aggiornata: id={} type={} symbol={} tf={} enabled={} stream_changed={}",
                 id,
                 slot.impl->type_key(),
                 slot.symbol,
                 market::timeframe_to_string(slot.timeframe),
                 slot.enabled,
                 stream_changed);
    return true;
}

bool StrategyHost::unregister_strategy(
    core::StrategyId id,
    bool close_open_positions,
    std::string& err_out) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        err_out = "strategy_id non trovato";
        return false;
    }
    if (close_open_positions) {
        (void)close_strategy_positions(id, it->second.last_active_account);
    }
    const std::string nm = it->second.impl->name();
    slots_.erase(it);
    spdlog::warn("Strategia rimossa: id={} ({})", id, nm);
    return true;
}

std::size_t StrategyHost::close_strategy_positions(
    core::StrategyId id,
    const std::optional<core::AccountKey>& fallback_account) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        return 0u;
    }
    auto ctx = make_context(it->second);
    if (ctx.account.server.empty() && ctx.account.login == 0 && fallback_account.has_value()) {
        ctx.account = *fallback_account;
    }
    if (ctx.account.server.empty() && ctx.account.login == 0) {
        return 0u;
    }
    const std::size_t closed = ctx.close_strategy_positions(it->second.symbol);
    spdlog::warn("Chiusura posizioni strategia id={}: {} richieste inviate su {}",
                 id,
                 closed,
                 it->second.symbol);
    return closed;
}

std::optional<core::StrategyId> StrategyHost::next_available_strategy_id() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (std::uint32_t id = core::kMinStrategyId; id <= core::kMaxStrategyId; ++id) {
        const auto sid = static_cast<core::StrategyId>(id);
        if (!slots_.contains(sid)) {
            return sid;
        }
    }
    return std::nullopt;
}

bool StrategyHost::set_strategy_enabled(core::StrategyId id, bool enabled) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        return false;
    }
    it->second.enabled = enabled;
    spdlog::warn("Strategia id={} ({}) -> {}",
                 id,
                 it->second.impl->name(),
                 enabled ? "ABILITATA" : "DISABILITATA");
    return true;
}

bool StrategyHost::reload_strategy_params(
    core::StrategyId id,
    const nlohmann::json& new_params,
    std::string& err_out) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        err_out = "strategy_id non trovato";
        return false;
    }
    if (!it->second.impl->validate_params(new_params, err_out)) {
        it->second.last_error = err_out;
        return false;
    }

    auto ctx = make_context(it->second);
    if (!it->second.impl->on_config_reload(ctx, new_params, err_out)) {
        it->second.last_error = err_out;
        return false;
    }

    it->second.params_json = new_params;
    it->second.last_error.clear();
    spdlog::info("Hot-reload parametri completato per strategia id={}", id);
    return true;
}

void StrategyHost::reset_all_for_run() {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto& [id, slot] : slots_) {
        (void)id;
        slot.metrics = StrategyMetrics{};
        slot.last_error.clear();
        slot.warmup_bars_fed = 0u;
        slot.last_closed_bar_open_msc = 0;
        slot.last_active_account.reset();
        auto ctx = make_context(slot);
        slot.impl->on_init(ctx, slot.params_json);
    }
}

std::size_t StrategyHost::warmup_slot_locked(
    StrategySlot& slot,
    const std::vector<market::Bar>& historical_bars) {
    auto ctx = make_context(slot);
    slot.impl->on_init(ctx, slot.params_json);
    std::size_t fed = 0u;
    core::TimestampMs max_open_msc = 0;
    for (const auto& bar : historical_bars) {
        if (!bar.is_closed) {
            continue;
        }
        slot.impl->on_warmup_bar(slot.timeframe, bar);
        if (bar.open_time_msc > max_open_msc) {
            max_open_msc = bar.open_time_msc;
        }
        ++fed;
    }
    slot.warmup_bars_fed = fed;
    slot.last_closed_bar_open_msc = max_open_msc;
    return fed;
}

std::size_t StrategyHost::warmup_strategy(
    core::StrategyId id,
    const std::vector<market::Bar>& historical_bars) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        return 0u;
    }
    try {
        const std::size_t fed = warmup_slot_locked(it->second, historical_bars);
        spdlog::info("Warm-up storico strategia id={} ({}): {} barre chiuse alimentate",
                     id,
                     it->second.impl->name(),
                     fed);
        return fed;
    } catch (const std::exception& ex) {
        it->second.last_error = ex.what();
        spdlog::error("Errore warm-up strategia id={}: {}", id, ex.what());
        return 0u;
    }
}

void StrategyHost::on_backfill_completed(
    const core::AccountKey& acc,
    const std::string& symbol,
    market::Timeframe tf,
    const std::vector<market::Bar>& all_bars) {
    std::size_t closed_count = 0u;
    core::TimestampMs latest_closed_open_msc = 0;
    for (const auto& b : all_bars) {
        if (b.is_closed) {
            ++closed_count;
            if (b.open_time_msc > latest_closed_open_msc) {
                latest_closed_open_msc = b.open_time_msc;
            }
        }
    }
    if (closed_count == 0u) {
        return;
    }

    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto& [id, slot] : slots_) {
        if (!account_matches(slot.account, acc)) {
            continue;
        }
        if (!slot.symbol.empty() && slot.symbol != symbol) {
            continue;
        }
        if (slot.timeframe != tf) {
            continue;
        }
        const bool has_more_bars = (closed_count > slot.warmup_bars_fed);
        const bool has_newer_bar = (latest_closed_open_msc > slot.last_closed_bar_open_msc);
        if (!has_more_bars && !has_newer_bar) {
            continue;
        }
        slot.last_active_account = acc;
        try {
            const std::size_t fed = warmup_slot_locked(slot, all_bars);
            spdlog::info("Auto warm-up post-backfill bot id={} [{} {}]: {} barre (last_bar_msc={})",
                         id,
                         symbol,
                         market::timeframe_to_string(tf),
                         fed,
                         slot.last_closed_bar_open_msc);
        } catch (const std::exception& ex) {
            slot.last_error = ex.what();
            spdlog::error("Errore auto warm-up bot id={}: {}", id, ex.what());
        }
    }
}

std::vector<std::pair<std::string, market::Timeframe>> StrategyHost::list_required_streams(
    const core::AccountKey& acc) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::set<std::pair<std::string, market::Timeframe>> uniq;
    for (const auto& [id, slot] : slots_) {
        (void)id;
        if (!account_matches(slot.account, acc) || slot.symbol.empty()) {
            continue;
        }
        uniq.emplace(slot.symbol, slot.timeframe);
    }
    return std::vector<std::pair<std::string, market::Timeframe>>(uniq.begin(), uniq.end());
}

std::vector<core::StrategyInstanceConfig> StrategyHost::export_configs() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<core::StrategyInstanceConfig> out;
    out.reserve(slots_.size());
    for (const auto& [id, slot] : slots_) {
        core::StrategyInstanceConfig sc;
        sc.strategy_id = id;
        sc.type = slot.impl->type_key();
        sc.label = slot.label;
        sc.account_server = slot.account.server;
        sc.account_login = slot.account.login;
        sc.symbol = slot.symbol;
        sc.timeframe = std::string(market::timeframe_to_string(slot.timeframe));
        sc.enabled = slot.enabled;
        sc.params = slot.params_json;
        out.push_back(std::move(sc));
    }
    return out;
}

void StrategyHost::on_tick(const core::AccountKey& acc, const protocol::TickMsg& tick) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto& [id, slot] : slots_) {
        (void)id;
        if (!slot.enabled || !account_matches(slot.account, acc)) {
            continue;
        }
        if (!slot.symbol.empty() && tick.symbol != slot.symbol) {
            continue;
        }
        slot.last_active_account = acc;
        auto ctx = make_context(slot);
        ctx.account = acc;
        try {
            slot.impl->on_tick(ctx, tick);
        } catch (const std::exception& ex) {
            slot.last_error = ex.what();
            spdlog::error("Eccezione strategia id={} su on_tick: {}", id, ex.what());
        }
    }
}

void StrategyHost::on_bar_closed(
    const core::AccountKey& acc,
    const std::string& symbol,
    market::Timeframe tf,
    const market::Bar& closed_bar) {
    if (!closed_bar.is_closed) {
        return;
    }
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto& [id, slot] : slots_) {
        (void)id;
        if (!slot.enabled || !account_matches(slot.account, acc)) {
            continue;
        }
        if (!slot.symbol.empty() && symbol != slot.symbol) {
            continue;
        }
        if (slot.timeframe != tf) {
            continue;
        }
        slot.last_active_account = acc;
        auto ctx = make_context(slot);
        ctx.account = acc;
        try {
            slot.impl->on_bar(ctx, tf, closed_bar);
            if (closed_bar.open_time_msc > slot.last_closed_bar_open_msc) {
                slot.last_closed_bar_open_msc = closed_bar.open_time_msc;
            }
        } catch (const std::exception& ex) {
            slot.last_error = ex.what();
            spdlog::error("Eccezione strategia id={} su on_bar: {}", id, ex.what());
        }
    }
}

void StrategyHost::on_order_update(const core::AccountKey& acc, const StrategyOrderUpdate& upd) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(upd.strategy_id);
    if (it == slots_.end() || !account_matches(it->second.account, acc)) {
        return;
    }
    auto& slot = it->second;
    slot.last_active_account = acc;
    if (upd.has_realized_pnl) {
        ++slot.metrics.trades_total;
        if (upd.realized_net_pnl >= 0.0) {
            ++slot.metrics.wins;
            slot.metrics.gross_profit += upd.realized_net_pnl;
        } else {
            ++slot.metrics.losses;
            slot.metrics.gross_loss += (-upd.realized_net_pnl);
        }
        slot.metrics.net_pnl += upd.realized_net_pnl;
        slot.metrics.peak_pnl = std::max(slot.metrics.peak_pnl, slot.metrics.net_pnl);
        const double ref_eq = 10000.0 + std::max(0.0, slot.metrics.peak_pnl);
        const double dd_pct = ((slot.metrics.peak_pnl - slot.metrics.net_pnl) / std::max(1.0, ref_eq)) * 100.0;
        slot.metrics.max_drawdown_pct = std::max(slot.metrics.max_drawdown_pct, dd_pct);
    }

    auto ctx = make_context(slot);
    ctx.account = acc;
    try {
        slot.impl->on_order_update(ctx, upd);
    } catch (const std::exception& ex) {
        slot.last_error = ex.what();
        spdlog::error("Eccezione strategia id={} su on_order_update: {}", upd.strategy_id, ex.what());
    }
}

void StrategyHost::on_timer(core::TimestampMs server_time_msc) {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    for (auto& [id, slot] : slots_) {
        (void)id;
        if (!slot.enabled) {
            continue;
        }
        auto ctx = make_context(slot);
        try {
            slot.impl->on_timer(ctx, server_time_msc);
        } catch (const std::exception& ex) {
            slot.last_error = ex.what();
            spdlog::error("Eccezione strategia id={} su on_timer: {}", id, ex.what());
        }
    }
}

std::vector<StrategyInfo> StrategyHost::list_strategies() const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    std::vector<StrategyInfo> out;
    out.reserve(slots_.size());
    for (const auto& [id, slot] : slots_) {
        out.push_back(to_info(id, slot));
    }
    return out;
}

std::optional<StrategyInfo> StrategyHost::find_strategy(core::StrategyId id) const {
    std::lock_guard<std::recursive_mutex> lock(mutex_);
    const auto it = slots_.find(id);
    if (it == slots_.end()) {
        return std::nullopt;
    }
    return to_info(id, it->second);
}

}  // namespace cpp_terminal::strategy
