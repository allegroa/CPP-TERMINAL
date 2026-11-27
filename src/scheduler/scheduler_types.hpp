#pragma once

#include <cstdint>
#include <string_view>
#include <array>
#include <optional>

namespace bot26::scheduler {

// -----------------------------------------------------------------------------
// Costanti di Dominio (ALG-06 Sez. 2)
// -----------------------------------------------------------------------------
inline constexpr std::size_t   kMaxAgents          = 320;
inline constexpr std::int32_t  kMinStrategyId      = 101;
inline constexpr std::int32_t  kMaxStrategyId      = 399;
inline constexpr double        kDefaultBaseCapital = 1000.0;
inline constexpr double        kDefaultMinCapital  = 500.0;
inline constexpr double        kDefaultMaxCapital  = 3000.0;
inline constexpr double        kDefaultCapitalCap  = 100000.0;
inline constexpr double        kDefaultCcyCapPct   = 0.15; // 15% (15.000 EUR)
inline constexpr std::int32_t  kDefaultKMaxLive    = 3;
inline constexpr std::int64_t  kDefaultSentimentTtl = 900000; // 15 min (ms)

// -----------------------------------------------------------------------------
// Enumerazioni Canoniche (ALG-06 / ARC-02 / CTR-01)
// -----------------------------------------------------------------------------

/// Identificativo del Pool di Esecuzione
enum class PoolId : std::uint8_t {
    Demo = 0,
    Live = 1
};

/// 9 Stati Operativi FSM dell'Agent nello Scheduler
enum class AgentScheduleState : std::uint8_t {
    WarmingUp       = 0,
    ArmedWaiting    = 1,
    SlotReserved    = 2,
    ActiveInTrade   = 3,
    LockedUnknown   = 4,
    SuspendedNoSlot = 5,
    Cooldown        = 6,
    PausedManual    = 7,
    Quarantined     = 8
};

/// 6 Stati del Ciclo di Vita / Maturità dell'Agent
enum class AgentMaturityState : std::uint8_t {
    Candidate       = 0,
    DemoProbation   = 1,
    PromotionReady  = 2,
    LiveActive      = 3,
    Quarantined     = 4,
    Retired         = 5
};

/// Motivazione Sospensione (valorizzata in SuspendedNoSlot)
enum class SuspendReason : std::uint8_t {
    None              = 0,
    CapitalCap        = 1,
    CcyDirCap         = 2,
    MarginReal        = 3,
    KMaxLive          = 4,
    AccountNotHedging = 5
};

/// Causa di Auto-Quarantena o Quarantena Manuale
enum class QuarantineReason : std::uint8_t {
    None          = 0,
    ConsecutiveSl = 1,
    BotDrawdown   = 2,
    RollingPf     = 3,
    CapitalFloor  = 4,
    Manual        = 5
};

/// Politica di Gestione della Capacità Saturata
enum class SuspensionPolicy : std::uint8_t {
    StrictGlobalSuspend    = 0,
    PerBotCapitalAdmission = 1
};

/// Stato di Raggiungibilità del Nodo AI Cluster
enum class ClusterNodeState : std::uint8_t {
    Online   = 0,
    Degraded = 1,
    Offline  = 2
};

/// Modalità Ordinamento Timeline Dock
enum class TimelineSortMode : std::uint8_t {
    EfficiencyDesc = 0, // Default raccomandato
    PnlDesc        = 1,
    SymbolAsc      = 2,
    StateAsc       = 3,
    IdAsc          = 4
};

// -----------------------------------------------------------------------------
// Strutture Dati del Dominio Scheduler (Core Qt-free, Fixed-size)
// -----------------------------------------------------------------------------

/// Intento di Apertura generato da IStrategy
struct OpenIntent {
    std::int32_t          strategy_id{0};
    PoolId                pool{PoolId::Demo};
    std::array<char, 16>  symbol{};
    std::uint8_t          side{0}; // 0 = BUY, 1 = SELL
    double                sl_price{0.0};
    double                tp_price{0.0};
    double                rr_ratio{0.0};
    std::int64_t          signal_ts_msc{0};
};

/// Slot Lease Finanziario a 2-Fasi
struct SlotLease {
    PoolId              pool{PoolId::Demo};
    std::int32_t        strategy_id{0};
    std::int32_t        slot_index{-1};
    AgentScheduleState  state{AgentScheduleState::ArmedWaiting};
    double              capital_frozen_eur{0.0};
    std::int64_t        client_order_id{0};
    std::int64_t        position_id{0};
    double              reserved_margin_est{0.0};
    std::int64_t        updated_ts_msc{0};
};

/// Capitale Virtuale e Compounding per Bot
struct AgentCapital {
    PoolId        pool{PoolId::Demo};
    std::int32_t  strategy_id{0};
    double        capital_eur{kDefaultBaseCapital};
    double        net_pnl_cum{0.0};
    std::int64_t  last_deal_id{0};
    std::int64_t  last_update_ts_msc{0};
};

/// Metriche di Efficienza e Classificazione
struct AgentEfficiency {
    std::int32_t  strategy_id{0};
    std::int32_t  closed_trades{0};
    double        pf_net{0.0};
    double        sqn{0.0};
    double        net_pnl_norm_1000{0.0};
    double        max_dd_pct{0.0};
    double        efficiency_score{0.0};
    std::int32_t  efficiency_rank{0};
    std::uint8_t  bucket{0}; // 0=Top, 1=Mid, 2=Bottom, 3=ZeroTrades/Quarantine
};

/// Segmento di Attività Operativa per Timeline e DB
struct BotActivitySegment {
    std::int64_t          segment_id{0};
    PoolId                pool{PoolId::Demo};
    std::int32_t          strategy_id{0};
    std::int64_t          account_id{0};
    std::array<char, 16>  symbol{};
    std::uint8_t          side{0}; // 0 = BUY, 1 = SELL
    std::int64_t          open_ts_msc{0};
    std::int64_t          close_ts_msc{0};
    double                volume{0.0};
    double                entry_price{0.0};
    double                exit_price{0.0};
    double                gross_pnl{0.0};
    double                commission{0.0};
    double                swap{0.0};
    double                net_pnl{0.0};
    double                capital_at_open_eur{0.0};
    std::array<char, 32>  close_reason{};
    bool                  is_open{false};
};

/// Snapshot Sentiment prodotto dal nodo AI
struct SentimentSnapshot {
    std::array<char, 16>  scope{}; // es. "EUR", "USD", "EURUSD"
    double                score{0.0};      // [-1.0 .. +1.0]
    double                confidence{0.0}; // [0.0 .. 1.0]
    std::int64_t          ts_msc{0};
    std::array<char, 32>  model_version{};
    std::array<char, 32>  source{};
    std::int64_t          ttl_ms{kDefaultSentimentTtl};
    bool                  is_stale{false};
};

/// Stato di un Nodo Cluster AI-Link
struct ClusterNodeStatus {
    std::array<char, 32>  node_id{};
    std::array<char, 64>  host{}; // "192.168.1.109:11434"
    ClusterNodeState      state{ClusterNodeState::Offline};
    std::int64_t          last_heartbeat_ms{0};
    std::int64_t          rtt_us{0};
};

/// Snapshot dello Stato del Pool di Capitale
struct SchedulerPoolSnapshot {
    PoolId        pool{PoolId::Demo};
    double        capital_cap_eur{kDefaultCapitalCap};
    double        allocated_capital_eur{0.0};
    std::int32_t  active_slots{0};
    std::int32_t  max_slots{100};
    bool          capital_full{false};
    std::int64_t  ts_msc{0};
};

// -----------------------------------------------------------------------------
// Funzioni Helper Inline di Conversione Stringa (Zero allocazione)
// -----------------------------------------------------------------------------

[[nodiscard]] constexpr std::string_view to_string(PoolId p) noexcept {
    switch (p) {
        case PoolId::Demo: return "DEMO";
        case PoolId::Live: return "LIVE";
    }
    return "UNKNOWN";
}

[[nodiscard]] constexpr std::string_view to_string(AgentScheduleState s) noexcept {
    switch (s) {
        case AgentScheduleState::WarmingUp:       return "WARMING_UP";
        case AgentScheduleState::ArmedWaiting:    return "ARMED_WAITING";
        case AgentScheduleState::SlotReserved:    return "SLOT_RESERVED";
        case AgentScheduleState::ActiveInTrade:   return "ACTIVE_IN_TRADE";
        case AgentScheduleState::LockedUnknown:   return "LOCKED_UNKNOWN";
        case AgentScheduleState::SuspendedNoSlot: return "SUSPENDED_NO_SLOT";
        case AgentScheduleState::Cooldown:        return "COOLDOWN";
        case AgentScheduleState::PausedManual:    return "PAUSED_MANUAL";
        case AgentScheduleState::Quarantined:     return "QUARANTINED";
    }
    return "UNKNOWN";
}

[[nodiscard]] constexpr std::string_view to_string(AgentMaturityState m) noexcept {
    switch (m) {
        case AgentMaturityState::Candidate:      return "CANDIDATE";
        case AgentMaturityState::DemoProbation:  return "DEMO_PROBATION";
        case AgentMaturityState::PromotionReady: return "PROMOTION_READY";
        case AgentMaturityState::LiveActive:     return "LIVE_ACTIVE";
        case AgentMaturityState::Quarantined:    return "QUARANTINED";
        case AgentMaturityState::Retired:        return "RETIRED";
    }
    return "UNKNOWN";
}

[[nodiscard]] constexpr std::string_view to_string(SuspendReason r) noexcept {
    switch (r) {
        case SuspendReason::None:              return "NONE";
        case SuspendReason::CapitalCap:        return "CAPITAL_CAP";
        case SuspendReason::CcyDirCap:         return "CCY_DIR_CAP";
        case SuspendReason::MarginReal:        return "MARGIN_REAL";
        case SuspendReason::KMaxLive:          return "K_MAX_LIVE";
        case SuspendReason::AccountNotHedging: return "ACCOUNT_NOT_HEDGING";
    }
    return "UNKNOWN";
}

[[nodiscard]] constexpr std::string_view to_string(QuarantineReason q) noexcept {
    switch (q) {
        case QuarantineReason::None:          return "NONE";
        case QuarantineReason::ConsecutiveSl: return "CONSECUTIVE_SL";
        case QuarantineReason::BotDrawdown:   return "BOT_DRAWDOWN";
        case QuarantineReason::RollingPf:     return "ROLLING_PF";
        case QuarantineReason::CapitalFloor:  return "CAPITAL_FLOOR";
        case QuarantineReason::Manual:        return "MANUAL";
    }
    return "UNKNOWN";
}

[[nodiscard]] constexpr std::string_view to_string(ClusterNodeState s) noexcept {
    switch (s) {
        case ClusterNodeState::Online:   return "ONLINE";
        case ClusterNodeState::Degraded: return "DEGRADED";
        case ClusterNodeState::Offline:  return "OFFLINE";
    }
    return "UNKNOWN";
}

} // namespace bot26::scheduler
