#pragma once

#include "bridge/replay_adapter.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

namespace cpp_terminal::analytics {

struct PerformanceMetrics {
    std::uint64_t trades_total = 0u;
    std::uint64_t wins = 0u;
    std::uint64_t losses = 0u;

    double win_rate_pct = 0.0;
    double gross_profit = 0.0;
    double gross_loss = 0.0;
    double net_pnl = 0.0;
    double profit_factor = 0.0;
    double expectancy = 0.0;
    double avg_win = 0.0;
    double avg_loss = 0.0;
    double max_drawdown_pct = 0.0;

    double sharpe_ratio = 0.0;
    double sortino_ratio = 0.0;
    double sqn = 0.0;

    double max_favorable_excursion = 0.0;
    double max_adverse_excursion = 0.0;
    std::uint64_t deterministic_hash = 0u;
};

// Calcola metriche statistiche avanzate (Sharpe, Sortino, SQN, MFE/MAE) da un ReplayReport
[[nodiscard]] PerformanceMetrics compute_performance_metrics(const bridge::ReplayReport& rep);

// Genera un report HTML5 autonomo in tema J.A.R.V.I.S. con grafico SVG inline dell'equity curve
[[nodiscard]] std::string render_html_report(
    const std::string& title,
    const bridge::ReplayReport& rep,
    const PerformanceMetrics& metrics);

// Scrive il report HTML+SVG su disco creando le directory genitrici se assenti
void write_html_report(
    const std::filesystem::path& output_path,
    const std::string& title,
    const bridge::ReplayReport& rep,
    const PerformanceMetrics& metrics);

}  // namespace cpp_terminal::analytics
