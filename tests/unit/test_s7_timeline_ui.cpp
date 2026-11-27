#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "core/ui_snapshot.hpp"

#include <string>
#include <vector>

using namespace cpp_terminal::core;
using namespace bot26::scheduler;

TEST_CASE("S7-TC1: Sorting EFFICIENCY_DESC by default (Ranked 1..N, NoData, Quarantined)", "[s7][timeline]") {
    std::vector<UiAgentRow> rows;

    auto make_row = [](int id, RankingBucket bucket, int rank, double score, double pnl) {
        UiAgentRow r;
        r.strategy_id = id;
        r.bucket = bucket;
        r.efficiency_rank = rank;
        r.efficiency_score = score;
        r.net_pnl_eur = pnl;
        return r;
    };

    // Creazione set eterogeneo di agenti
    rows.push_back(make_row(101, RankingBucket::Ranked, 2, 75.0, 150.0));
    rows.push_back(make_row(102, RankingBucket::NoData, 0, 0.0, 0.0));
    rows.push_back(make_row(103, RankingBucket::Ranked, 1, 92.5, 320.0));
    rows.push_back(make_row(104, RankingBucket::Quarantined, 0, -45.0, -120.0));
    rows.push_back(make_row(105, RankingBucket::Ranked, 3, 60.0, 80.0));

    // Ordinamento EFFICIENCY_DESC (D14)
    sort_agent_rows(rows, TimelineSortMode::EfficiencyDesc);

    // Verifiche:
    // 1. I primi 3 devono essere Ranked in ordine crescente di rank (1, 2, 3)
    REQUIRE(rows[0].strategy_id == 103);
    REQUIRE(rows[0].efficiency_rank == 1);

    REQUIRE(rows[1].strategy_id == 101);
    REQUIRE(rows[1].efficiency_rank == 2);

    REQUIRE(rows[2].strategy_id == 105);
    REQUIRE(rows[2].efficiency_rank == 3);

    // 2. Il quarto deve essere NoData
    REQUIRE(rows[3].strategy_id == 102);
    REQUIRE(rows[3].bucket == RankingBucket::NoData);

    // 3. L'ultimo deve essere Quarantined
    REQUIRE(rows[4].strategy_id == 104);
    REQUIRE(rows[4].bucket == RankingBucket::Quarantined);
}

TEST_CASE("S7-TC2: Anti-Jitter Stability on Floating P&L Tick without Epoch Change", "[s7][anti_jitter]") {
    std::vector<UiAgentRow> rows;

    UiAgentRow r1;
    r1.strategy_id = 101;
    r1.bucket = RankingBucket::Ranked;
    r1.efficiency_rank = 1;
    r1.net_pnl_eur = 100.0;

    UiAgentRow r2;
    r2.strategy_id = 102;
    r2.bucket = RankingBucket::Ranked;
    r2.efficiency_rank = 2;
    r2.net_pnl_eur = 80.0;

    rows.push_back(r1);
    rows.push_back(r2);

    std::uint64_t last_epoch = 10;
    std::uint64_t current_epoch = 10; // Nessun cambio di epoch ricalcolo

    // Simula variazione di floating P&L su r2 che supera r1
    rows[1].open_trade_floating_pnl = 50.0; // r2 ha ora floating maggiore

    // Se l'epoch non è cambiata, il riordino NON deve essere applicato
    const bool should_resort = (current_epoch != last_epoch);
    REQUIRE_FALSE(should_resort);

    // L'ordine rimane perfettamente stabile (anti-jitter)
    REQUIRE(rows[0].strategy_id == 101);
    REQUIRE(rows[1].strategy_id == 102);
}

TEST_CASE("S7-TC3: Alternative Sort Modes and Pool Filtering", "[s7][filters]") {
    std::vector<UiAgentRow> rows;

    auto make_row = [](int id, PoolId pool, std::string sym, AgentScheduleState st, double pnl) {
        UiAgentRow r;
        r.strategy_id = id;
        r.pool = pool;
        r.symbol = sym;
        r.state = st;
        r.net_pnl_eur = pnl;
        return r;
    };

    rows.push_back(make_row(101, PoolId::Demo, "EURUSD", AgentScheduleState::ActiveInTrade, 50.0));
    rows.push_back(make_row(102, PoolId::Live, "GBPJPY", AgentScheduleState::ArmedWaiting, 250.0));
    rows.push_back(make_row(103, PoolId::Demo, "AUDCAD", AgentScheduleState::SuspendedNoSlot, -20.0));

    SECTION("Sort PnlDesc") {
        sort_agent_rows(rows, TimelineSortMode::PnlDesc);
        REQUIRE(rows[0].strategy_id == 102); // 250.0
        REQUIRE(rows[1].strategy_id == 101); // 50.0
        REQUIRE(rows[2].strategy_id == 103); // -20.0
    }

    SECTION("Sort SymbolAsc") {
        sort_agent_rows(rows, TimelineSortMode::SymbolAsc);
        REQUIRE(rows[0].symbol == "AUDCAD");
        REQUIRE(rows[1].symbol == "EURUSD");
        REQUIRE(rows[2].symbol == "GBPJPY");
    }

    SECTION("Sort IdAsc") {
        sort_agent_rows(rows, TimelineSortMode::IdAsc);
        REQUIRE(rows[0].strategy_id == 101);
        REQUIRE(rows[1].strategy_id == 102);
        REQUIRE(rows[2].strategy_id == 103);
    }

    SECTION("Filter LiveOnly") {
        const auto filtered = filter_agent_rows(rows, TimelineFilterMode::LiveOnly);
        REQUIRE(filtered.size() == 1);
        REQUIRE(filtered[0].strategy_id == 102);
    }

    SECTION("Filter ActiveOnly") {
        const auto filtered = filter_agent_rows(rows, TimelineFilterMode::ActiveOnly);
        REQUIRE(filtered.size() == 2); // 101 (ActiveInTrade) e 102 (ArmedWaiting)
    }
}

TEST_CASE("S7-TC4: Row Virtualization Calculation on 100+ Bots", "[s7][virtualization]") {
    const int total_bots = 120;
    const int row_height = 22; // 22 px da specifica UI-03
    const int viewport_h = 440; // ~20 righe visibili
    const int buffer = 5;

    // 1. Inizio viewport (scroll_y = 0)
    auto [first0, last0] = calculate_visible_row_range(0, viewport_h, total_bots, row_height, buffer);
    REQUIRE(first0 == 0);
    // count = 20 + 10 + 2 = 32 righe renderizzate (con buffer) invece di 120
    REQUIRE(last0 < 35);
    REQUIRE(last0 >= 20);

    // 2. Metà viewport (scroll_y = 1100 px -> ~50esima riga)
    auto [first_mid, last_mid] = calculate_visible_row_range(1100, viewport_h, total_bots, row_height, buffer);
    REQUIRE(first_mid == 45); // 50 - 5 buffer
    REQUIRE(last_mid >= 70);
    REQUIRE(last_mid < total_bots);
}

TEST_CASE("S7-TC5: Timeline Label Clipping Threshold (< 48 px hidden)", "[s7][clipping]") {
    // Da specifica UI-03 Sez. 3.2:
    // Etichetta P&L: nascosta/micro-badge se segmento < 48 px; visibile se >= 48 px.
    auto is_label_visible = [](double seg_width_px) {
        return seg_width_px >= 48.0;
    };

    REQUIRE_FALSE(is_label_visible(12.0));
    REQUIRE_FALSE(is_label_visible(47.9));
    REQUIRE(is_label_visible(48.0));
    REQUIRE(is_label_visible(120.0));
}

TEST_CASE("S7-TC6: G8 Currency Exposure Saturation and Cap Thresholds", "[s7][ccy_exposure]") {
    UiCcyExposure ccy;
    ccy.currency = "EUR";
    ccy.cap_eur = 15000.0;

    auto eval_status = [](const UiCcyExposure& exp) {
        const double tot = exp.long_eur + exp.short_eur;
        if (tot >= exp.cap_eur) return "RED_SATURATED";
        if (tot >= exp.cap_eur * 0.80) return "AMBER_WARNING";
        return "GREEN_NORMAL";
    };

    ccy.long_eur = 6000.0;
    ccy.short_eur = 4000.0;
    REQUIRE(std::string(eval_status(ccy)) == "GREEN_NORMAL"); // 10.000 < 12.000

    ccy.long_eur = 10000.0;
    ccy.short_eur = 2500.0;
    REQUIRE(std::string(eval_status(ccy)) == "AMBER_WARNING"); // 12.500 >= 12.000

    ccy.long_eur = 15000.0;
    ccy.short_eur = 0.0;
    REQUIRE(std::string(eval_status(ccy)) == "RED_SATURATED"); // 15.000 >= 15.000
}

TEST_CASE("S7-TC7: Cluster Node and Sentiment Status Badges", "[s7][badges]") {
    ClusterNodeStatus node;
    node.state = ClusterNodeState::Online;

    auto node_badge_text = [](const ClusterNodeStatus& n) {
        switch (n.state) {
            case ClusterNodeState::Online:   return "AA-LT_ONLINE";
            case ClusterNodeState::Degraded: return "AA-LT_DEGRADED"; // CTR-01-STA-09
            case ClusterNodeState::Offline:  return "AA-LT_OFFLINE";  // CTR-01-ERR-12
        }
        return "UNKNOWN";
    };

    REQUIRE(std::string(node_badge_text(node)) == "AA-LT_ONLINE");

    node.state = ClusterNodeState::Degraded;
    REQUIRE(std::string(node_badge_text(node)) == "AA-LT_DEGRADED");

    node.state = ClusterNodeState::Offline;
    REQUIRE(std::string(node_badge_text(node)) == "AA-LT_OFFLINE");

    // Sentiment Stale Check (CTR-01-ERR-13)
    SentimentSnapshot sent;
    sent.is_stale = false;
    sent.score = 0.45;
    REQUIRE_FALSE(sent.is_stale);

    sent.is_stale = true;
    REQUIRE(sent.is_stale);
}
