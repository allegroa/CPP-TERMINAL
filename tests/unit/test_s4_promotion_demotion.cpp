#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "scheduler/multi_agent_scheduler.hpp"
#include "scheduler/promotion_evaluator.hpp"

#include <memory>
#include <vector>
#include <string>

using namespace bot26::scheduler;
using namespace bot26::core;

TEST_CASE("S4-TC1: Calcolo Esatto SQN ed Efficiency Score", "[scheduler][promotion][sqn]") {
    // 1. Verifica compute_sqn
    std::vector<double> empty_pnls;
    REQUIRE(PromotionEvaluator::compute_sqn(empty_pnls) == 0.0);

    std::vector<double> single_pnl = {10.0};
    REQUIRE(PromotionEvaluator::compute_sqn(single_pnl) == 0.0);

    std::vector<double> identical_pnls = {10.0, 10.0, 10.0};
    REQUIRE(PromotionEvaluator::compute_sqn(identical_pnls) == 0.0);

    // 10 trade campione
    // [10.0, -5.0, 15.0, -5.0, 20.0, -10.0, 10.0, -5.0, 15.0, 10.0]
    // Somma = 45.0, Media = 4.5, N = 10
    // Varianza campione = 76.222, Stdev = 8.7305
    // SQN = sqrt(10) * (4.5 / 8.7305) = 1.6317
    std::vector<double> sample_pnls = {10.0, -5.0, 15.0, -5.0, 20.0, -10.0, 10.0, -5.0, 15.0, 10.0};
    const double sqn = PromotionEvaluator::compute_sqn(sample_pnls);
    REQUIRE(sqn == Catch::Approx(1.632).margin(0.01));

    // 2. Verifica compute_efficiency_score
    // Caso zero trade: conf = 0, nessun trade -> score = 0.0
    const double score_zero = PromotionEvaluator::compute_efficiency_score(0.0, 0.0, 0.0, 0.0, 0);
    REQUIRE(score_zero == Catch::Approx(0.0));

    // Caso trade eccellenti (massimo teorico 100.0)
    // 30 trade, SQN >= 3.0 (s_sqn=1.0), PF >= 2.0 (s_pf=1.0), NetRet >= 100 (s_ret=1.0), DD=0.0
    const double score_max = PromotionEvaluator::compute_efficiency_score(3.0, 2.0, 100.0, 0.0, 30);
    REQUIRE(score_max == Catch::Approx(100.0));

    // Caso con penalita' di drawdown (max DD 6% -> p_dd = 1.0 -> -25 punti)
    const double score_with_dd = PromotionEvaluator::compute_efficiency_score(3.0, 2.0, 100.0, 6.0, 30);
    REQUIRE(score_with_dd == Catch::Approx(75.0));

    // Caso con confidenza parziale (15 trade -> conf = 0.5)
    const double score_half_conf = PromotionEvaluator::compute_efficiency_score(3.0, 2.0, 100.0, 0.0, 15);
    REQUIRE(score_half_conf == Catch::Approx(50.0));
}

TEST_CASE("S4-TC2: Deterministic Ranking su Bucket, Rank e Monotonia Epoch", "[scheduler][promotion][ranking]") {
    PromotionGateConfig gate_cfg{};
    AutoDemotionConfig  demotion_cfg{};
    CapitalModelConfig  cap_cfg{};

    PromotionEvaluator pe(gate_cfg, demotion_cfg, cap_cfg);
    const std::uint64_t initial_epoch = pe.rank_epoch();

    // Bot 101: 30 trade vincenti con varianza (score alto e SQN > 0)
    for (int i = 0; i < 30; ++i) {
        const double pnl = 15.0 + (i % 5) * 5.0; // 15, 20, 25, 30, 35
        pe.record_trade(101, pnl, pnl, 0.0, 0.0, 1000.0, 1000 + i * 100, 1000 + i * 100 + 50, false);
    }
    pe.recalculate_metrics(101, 1750.0, AgentMaturityState::DemoProbation);

    // Bot 102: 30 trade con profitto piu' modesto e una perdita
    for (int i = 0; i < 30; ++i) {
        const double pnl = (i == 0) ? -5.0 : 5.0;
        pe.record_trade(102, pnl, (pnl > 0.0 ? pnl : 0.0), 0.0, 0.0, 1000.0, 1000 + i * 100, 1000 + i * 100 + 50, (pnl < 0.0));
    }
    pe.recalculate_metrics(102, 1140.0, AgentMaturityState::DemoProbation);

    // Bot 103: 0 trade (NO_DATA)
    pe.recalculate_metrics(103, 1000.0, AgentMaturityState::DemoProbation);

    // Bot 104: Quarantinato (QUARANTINED)
    pe.recalculate_metrics(104, 1000.0, AgentMaturityState::Quarantined);

    pe.recalculate_all_ranks();
    REQUIRE(pe.rank_epoch() == initial_epoch + 1);

    const auto m101 = pe.get_metrics(101);
    const auto m102 = pe.get_metrics(102);
    const auto m103 = pe.get_metrics(103);
    const auto m104 = pe.get_metrics(104);

    // Bucket check
    REQUIRE(m101.bucket == 0); // RANKED
    REQUIRE(m102.bucket == 0); // RANKED
    REQUIRE(m103.bucket == 1); // NO_DATA
    REQUIRE(m104.bucket == 2); // QUARANTINED

    // Ranking deterministico: Bot 101 primo, Bot 102 secondo
    REQUIRE(m101.efficiency_rank == 1);
    REQUIRE(m102.efficiency_rank == 2);
    REQUIRE(m101.efficiency_score > m102.efficiency_score);

    // Bucket NO_DATA e QUARANTINED ricevono rank = 0
    REQUIRE(m103.efficiency_rank == 0);
    REQUIRE(m104.efficiency_rank == 0);

    // Ricalcolo: monotonia epoch
    pe.recalculate_all_ranks();
    REQUIRE(pe.rank_epoch() == initial_epoch + 2);
    REQUIRE(pe.get_metrics(101).efficiency_rank == 1);
    REQUIRE(pe.get_metrics(102).efficiency_rank == 2);
}

TEST_CASE("S4-TC3: Promotion Gate: Superamento dei 9 Criteri e Transizione PromotionReady", "[scheduler][promotion][gate_pass]") {
    SchedulerConfig sched_cfg{};
    CapitalModelConfig cap_cfg{};
    PromotionGateConfig gate_cfg{};
    gate_cfg.min_closed_trades = 30;
    gate_cfg.min_active_days = 14;
    gate_cfg.min_profit_factor = 1.20;
    gate_cfg.max_drawdown_pct = 6.0;
    gate_cfg.min_sqn = 1.5;
    gate_cfg.max_drift_vs_replay_pct = 1.0;
    gate_cfg.max_critical_errors = 0;
    gate_cfg.min_capital_eur = 1000.0;

    AutoDemotionConfig demotion_cfg{};

    MultiAgentScheduler sched(sched_cfg, cap_cfg, gate_cfg, demotion_cfg);
    const std::int32_t sid = 105;

    sched.set_armed_waiting(sid);
    REQUIRE(sched.get_agent_maturity(sid) == AgentMaturityState::DemoProbation);

    // Eseguiamo 30 trade vincenti e 5 trade perdenti distribuiti su 15 giorni solari
    // Gross profit = 30 * 20 = 600, Gross loss = 5 * 10 = 50 -> PF = 12.0 (> 1.20)
    // Drawdown ridotto (< 6.0%)
    const std::int64_t one_day_ms = 86400000LL;
    std::int64_t base_ts = 100000000LL;

    for (int i = 0; i < 35; ++i) {
        const std::int64_t ts = base_ts + (i % 15) * one_day_ms + i * 1000;
        const bool win = (i % 7 != 0); // 5 perdite, 30 vincite
        const double pnl = win ? 20.0 : -10.0;
        const double gross = win ? 20.0 : 0.0;

        sched.evaluator().record_trade(
            sid,
            pnl,
            gross,
            0.0,
            0.0,
            1000.0,
            ts,
            ts + 30000,
            !win);
    }

    sched.set_replay_drift(sid, 0.4); // <= 1.0%
    sched.recalculate_metrics(sid);

    std::string reason;
    const bool passed = sched.evaluator().evaluate_promotion_gate(sid, reason);
    REQUIRE(passed == true);

    // Esecuzione di un trade tramite MultiAgentScheduler::on_trade_closed per attivare il gate
    sched.on_trade_closed(sid, 9999, 20.0, 0.0, 0.0, 20.0, 1.0850, "TP", base_ts + 16 * one_day_ms);
    REQUIRE(sched.get_agent_maturity(sid) == AgentMaturityState::PromotionReady);
}

TEST_CASE("S4-TC4: Promotion Gate: Fallimento Singoli Criteri e Blocco Promozione", "[scheduler][promotion][gate_fail]") {
    PromotionGateConfig gate_cfg{};
    gate_cfg.min_closed_trades = 30;
    gate_cfg.min_active_days = 14;
    gate_cfg.min_profit_factor = 1.20;
    gate_cfg.max_drawdown_pct = 6.0;
    gate_cfg.min_sqn = 1.5;
    gate_cfg.max_drift_vs_replay_pct = 1.0;
    gate_cfg.max_critical_errors = 0;
    gate_cfg.min_capital_eur = 1000.0;

    AutoDemotionConfig demotion_cfg{};
    CapitalModelConfig cap_cfg{};

    // Helper per popolare trade base
    auto make_evaluator = [&](int trades, int days, double win_val, double loss_val, double drift, int errors) {
        auto pe = std::make_unique<PromotionEvaluator>(gate_cfg, demotion_cfg, cap_cfg);
        const std::int64_t one_day_ms = 86400000LL;
        const std::int64_t base_ts = 100000000LL;

        for (int i = 0; i < trades; ++i) {
            const std::int64_t ts = base_ts + (i % days) * one_day_ms + i * 500;
            const bool is_loss = (i % 2 == 1 && loss_val > 0.0);
            const double net = is_loss ? -loss_val : win_val;
            pe->record_trade(110, net, is_loss ? 0.0 : win_val, 0.0, 0.0, 1000.0, ts, ts + 100, is_loss);
        }
        if (drift > 0.0) {
            pe->set_replay_drift(110, drift);
        }
        for (int e = 0; e < errors; ++e) {
            pe->record_critical_error(110);
        }
        const auto m = pe->get_metrics(110);
        pe->recalculate_metrics(110, 1000.0 + m.net_pnl_cum, AgentMaturityState::DemoProbation);
        return pe;
    };

    std::string reason;

    // 1. Fallimento: Trade insufficienti (29 < 30)
    {
        auto pe = make_evaluator(29, 15, 20.0, 5.0, 0.2, 0);
        REQUIRE_FALSE(pe->evaluate_promotion_gate(110, reason));
        REQUIRE(reason.find("Trade chiusi insufficienti") != std::string::npos);
    }

    // 2. Fallimento: Giorni attivi insufficienti (10 < 14)
    {
        auto pe = make_evaluator(35, 10, 20.0, 5.0, 0.2, 0);
        REQUIRE_FALSE(pe->evaluate_promotion_gate(110, reason));
        REQUIRE(reason.find("Giorni attivi insufficienti") != std::string::npos);
    }

    // 3. Fallimento: Profit Factor insufficiente (PF < 1.20)
    {
        auto pe = make_evaluator(30, 15, 10.0, 9.5, 0.2, 0);
        REQUIRE_FALSE(pe->evaluate_promotion_gate(110, reason));
        REQUIRE(reason.find("Profit Factor") != std::string::npos);
    }

    // 4. Fallimento: Drawdown massimo superato (> 6.0%)
    {
        PromotionEvaluator pe(gate_cfg, demotion_cfg, cap_cfg);
        const std::int64_t one_day_ms = 86400000LL;
        // Portiamo il capitale in alto, poi grande perdita che crea >6% DD
        pe.record_trade(110, 300.0, 300.0, 0.0, 0.0, 1000.0, 1000, 2000, false); // Cap 1300
        for (int i = 0; i < 30; ++i) {
            const std::int64_t ts = 100000 + i * one_day_ms;
            pe.record_trade(110, 5.0, 5.0, 0.0, 0.0, 1300.0, ts, ts + 100, false);
        }
        // Drawdown > 6% da 1450 (87 EUR di perdita)
        pe.record_trade(110, -120.0, 0.0, 0.0, 0.0, 1450.0, 5000000, 5000100, true);
        pe.recalculate_metrics(110, 1330.0, AgentMaturityState::DemoProbation);

        REQUIRE_FALSE(pe.evaluate_promotion_gate(110, reason));
        REQUIRE(reason.find("Drawdown massimo superato") != std::string::npos);
    }

    // 5. Fallimento: Drift vs Replay superato (> 1.0%)
    {
        auto pe = make_evaluator(35, 15, 20.0, 5.0, 1.8, 0);
        REQUIRE_FALSE(pe->evaluate_promotion_gate(110, reason));
        REQUIRE(reason.find("Drift vs Replay L2 superato") != std::string::npos);
    }

    // 6. Fallimento: Errori critici di esecuzione (> 0)
    {
        auto pe = make_evaluator(35, 15, 20.0, 5.0, 0.2, 1);
        REQUIRE_FALSE(pe->evaluate_promotion_gate(110, reason));
        REQUIRE(reason.find("Errori critici di esecuzione presenti") != std::string::npos);
    }
}

TEST_CASE("S4-TC5: Auto-Demotion: 5 SL Demo, 3 SL Live, DD Demo/Live, Rolling PF e CapitalFloor", "[scheduler][promotion][auto_demotion]") {
    SchedulerConfig sched_cfg{};
    CapitalModelConfig cap_cfg{};
    PromotionGateConfig gate_cfg{};
    AutoDemotionConfig demotion_cfg{};
    demotion_cfg.consecutive_sl_limit = 5;
    demotion_cfg.max_bot_drawdown_pct = 6.0;
    demotion_cfg.rolling_20_pf_floor = 0.85;

    MultiAgentScheduler sched(sched_cfg, cap_cfg, gate_cfg, demotion_cfg);

    // 1. Consecutivi SL in Demo (5 SL)
    {
        const std::int32_t sid = 120;
        sched.set_armed_waiting(sid);
        for (int i = 0; i < 4; ++i) {
            sched.on_trade_closed(sid, 1000 + i, 0.0, 0.0, 0.0, -10.0, 1.0800, "SL", 100000 + i * 1000);
            REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Cooldown);
            sched.set_armed_waiting(sid);
        }
        // Il 5° SL deve innescare auto-demotion in quarantena
        sched.on_trade_closed(sid, 1005, 0.0, 0.0, 0.0, -10.0, 1.0800, "SL", 105000);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Quarantined);
        REQUIRE(sched.get_agent_quarantine_reason(sid) == QuarantineReason::ConsecutiveSl);
    }

    // 2. Consecutivi SL in Live (3 SL)
    {
        const std::int32_t sid = 121;
        // Simuliamo promozione a Live
        std::string err;
        sched.evaluator().recalculate_metrics(sid, 1000.0, AgentMaturityState::PromotionReady);
        REQUIRE(sched.promote_agent(sid, true, err) == true);
        REQUIRE(sched.get_agent_pool(sid) == PoolId::Live);

        sched.set_armed_waiting(sid);
        for (int i = 0; i < 2; ++i) {
            sched.on_trade_closed(sid, 2000 + i, 0.0, 0.0, 0.0, -10.0, 1.0800, "SL", 200000 + i * 1000);
            REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Cooldown);
            sched.set_armed_waiting(sid);
        }
        // Il 3° SL in Live deve innescare quarantena/ritiro
        sched.on_trade_closed(sid, 2003, 0.0, 0.0, 0.0, -10.0, 1.0800, "SL", 205000);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Quarantined);
        REQUIRE(sched.get_agent_quarantine_reason(sid) == QuarantineReason::ConsecutiveSl);
        REQUIRE(sched.get_agent_maturity(sid) == AgentMaturityState::Retired);
    }

    // 3. Drawdown in Demo (DD >= 6.0%)
    {
        const std::int32_t sid = 122;
        sched.set_armed_waiting(sid);
        // Trade positivo iniziale
        sched.on_trade_closed(sid, 3001, 100.0, 0.0, 0.0, 100.0, 1.0850, "TP", 300000); // Cap 1100
        sched.set_armed_waiting(sid);
        // Perdita di 70 EUR (> 6% di 1100 = 66 EUR)
        sched.on_trade_closed(sid, 3002, 0.0, 0.0, 0.0, -70.0, 1.0750, "SL", 305000);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Quarantined);
        REQUIRE(sched.get_agent_quarantine_reason(sid) == QuarantineReason::BotDrawdown);
    }

    // 4. Rolling 20 PF < 0.85
    {
        const std::int32_t sid = 123;
        sched.set_armed_waiting(sid);
        // Eseguiamo 20 trade alternati con perdite superiori ai guadagni (es. +8, -10 -> PF = 80/100 = 0.80 < 0.85)
        for (int i = 0; i < 20; ++i) {
            sched.set_armed_waiting(sid);
            const double pnl = (i % 2 == 0) ? 8.0 : -10.0;
            const char* reason = (i % 2 == 0) ? "TP" : "CLOSE";
            sched.on_trade_closed(sid, 4000 + i, (pnl > 0) ? pnl : 0.0, 0.0, 0.0, pnl, 1.0800, reason, 400000 + i * 1000);
        }
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Quarantined);
        REQUIRE(sched.get_agent_quarantine_reason(sid) == QuarantineReason::RollingPf);
    }

    // 5. Pavimento Capitale (CapitalFloor < 500 EUR in Demo)
    {
        const std::int32_t sid = 124;
        sched.set_armed_waiting(sid);
        // Perdita catastrofica che porta C_i < 500 EUR (es. -550 EUR da 1000)
        sched.on_trade_closed(sid, 5001, 0.0, 0.0, 0.0, -550.0, 1.0500, "SL", 500000);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Quarantined);
        REQUIRE(sched.get_agent_quarantine_reason(sid) == QuarantineReason::CapitalFloor);
    }
}

TEST_CASE("S4-TC6: Promozione Manuale CMD-27 e Vincolo R02_LIVE_LOCK", "[scheduler][promotion][cmd27]") {
    SchedulerConfig sched_cfg{};
    CapitalModelConfig cap_cfg{};
    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const std::int32_t sid = 130;

    std::string err;

    // 1. Tentativo di promozione quando il bot e' ancora in DemoProbation -> Rifiuto
    REQUIRE(sched.get_agent_maturity(sid) == AgentMaturityState::DemoProbation);
    REQUIRE_FALSE(sched.promote_agent(sid, true, err));
    REQUIRE(err.find("PROMOTION_READY") != std::string::npos);

    // 2. Transizione a PromotionReady
    sched.evaluator().recalculate_metrics(sid, 1200.0, AgentMaturityState::PromotionReady);

    // 3. Tentativo con R02_LIVE_LOCK bloccato (live_lock_unlocked = false) -> Rifiuto
    REQUIRE_FALSE(sched.promote_agent(sid, false, err));
    REQUIRE(err.find("R02_LIVE_LOCK") != std::string::npos);
    REQUIRE(sched.get_agent_pool(sid) == PoolId::Demo);

    // 4. Promozione autorizzata con R02_LIVE_LOCK sbloccato (live_lock_unlocked = true) -> Successo
    REQUIRE(sched.promote_agent(sid, true, err) == true);
    REQUIRE(err.empty());
    REQUIRE(sched.get_agent_pool(sid) == PoolId::Live);
    REQUIRE(sched.get_agent_maturity(sid) == AgentMaturityState::LiveActive);

    // 5. Verifica regola D15: Nessun riporto del capitale Demo virtuale al conto Live!
    REQUIRE(sched.ledger().get_capital(PoolId::Live, sid) == 0.0);
    REQUIRE(sched.ledger().get_capital(PoolId::Demo, sid) == 1000.0);
}
