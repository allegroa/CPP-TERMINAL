#include "scheduler/capital_ledger.hpp"
#include <algorithm>

namespace bot26::scheduler {

CapitalLedger::CapitalLedger(const bot26::core::CapitalModelConfig& cfg,
                             const bot26::core::SchedulerConfig& sched_cfg)
    : cfg_(cfg), sched_cfg_(sched_cfg) {
    for (std::size_t i = 0; i < demo_capitals_.size(); ++i) {
        demo_capitals_[i].pool = PoolId::Demo;
        demo_capitals_[i].strategy_id = static_cast<std::int32_t>(i + kMinStrategyId);
        demo_capitals_[i].capital_eur = cfg_.bot_capital_base_eur;
        demo_capitals_[i].net_pnl_cum = 0.0;
        demo_capitals_[i].last_deal_id = 0;
        demo_capitals_[i].last_update_ts_msc = 0;
    }
}

int CapitalLedger::parse_currency(std::string_view ccy) noexcept {
    if (ccy == "EUR") return 0;
    if (ccy == "USD") return 1;
    if (ccy == "GBP") return 2;
    if (ccy == "JPY") return 3;
    if (ccy == "AUD") return 4;
    if (ccy == "CAD") return 5;
    if (ccy == "CHF") return 6;
    if (ccy == "NZD") return 7;
    return -1;
}

bool CapitalLedger::extract_pair_currencies(std::string_view symbol, int& out_base, int& out_quote) noexcept {
    if (symbol.size() < 6) {
        return false;
    }
    out_base = parse_currency(symbol.substr(0, 3));
    out_quote = parse_currency(symbol.substr(3, 3));
    return (out_base >= 0 && out_quote >= 0);
}

double CapitalLedger::get_capital(PoolId pool, std::int32_t strategy_id) const noexcept {
    if (pool == PoolId::Live) {
        // Live non eredita né usa C_i Demo (D15)
        return 0.0;
    }
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return 0.0;
    }
    return demo_capitals_[agent_index(strategy_id)].capital_eur;
}

AgentCapital CapitalLedger::get_agent_capital(PoolId pool, std::int32_t strategy_id) const noexcept {
    (void)pool;
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return AgentCapital{};
    }
    return demo_capitals_[agent_index(strategy_id)];
}

double CapitalLedger::get_total_allocated(PoolId pool) const noexcept {
    return (pool == PoolId::Demo) ? total_allocated_demo_ : 0.0;
}

double CapitalLedger::get_ccy_exposure(std::uint8_t ccy_idx, std::uint8_t dir_idx) const noexcept {
    if (ccy_idx >= 8 || dir_idx >= 2) {
        return 0.0;
    }
    return ccy_exposure_[ccy_idx][dir_idx];
}

double CapitalLedger::get_ccy_dir_cap() const noexcept {
    return (cfg_.ccy_dir_cap_pct / 100.0) * cfg_.capital_cap_eur;
}

std::int32_t CapitalLedger::get_active_slots(PoolId pool) const noexcept {
    return (pool == PoolId::Demo) ? active_slots_demo_ : active_slots_live_;
}

void CapitalLedger::reset_capital(PoolId pool, std::int32_t strategy_id) noexcept {
    if (pool != PoolId::Demo || strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return;
    }
    auto& cap = demo_capitals_[agent_index(strategy_id)];
    cap.capital_eur = cfg_.bot_capital_base_eur;
    cap.net_pnl_cum = 0.0;
    cap.last_deal_id = 0;
}

SizingResult CapitalLedger::calculate_sizing(double C_i, double loss_per_lot_at_sl,
                                             double vol_min, double vol_step, double vol_max) const noexcept {
    SizingResult res{};
    if (C_i <= 0.0 || loss_per_lot_at_sl <= 0.0 || vol_step <= 0.0 || vol_min <= 0.0) {
        return res;
    }

    res.risk_money = (cfg_.risk_per_trade_pct / 100.0) * C_i;
    const double raw_lots = res.risk_money / loss_per_lot_at_sl;
    res.lots = std::floor(raw_lots / vol_step) * vol_step;

    if (res.lots < vol_min) {
        res.lots = 0.0;
        res.valid = false;
        return res;
    }

    if (res.lots > vol_max) {
        res.lots = vol_max;
    }

    res.valid = true;
    return res;
}

AllocationResult CapitalLedger::can_allocate(PoolId pool, std::int32_t strategy_id,
                                             std::string_view symbol, std::uint8_t side,
                                             double C_i) const noexcept {
    if (strategy_id < kMinStrategyId || strategy_id > kMaxStrategyId) {
        return AllocationResult::RejectedInvalidAgent;
    }

    if (pool == PoolId::Live) {
        if (active_slots_live_ >= sched_cfg_.k_max_live) {
            return AllocationResult::RejectedKMaxLive;
        }
        return AllocationResult::Success;
    }

    // Verifica pool DEMO
    if (active_slots_demo_ >= sched_cfg_.max_active_slots_demo) {
        return AllocationResult::RejectedCapitalCap;
    }

    // Capital Cap Gate aggregato (100.000 EUR)
    if (total_allocated_demo_ + C_i > cfg_.capital_cap_eur) {
        return AllocationResult::RejectedCapitalCap;
    }

    // Verifica Cap Valuta/Direzione G8 (15% = 15.000 EUR)
    int base_ccy = -1;
    int quote_ccy = -1;
    if (extract_pair_currencies(symbol, base_ccy, quote_ccy)) {
        const std::uint8_t dir_base = (side == 0) ? 0 : 1;  // BUY: Base LONG (0), SELL: Base SHORT (1)
        const std::uint8_t dir_quote = (side == 0) ? 1 : 0; // BUY: Quote SHORT (1), SELL: Quote LONG (0)

        const double ccy_cap = get_ccy_dir_cap();
        if (ccy_exposure_[base_ccy][dir_base] + C_i > ccy_cap) {
            return AllocationResult::RejectedCcyDirCap;
        }
        if (ccy_exposure_[quote_ccy][dir_quote] + C_i > ccy_cap) {
            return AllocationResult::RejectedCcyDirCap;
        }
    }

    return AllocationResult::Success;
}

bool CapitalLedger::allocate_lease(SlotLease& lease, std::string_view symbol, std::uint8_t side,
                                   std::int64_t client_order_id, std::int64_t position_id,
                                   double reserved_margin, std::int64_t now_msc) noexcept {
    const auto can_res = can_allocate(lease.pool, lease.strategy_id, symbol, side, lease.capital_frozen_eur);
    if (can_res != AllocationResult::Success) {
        return false;
    }

    if (lease.pool == PoolId::Demo) {
        total_allocated_demo_ += lease.capital_frozen_eur;
        active_slots_demo_++;

        int base_ccy = -1;
        int quote_ccy = -1;
        if (extract_pair_currencies(symbol, base_ccy, quote_ccy)) {
            const std::uint8_t dir_base = (side == 0) ? 0 : 1;
            const std::uint8_t dir_quote = (side == 0) ? 1 : 0;
            ccy_exposure_[base_ccy][dir_base] += lease.capital_frozen_eur;
            ccy_exposure_[quote_ccy][dir_quote] += lease.capital_frozen_eur;
        }
    } else {
        active_slots_live_++;
    }

    lease.state = AgentScheduleState::SlotReserved;
    lease.client_order_id = client_order_id;
    lease.position_id = position_id;
    lease.reserved_margin_est = reserved_margin;
    lease.updated_ts_msc = now_msc;

    return true;
}

bool CapitalLedger::release_lease(SlotLease& lease, std::string_view symbol, std::uint8_t side,
                                  double net_pnl, std::int64_t deal_id, std::int64_t now_msc,
                                  QuarantineReason& out_quarantine_reason) noexcept {
    out_quarantine_reason = QuarantineReason::None;

    if (lease.pool == PoolId::Demo) {
        total_allocated_demo_ = std::max(0.0, total_allocated_demo_ - lease.capital_frozen_eur);
        active_slots_demo_ = std::max(0, active_slots_demo_ - 1);

        int base_ccy = -1;
        int quote_ccy = -1;
        if (extract_pair_currencies(symbol, base_ccy, quote_ccy)) {
            const std::uint8_t dir_base = (side == 0) ? 0 : 1;
            const std::uint8_t dir_quote = (side == 0) ? 1 : 0;
            ccy_exposure_[base_ccy][dir_base] = std::max(0.0, ccy_exposure_[base_ccy][dir_base] - lease.capital_frozen_eur);
            ccy_exposure_[quote_ccy][dir_quote] = std::max(0.0, ccy_exposure_[quote_ccy][dir_quote] - lease.capital_frozen_eur);
        }

        // Aggiornamento di C_i esclusivamente alla chiusura netta reale
        if (lease.strategy_id >= kMinStrategyId && lease.strategy_id <= kMaxStrategyId) {
            auto& cap = demo_capitals_[agent_index(lease.strategy_id)];
            cap.net_pnl_cum += net_pnl;
            cap.last_deal_id = deal_id;
            cap.last_update_ts_msc = now_msc;

            const double raw_capital = cfg_.bot_capital_base_eur + cap.net_pnl_cum;
            cap.capital_eur = std::min(cfg_.capital_max_eur, raw_capital);

            // Pavimento C_i < C_min (500 EUR) -> auto-quarantena
            if (cap.capital_eur < cfg_.capital_min_eur) {
                out_quarantine_reason = QuarantineReason::CapitalFloor;
                lease.state = AgentScheduleState::Quarantined;
            } else {
                lease.state = AgentScheduleState::Cooldown;
            }
        }
    } else {
        active_slots_live_ = std::max(0, active_slots_live_ - 1);
        lease.state = AgentScheduleState::Cooldown;
    }

    lease.updated_ts_msc = now_msc;
    return true;
}

} // namespace bot26::scheduler
