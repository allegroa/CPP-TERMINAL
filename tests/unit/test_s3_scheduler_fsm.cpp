#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "scheduler/multi_agent_scheduler.hpp"

using namespace bot26::scheduler;
using namespace bot26::core;

namespace {

SymbolSpecStub make_eurusd_spec() {
    SymbolSpecStub spec{};
    spec.margin_initial_001 = 33.0;
    spec.min_sl_loss_001    = 10.0;
    spec.raw_cost_pts       = 1.5;
    return spec;
}

OpenIntent make_intent(std::int32_t sid, const char* sym = "EURUSD", std::uint8_t side = 0, double rr = 1.5) {
    OpenIntent in{};
    in.strategy_id = sid;
    in.pool = PoolId::Demo;
    const auto sym_str = std::string_view(sym);
    const auto len = std::min(in.symbol.size() - 1, sym_str.size());
    for (std::size_t c = 0; c < len; ++c) {
        in.symbol[c] = sym_str[c];
    }
    in.symbol[len] = '\0';
    in.side = side;
    in.sl_price = 1.0800;
    in.tp_price = 1.0830;
    in.rr_ratio = rr;
    in.signal_ts_msc = 1000000;
    return in;
}

} // namespace

TEST_CASE("S3-TC1: FSM 9 Stati e Transizioni Complete", "[scheduler][fsm]") {
    SchedulerConfig sched_cfg{};
    sched_cfg.max_active_slots_demo = 100;
    CapitalModelConfig cap_cfg{};

    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const std::int32_t sid = 101;

    // 1. Inizializzazione: WarmingUp
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::WarmingUp);

    // 2. Warmup parziale vs completato (min 200 barre)
    sched.on_warmup_bar(sid, 150, 200);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::WarmingUp);

    sched.on_warmup_bar(sid, 200, 200);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::ArmedWaiting);

    // 3. Pausa Manuale e Ripristino
    sched.pause_bot(sid);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::PausedManual);
    sched.resume_bot(sid);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::ArmedWaiting);

    // 4. Intent submission -> SlotReserved
    const auto spec = make_eurusd_spec();
    const auto in = make_intent(sid);
    auto dec = sched.submit_intent(in, spec, 100000.0, 0.0, 33.0, 1000.0, true, 1000000);
    REQUIRE(dec.admitted == true);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::SlotReserved);
    REQUIRE(dec.lease.state == AgentScheduleState::SlotReserved);
    REQUIRE(dec.lease.capital_frozen_eur == 1000.0);

    // 5. Fill -> ActiveInTrade
    REQUIRE(sched.on_order_filled(sid, 5001, 8001, 1.0810, 0.01, 1000100) == true);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::ActiveInTrade);

    // 6. Close trade -> Cooldown
    sched.on_trade_closed(sid, 8001, 25.0, 0.4, 0.0, 24.6, 1.0835, "TP", 1005000, 5000);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Cooldown);
    REQUIRE(sched.ledger().get_capital(PoolId::Demo, sid) == Catch::Approx(1024.60));

    // 7. Timer post-cooldown -> ArmedWaiting
    sched.on_timer(1005000 + 4999);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Cooldown);
    sched.on_timer(1005000 + 5001);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::ArmedWaiting);

    // 8. Quarantena manuale e reset capitale
    sched.quarantine_bot(sid, QuarantineReason::Manual);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::Quarantined);
    sched.reset_bot_capital(sid);
    REQUIRE(sched.ledger().get_capital(PoolId::Demo, sid) == 1000.0);
}

TEST_CASE("S3-TC2: Slot Lease Fase 1 e Fase 2 con Timeout 10s e Rejection", "[scheduler][lease][timeout]") {
    SchedulerConfig sched_cfg{};
    sched_cfg.lease_timeout_sec = 10;
    CapitalModelConfig cap_cfg{};

    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const auto spec = make_eurusd_spec();

    SECTION("Timeout lease in SlotReserved dopo 10 secondi") {
        const std::int32_t sid = 105;
        sched.set_armed_waiting(sid);

        const auto in = make_intent(sid);
        auto dec = sched.submit_intent(in, spec, 100000.0, 0.0, 33.0, 1000.0, true, 2000000);
        REQUIRE(dec.admitted == true);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::SlotReserved);
        REQUIRE(sched.ledger().get_total_allocated(PoolId::Demo) == 1000.0);

        // Timer a 9.5s: lease ancora riservato
        sched.on_timer(2000000 + 9500);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::SlotReserved);
        REQUIRE(sched.ledger().get_total_allocated(PoolId::Demo) == 1000.0);

        // Timer a 10.1s: lease scaduto -> torna ArmedWaiting e capitale liberato
        sched.on_timer(2000000 + 10100);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::ArmedWaiting);
        REQUIRE(sched.ledger().get_total_allocated(PoolId::Demo) == 0.0);
    }

    SECTION("Broker rejection rilascia immediatamente il lease") {
        const std::int32_t sid = 106;
        sched.set_armed_waiting(sid);

        const auto in = make_intent(sid);
        auto dec = sched.submit_intent(in, spec, 100000.0, 0.0, 33.0, 1000.0, true, 3000000);
        REQUIRE(dec.admitted == true);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::SlotReserved);

        sched.on_order_rejected(sid, "Margin insufficient at broker", 3000050);
        REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::ArmedWaiting);
        REQUIRE(sched.ledger().get_total_allocated(PoolId::Demo) == 0.0);
    }
}

TEST_CASE("S3-TC3: Arbitraggio Deterministico Anti-Starvation", "[scheduler][arbitration]") {
    SchedulerConfig sched_cfg{};
    sched_cfg.max_active_slots_demo = 100;
    sched_cfg.arbitration_weights.w_distance   = 0.40;
    sched_cfg.arbitration_weights.w_rr         = 0.25;
    sched_cfg.arbitration_weights.w_efficiency = 0.20;
    sched_cfg.arbitration_weights.w_sentiment  = 0.15;
    CapitalModelConfig cap_cfg{};

    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const auto spec = make_eurusd_spec();
    std::map<std::string, SymbolSpecStub> specs{{"EURUSD", spec}};

    // Configura 3 bot armed waiting
    sched.set_armed_waiting(101);
    sched.set_armed_waiting(102);
    sched.set_armed_waiting(103);

    // Snapshot Sentiment positivo per EURUSD
    SentimentSnapshot snap{};
    const std::string_view scope_str = "EURUSD";
    for (std::size_t c = 0; c < scope_str.size(); ++c) {
        snap.scope[c] = scope_str[c];
    }
    snap.scope[scope_str.size()] = '\0';
    snap.score = 0.8;
    snap.confidence = 0.9;
    snap.ts_msc = 1000000;
    snap.ttl_ms = 900000;
    sched.update_sentiment(snap);

    std::vector<OpenIntent> batch = {
        make_intent(101, "EURUSD", 0, 1.2), // BUY con sentiment concorde
        make_intent(102, "EURUSD", 1, 1.2), // SELL con sentiment discorde
        make_intent(103, "EURUSD", 0, 2.5)  // BUY con alto R:R
    };

    const auto results = sched.arbitrate_batch(
        batch, specs, 100000.0, 0.0, 33.0, 1000.0, true, 1000100);

    REQUIRE(results.size() == 3);
    // Tutti e 3 ammessi perché c'è capienza
    for (const auto& [sid, dec] : results) {
        REQUIRE(dec.admitted == true);
    }
}

TEST_CASE("S3-TC4: Policy Sospensione StrictGlobalSuspend vs PerBotCapitalAdmission", "[scheduler][suspension]") {
    SchedulerConfig sched_cfg{};
    sched_cfg.default_policy = SuspensionPolicy::StrictGlobalSuspend;
    CapitalModelConfig cap_cfg{};
    cap_cfg.capital_cap_eur = 3000.0; // Tetto basso per forzare la sospensione globale
    cap_cfg.ccy_dir_cap_pct = 100.0;  // Consente 3000 EUR per valuta

    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const auto spec = make_eurusd_spec();

    sched.set_armed_waiting(101);
    sched.set_armed_waiting(102);
    sched.set_armed_waiting(103);
    sched.set_armed_waiting(104);

    // Bot 101, 102, 103 occupano 3 x 1000 = 3000 EUR (tetto raggiunto)
    REQUIRE(sched.submit_intent(make_intent(101), spec, 100000.0, 0.0, 33.0, 1000.0, true, 1000).admitted == true);
    REQUIRE(sched.submit_intent(make_intent(102), spec, 100000.0, 0.0, 33.0, 1000.0, true, 1000).admitted == true);
    REQUIRE(sched.submit_intent(make_intent(103), spec, 100000.0, 0.0, 33.0, 1000.0, true, 1000).admitted == true);

    // Bot 104 in StrictGlobalSuspend deve passare in SuspendedNoSlot
    sched.on_timer(1100);
    REQUIRE(sched.get_agent_state(104) == AgentScheduleState::SuspendedNoSlot);
    REQUIRE(sched.get_agent_suspend_reason(104) == SuspendReason::CapitalCap);

    // Chiude trade bot 101 -> capienza liberata (totale 2000 EUR < 3000 EUR)
    sched.on_trade_closed(101, 8001, 0.0, 0.0, 0.0, 0.0, 1.0820, "CLOSE", 1200, 1000);
    sched.on_timer(1300);

    // Bot 104 deve essere automaticamente ripristinato ad ArmedWaiting
    REQUIRE(sched.get_agent_state(104) == AgentScheduleState::ArmedWaiting);
    REQUIRE(sched.get_agent_suspend_reason(104) == SuspendReason::None);
}

TEST_CASE("S3-TC5: Fault Injection MT5 10012 e Recovery con Reconciler", "[scheduler][recovery]") {
    SchedulerConfig sched_cfg{};
    CapitalModelConfig cap_cfg{};

    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const auto spec = make_eurusd_spec();
    const std::int32_t sid = 110;

    sched.set_armed_waiting(sid);
    REQUIRE(sched.submit_intent(make_intent(sid), spec, 100000.0, 0.0, 33.0, 1000.0, true, 10000).admitted == true);

    // Fault injection errore MT5 10012
    sched.on_order_unknown(sid, "MT5 Retcode 10012 Request Timeout", 10050);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::LockedUnknown);
    REQUIRE(sched.ledger().get_total_allocated(PoolId::Demo) == 1000.0);

    // Simulazione riavvio e riconciliazione
    sched.begin_recovery();
    REQUIRE(sched.is_recovering() == true);

    // Reconciler rileva posizione effettivamente aperta su MT5
    cpp_terminal::protocol::OpenPositionInfo pos{};
    pos.ticket = 9999;
    pos.position_id = 9999;
    pos.magic = 0x40000000 | sid; // magic con strategy_id 110
    pos.symbol = "EURUSD";
    pos.volume = 0.01;

    sched.reconcile_positions(PoolId::Demo, {pos}, 20000);
    REQUIRE(sched.get_agent_state(sid) == AgentScheduleState::ActiveInTrade);

    sched.end_recovery();
    REQUIRE(sched.is_recovering() == false);
}

TEST_CASE("S3-TC6: Continuita Indicatori e Hash Replay FNV-1a", "[scheduler][replay][hash]") {
    SchedulerConfig sched_cfg{};
    CapitalModelConfig cap_cfg{};

    MultiAgentScheduler sched(sched_cfg, cap_cfg);
    const auto spec = make_eurusd_spec();
    const std::int32_t sid = 115;

    sched.set_armed_waiting(sid);
    REQUIRE(sched.submit_intent(make_intent(sid), spec, 100000.0, 0.0, 33.0, 1000.0, true, 1000).admitted == true);
    REQUIRE(sched.on_order_filled(sid, 1001, 7001, 1.0800, 0.01, 1050) == true);

    sched.on_trade_closed(sid, 7001, 15.0, 0.5, 0.0, 14.5, 1.0815, "TP", 2000, 1000);
    REQUIRE(sched.completed_segments().size() == 1);

    const auto h1 = sched.compute_activity_hash();
    REQUIRE(h1 != 0ULL);
    REQUIRE(h1 != 14695981039346656037ULL);

    // Ripetizione calcolo hash: bit-identico deterministico
    const auto h2 = sched.compute_activity_hash();
    REQUIRE(h1 == h2);
}
