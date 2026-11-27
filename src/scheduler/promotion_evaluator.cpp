#include "scheduler/promotion_evaluator.hpp"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace bot26::scheduler {

PromotionEvaluator::PromotionEvaluator(
    const bot26::core::PromotionGateConfig& gate_cfg,
    const bot26::core::AutoDemotionConfig& demotion_cfg,
    const bot26::core::CapitalModelConfig& cap_cfg)
    : gate_cfg_(gate_cfg),
      demotion_cfg_(demotion_cfg),
      cap_cfg_(cap_cfg) {
    for (std::size_t i = 0; i < kMaxAgents; ++i) {
        const auto sid = static_cast<std::int32_t>(i + kMinStrategyId);
        cached_metrics_[i].strategy_id = sid;
        cached_metrics_[i].bucket = 1; // NO_DATA
        cached_metrics_[i].current_capital = cap_cfg.bot_capital_base_eur;
        cached_metrics_[i].peak_capital = cap_cfg.bot_capital_base_eur;

        histories_[i].running_capital = cap_cfg.bot_capital_base_eur;
        histories_[i].peak_capital = cap_cfg.bot_capital_base_eur;
    }
}

void PromotionEvaluator::record_trade(
    std::int32_t strategy_id,
    double net_pnl,
    double gross_pnl,
    double commission,
    double swap,
    double capital_at_open,
    std::int64_t open_ts_msc,
    std::int64_t close_ts_msc,
    bool is_sl) {
    (void)gross_pnl;
    (void)commission;
    (void)swap;
    (void)capital_at_open;

    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    auto& h = histories_[idx];

    h.pnls.push_back(net_pnl);
    h.recent_20_pnls.push_back(net_pnl);
    if (h.recent_20_pnls.size() > 20) {
        h.recent_20_pnls.pop_front();
    }

    if (open_ts_msc > 0) {
        h.active_calendar_days.insert(open_ts_msc / 86400000LL);
    }
    if (close_ts_msc > 0) {
        h.active_calendar_days.insert(close_ts_msc / 86400000LL);
    }

    if (net_pnl >= 0.0) {
        h.gross_profit += net_pnl;
        h.consecutive_sl = 0;
    } else {
        h.gross_loss += (-net_pnl);
        if (is_sl || net_pnl < 0.0) {
            ++h.consecutive_sl;
        }
    }

    h.net_pnl_cum += net_pnl;
    h.running_capital = std::max(0.0, cap_cfg_.bot_capital_base_eur + h.net_pnl_cum);
    h.peak_capital = std::max(h.peak_capital, h.running_capital);

    if (h.peak_capital > 1e-6) {
        const double dd_pct = ((h.peak_capital - h.running_capital) / h.peak_capital) * 100.0;
        h.max_drawdown_pct = std::max(h.max_drawdown_pct, dd_pct);
    }
}

void PromotionEvaluator::record_critical_error(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    ++histories_[idx].critical_errors;
}

void PromotionEvaluator::reset_bot(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    histories_[idx] = BotTradeHistory{};
    histories_[idx].running_capital = cap_cfg_.bot_capital_base_eur;
    histories_[idx].peak_capital = cap_cfg_.bot_capital_base_eur;

    cached_metrics_[idx] = BotPromotionMetrics{};
    cached_metrics_[idx].strategy_id = strategy_id;
    cached_metrics_[idx].bucket = 1; // NO_DATA
    cached_metrics_[idx].current_capital = cap_cfg_.bot_capital_base_eur;
    cached_metrics_[idx].peak_capital = cap_cfg_.bot_capital_base_eur;
}

void PromotionEvaluator::set_replay_drift(std::int32_t strategy_id, double drift_pct) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    histories_[idx].replay_drift_pct = drift_pct;
}

double PromotionEvaluator::compute_sqn(const std::vector<double>& pnls) noexcept {
    if (pnls.size() < 2) {
        return 0.0;
    }

    const double n = static_cast<double>(pnls.size());
    const double sum = std::accumulate(pnls.begin(), pnls.end(), 0.0);
    const double mean = sum / n;

    double sq_diff_sum = 0.0;
    for (const double p : pnls) {
        const double diff = p - mean;
        sq_diff_sum += diff * diff;
    }

    const double variance = sq_diff_sum / (n - 1.0);
    const double stdev = std::sqrt(variance);

    if (stdev < 1e-9) {
        return 0.0;
    }

    return std::sqrt(n) * (mean / stdev);
}

double PromotionEvaluator::compute_efficiency_score(
    double sqn,
    double net_pf,
    double net_pnl_norm_1000,
    double max_dd_pct,
    std::int32_t closed_trades) noexcept {
    const double s_sqn = std::clamp(sqn / 3.0, -1.0, 1.0);
    const double s_pf  = (net_pf >= 99.0) ? 1.0 : std::clamp(net_pf - 1.0, -1.0, 1.0);
    const double s_ret = std::clamp(net_pnl_norm_1000 / 100.0, -1.0, 1.0);
    const double p_dd  = std::clamp(max_dd_pct / 6.0, 0.0, 1.0);
    const double conf  = std::min(1.0, static_cast<double>(closed_trades) / 30.0);

    const double score = conf * (100.0 * (0.40 * s_sqn + 0.30 * s_pf + 0.30 * s_ret)) - 25.0 * p_dd;
    return score;
}

void PromotionEvaluator::recalculate_metrics(
    std::int32_t strategy_id,
    double current_Ci,
    AgentMaturityState maturity) {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    auto& h = histories_[idx];
    auto& m = cached_metrics_[idx];

    h.maturity = maturity;

    m.strategy_id = strategy_id;
    m.closed_trades = static_cast<std::int32_t>(h.pnls.size());
    m.active_days = static_cast<std::int32_t>(h.active_calendar_days.size());
    m.net_pnl_cum = h.net_pnl_cum;
    m.net_pnl_norm_1000 = (cap_cfg_.bot_capital_base_eur > 0.0)
        ? (h.net_pnl_cum / cap_cfg_.bot_capital_base_eur) * 1000.0
        : h.net_pnl_cum;
    m.current_capital = current_Ci;
    m.peak_capital = h.peak_capital;
    m.max_drawdown_pct = h.max_drawdown_pct;
    m.critical_errors = h.critical_errors;
    m.consecutive_sl = h.consecutive_sl;
    m.replay_drift_pct = h.replay_drift_pct;

    // Net Profit Factor
    if (h.gross_loss > 1e-9) {
        m.net_profit_factor = h.gross_profit / h.gross_loss;
    } else if (h.gross_profit > 1e-9) {
        m.net_profit_factor = 99.99;
    } else {
        m.net_profit_factor = 0.0;
    }

    // Rolling 20 Profit Factor
    if (!h.recent_20_pnls.empty()) {
        double r_gain = 0.0, r_loss = 0.0;
        for (const double p : h.recent_20_pnls) {
            if (p >= 0.0) r_gain += p;
            else r_loss += (-p);
        }
        if (r_loss > 1e-9) {
            m.rolling_20_pf = r_gain / r_loss;
        } else if (r_gain > 1e-9) {
            m.rolling_20_pf = 99.99;
        } else {
            m.rolling_20_pf = 0.0;
        }
    } else {
        m.rolling_20_pf = 0.0;
    }

    // SQN
    m.sqn = compute_sqn(h.pnls);

    // Efficiency Score
    m.efficiency_score = compute_efficiency_score(
        m.sqn,
        m.net_profit_factor,
        m.net_pnl_norm_1000,
        m.max_drawdown_pct,
        m.closed_trades);

    // Bucket deterministico
    if (maturity == AgentMaturityState::Quarantined || maturity == AgentMaturityState::Retired) {
        m.bucket = 2; // QUARANTINED / RETIRED
    } else if (m.closed_trades == 0) {
        m.bucket = 1; // NO_DATA
    } else {
        m.bucket = 0; // RANKED
    }

    // Gate verification
    std::string dummy;
    m.gate_passed = evaluate_promotion_gate(strategy_id, dummy);
}

void PromotionEvaluator::recalculate_all_ranks() {
    std::lock_guard<std::mutex> lock(mutex_);
    ++rank_epoch_;

    struct RankEntry {
        std::size_t   idx{0};
        std::int32_t  strategy_id{0};
        std::uint8_t  bucket{0};
        std::int64_t  score_key{0};
        std::int64_t  ret_key{0};
    };

    std::vector<RankEntry> ranked_entries;
    ranked_entries.reserve(kMaxAgents);

    for (std::size_t i = 0; i < kMaxAgents; ++i) {
        const auto& m = cached_metrics_[i];
        if (m.bucket == 0) { // Solo bucket RANKED riceve ranking 1..N
            RankEntry e{};
            e.idx = i;
            e.strategy_id = m.strategy_id;
            e.bucket = m.bucket;
            e.score_key = std::llround(m.efficiency_score * 1e6);
            e.ret_key = std::llround(m.net_pnl_norm_1000 * 100.0);
            ranked_entries.push_back(e);
        } else {
            cached_metrics_[i].efficiency_rank = 0; // Zero per NO_DATA o QUARANTINED
        }
    }

    // Ordinamento deterministico: score DESC, net_pnl_norm DESC, strategy_id ASC
    std::stable_sort(ranked_entries.begin(), ranked_entries.end(), [](const RankEntry& a, const RankEntry& b) {
        if (a.score_key != b.score_key) {
            return a.score_key > b.score_key;
        }
        if (a.ret_key != b.ret_key) {
            return a.ret_key > b.ret_key;
        }
        return a.strategy_id < b.strategy_id;
    });

    for (std::size_t r = 0; r < ranked_entries.size(); ++r) {
        const std::size_t target_idx = ranked_entries[r].idx;
        cached_metrics_[target_idx].efficiency_rank = static_cast<std::int32_t>(r + 1);
    }
}

BotPromotionMetrics PromotionEvaluator::get_metrics(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return BotPromotionMetrics{};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return cached_metrics_[agent_index(strategy_id)];
}

std::vector<BotPromotionMetrics> PromotionEvaluator::get_all_metrics() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<BotPromotionMetrics> out;
    out.reserve(kMaxAgents);
    for (std::size_t i = 0; i < kMaxAgents; ++i) {
        out.push_back(cached_metrics_[i]);
    }
    return out;
}

bool PromotionEvaluator::evaluate_promotion_gate(
    std::int32_t strategy_id,
    std::string& out_reason) const {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        out_reason = "strategy_id fuori intervallo 101..399";
        return false;
    }

    const std::size_t idx = agent_index(strategy_id);
    const auto& m = cached_metrics_[idx];

    if (m.closed_trades < gate_cfg_.min_closed_trades) {
        out_reason = "Trade chiusi insufficienti: " + std::to_string(m.closed_trades) + " < " + std::to_string(gate_cfg_.min_closed_trades);
        return false;
    }
    if (m.active_days < gate_cfg_.min_active_days) {
        out_reason = "Giorni attivi insufficienti: " + std::to_string(m.active_days) + " < " + std::to_string(gate_cfg_.min_active_days);
        return false;
    }
    if (m.net_profit_factor < gate_cfg_.min_profit_factor) {
        out_reason = "Profit Factor netto insufficiente: " + std::to_string(m.net_profit_factor) + " < " + std::to_string(gate_cfg_.min_profit_factor);
        return false;
    }
    if (m.net_pnl_cum <= 0.0) {
        out_reason = "Profitto cumulativo netto non positivo: " + std::to_string(m.net_pnl_cum) + " <= 0.0 EUR";
        return false;
    }
    if (m.max_drawdown_pct > gate_cfg_.max_drawdown_pct) {
        out_reason = "Drawdown massimo superato: " + std::to_string(m.max_drawdown_pct) + "% > " + std::to_string(gate_cfg_.max_drawdown_pct) + "%";
        return false;
    }
    if (m.sqn < gate_cfg_.min_sqn) {
        out_reason = "System Quality Number (SQN) insufficiente: " + std::to_string(m.sqn) + " < " + std::to_string(gate_cfg_.min_sqn);
        return false;
    }
    if (m.replay_drift_pct > gate_cfg_.max_drift_vs_replay_pct) {
        out_reason = "Drift vs Replay L2 superato: " + std::to_string(m.replay_drift_pct) + "% > " + std::to_string(gate_cfg_.max_drift_vs_replay_pct) + "%";
        return false;
    }
    if (m.critical_errors > gate_cfg_.max_critical_errors) {
        out_reason = "Errori critici di esecuzione presenti: " + std::to_string(m.critical_errors) + " > " + std::to_string(gate_cfg_.max_critical_errors);
        return false;
    }
    if (m.current_capital < gate_cfg_.min_capital_eur) {
        out_reason = "Capitale attuale inferiore alla base iniziale: " + std::to_string(m.current_capital) + " < " + std::to_string(gate_cfg_.min_capital_eur) + " EUR";
        return false;
    }

    out_reason = "Tutti i 9 requisiti del Promotion Gate sono superati";
    return true;
}

std::optional<QuarantineReason> PromotionEvaluator::evaluate_auto_demotion(
    PoolId pool,
    std::int32_t strategy_id,
    double current_Ci) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return QuarantineReason::Manual;
    }

    const std::size_t idx = agent_index(strategy_id);
    const auto& m = cached_metrics_[idx];

    // 1. Pavimento Capitale (solo DEMO)
    if (pool == PoolId::Demo && current_Ci < cap_cfg_.capital_min_eur) {
        return QuarantineReason::CapitalFloor;
    }

    // 2. Consecutivi SL
    const std::int32_t sl_limit = (pool == PoolId::Live) ? 3 : demotion_cfg_.consecutive_sl_limit;
    if (m.consecutive_sl >= sl_limit) {
        return QuarantineReason::ConsecutiveSl;
    }

    // 3. Drawdown massimo
    const double dd_limit = (pool == PoolId::Live) ? 2.5 : demotion_cfg_.max_bot_drawdown_pct;
    if (m.max_drawdown_pct >= dd_limit) {
        return QuarantineReason::BotDrawdown;
    }

    // 4. Rolling 20 PF < 0.85 (ultimi >= 20 trade)
    if (m.closed_trades >= 20 && m.rolling_20_pf < demotion_cfg_.rolling_20_pf_floor) {
        return QuarantineReason::RollingPf;
    }

    return std::nullopt;
}

bool PromotionEvaluator::promote_to_live(
    std::int32_t strategy_id,
    bool live_lock_unlocked,
    AgentMaturityState& out_maturity,
    std::string& err_out) {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        err_out = "strategy_id fuori intervallo 101..399";
        return false;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    auto& h = histories_[idx];

    if (h.maturity != AgentMaturityState::PromotionReady) {
        err_out = "Bot non in stato PROMOTION_READY (stato attuale=" + std::string(to_string(h.maturity)) + ")";
        return false;
    }

    if (!live_lock_unlocked) {
        err_out = "Comando bloccato da R02_LIVE_LOCK (trading live non sbloccato)";
        return false;
    }

    // Transizione a LiveActive (D15: nessun riporto capitale C_i)
    h.maturity = AgentMaturityState::LiveActive;
    cached_metrics_[idx].bucket = 0; // RANKED
    out_maturity = AgentMaturityState::LiveActive;
    err_out.clear();
    return true;
}

} // namespace bot26::scheduler
