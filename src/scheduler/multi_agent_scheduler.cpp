#include "scheduler/multi_agent_scheduler.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bot26::scheduler {

namespace {

// FNV-1a 64-bit constants
constexpr std::uint64_t kFnvOffsetBasis = 14695981039346656037ULL;
constexpr std::uint64_t kFnvPrime       = 1099511628211ULL;

inline void fnv1a_update_bytes(std::uint64_t& hash, const void* data, std::size_t size) noexcept {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= static_cast<std::uint64_t>(bytes[i]);
        hash *= kFnvPrime;
    }
}

} // namespace

MultiAgentScheduler::MultiAgentScheduler(
    const bot26::core::SchedulerConfig& sched_cfg,
    const bot26::core::CapitalModelConfig& cap_cfg,
    const bot26::core::PromotionGateConfig& gate_cfg,
    const bot26::core::AutoDemotionConfig& demotion_cfg)
    : sched_cfg_(sched_cfg),
      cap_cfg_(cap_cfg),
      gate_cfg_(gate_cfg),
      demotion_cfg_(demotion_cfg),
      evaluator_(gate_cfg, demotion_cfg, cap_cfg),
      ledger_(cap_cfg, sched_cfg),
      policy_(sched_cfg.default_policy) {
    for (std::size_t i = 0; i < kMaxAgents; ++i) {
        states_[i]            = AgentScheduleState::WarmingUp;
        maturities_[i]        = AgentMaturityState::DemoProbation;
        pools_[i]             = PoolId::Demo;
        suspend_reasons_[i]   = SuspendReason::None;
        quarantine_reasons_[i]= QuarantineReason::None;
        buckets_[i]           = 1; // NO_DATA
        leases_[i].strategy_id = static_cast<std::int32_t>(i + kMinStrategyId);
        leases_[i].pool        = PoolId::Demo;
        leases_[i].state       = AgentScheduleState::WarmingUp;
    }
}

AgentScheduleState MultiAgentScheduler::get_agent_state(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return AgentScheduleState::Quarantined;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return states_[agent_index(strategy_id)];
}

AgentMaturityState MultiAgentScheduler::get_agent_maturity(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return AgentMaturityState::Quarantined;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return maturities_[agent_index(strategy_id)];
}

PoolId MultiAgentScheduler::get_agent_pool(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return PoolId::Demo;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return pools_[agent_index(strategy_id)];
}

SuspendReason MultiAgentScheduler::get_agent_suspend_reason(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return SuspendReason::None;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return suspend_reasons_[agent_index(strategy_id)];
}

QuarantineReason MultiAgentScheduler::get_agent_quarantine_reason(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return QuarantineReason::Manual;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return quarantine_reasons_[agent_index(strategy_id)];
}

SlotLease MultiAgentScheduler::get_agent_lease(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return SlotLease{};
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return leases_[agent_index(strategy_id)];
}

double MultiAgentScheduler::get_agent_efficiency_score(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return 0.0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return efficiency_scores_[agent_index(strategy_id)];
}

std::int32_t MultiAgentScheduler::get_agent_efficiency_rank(std::int32_t strategy_id) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    return efficiency_ranks_[agent_index(strategy_id)];
}

void MultiAgentScheduler::on_warmup_bar(std::int32_t strategy_id, std::size_t bars_fed, std::size_t min_warmup_bars) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    if (states_[idx] == AgentScheduleState::WarmingUp && bars_fed >= min_warmup_bars) {
        states_[idx] = AgentScheduleState::ArmedWaiting;
        leases_[idx].state = AgentScheduleState::ArmedWaiting;
    }
}

void MultiAgentScheduler::set_armed_waiting(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    states_[idx] = AgentScheduleState::ArmedWaiting;
    leases_[idx].state = AgentScheduleState::ArmedWaiting;
    suspend_reasons_[idx] = SuspendReason::None;
}

void MultiAgentScheduler::pause_bot(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    if (states_[idx] != AgentScheduleState::LockedUnknown) {
        states_[idx] = AgentScheduleState::PausedManual;
        leases_[idx].state = AgentScheduleState::PausedManual;
    }
}

void MultiAgentScheduler::resume_bot(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    if (states_[idx] == AgentScheduleState::PausedManual) {
        states_[idx] = AgentScheduleState::ArmedWaiting;
        leases_[idx].state = AgentScheduleState::ArmedWaiting;
        suspend_reasons_[idx] = SuspendReason::None;
    }
}

void MultiAgentScheduler::quarantine_bot(std::int32_t strategy_id, QuarantineReason reason) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    states_[idx] = AgentScheduleState::Quarantined;
    quarantine_reasons_[idx] = reason;
    leases_[idx].state = AgentScheduleState::Quarantined;
    maturities_[idx] = (pools_[idx] == PoolId::Live) ? AgentMaturityState::Retired : AgentMaturityState::Quarantined;
    buckets_[idx] = 2; // QUARANTINED

    const double cur_Ci = ledger_.get_capital(pools_[idx], strategy_id);
    evaluator_.recalculate_metrics(strategy_id, cur_Ci, maturities_[idx]);
    evaluator_.recalculate_all_ranks();
    const auto m = evaluator_.get_metrics(strategy_id);
    efficiency_scores_[idx] = m.efficiency_score;
    efficiency_ranks_[idx] = m.efficiency_rank;
}

void MultiAgentScheduler::reset_bot_capital(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    ledger_.reset_capital(pools_[idx], strategy_id);
    evaluator_.reset_bot(strategy_id);
    if (states_[idx] == AgentScheduleState::Quarantined &&
        quarantine_reasons_[idx] == QuarantineReason::CapitalFloor) {
        states_[idx] = AgentScheduleState::ArmedWaiting;
        quarantine_reasons_[idx] = QuarantineReason::None;
        maturities_[idx] = AgentMaturityState::DemoProbation;
        leases_[idx].state = AgentScheduleState::ArmedWaiting;
        buckets_[idx] = 1; // NO_DATA
    }
    const double cur_Ci = ledger_.get_capital(pools_[idx], strategy_id);
    evaluator_.recalculate_metrics(strategy_id, cur_Ci, maturities_[idx]);
    evaluator_.recalculate_all_ranks();
    const auto m = evaluator_.get_metrics(strategy_id);
    efficiency_scores_[idx] = m.efficiency_score;
    efficiency_ranks_[idx] = m.efficiency_rank;
}

bool MultiAgentScheduler::promote_agent(
    std::int32_t strategy_id,
    bool live_lock_unlocked,
    std::string& err_out) {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        err_out = "strategy_id fuori intervallo 101..399";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);

    AgentMaturityState new_mat = maturities_[idx];
    if (!evaluator_.promote_to_live(strategy_id, live_lock_unlocked, new_mat, err_out)) {
        return false;
    }

    maturities_[idx] = new_mat;
    pools_[idx] = PoolId::Live;
    // D15: nessun riporto capitale C_i accumulato in Demo al conto Live
    ledger_.reset_capital(PoolId::Live, strategy_id);
    const double live_Ci = ledger_.get_capital(PoolId::Live, strategy_id);
    evaluator_.recalculate_metrics(strategy_id, live_Ci, maturities_[idx]);
    evaluator_.recalculate_all_ranks();

    const auto m = evaluator_.get_metrics(strategy_id);
    efficiency_scores_[idx] = m.efficiency_score;
    efficiency_ranks_[idx] = m.efficiency_rank;
    buckets_[idx] = m.bucket;

    return true;
}

bool MultiAgentScheduler::demote_agent(
    std::int32_t strategy_id,
    QuarantineReason reason,
    std::string& err_out) {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        err_out = "strategy_id fuori intervallo 101..399";
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);

    states_[idx] = AgentScheduleState::Quarantined;
    quarantine_reasons_[idx] = reason;
    leases_[idx].state = AgentScheduleState::Quarantined;
    maturities_[idx] = (pools_[idx] == PoolId::Live) ? AgentMaturityState::Retired : AgentMaturityState::Quarantined;
    buckets_[idx] = 2; // QUARANTINED

    const double cur_Ci = ledger_.get_capital(pools_[idx], strategy_id);
    evaluator_.recalculate_metrics(strategy_id, cur_Ci, maturities_[idx]);
    evaluator_.recalculate_all_ranks();

    const auto m = evaluator_.get_metrics(strategy_id);
    efficiency_scores_[idx] = m.efficiency_score;
    efficiency_ranks_[idx] = m.efficiency_rank;
    buckets_[idx] = m.bucket;

    err_out.clear();
    return true;
}

void MultiAgentScheduler::record_critical_error(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    evaluator_.record_critical_error(strategy_id);
    const std::size_t idx = agent_index(strategy_id);
    const double cur_Ci = ledger_.get_capital(pools_[idx], strategy_id);
    evaluator_.recalculate_metrics(strategy_id, cur_Ci, maturities_[idx]);
}

void MultiAgentScheduler::set_replay_drift(std::int32_t strategy_id, double drift_pct) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    evaluator_.set_replay_drift(strategy_id, drift_pct);
    const std::size_t idx = agent_index(strategy_id);
    const double cur_Ci = ledger_.get_capital(pools_[idx], strategy_id);
    evaluator_.recalculate_metrics(strategy_id, cur_Ci, maturities_[idx]);
}

void MultiAgentScheduler::recalculate_metrics(std::int32_t strategy_id) noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    const double cur_Ci = ledger_.get_capital(pools_[idx], strategy_id);
    evaluator_.recalculate_metrics(strategy_id, cur_Ci, maturities_[idx]);
    evaluator_.recalculate_all_ranks();
    const auto m = evaluator_.get_metrics(strategy_id);
    efficiency_scores_[idx] = m.efficiency_score;
    efficiency_ranks_[idx] = m.efficiency_rank;
    buckets_[idx] = m.bucket;
}

AdmissionDecision MultiAgentScheduler::submit_intent(
    const OpenIntent& intent,
    const SymbolSpecStub& spec,
    double account_equity,
    double used_margin,
    double est_margin_001,
    double projected_margin_level,
    bool is_account_hedging,
    std::int64_t now_msc) {

    AdmissionDecision dec{};
    if (intent.strategy_id < kMinStrategyId || intent.strategy_id > kMaxStrategyId) {
        dec.reason_detail = "strategy_id fuori intervallo 101..399";
        return dec;
    }

    std::lock_guard<std::mutex> lock(mutex_);
    if (recovering_) {
        dec.reason_detail = "Scheduler in fase di ripristino post-riavvio (recovering=true)";
        return dec;
    }

    const std::size_t idx = agent_index(intent.strategy_id);
    if (states_[idx] != AgentScheduleState::ArmedWaiting) {
        dec.reason_detail = "Bot non in stato ARMED_WAITING (stato=" + std::string(to_string(states_[idx])) + ")";
        return dec;
    }

    const std::string_view sym_view(intent.symbol.data());
    const double C_i = ledger_.get_capital(intent.pool, intent.strategy_id);

    // 1. UniverseSelector validation (ALG-06 Sez. 3.2, U1..U4)
    const double expected_tp_pts = (intent.tp_price > 0.0 && intent.sl_price > 0.0)
        ? std::abs(intent.tp_price - intent.sl_price) * 10000.0
        : 200.0;
    const auto pair_adm = UniverseSelector::evaluate_pair(sym_view, C_i, spec, expected_tp_pts);
    if (pair_adm != PairAdmissibility::Admissible) {
        dec.reason_detail = "Simbolo escluso da UniverseSelector: " + std::string(UniverseSelector::to_string(pair_adm));
        return dec;
    }

    // 2. Capital-Cap Gate (ALG-06 Sez. 4.2)
    if (intent.pool == PoolId::Demo) {
        if (!is_account_hedging) {
            dec.suspend_reason = SuspendReason::AccountNotHedging;
            dec.reason_detail = "Conto non in modalita' HEDGING (ERR-16)";
            states_[idx] = AgentScheduleState::SuspendedNoSlot;
            suspend_reasons_[idx] = SuspendReason::AccountNotHedging;
            return dec;
        }

        const auto alloc_res = ledger_.can_allocate(PoolId::Demo, intent.strategy_id, sym_view, intent.side, C_i);
        if (alloc_res == AllocationResult::RejectedCapitalCap) {
            dec.suspend_reason = SuspendReason::CapitalCap;
            dec.reason_detail = "Tetto capitale globale superato (allocated + C_i > 100.000 EUR)";
            states_[idx] = AgentScheduleState::SuspendedNoSlot;
            suspend_reasons_[idx] = SuspendReason::CapitalCap;
            if (policy_ == SuspensionPolicy::StrictGlobalSuspend) {
                update_strict_suspension_state();
            }
            return dec;
        }
        if (alloc_res == AllocationResult::RejectedCcyDirCap) {
            dec.suspend_reason = SuspendReason::CcyDirCap;
            dec.reason_detail = "Tetto valuta/direzione G8 superato (> 15.000 EUR)";
            states_[idx] = AgentScheduleState::SuspendedNoSlot;
            suspend_reasons_[idx] = SuspendReason::CcyDirCap;
            return dec;
        }

        // Sizing bot su C_i
        const double loss_per_lot_at_sl = (spec.min_sl_loss_001 > 0.0) ? (spec.min_sl_loss_001 / 0.01) : 1000.0;
        const auto sizing = ledger_.calculate_sizing(C_i, loss_per_lot_at_sl, 0.01, 0.01, 100.0);
        if (!sizing.valid || sizing.lots < 0.01) {
            dec.suspend_reason = SuspendReason::None;
            dec.reason_detail = "Sizing lotti inferiore al minimo broker (LOT_BELOW_MIN)";
            return dec; // Resta ArmedWaiting
        }

        // Margine reale (controllo secondario)
        const double est_margin = (est_margin_001 > 0.0) ? (est_margin_001 * (sizing.lots / 0.01)) : 33.0;
        if (used_margin + est_margin > account_equity * 0.15 || projected_margin_level < 250.0) {
            dec.suspend_reason = SuspendReason::MarginReal;
            dec.reason_detail = "Vincolo di margine reale del conto superato";
            states_[idx] = AgentScheduleState::SuspendedNoSlot;
            suspend_reasons_[idx] = SuspendReason::MarginReal;
            return dec;
        }

        // Ammissione Fase 1: Slot Reserved
        SlotLease lease{};
        lease.pool = PoolId::Demo;
        lease.strategy_id = intent.strategy_id;
        lease.capital_frozen_eur = C_i;
        lease.reserved_margin_est = est_margin;
        lease.updated_ts_msc = now_msc;
        lease.state = AgentScheduleState::SlotReserved;

        if (!ledger_.allocate_lease(lease, sym_view, intent.side, 0, 0, est_margin, now_msc)) {
            dec.reason_detail = "Fallimento allocazione lease in CapitalLedger";
            return dec;
        }

        states_[idx] = AgentScheduleState::SlotReserved;
        leases_[idx] = lease;
        suspend_reasons_[idx] = SuspendReason::None;

        dec.admitted = true;
        dec.allocated_capital_eur = C_i;
        dec.sized_lots = sizing.lots;
        dec.lease = lease;

        if (policy_ == SuspensionPolicy::StrictGlobalSuspend) {
            update_strict_suspension_state();
        }
        return dec;
    }

    // PoolId::Live
    if (ledger_.get_active_slots(PoolId::Live) >= sched_cfg_.k_max_live) {
        dec.suspend_reason = SuspendReason::KMaxLive;
        dec.reason_detail = "Limite slot live K_max_live (3) raggiunto";
        states_[idx] = AgentScheduleState::SuspendedNoSlot;
        suspend_reasons_[idx] = SuspendReason::KMaxLive;
        return dec;
    }

    // Sizing Live su equity
    const double risk_money = (account_equity * cap_cfg_.risk_per_trade_pct) / 100.0;
    const double loss_at_sl = (spec.min_sl_loss_001 > 0.0) ? spec.min_sl_loss_001 : 10.0;
    double live_lots = std::floor((risk_money / loss_at_sl) * 0.01 * 100.0) / 100.0;
    if (live_lots < 0.01) live_lots = 0.01;

    SlotLease lease{};
    lease.pool = PoolId::Live;
    lease.strategy_id = intent.strategy_id;
    lease.capital_frozen_eur = 0.0;
    lease.reserved_margin_est = est_margin_001;
    lease.updated_ts_msc = now_msc;
    lease.state = AgentScheduleState::SlotReserved;

    if (!ledger_.allocate_lease(lease, sym_view, intent.side, 0, 0, est_margin_001, now_msc)) {
        dec.reason_detail = "Fallimento allocazione lease live";
        return dec;
    }

    states_[idx] = AgentScheduleState::SlotReserved;
    leases_[idx] = lease;
    suspend_reasons_[idx] = SuspendReason::None;

    dec.admitted = true;
    dec.allocated_capital_eur = 0.0;
    dec.sized_lots = live_lots;
    dec.lease = lease;
    return dec;
}

double MultiAgentScheduler::calculate_arbitration_score(
    const OpenIntent& intent,
    double C_i,
    std::int64_t now_msc) const {
    (void)C_i;
    const std::size_t idx = agent_index(intent.strategy_id);

    // Q_i: qualita' statistica [0, 1]
    double Q_i = 0.5;
    if (buckets_[idx] == 0) { // RANKED
        Q_i = std::clamp((efficiency_scores_[idx] + 125.0) / 225.0, 0.0, 1.0);
    }

    // RR_i: rapporto rendimento/rischio normalizzato [0, 1]
    const double RR_i = std::clamp(intent.rr_ratio / 3.0, 0.0, 1.0);

    // A_i: aging dall'ultimo rilascio lease [0, 1]
    double A_i = 1.0;
    if (last_lease_release_msc_[idx] > 0 && now_msc >= last_lease_release_msc_[idx]) {
        A_i = std::clamp(static_cast<double>(now_msc - last_lease_release_msc_[idx]) / 86400000.0, 0.0, 1.0);
    }

    // O_i: saturazione massima esposizione valuta coinvolta
    double O_i = 0.0;
    int base_idx = -1, quote_idx = -1;
    if (CapitalLedger::extract_pair_currencies(std::string_view(intent.symbol.data()), base_idx, quote_idx)) {
        const double ccy_cap = ledger_.get_ccy_dir_cap();
        const double exp_base = ledger_.get_ccy_exposure(static_cast<std::uint8_t>(base_idx), intent.side);
        const double exp_quote = ledger_.get_ccy_exposure(static_cast<std::uint8_t>(quote_idx), static_cast<std::uint8_t>(1 - intent.side));
        O_i = std::clamp(std::max(exp_base, exp_quote) / std::max(1.0, ccy_cap), 0.0, 1.0);
    }

    // S_i: sentiment score * confidence * dir_sign
    double S_i = 0.0;
    const std::string sym_str(intent.symbol.data());
    const auto it_sent = sentiment_cache_.find(sym_str);
    if (it_sent != sentiment_cache_.end()) {
        const auto& s = it_sent->second;
        if (now_msc - s.ts_msc <= s.ttl_ms) {
            const double dir_sign = (intent.side == 0) ? 1.0 : -1.0;
            S_i = s.score * s.confidence * dir_sign;
        }
    }

    const auto& w = sched_cfg_.arbitration_weights;
    const double score = (w.w_distance * Q_i) + (w.w_rr * RR_i) + (w.w_efficiency * A_i) - (0.15 * O_i) + (w.w_sentiment * S_i);
    return score;
}

std::vector<std::pair<std::int32_t, AdmissionDecision>> MultiAgentScheduler::arbitrate_batch(
    const std::vector<OpenIntent>& intents,
    const std::map<std::string, SymbolSpecStub>& specs,
    double account_equity,
    double used_margin,
    double est_margin_001,
    double projected_margin_level,
    bool is_account_hedging,
    std::int64_t now_msc) {

    if (intents.empty()) {
        return {};
    }

    std::vector<ArbitratedContender> contenders;
    contenders.reserve(intents.size());

    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const auto& in : intents) {
            if (in.strategy_id < kMinStrategyId || in.strategy_id > kMaxStrategyId) {
                continue;
            }
            const std::size_t idx = agent_index(in.strategy_id);
            if (states_[idx] != AgentScheduleState::ArmedWaiting) {
                continue;
            }
            const double C_i = ledger_.get_capital(in.pool, in.strategy_id);
            const double score = calculate_arbitration_score(in, C_i, now_msc);

            ArbitratedContender c{};
            c.intent = in;
            c.score = score;
            c.quantized_key = std::llround(score * 1e6);
            c.last_trade_ts_msc = last_trade_ts_msc_[idx];
            c.strategy_id = in.strategy_id;
            c.C_i = C_i;

            const auto it_spec = specs.find(std::string(in.symbol.data()));
            if (it_spec != specs.end()) {
                c.spec = it_spec->second;
            }
            contenders.push_back(c);
        }
    }

    // Ordinamento deterministico anti-starvation: key DESC, last_trade_ts_msc ASC, strategy_id ASC
    std::stable_sort(contenders.begin(), contenders.end(), [](const ArbitratedContender& a, const ArbitratedContender& b) {
        if (a.quantized_key != b.quantized_key) {
            return a.quantized_key > b.quantized_key;
        }
        if (a.last_trade_ts_msc != b.last_trade_ts_msc) {
            return a.last_trade_ts_msc < b.last_trade_ts_msc;
        }
        return a.strategy_id < b.strategy_id;
    });

    std::vector<std::pair<std::int32_t, AdmissionDecision>> results;
    results.reserve(contenders.size());

    for (const auto& c : contenders) {
        auto dec = submit_intent(
            c.intent,
            c.spec,
            account_equity,
            used_margin,
            est_margin_001,
            projected_margin_level,
            is_account_hedging,
            now_msc);
        results.emplace_back(c.strategy_id, std::move(dec));
    }

    return results;
}

bool MultiAgentScheduler::on_order_filled(
    std::int32_t strategy_id,
    std::int64_t client_order_id,
    std::int64_t position_id,
    double fill_price,
    double volume,
    std::int64_t now_msc) {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    if (states_[idx] != AgentScheduleState::SlotReserved) {
        return false;
    }

    states_[idx] = AgentScheduleState::ActiveInTrade;
    leases_[idx].state = AgentScheduleState::ActiveInTrade;
    leases_[idx].client_order_id = client_order_id;
    leases_[idx].position_id = position_id;
    leases_[idx].updated_ts_msc = now_msc;
    last_trade_ts_msc_[idx] = now_msc;

    // Apertura BotActivitySegment
    BotActivitySegment seg{};
    seg.segment_id = segment_id_seq_++;
    seg.pool = leases_[idx].pool;
    seg.strategy_id = strategy_id;
    seg.open_ts_msc = now_msc;
    seg.volume = volume;
    seg.entry_price = fill_price;
    seg.capital_at_open_eur = leases_[idx].capital_frozen_eur;
    seg.is_open = true;
    active_segments_[idx] = seg;

    return true;
}

void MultiAgentScheduler::on_order_rejected(
    std::int32_t strategy_id,
    std::string_view reason,
    std::int64_t now_msc) {
    (void)reason;
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    if (states_[idx] == AgentScheduleState::SlotReserved) {
        QuarantineReason qr = QuarantineReason::None;
        (void)ledger_.release_lease(leases_[idx], "", 0, 0.0, 0, now_msc, qr);
        states_[idx] = AgentScheduleState::ArmedWaiting;
        leases_[idx].state = AgentScheduleState::ArmedWaiting;
        leases_[idx].client_order_id = 0;
        leases_[idx].position_id = 0;
        leases_[idx].updated_ts_msc = now_msc;
        active_segments_[idx].reset();

        if (policy_ == SuspensionPolicy::StrictGlobalSuspend) {
            update_strict_suspension_state();
        }
    }
}

void MultiAgentScheduler::on_order_unknown(
    std::int32_t strategy_id,
    std::string_view reason,
    std::int64_t now_msc) {
    (void)reason;
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);
    states_[idx] = AgentScheduleState::LockedUnknown;
    leases_[idx].state = AgentScheduleState::LockedUnknown;
    leases_[idx].updated_ts_msc = now_msc;
}

void MultiAgentScheduler::on_trade_closed(
    std::int32_t strategy_id,
    std::int64_t position_id,
    double gross_pnl,
    double commission,
    double swap,
    double net_pnl,
    double exit_price,
    std::string_view close_reason,
    std::int64_t now_msc,
    std::int64_t cooldown_duration_msc) {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t idx = agent_index(strategy_id);

    std::int64_t open_ts = now_msc;
    double cap_at_open = leases_[idx].capital_frozen_eur;

    // Chiusura BotActivitySegment
    if (active_segments_[idx].has_value()) {
        auto seg = *active_segments_[idx];
        seg.close_ts_msc = now_msc;
        seg.exit_price = exit_price;
        seg.gross_pnl = gross_pnl;
        seg.commission = commission;
        seg.swap = swap;
        seg.net_pnl = net_pnl;
        seg.is_open = false;
        open_ts = seg.open_ts_msc;
        cap_at_open = seg.capital_at_open_eur;
        const auto len = std::min(seg.close_reason.size() - 1, close_reason.size());
        for (std::size_t c = 0; c < len; ++c) {
            seg.close_reason[c] = close_reason[c];
        }
        seg.close_reason[len] = '\0';
        completed_segments_.push_back(seg);
        active_segments_[idx].reset();
    }

    QuarantineReason qr = QuarantineReason::None;
    (void)ledger_.release_lease(leases_[idx], "", 0, net_pnl, position_id, now_msc, qr);

    last_lease_release_msc_[idx] = now_msc;
    last_trade_ts_msc_[idx] = now_msc;

    const bool is_sl = (net_pnl < 0.0) || (close_reason.find("SL") != std::string_view::npos);
    evaluator_.record_trade(
        strategy_id,
        net_pnl,
        gross_pnl,
        commission,
        swap,
        cap_at_open,
        open_ts,
        now_msc,
        is_sl);

    const double current_Ci = ledger_.get_capital(pools_[idx], strategy_id);
    evaluator_.recalculate_metrics(strategy_id, current_Ci, maturities_[idx]);

    // Promotion gate evaluation
    if (maturities_[idx] == AgentMaturityState::DemoProbation) {
        std::string dummy;
        if (evaluator_.evaluate_promotion_gate(strategy_id, dummy)) {
            maturities_[idx] = AgentMaturityState::PromotionReady;
            evaluator_.recalculate_metrics(strategy_id, current_Ci, maturities_[idx]);
        }
    }

    // Auto-Demotion evaluation
    const auto auto_demote = evaluator_.evaluate_auto_demotion(pools_[idx], strategy_id, current_Ci);
    if (auto_demote.has_value() && qr == QuarantineReason::None) {
        qr = *auto_demote;
    }

    evaluator_.recalculate_all_ranks();
    const auto m = evaluator_.get_metrics(strategy_id);
    efficiency_scores_[idx] = m.efficiency_score;
    efficiency_ranks_[idx] = m.efficiency_rank;
    buckets_[idx] = m.bucket;

    if (qr != QuarantineReason::None) {
        states_[idx] = AgentScheduleState::Quarantined;
        quarantine_reasons_[idx] = qr;
        leases_[idx].state = AgentScheduleState::Quarantined;
        maturities_[idx] = (pools_[idx] == PoolId::Live) ? AgentMaturityState::Retired : AgentMaturityState::Quarantined;
        buckets_[idx] = 2; // QUARANTINED
    } else {
        states_[idx] = AgentScheduleState::Cooldown;
        leases_[idx].state = AgentScheduleState::Cooldown;
        cooldown_until_msc_[idx] = now_msc + cooldown_duration_msc;
    }

    if (policy_ == SuspensionPolicy::StrictGlobalSuspend) {
        update_strict_suspension_state();
    }
}

void MultiAgentScheduler::on_timer(std::int64_t now_msc) noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::int64_t lease_timeout_msc = static_cast<std::int64_t>(sched_cfg_.lease_timeout_sec) * 1000;

    for (std::size_t i = 0; i < kMaxAgents; ++i) {
        // 1. Timeout Lease in SlotReserved
        if (states_[i] == AgentScheduleState::SlotReserved) {
            if (now_msc - leases_[i].updated_ts_msc >= lease_timeout_msc) {
                QuarantineReason qr = QuarantineReason::None;
                (void)ledger_.release_lease(leases_[i], "", 0, 0.0, 0, now_msc, qr);
                states_[i] = AgentScheduleState::ArmedWaiting;
                leases_[i].state = AgentScheduleState::ArmedWaiting;
                leases_[i].client_order_id = 0;
                leases_[i].position_id = 0;
                leases_[i].updated_ts_msc = now_msc;
                active_segments_[i].reset();
            }
        }
        // 2. Scadenza Cooldown
        else if (states_[i] == AgentScheduleState::Cooldown) {
            if (now_msc >= cooldown_until_msc_[i]) {
                states_[i] = AgentScheduleState::ArmedWaiting;
                leases_[i].state = AgentScheduleState::ArmedWaiting;
                cooldown_until_msc_[i] = 0;
            }
        }
    }

    if (policy_ == SuspensionPolicy::StrictGlobalSuspend) {
        update_strict_suspension_state();
    }
}

void MultiAgentScheduler::update_strict_suspension_state() noexcept {
    const double total_allocated = ledger_.get_total_allocated(PoolId::Demo);
    double min_waiting_capital = 999999.0;
    bool has_waiting = false;

    for (std::size_t i = 0; i < kMaxAgents; ++i) {
        if (pools_[i] == PoolId::Demo && states_[i] == AgentScheduleState::ArmedWaiting) {
            has_waiting = true;
            const double c = ledger_.get_capital(PoolId::Demo, static_cast<std::int32_t>(i + kMinStrategyId));
            if (c < min_waiting_capital) {
                min_waiting_capital = c;
            }
        }
    }

    if (!has_waiting) {
        // Nessun bot in attesa, verifica se ripristinare i sospesi da CapitalCap
        for (std::size_t i = 0; i < kMaxAgents; ++i) {
            if (pools_[i] == PoolId::Demo &&
                states_[i] == AgentScheduleState::SuspendedNoSlot &&
                suspend_reasons_[i] == SuspendReason::CapitalCap) {
                const double c = ledger_.get_capital(PoolId::Demo, static_cast<std::int32_t>(i + kMinStrategyId));
                if (total_allocated + c <= cap_cfg_.capital_cap_eur) {
                    states_[i] = AgentScheduleState::ArmedWaiting;
                    leases_[i].state = AgentScheduleState::ArmedWaiting;
                    suspend_reasons_[i] = SuspendReason::None;
                }
            }
        }
        return;
    }

    // Se la capienza residua non copre neppure il bot con capitale minimo -> sospendi tutti i waiting
    if (total_allocated + min_waiting_capital > cap_cfg_.capital_cap_eur) {
        for (std::size_t i = 0; i < kMaxAgents; ++i) {
            if (pools_[i] == PoolId::Demo && states_[i] == AgentScheduleState::ArmedWaiting) {
                states_[i] = AgentScheduleState::SuspendedNoSlot;
                leases_[i].state = AgentScheduleState::SuspendedNoSlot;
                suspend_reasons_[i] = SuspendReason::CapitalCap;
            }
        }
    } else {
        // Capienza rientrata -> ripristina eventuali sospesi
        for (std::size_t i = 0; i < kMaxAgents; ++i) {
            if (pools_[i] == PoolId::Demo &&
                states_[i] == AgentScheduleState::SuspendedNoSlot &&
                suspend_reasons_[i] == SuspendReason::CapitalCap) {
                states_[i] = AgentScheduleState::ArmedWaiting;
                leases_[i].state = AgentScheduleState::ArmedWaiting;
                suspend_reasons_[i] = SuspendReason::None;
            }
        }
    }
}

void MultiAgentScheduler::reconcile_positions(
    PoolId pool,
    const std::vector<cpp_terminal::protocol::OpenPositionInfo>& active_positions,
    std::int64_t now_msc) {
    std::lock_guard<std::mutex> lock(mutex_);

    // 1. Mappa posizioni attive per strategy_id
    std::map<std::int32_t, const cpp_terminal::protocol::OpenPositionInfo*> active_map;
    for (const auto& pos : active_positions) {
        const auto sid = static_cast<std::int32_t>(pos.magic & 0x3FF);
        if (sid >= kMinStrategyId && sid <= kMaxStrategyId) {
            active_map[sid] = &pos;
        }
    }

    // 2. Allineamento con lo stato FSM dello scheduler
    for (std::size_t i = 0; i < kMaxAgents; ++i) {
        const std::int32_t sid = static_cast<std::int32_t>(i + kMinStrategyId);
        if (pools_[i] != pool) {
            continue;
        }

        const auto it = active_map.find(sid);
        if (it != active_map.end()) {
            // Posizione presente su MT5
            const auto* pos = it->second;
            states_[i] = AgentScheduleState::ActiveInTrade;
            leases_[i].state = AgentScheduleState::ActiveInTrade;
            leases_[i].position_id = (pos->position_id > 0) ? pos->position_id : pos->ticket;
            leases_[i].capital_frozen_eur = ledger_.get_capital(pool, sid);
            leases_[i].updated_ts_msc = now_msc;
            last_trade_ts_msc_[i] = now_msc;
        } else {
            // Nessuna posizione attiva su MT5 per questo strategy_id
            if (states_[i] == AgentScheduleState::ActiveInTrade || states_[i] == AgentScheduleState::SlotReserved) {
                QuarantineReason qr = QuarantineReason::None;
                (void)ledger_.release_lease(leases_[i], "", 0, 0.0, 0, now_msc, qr);
                states_[i] = AgentScheduleState::ArmedWaiting;
                leases_[i].state = AgentScheduleState::ArmedWaiting;
                leases_[i].client_order_id = 0;
                leases_[i].position_id = 0;
                leases_[i].updated_ts_msc = now_msc;
                active_segments_[i].reset();
            }
        }
    }
}

void MultiAgentScheduler::update_sentiment(const SentimentSnapshot& snapshot) {
    std::lock_guard<std::mutex> lock(mutex_);
    sentiment_cache_[std::string(snapshot.scope.data())] = snapshot;
}

std::optional<SentimentSnapshot> MultiAgentScheduler::get_sentiment(std::string_view scope) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = sentiment_cache_.find(std::string(scope));
    if (it != sentiment_cache_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::uint64_t MultiAgentScheduler::compute_activity_hash() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    std::uint64_t h = kFnvOffsetBasis;
    for (const auto& seg : completed_segments_) {
        fnv1a_update_bytes(h, &seg.segment_id, sizeof(seg.segment_id));
        fnv1a_update_bytes(h, &seg.strategy_id, sizeof(seg.strategy_id));
        fnv1a_update_bytes(h, &seg.open_ts_msc, sizeof(seg.open_ts_msc));
        fnv1a_update_bytes(h, &seg.close_ts_msc, sizeof(seg.close_ts_msc));
        fnv1a_update_bytes(h, &seg.net_pnl, sizeof(seg.net_pnl));
        fnv1a_update_bytes(h, &seg.volume, sizeof(seg.volume));
    }
    return h;
}

} // namespace bot26::scheduler
