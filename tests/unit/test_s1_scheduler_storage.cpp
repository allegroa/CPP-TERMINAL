#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_approx.hpp>
#include "scheduler/scheduler_types.hpp"
#include "core/config.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"

using namespace bot26::scheduler;
using namespace bot26::core;
using namespace bot26::storage;

TEST_CASE("S1-TC1: Scheduler Enums e Helper String", "[scheduler][types]") {
    SECTION("PoolId conversion") {
        REQUIRE(std::string(to_string(PoolId::Demo)) == "DEMO");
        REQUIRE(std::string(to_string(PoolId::Live)) == "LIVE");
    }

    SECTION("AgentScheduleState 9 stati canonici") {
        REQUIRE(std::string(to_string(AgentScheduleState::WarmingUp)) == "WARMING_UP");
        REQUIRE(std::string(to_string(AgentScheduleState::ArmedWaiting)) == "ARMED_WAITING");
        REQUIRE(std::string(to_string(AgentScheduleState::SlotReserved)) == "SLOT_RESERVED");
        REQUIRE(std::string(to_string(AgentScheduleState::ActiveInTrade)) == "ACTIVE_IN_TRADE");
        REQUIRE(std::string(to_string(AgentScheduleState::LockedUnknown)) == "LOCKED_UNKNOWN");
        REQUIRE(std::string(to_string(AgentScheduleState::SuspendedNoSlot)) == "SUSPENDED_NO_SLOT");
        REQUIRE(std::string(to_string(AgentScheduleState::Cooldown)) == "COOLDOWN");
        REQUIRE(std::string(to_string(AgentScheduleState::PausedManual)) == "PAUSED_MANUAL");
        REQUIRE(std::string(to_string(AgentScheduleState::Quarantined)) == "QUARANTINED");
    }

    SECTION("AgentMaturityState 6 stati") {
        REQUIRE(std::string(to_string(AgentMaturityState::Candidate)) == "CANDIDATE");
        REQUIRE(std::string(to_string(AgentMaturityState::DemoProbation)) == "DEMO_PROBATION");
        REQUIRE(std::string(to_string(AgentMaturityState::PromotionReady)) == "PROMOTION_READY");
        REQUIRE(std::string(to_string(AgentMaturityState::LiveActive)) == "LIVE_ACTIVE");
        REQUIRE(std::string(to_string(AgentMaturityState::Quarantined)) == "QUARANTINED");
        REQUIRE(std::string(to_string(AgentMaturityState::Retired)) == "RETIRED");
    }

    SECTION("SuspendReason e QuarantineReason") {
        REQUIRE(std::string(to_string(SuspendReason::CapitalCap)) == "CAPITAL_CAP");
        REQUIRE(std::string(to_string(SuspendReason::CcyDirCap)) == "CCY_DIR_CAP");
        REQUIRE(std::string(to_string(QuarantineReason::ConsecutiveSl)) == "CONSECUTIVE_SL");
        REQUIRE(std::string(to_string(QuarantineReason::CapitalFloor)) == "CAPITAL_FLOOR");
    }

    SECTION("ClusterNodeState") {
        REQUIRE(std::string(to_string(ClusterNodeState::Online)) == "ONLINE");
        REQUIRE(std::string(to_string(ClusterNodeState::Degraded)) == "DEGRADED");
        REQUIRE(std::string(to_string(ClusterNodeState::Offline)) == "OFFLINE");
    }
}

TEST_CASE("S1-TC2: AppConfig Validazione Vincoli Normativi", "[config][validation]") {
    AppConfig cfg{};

    SECTION("Default config e' valida") {
        REQUIRE(cfg.validate() == true);
        REQUIRE(cfg.cluster.primary_url == "http://192.168.1.109:11434/api/generate");
        REQUIRE(cfg.cluster.model == "qwen3.8:27b");
    }

    SECTION("Rifiuto slot invalidi") {
        cfg.scheduler.max_active_slots_demo = 0;
        REQUIRE(cfg.validate() == false);
        cfg.scheduler.max_active_slots_demo = 500;
        REQUIRE(cfg.validate() == false);
        cfg.scheduler.max_active_slots_demo = 100;
        REQUIRE(cfg.validate() == true);
    }

    SECTION("Rifiuto floor capitale superiore a capitale base") {
        cfg.capital_model.capital_min_eur = 1200.0;
        cfg.capital_model.bot_capital_base_eur = 1000.0;
        REQUIRE(cfg.validate() == false);
    }

    SECTION("Rifiuto 0.0.0.0 in allowlist cluster (PRM-21)") {
        cfg.cluster.allowlist.push_back("0.0.0.0");
        REQUIRE(cfg.validate() == false);
    }

    SECTION("Rifiuto strategy_id range fuori dai vincoli 101..399") {
        cfg.managed_strategy_ids.min = 50;
        REQUIRE(cfg.validate() == false);
        cfg.managed_strategy_ids.min = 101;
        cfg.managed_strategy_ids.max = 500;
        REQUIRE(cfg.validate() == false);
    }
}

TEST_CASE("S1-TC3: DDL Migrazioni Idempotenti Dual-DB", "[storage][migrations]") {
    SECTION("journal.db DDL non vuote") {
        const auto stmts = IntentJournalMigrations::get_all_s1_migration_statements();
        REQUIRE(stmts.size() == 3);
        for (const auto& sql : stmts) {
            REQUIRE_FALSE(sql.empty());
            REQUIRE(sql.find("CREATE TABLE IF NOT EXISTS") != std::string_view::npos);
        }
    }

    SECTION("telemetry.db DDL non vuote con indice temporale") {
        const auto stmts = PersistenceWriterMigrations::get_all_s1_migration_statements();
        REQUIRE(stmts.size() == 6);
        bool has_time_idx = false;
        for (const auto& sql : stmts) {
            REQUIRE_FALSE(sql.empty());
            if (sql.find("idx_segments_time") != std::string_view::npos) {
                has_time_idx = true;
            }
        }
        REQUIRE(has_time_idx == true);
    }
}
