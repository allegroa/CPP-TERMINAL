#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "scheduler/capital_ledger.hpp"
#include "scheduler/universe_selector.hpp"

using namespace bot26::scheduler;
using namespace bot26::core;

TEST_CASE("S2-TC1: Compounding e Invariante Capitale durante Lease", "[scheduler][capital]") {
    CapitalModelConfig cap_cfg{};
    cap_cfg.bot_capital_base_eur = 1000.0;
    cap_cfg.capital_cap_eur = 100000.0;
    cap_cfg.capital_min_eur = 500.0;
    cap_cfg.capital_max_eur = 3000.0;
    cap_cfg.risk_per_trade_pct = 1.0;
    cap_cfg.ccy_dir_cap_pct = 15.0;

    SchedulerConfig sched_cfg{};
    sched_cfg.max_active_slots_demo = 100;

    CapitalLedger ledger(cap_cfg, sched_cfg);

    const std::int32_t bot_id = 105;
    REQUIRE(ledger.get_capital(PoolId::Demo, bot_id) == 1000.0);

    SlotLease lease{};
    lease.pool = PoolId::Demo;
    lease.strategy_id = bot_id;
    lease.capital_frozen_eur = ledger.get_capital(PoolId::Demo, bot_id);

    REQUIRE(ledger.allocate_lease(lease, "EURUSD", 0, 1001, 5001, 33.0, 10000) == true);
    REQUIRE(lease.state == AgentScheduleState::SlotReserved);
    REQUIRE(lease.capital_frozen_eur == 1000.0);
    REQUIRE(ledger.get_total_allocated(PoolId::Demo) == 1000.0);

    // Trade 1 chiude in profitto netto +75.50 EUR
    QuarantineReason qr = QuarantineReason::None;
    REQUIRE(ledger.release_lease(lease, "EURUSD", 0, 75.50, 9001, 20000, qr) == true);
    REQUIRE(qr == QuarantineReason::None);
    REQUIRE(lease.state == AgentScheduleState::Cooldown);
    REQUIRE(ledger.get_total_allocated(PoolId::Demo) == 0.0);

    // Nuovo capitale compounding: 1000 + 75.50 = 1075.50 EUR
    REQUIRE(ledger.get_capital(PoolId::Demo, bot_id) == Catch::Approx(1075.50));

    // Trade 2: allocazione con nuovo C_i
    lease.capital_frozen_eur = ledger.get_capital(PoolId::Demo, bot_id);
    REQUIRE(ledger.allocate_lease(lease, "EURUSD", 0, 1002, 5002, 33.0, 30000) == true);
    REQUIRE(lease.capital_frozen_eur == Catch::Approx(1075.50));
    REQUIRE(ledger.get_total_allocated(PoolId::Demo) == Catch::Approx(1075.50));

    // Trade 2 chiude a +2000.0 EUR -> clamp al tetto C_max = 3000.0 EUR
    REQUIRE(ledger.release_lease(lease, "EURUSD", 0, 2000.0, 9002, 40000, qr) == true);
    REQUIRE(ledger.get_capital(PoolId::Demo, bot_id) == 3000.0);
}

TEST_CASE("S2-TC2: Pavimento Capitale (500 EUR), Auto-Quarantena e Reset", "[scheduler][capital][floor]") {
    CapitalModelConfig cap_cfg{};
    cap_cfg.bot_capital_base_eur = 1000.0;
    cap_cfg.capital_min_eur = 500.0;

    SchedulerConfig sched_cfg{};
    CapitalLedger ledger(cap_cfg, sched_cfg);

    const std::int32_t bot_id = 110;
    SlotLease lease{};
    lease.pool = PoolId::Demo;
    lease.strategy_id = bot_id;
    lease.capital_frozen_eur = ledger.get_capital(PoolId::Demo, bot_id);

    REQUIRE(ledger.allocate_lease(lease, "GBPUSD", 0, 2001, 6001, 33.0, 10000) == true);

    // Perdita netta pesante: -550 EUR (capitale scende a 450 EUR < 500 EUR)
    QuarantineReason qr = QuarantineReason::None;
    REQUIRE(ledger.release_lease(lease, "GBPUSD", 0, -550.0, 9101, 20000, qr) == true);
    REQUIRE(qr == QuarantineReason::CapitalFloor);
    REQUIRE(lease.state == AgentScheduleState::Quarantined);
    REQUIRE(ledger.get_capital(PoolId::Demo, bot_id) == 450.0);

    // Reset manuale operatore CMD-28
    ledger.reset_capital(PoolId::Demo, bot_id);
    REQUIRE(ledger.get_capital(PoolId::Demo, bot_id) == 1000.0);
    const auto ac = ledger.get_agent_capital(PoolId::Demo, bot_id);
    REQUIRE(ac.net_pnl_cum == 0.0);
}

TEST_CASE("S2-TC3: Cap Valuta/Direzione G8 (15% = 15.000 EUR)", "[scheduler][ccy_cap]") {
    CapitalModelConfig cap_cfg{};
    cap_cfg.capital_cap_eur = 100000.0;
    cap_cfg.ccy_dir_cap_pct = 15.0; // 15.000 EUR

    SchedulerConfig sched_cfg{};
    sched_cfg.max_active_slots_demo = 100;

    CapitalLedger ledger(cap_cfg, sched_cfg);
    REQUIRE(ledger.get_ccy_dir_cap() == 15000.0);

    // Alloca 15 bot su EURUSD BUY (1.000 EUR ciascuno) -> EUR LONG raggiunge 15.000 EUR
    for (std::int32_t id = 101; id <= 115; ++id) {
        SlotLease lease{};
        lease.pool = PoolId::Demo;
        lease.strategy_id = id;
        lease.capital_frozen_eur = 1000.0;
        REQUIRE(ledger.allocate_lease(lease, "EURUSD", 0, id, id * 10, 33.0, 1000) == true);
    }

    const int eur_idx = CapitalLedger::parse_currency("EUR");
    REQUIRE(ledger.get_ccy_exposure(static_cast<std::uint8_t>(eur_idx), 0) == 15000.0);

    // Il 16° bot che tenta BUY EURUSD (EUR LONG) deve essere rifiutato per CcyDirCap
    const auto can_buy = ledger.can_allocate(PoolId::Demo, 116, "EURUSD", 0, 1000.0);
    REQUIRE(can_buy == AllocationResult::RejectedCcyDirCap);

    // Ma un SELL EURUSD (EUR SHORT, USD LONG) è accettato perché non aumenta EUR LONG
    const auto can_sell = ledger.can_allocate(PoolId::Demo, 116, "EURUSD", 1, 1000.0);
    REQUIRE(can_sell == AllocationResult::Success);
}

TEST_CASE("S2-TC4: Calcolo Sizing a Step e Scarto Volume Minimo", "[scheduler][sizing]") {
    CapitalModelConfig cap_cfg{};
    cap_cfg.risk_per_trade_pct = 1.0; // 1% di 1000 = 10 EUR

    SchedulerConfig sched_cfg{};
    CapitalLedger ledger(cap_cfg, sched_cfg);

    SECTION("Sizing normale valido") {
        // loss_per_lot = 500 EUR -> raw = 10 / 500 = 0.02
        const auto res = ledger.calculate_sizing(1000.0, 500.0, 0.01, 0.01, 10.0);
        REQUIRE(res.valid == true);
        REQUIRE(res.lots == Catch::Approx(0.02));
        REQUIRE(res.risk_money == Catch::Approx(10.0));
    }

    SECTION("Scarto per lotto inferiore al minimo (LOT_BELOW_MIN)") {
        // loss_per_lot = 2000 EUR -> raw = 10 / 2000 = 0.005 < 0.01
        const auto res = ledger.calculate_sizing(1000.0, 2000.0, 0.01, 0.01, 10.0);
        REQUIRE(res.valid == false);
        REQUIRE(res.lots == 0.0);
    }
}

TEST_CASE("S2-TC5: UniverseSelector 20 Coppie FX-G8 e Regola U1 GBPAUD", "[universe][selector]") {
    SECTION("Verifica appartenenza 20 coppie canoniche") {
        REQUIRE(UniverseSelector::is_fx_g8_pair("EURUSD") == true);
        REQUIRE(UniverseSelector::is_fx_g8_pair("GBPAUD") == true);
        REQUIRE(UniverseSelector::is_fx_g8_pair("NZDJPY") == true);
        REQUIRE(UniverseSelector::is_fx_g8_pair("BTCUSD") == false);
        REQUIRE(UniverseSelector::is_fx_g8_pair("XAUUSD") == false);
    }

    SymbolSpecStub spec{};
    spec.margin_initial_001 = 45.0; // 45 EUR
    spec.min_sl_loss_001 = 8.0;     // 8 EUR
    spec.raw_cost_pts = 2.0;        // 2 pts

    SECTION("Coppia non appartenente all'universo") {
        const auto res = UniverseSelector::evaluate_pair("XAUUSD", 1000.0, spec, 50.0);
        REQUIRE(res == PairAdmissibility::RejectedUnknownPair);
    }

    SECTION("Regola U1: Filtro speciale GBPAUD") {
        // Con C_i = 1000 EUR (< 1075 EUR) -> Rifiutato
        const auto res_low = UniverseSelector::evaluate_pair("GBPAUD", 1000.0, spec, 50.0);
        REQUIRE(res_low == PairAdmissibility::RejectedGbpAudCondition);

        // Con C_i = 1080 EUR (>= 1075 EUR) -> Ammissibile
        const auto res_ok = UniverseSelector::evaluate_pair("GBPAUD", 1080.0, spec, 50.0);
        REQUIRE(res_ok == PairAdmissibility::Admissible);
    }

    SECTION("Regola U2: Margine eccedente 5.5% C_i") {
        spec.margin_initial_001 = 60.0; // 60 EUR > 5.5% di 1000 (55 EUR)
        const auto res = UniverseSelector::evaluate_pair("EURUSD", 1000.0, spec, 50.0);
        REQUIRE(res == PairAdmissibility::RejectedMarginExceeded);
    }

    SECTION("Regola U3: Min SL eccedente 1.0% C_i") {
        spec.margin_initial_001 = 40.0;
        spec.min_sl_loss_001 = 15.0; // 15 EUR > 1% di 1000 (10 EUR)
        const auto res = UniverseSelector::evaluate_pair("EURUSD", 1000.0, spec, 50.0);
        REQUIRE(res == PairAdmissibility::RejectedMinSlExceeded);
    }

    SECTION("Regola U4: Costo RAW eccedente 20% del TP") {
        spec.margin_initial_001 = 40.0;
        spec.min_sl_loss_001 = 8.0;
        spec.raw_cost_pts = 15.0; // 15 pts su TP di 50 pts = 30% > 20%
        const auto res = UniverseSelector::evaluate_pair("EURUSD", 1000.0, spec, 50.0);
        REQUIRE(res == PairAdmissibility::RejectedRawCostRatio);
    }
}
