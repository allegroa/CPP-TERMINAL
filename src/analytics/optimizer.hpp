#pragma once

#include "analytics/performance_report.hpp"
#include "bridge/replay_adapter.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "market/market_types.hpp"
#include "protocol/messages.hpp"
#include "strategy/params_loader.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::analytics {

struct CandidateEval {
    std::vector<int> grid_coords;
    nlohmann::json params = nlohmann::json::object();

    std::uint64_t trades = 0u;
    std::uint64_t wins = 0u;
    double wr_pct = 0.0;
    double net_pnl = 0.0;
    double gross_profit = 0.0;
    double gross_loss = 0.0;
    double pf = 0.0;
    double max_dd_pct = 0.0;
    double sharpe = 0.0;
    double sortino = 0.0;
    double sqn = 0.0;
    double fitness = -1e9;

    double plateau_score = -1e9;
    std::size_t neighbor_count = 0u;
    double neighbor_mean_pf = 0.0;
    double neighbor_mean_pnl = 0.0;
    double neighbor_profitable_pct = 0.0;

    std::uint64_t deterministic_hash = 0u;
    bool valid = false;
    std::string invalid_reason;
};

struct OptimizerConfig {
    std::string strategy_type = "micro_scalper";
    std::string symbol = "EURUSD";
    market::Timeframe timeframe = market::Timeframe::M5;
    std::string mode = "auto";  // auto | genetic | lhs | grid | single

    std::size_t threads = 0u;  // 0 = std::thread::hardware_concurrency()
    std::size_t population_size = 80u;
    std::size_t generations = 15u;
    std::size_t max_evals = 1200u;
    std::size_t phase2_max_evals = 400u;

    double is_ratio = 0.70;
    int wf_folds = 3;
    std::uint64_t seed = 42u;
    core::TimestampMs from_msc = 0;
    core::TimestampMs to_msc = 0;

    nlohmann::json base_params = nlohmann::json::object();
    std::vector<strategy::ParamRangeSpec> ranges;

    bridge::ReplayConfig replay_cfg{};
    core::AppConfig risk_app_cfg{};

    // Soglie di selezione IS, Plateau e Gate promozione OOS/Stress
    std::uint64_t min_trades = 40u;
    double max_dd_pct = 15.0;
    double min_pf = 1.10;
    std::size_t min_neighbors = 3u;

    double oos_min_pf = 1.25;
    double oos_max_dd_pct = 12.0;
    double oos_is_pf_ratio = 0.65;
    double stress_min_pf = 1.10;

    std::function<void(std::string_view phase, std::size_t done, std::size_t total)> progress_cb;
};

struct ValidationReport {
    CandidateEval is_eval;
    CandidateEval oos_eval;
    CandidateEval stress_eval;
    std::vector<CandidateEval> wf_folds;
    std::optional<CandidateEval> baseline_oos_eval;
    bool promoted = false;
    std::vector<std::string> rejection_reasons;
};

struct OptimizationResult {
    std::vector<CandidateEval> phase1_evals;
    std::vector<CandidateEval> phase2_evals;
    CandidateEval winner;
    ValidationReport validation;
    bridge::ReplayReport oos_replay_report;

    core::TimestampMs is_from_msc = 0;
    core::TimestampMs is_to_msc = 0;
    core::TimestampMs oos_from_msc = 0;
    core::TimestampMs oos_to_msc = 0;

    std::size_t total_evals = 0u;
    double elapsed_ms = 0.0;
    double aggregate_tps = 0.0;
};

// Restituisce SymbolSpec di default realistico per i principali simboli Tickmill
[[nodiscard]] market::SymbolSpec default_symbol_spec(const std::string& symbol);

// Carica SymbolSpec reale salvato da BridgeGatewayEA in telemetry.db (tabella symbol_specs)
[[nodiscard]] std::optional<market::SymbolSpec> load_symbol_spec_from_telemetry_db(
    const std::filesystem::path& telemetry_db_path,
    const std::string& symbol);

// Converte stringhe ISO (YYYY-MM-DD / YYYY.MM.DD / YYYY-MM-DDTHH:MM:SS) oppure ms/sec numerici in UTC ms
[[nodiscard]] std::optional<core::TimestampMs> parse_utc_date_or_ms(std::string_view text);

// Spazio di ricerca fallback nativo se non viene fornito un file .set/.json
[[nodiscard]] std::vector<strategy::ParamRangeSpec> default_search_space_for(
    const std::string& strategy_type,
    const std::string& symbol);

// Esegue l'ottimizzazione multi-thread deterministica (auto / genetic / lhs / grid / single)
[[nodiscard]] OptimizationResult run_optimization(
    const OptimizerConfig& cfg,
    const market::SymbolSpec& spec,
    const std::vector<protocol::TickMsg>& presorted_ticks,
    const std::optional<nlohmann::json>& baseline_params = std::nullopt);

// Esporta risultati CSV, summary JSON, preset vincitore (.json + .set) e report OOS HTML+SVG
void write_optimization_artifacts(
    const std::filesystem::path& out_dir,
    const OptimizerConfig& cfg,
    const OptimizationResult& res);

}  // namespace cpp_terminal::analytics
