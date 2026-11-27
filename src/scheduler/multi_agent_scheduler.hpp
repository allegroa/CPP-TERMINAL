#pragma once

#include "scheduler/scheduler_types.hpp"
#include "scheduler/capital_ledger.hpp"
#include "scheduler/universe_selector.hpp"
#include "scheduler/promotion_evaluator.hpp"
#include "core/config.hpp"
#include "protocol/messages.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bot26::scheduler {

/// Esito della valutazione ammissione intent nello scheduler
struct AdmissionDecision {
    bool                admitted{false};
    SuspendReason       suspend_reason{SuspendReason::None};
    std::string         reason_detail{};
    double              allocated_capital_eur{0.0};
    double              sized_lots{0.0};
    SlotLease           lease{};
};

/// Contendente ordinato per arbitraggio deterministico
struct ArbitratedContender {
    OpenIntent          intent;
    SymbolSpecStub      spec;
    double              score{0.0};
    std::int64_t        quantized_key{0};
    std::int64_t        last_trade_ts_msc{0};
    std::int32_t        strategy_id{0};
    double              sized_lots{0.0};
    double              C_i{0.0};
};

/// Scheduler Core Qt-Free per orchestrazione multi-bot su 20 coppie FX-G8
class MultiAgentScheduler {
public:
    MultiAgentScheduler(
        const bot26::core::SchedulerConfig& sched_cfg,
        const bot26::core::CapitalModelConfig& cap_cfg,
        const bot26::core::PromotionGateConfig& gate_cfg = bot26::core::PromotionGateConfig{},
        const bot26::core::AutoDemotionConfig& demotion_cfg = bot26::core::AutoDemotionConfig{});

    // -------------------------------------------------------------------------
    // Configurazione e Stato Globale
    // -------------------------------------------------------------------------
    [[nodiscard]] const bot26::core::SchedulerConfig& scheduler_config() const noexcept { return sched_cfg_; }
    [[nodiscard]] const bot26::core::CapitalModelConfig& capital_config() const noexcept { return cap_cfg_; }
    [[nodiscard]] const bot26::core::PromotionGateConfig& promotion_gate_config() const noexcept { return gate_cfg_; }
    [[nodiscard]] const bot26::core::AutoDemotionConfig& auto_demotion_config() const noexcept { return demotion_cfg_; }
    [[nodiscard]] const CapitalLedger& ledger() const noexcept { return ledger_; }
    [[nodiscard]] CapitalLedger& ledger() noexcept { return ledger_; }
    [[nodiscard]] const PromotionEvaluator& evaluator() const noexcept { return evaluator_; }
    [[nodiscard]] PromotionEvaluator& evaluator() noexcept { return evaluator_; }

    [[nodiscard]] SuspensionPolicy get_suspension_policy() const noexcept { return policy_; }
    void set_suspension_policy(SuspensionPolicy p) noexcept { policy_ = p; }

    [[nodiscard]] bool is_recovering() const noexcept { return recovering_; }
    void begin_recovery() noexcept { recovering_ = true; }
    void end_recovery() noexcept { recovering_ = false; }

    // -------------------------------------------------------------------------
    // Ispezione Stato Singolo Agent (FSM a 9 stati, ALG-06 Sez. 4.1)
    // -------------------------------------------------------------------------
    [[nodiscard]] AgentScheduleState get_agent_state(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] AgentMaturityState get_agent_maturity(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] PoolId             get_agent_pool(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] SuspendReason      get_agent_suspend_reason(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] QuarantineReason   get_agent_quarantine_reason(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] SlotLease          get_agent_lease(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] double             get_agent_efficiency_score(std::int32_t strategy_id) const noexcept;
    [[nodiscard]] std::int32_t       get_agent_efficiency_rank(std::int32_t strategy_id) const noexcept;

    // -------------------------------------------------------------------------
    // Controllo FSM e Transizioni del Bot
    // -------------------------------------------------------------------------
    void on_warmup_bar(std::int32_t strategy_id, std::size_t bars_fed, std::size_t min_warmup_bars = 200) noexcept;
    void set_armed_waiting(std::int32_t strategy_id) noexcept;
    void pause_bot(std::int32_t strategy_id) noexcept;
    void resume_bot(std::int32_t strategy_id) noexcept;
    void quarantine_bot(std::int32_t strategy_id, QuarantineReason reason) noexcept;
    void reset_bot_capital(std::int32_t strategy_id) noexcept;

    // -------------------------------------------------------------------------
    // Gestione Promozione e Demozione (CMD-27 / CMD-28)
    // -------------------------------------------------------------------------
    bool promote_agent(
        std::int32_t strategy_id,
        bool live_lock_unlocked,
        std::string& err_out);

    bool demote_agent(
        std::int32_t strategy_id,
        QuarantineReason reason,
        std::string& err_out);

    void record_critical_error(std::int32_t strategy_id) noexcept;
    void set_replay_drift(std::int32_t strategy_id, double drift_pct) noexcept;
    void recalculate_metrics(std::int32_t strategy_id) noexcept;

    // -------------------------------------------------------------------------
    // Fase 1: Sottomissione e Ammissione Intent (Capital-Cap Gate & Arbitraggio)
    // -------------------------------------------------------------------------
    [[nodiscard]] AdmissionDecision submit_intent(
        const OpenIntent& intent,
        const SymbolSpecStub& spec,
        double account_equity,
        double used_margin,
        double est_margin_001,
        double projected_margin_level,
        bool is_account_hedging,
        std::int64_t now_msc);

    [[nodiscard]] std::vector<std::pair<std::int32_t, AdmissionDecision>> arbitrate_batch(
        const std::vector<OpenIntent>& intents,
        const std::map<std::string, SymbolSpecStub>& specs,
        double account_equity,
        double used_margin,
        double est_margin_001,
        double projected_margin_level,
        bool is_account_hedging,
        std::int64_t now_msc);

    // -------------------------------------------------------------------------
    // Fase 2: Protocollo Slot Lease (Fill, Reject, Unknown, Close, Timeout)
    // -------------------------------------------------------------------------
    bool on_order_filled(
        std::int32_t strategy_id,
        std::int64_t client_order_id,
        std::int64_t position_id,
        double fill_price,
        double volume,
        std::int64_t now_msc);

    void on_order_rejected(
        std::int32_t strategy_id,
        std::string_view reason,
        std::int64_t now_msc);

    void on_order_unknown(
        std::int32_t strategy_id,
        std::string_view reason,
        std::int64_t now_msc);

    void on_trade_closed(
        std::int32_t strategy_id,
        std::int64_t position_id,
        double gross_pnl,
        double commission,
        double swap,
        double net_pnl,
        double exit_price,
        std::string_view close_reason,
        std::int64_t now_msc,
        std::int64_t cooldown_duration_msc = 60000);

    // Event Loop Timer / Tick (verifica timeout lease 10s e scadenza cooldown)
    void on_timer(std::int64_t now_msc) noexcept;

    // -------------------------------------------------------------------------
    // Ricostruzione e Recovery con Reconciler (ALG-06 Sez. 4.5)
    // -------------------------------------------------------------------------
    void reconcile_positions(
        PoolId pool,
        const std::vector<cpp_terminal::protocol::OpenPositionInfo>& active_positions,
        std::int64_t now_msc);

    // -------------------------------------------------------------------------
    // Sentiment Management (Node AI REST / Replay)
    // -------------------------------------------------------------------------
    void update_sentiment(const SentimentSnapshot& snapshot);
    [[nodiscard]] std::optional<SentimentSnapshot> get_sentiment(std::string_view scope) const;

    // -------------------------------------------------------------------------
    // Segmenti e Verifica Deterministica Replay (FNV-1a Hash 64-bit)
    // -------------------------------------------------------------------------
    [[nodiscard]] const std::vector<BotActivitySegment>& completed_segments() const noexcept {
        return completed_segments_;
    }
    [[nodiscard]] std::uint64_t compute_activity_hash() const noexcept;

private:
    [[nodiscard]] static std::size_t agent_index(std::int32_t strategy_id) noexcept {
        return static_cast<std::size_t>(strategy_id - kMinStrategyId);
    }

    [[nodiscard]] double calculate_arbitration_score(
        const OpenIntent& intent,
        double C_i,
        std::int64_t now_msc) const;

    void update_strict_suspension_state() noexcept;

    bot26::core::SchedulerConfig     sched_cfg_;
    bot26::core::CapitalModelConfig  cap_cfg_;
    bot26::core::PromotionGateConfig gate_cfg_;
    bot26::core::AutoDemotionConfig  demotion_cfg_;
    PromotionEvaluator               evaluator_;
    CapitalLedger                    ledger_;
    SuspensionPolicy                 policy_{SuspensionPolicy::StrictGlobalSuspend};
    bool                             recovering_{false};

    mutable std::mutex               mutex_;

    // Tabelle per-agent fixed-size a zero-allocazioni (ALG-06 Sez. 2)
    std::array<AgentScheduleState, kMaxAgents> states_{};
    std::array<AgentMaturityState, kMaxAgents> maturities_{};
    std::array<PoolId, kMaxAgents>             pools_{};
    std::array<SuspendReason, kMaxAgents>      suspend_reasons_{};
    std::array<QuarantineReason, kMaxAgents>   quarantine_reasons_{};
    std::array<std::int64_t, kMaxAgents>       last_lease_release_msc_{};
    std::array<std::int64_t, kMaxAgents>       last_trade_ts_msc_{};
    std::array<std::int64_t, kMaxAgents>       cooldown_until_msc_{};
    std::array<double, kMaxAgents>             efficiency_scores_{};
    std::array<std::int32_t, kMaxAgents>       efficiency_ranks_{};
    std::array<std::uint8_t, kMaxAgents>       buckets_{};
    std::array<SlotLease, kMaxAgents>          leases_{};
    std::array<std::optional<BotActivitySegment>, kMaxAgents> active_segments_{};

    // Audit e tracciamento
    std::vector<BotActivitySegment>            completed_segments_{};
    std::int64_t                               segment_id_seq_{1};
    std::map<std::string, SentimentSnapshot>   sentiment_cache_{};
};

} // namespace bot26::scheduler

namespace cpp_terminal::scheduler {
using MultiAgentScheduler = bot26::scheduler::MultiAgentScheduler;
using AdmissionDecision = bot26::scheduler::AdmissionDecision;
using ArbitratedContender = bot26::scheduler::ArbitratedContender;
}
