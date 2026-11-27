#include "analytics/optimizer.hpp"

#include "storage/sqlite_db.hpp"
#include "strategy/strategy_factory.hpp"
#include "strategy/strategy_host.hpp"

#include <spdlog/spdlog.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cctype>
#include <ctime>
#include <fstream>
#include <iomanip>
#include <map>
#include <memory>
#include <numeric>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <utility>

namespace cpp_terminal::analytics {

namespace {

int count_steps(const strategy::ParamRangeSpec& r) noexcept {
    if (r.step <= 0.0 || r.stop < r.start) {
        return 1;
    }
    const double raw = (r.stop - r.start) / r.step;
    return std::max(1, static_cast<int>(std::floor(raw + 1e-6)) + 1);
}

double coord_to_value(const strategy::ParamRangeSpec& r, int idx) noexcept {
    const int n = count_steps(r);
    const int clamped = std::clamp(idx, 0, n - 1);
    double v = r.start + static_cast<double>(clamped) * r.step;
    if (v > r.stop && clamped == n - 1) {
        v = r.stop;
    }
    if (r.is_int) {
        return static_cast<double>(std::llround(v));
    }
    return std::round(v * 1e6) / 1e6;
}

int value_to_nearest_coord(const strategy::ParamRangeSpec& r, double val) noexcept {
    const int n = count_steps(r);
    if (r.step <= 0.0 || n <= 1) {
        return 0;
    }
    const int idx = static_cast<int>(std::llround((val - r.start) / r.step));
    return std::clamp(idx, 0, n - 1);
}

nlohmann::json materialize_params(
    const nlohmann::json& base_params,
    const std::vector<strategy::ParamRangeSpec>& ranges,
    const std::vector<int>& coords) {
    nlohmann::json p = base_params.is_object() ? base_params : nlohmann::json::object();
    const std::size_t n = std::min(ranges.size(), coords.size());
    for (std::size_t i = 0u; i < n; ++i) {
        const double val = coord_to_value(ranges[i], coords[i]);
        if (ranges[i].is_int) {
            p[ranges[i].json_key] = static_cast<int>(std::llround(val));
        } else {
            p[ranges[i].json_key] = val;
        }
        if (ranges[i].json_key == "stoch_buy_level") {
            p["stoch_sell_level"] = 100.0 - val;
        }
    }
    return p;
}

bool check_strategy_domain_constraints(
    const std::string& strategy_type,
    const strategy::IStrategy& validator,
    const nlohmann::json& params,
    std::string& err_out) {
    if (!validator.validate_params(params, err_out)) {
        return false;
    }
    if (strategy_type == "micro_scalper") {
        const double sl = params.value("sl_pts", 80.0);
        const double tp = params.value("tp_pts", 50.0);
        const double be = params.value("be_trigger_pts", 30.0);
        const double be_buf = params.value("be_buffer_pts", 8.0);
        if (be > 0.0 && be >= tp) {
            err_out = "be_trigger_pts >= tp_pts";
            return false;
        }
        if (be > 0.0 && be_buf >= be) {
            err_out = "be_buffer_pts >= be_trigger_pts";
            return false;
        }
        if (sl <= 0.0 || tp <= 0.0) {
            err_out = "sl_pts o tp_pts non positivi";
            return false;
        }
    }
    return true;
}

double compute_single_fitness(
    const CandidateEval& e,
    std::uint64_t min_trades,
    double max_dd_pct) noexcept {
    if (!e.valid || e.trades == 0u) {
        return -1e6;
    }
    const double trade_factor = std::log10(static_cast<double>(std::max<std::uint64_t>(2u, e.trades)));
    const double dd_factor = std::max(0.05, 1.0 - (e.max_dd_pct / 100.0));
    const double capped_pf = std::min(e.pf, 5.0);
    double score = capped_pf * dd_factor * trade_factor;
    if (e.net_pnl <= 0.0) {
        score *= 0.25;
        score += (e.net_pnl * 0.01);
    } else {
        score += std::log10(1.0 + e.net_pnl) * 0.15;
    }
    if (e.trades < min_trades) {
        const double ratio = static_cast<double>(e.trades) / static_cast<double>(std::max<std::uint64_t>(1u, min_trades));
        score *= (0.20 + 0.80 * ratio);
        score -= 5.0;
    }
    if (e.max_dd_pct > max_dd_pct) {
        score -= (e.max_dd_pct - max_dd_pct) * 0.8;
    }
    return score;
}

CandidateEval evaluate_single_params(
    const OptimizerConfig& cfg,
    const market::SymbolSpec& spec,
    const std::vector<protocol::TickMsg>& presorted_ticks,
    const nlohmann::json& params,
    const std::vector<int>& coords,
    core::TimestampMs from_msc,
    core::TimestampMs to_msc,
    bool collect_deals,
    bridge::ReplayReport* out_report = nullptr) {
    CandidateEval ev;
    ev.grid_coords = coords;
    ev.params = params;

    auto strat = strategy::StrategyFactory::create(cfg.strategy_type, 1u);
    if (!strat) {
        ev.valid = false;
        ev.invalid_reason = "Tipo strategia non supportato: " + cfg.strategy_type;
        return ev;
    }

    std::string dom_err;
    if (!check_strategy_domain_constraints(cfg.strategy_type, *strat, params, dom_err)) {
        ev.valid = false;
        ev.invalid_reason = dom_err;
        return ev;
    }

    bridge::ReplayConfig rc = cfg.replay_cfg;
    rc.fast_mode = !collect_deals;
    rc.collect_deals = collect_deals;
    rc.from_msc = from_msc;
    rc.to_msc = to_msc;

    bridge::ReplayAdapter replay(rc, cfg.risk_app_cfg);
    replay.register_symbol_spec(spec);

    strategy::StrategyHost host(replay.clock(), replay);
    replay.set_order_update_callback(
        [&host](const core::AccountKey& acc, const strategy::StrategyOrderUpdate& upd) {
            host.on_order_update(acc, upd);
        });

    std::string reg_err;
    if (!host.register_strategy(
            std::move(strat),
            rc.account,
            cfg.symbol,
            cfg.timeframe,
            params,
            true,
            reg_err)) {
        ev.valid = false;
        ev.invalid_reason = reg_err;
        return ev;
    }

    const bridge::ReplayReport rep = replay.run_ticks_presorted(cfg.symbol, cfg.timeframe, presorted_ticks, host);
    const PerformanceMetrics m = compute_performance_metrics(rep);

    ev.valid = true;
    ev.trades = m.trades_total;
    ev.wins = m.wins;
    ev.wr_pct = m.win_rate_pct;
    ev.net_pnl = m.net_pnl;
    ev.gross_profit = m.gross_profit;
    ev.gross_loss = m.gross_loss;
    ev.pf = m.profit_factor;
    ev.max_dd_pct = m.max_drawdown_pct;
    ev.sharpe = m.sharpe_ratio;
    ev.sortino = m.sortino_ratio;
    ev.sqn = m.sqn;
    ev.deterministic_hash = rep.deterministic_hash;
    ev.fitness = compute_single_fitness(ev, cfg.min_trades, cfg.max_dd_pct);

    if (out_report != nullptr) {
        *out_report = rep;
    }
    return ev;
}

std::string coords_key(const std::vector<int>& coords) {
    std::ostringstream oss;
    for (std::size_t i = 0u; i < coords.size(); ++i) {
        if (i > 0u) {
            oss << ',';
        }
        oss << coords[i];
    }
    return oss.str();
}

std::vector<CandidateEval> evaluate_batch_parallel(
    const OptimizerConfig& cfg,
    const market::SymbolSpec& spec,
    const std::vector<protocol::TickMsg>& presorted_ticks,
    const std::vector<std::vector<int>>& batch_coords,
    core::TimestampMs from_msc,
    core::TimestampMs to_msc,
    std::string_view phase_name,
    std::uint64_t& total_ticks_out) {
    std::vector<CandidateEval> out(batch_coords.size());
    if (batch_coords.empty()) {
        return out;
    }

    const std::size_t hw = std::max<std::size_t>(1u, std::thread::hardware_concurrency());
    const std::size_t n_threads = std::min(
        batch_coords.size(),
        (cfg.threads > 0u) ? cfg.threads : hw);

    std::atomic<std::size_t> next_idx{0u};
    std::atomic<std::size_t> done_cnt{0u};
    std::atomic<std::uint64_t> ticks_acc{0u};

    auto worker = [&]() {
        auto validator = strategy::StrategyFactory::create(cfg.strategy_type, 1u);
        bridge::ReplayConfig rc = cfg.replay_cfg;
        rc.fast_mode = true;
        rc.collect_deals = false;
        rc.from_msc = from_msc;
        rc.to_msc = to_msc;

        for (;;) {
            const std::size_t i = next_idx.fetch_add(1u, std::memory_order_relaxed);
            if (i >= batch_coords.size()) {
                break;
            }
            const auto& coords = batch_coords[i];
            const nlohmann::json params = materialize_params(cfg.base_params, cfg.ranges, coords);

            CandidateEval ev;
            ev.grid_coords = coords;
            ev.params = params;

            std::string dom_err;
            if (!validator || !check_strategy_domain_constraints(cfg.strategy_type, *validator, params, dom_err)) {
                ev.valid = false;
                ev.invalid_reason = dom_err;
            } else {
                auto strat = strategy::StrategyFactory::create(cfg.strategy_type, 1u);
                bridge::ReplayAdapter replay(rc, cfg.risk_app_cfg);
                replay.register_symbol_spec(spec);
                strategy::StrategyHost host(replay.clock(), replay);
                replay.set_order_update_callback(
                    [&host](const core::AccountKey& acc, const strategy::StrategyOrderUpdate& upd) {
                        host.on_order_update(acc, upd);
                    });

                std::string reg_err;
                if (!host.register_strategy(
                        std::move(strat),
                        rc.account,
                        cfg.symbol,
                        cfg.timeframe,
                        params,
                        true,
                        reg_err)) {
                    ev.valid = false;
                    ev.invalid_reason = reg_err;
                } else {
                    const bridge::ReplayReport rep =
                        replay.run_ticks_presorted(cfg.symbol, cfg.timeframe, presorted_ticks, host);
                    ticks_acc.fetch_add(rep.ticks_processed, std::memory_order_relaxed);
                    const PerformanceMetrics m = compute_performance_metrics(rep);
                    ev.valid = true;
                    ev.trades = m.trades_total;
                    ev.wins = m.wins;
                    ev.wr_pct = m.win_rate_pct;
                    ev.net_pnl = m.net_pnl;
                    ev.gross_profit = m.gross_profit;
                    ev.gross_loss = m.gross_loss;
                    ev.pf = m.profit_factor;
                    ev.max_dd_pct = m.max_drawdown_pct;
                    ev.sharpe = m.sharpe_ratio;
                    ev.sortino = m.sortino_ratio;
                    ev.sqn = m.sqn;
                    ev.deterministic_hash = rep.deterministic_hash;
                    ev.fitness = compute_single_fitness(ev, cfg.min_trades, cfg.max_dd_pct);
                }
            }

            out[i] = std::move(ev);
            const std::size_t finished = done_cnt.fetch_add(1u, std::memory_order_relaxed) + 1u;
            if (cfg.progress_cb && (finished == batch_coords.size() || (finished % 20u) == 0u)) {
                cfg.progress_cb(phase_name, finished, batch_coords.size());
            }
        }
    };

    std::vector<std::thread> pool;
    pool.reserve(n_threads);
    for (std::size_t t = 0u; t < n_threads; ++t) {
        pool.emplace_back(worker);
    }
    for (auto& th : pool) {
        th.join();
    }
    total_ticks_out += ticks_acc.load(std::memory_order_relaxed);
    return out;
}

std::vector<std::vector<int>> generate_grid_coords(
    const std::vector<strategy::ParamRangeSpec>& ranges,
    std::size_t max_evals) {
    if (ranges.empty()) {
        return {{}};
    }
    std::vector<int> dims(ranges.size(), 1);
    for (std::size_t d = 0u; d < ranges.size(); ++d) {
        dims[d] = count_steps(ranges[d]);
    }
    std::vector<std::vector<int>> out;
    std::vector<int> cur(ranges.size(), 0);
    std::function<void(std::size_t)> dfs = [&](std::size_t depth) {
        if (out.size() >= max_evals) {
            return;
        }
        if (depth == ranges.size()) {
            out.push_back(cur);
            return;
        }
        for (int i = 0; i < dims[depth] && out.size() < max_evals; ++i) {
            cur[depth] = i;
            dfs(depth + 1u);
        }
    };
    dfs(0u);
    return out;
}

std::vector<std::vector<int>> generate_lhs_coords(
    const std::vector<strategy::ParamRangeSpec>& ranges,
    std::size_t num_samples,
    std::mt19937_64& rng) {
    if (ranges.empty()) {
        return {{}};
    }
    const std::size_t dims = ranges.size();
    std::vector<std::vector<int>> cols(dims, std::vector<int>(num_samples, 0));
    for (std::size_t d = 0u; d < dims; ++d) {
        const int n_steps = count_steps(ranges[d]);
        for (std::size_t s = 0u; s < num_samples; ++s) {
            const double u = (static_cast<double>(s) + 0.5) / static_cast<double>(num_samples);
            cols[d][s] = std::clamp(static_cast<int>(std::floor(u * static_cast<double>(n_steps))), 0, n_steps - 1);
        }
        std::shuffle(cols[d].begin(), cols[d].end(), rng);
    }
    std::vector<std::vector<int>> out;
    out.reserve(num_samples);
    for (std::size_t s = 0u; s < num_samples; ++s) {
        std::vector<int> pt(dims, 0);
        for (std::size_t d = 0u; d < dims; ++d) {
            pt[d] = cols[d][s];
        }
        out.push_back(std::move(pt));
    }
    return out;
}

std::vector<CandidateEval> run_search_phase(
    const OptimizerConfig& cfg,
    const market::SymbolSpec& spec,
    const std::vector<protocol::TickMsg>& presorted_ticks,
    core::TimestampMs from_msc,
    core::TimestampMs to_msc,
    const std::string& mode,
    std::size_t max_evals,
    std::string_view phase_label,
    std::uint64_t& total_ticks_out) {
    if (cfg.ranges.empty()) {
        const auto single = evaluate_single_params(
            cfg, spec, presorted_ticks, cfg.base_params, {}, from_msc, to_msc, false);
        total_ticks_out += presorted_ticks.size();
        return {single};
    }

    std::size_t total_grid = 1u;
    for (const auto& r : cfg.ranges) {
        const std::size_t s = static_cast<std::size_t>(count_steps(r));
        if (total_grid > max_evals / std::max<std::size_t>(1u, s)) {
            total_grid = max_evals + 1u;
            break;
        }
        total_grid *= s;
    }

    std::vector<CandidateEval> all_evals;
    std::set<std::string> seen;

    if (mode == "grid" || total_grid <= max_evals) {
        const auto batch = generate_grid_coords(cfg.ranges, max_evals);
        return evaluate_batch_parallel(
            cfg, spec, presorted_ticks, batch, from_msc, to_msc, phase_label, total_ticks_out);
    }

    std::mt19937_64 rng(cfg.seed ^ (phase_label == "Fase2_Fine" ? 0x9E3779B97F4A7C15ULL : 0ULL));

    if (mode == "lhs") {
        std::vector<std::vector<int>> batch;
        const auto raw = generate_lhs_coords(cfg.ranges, max_evals, rng);
        for (const auto& c : raw) {
            if (seen.insert(coords_key(c)).second) {
                batch.push_back(c);
            }
        }
        return evaluate_batch_parallel(
            cfg, spec, presorted_ticks, batch, from_msc, to_msc, phase_label, total_ticks_out);
    }

    // Algoritmo Genetico multi-thread a batch generazionali con elitismo 15% e mutazione locale +-1..2
    const std::size_t pop_sz = std::min(max_evals, std::max<std::size_t>(16u, cfg.population_size));
    std::vector<std::vector<int>> init_batch;
    for (const auto& c : generate_lhs_coords(cfg.ranges, pop_sz, rng)) {
        if (seen.insert(coords_key(c)).second) {
            init_batch.push_back(c);
        }
    }
    auto pop = evaluate_batch_parallel(
        cfg, spec, presorted_ticks, init_batch, from_msc, to_msc, phase_label, total_ticks_out);
    all_evals = pop;

    const std::size_t max_gens = std::max<std::size_t>(1u, cfg.generations);
    for (std::size_t g = 0u; g < max_gens && all_evals.size() < max_evals; ++g) {
        std::sort(
            pop.begin(),
            pop.end(),
            [](const CandidateEval& a, const CandidateEval& b) { return a.fitness > b.fitness; });

        const std::size_t elite_n = std::max<std::size_t>(2u, pop.size() / 6u);
        std::vector<CandidateEval> elites(
            pop.begin(),
            pop.begin() + static_cast<std::ptrdiff_t>(std::min(elite_n, pop.size())));

        auto tournament = [&]() -> const CandidateEval& {
            std::uniform_int_distribution<std::size_t> pick(0u, pop.size() - 1u);
            std::size_t best_i = pick(rng);
            for (int k = 1; k < 3; ++k) {
                const std::size_t cand = pick(rng);
                if (pop[cand].fitness > pop[best_i].fitness) {
                    best_i = cand;
                }
            }
            return pop[best_i];
        };

        const std::size_t budget_left = max_evals - all_evals.size();
        const std::size_t target_children = std::min(budget_left, pop_sz);
        std::vector<std::vector<int>> children_coords;
        children_coords.reserve(target_children);

        std::uniform_real_distribution<double> u01(0.0, 1.0);
        std::size_t attempts = 0u;
        while (children_coords.size() < target_children && attempts < target_children * 12u) {
            ++attempts;
            const auto& p1 = tournament();
            const auto& p2 = tournament();
            std::vector<int> child = p1.grid_coords;
            for (std::size_t d = 0u; d < cfg.ranges.size(); ++d) {
                if (u01(rng) < 0.5 && d < p2.grid_coords.size()) {
                    child[d] = p2.grid_coords[d];
                }
                const int n_steps = count_steps(cfg.ranges[d]);
                if (n_steps > 1 && u01(rng) < 0.28) {
                    const std::array<int, 4> deltas{-2, -1, 1, 2};
                    std::uniform_int_distribution<int> dp(0, 3);
                    child[d] = std::clamp(child[d] + deltas[static_cast<std::size_t>(dp(rng))], 0, n_steps - 1);
                }
            }
            if (seen.insert(coords_key(child)).second) {
                children_coords.push_back(std::move(child));
            }
        }

        if (children_coords.empty()) {
            break;
        }

        auto child_evals = evaluate_batch_parallel(
            cfg, spec, presorted_ticks, children_coords, from_msc, to_msc, phase_label, total_ticks_out);
        for (const auto& ce : child_evals) {
            all_evals.push_back(ce);
        }

        pop = std::move(elites);
        pop.insert(pop.end(), child_evals.begin(), child_evals.end());
    }

    return all_evals;
}

void compute_plateau_scores(
    std::vector<CandidateEval>& evals,
    const std::vector<strategy::ParamRangeSpec>& ranges,
    const OptimizerConfig& cfg) {
    const std::size_t dims = ranges.size();
    std::vector<int> span_steps(dims, 1);
    for (std::size_t d = 0u; d < dims; ++d) {
        span_steps[d] = std::max(1, count_steps(ranges[d]) - 1);
    }

    for (std::size_t i = 0u; i < evals.size(); ++i) {
        auto& ci = evals[i];
        if (!ci.valid) {
            ci.plateau_score = -1e9;
            continue;
        }
        if (dims == 0u || ci.grid_coords.size() != dims) {
            ci.plateau_score = ci.fitness;
            continue;
        }

        // Raccogli candidati vicini: L_inf <= 1 in <=4D, altrimenti distanza media normalizzata <= 0.25
        struct NeighborDist {
            std::size_t idx = 0u;
            double norm_dist = 0.0;
        };
        std::vector<NeighborDist> strict_neighbors;
        std::vector<NeighborDist> knn_pool;

        for (std::size_t j = 0u; j < evals.size(); ++j) {
            if (i == j || !evals[j].valid || evals[j].grid_coords.size() != dims) {
                continue;
            }
            int l_inf = 0;
            double sq_norm = 0.0;
            for (std::size_t d = 0u; d < dims; ++d) {
                const int diff = std::abs(ci.grid_coords[d] - evals[j].grid_coords[d]);
                l_inf = std::max(l_inf, diff);
                const double nd = static_cast<double>(diff) / static_cast<double>(span_steps[d]);
                sq_norm += nd * nd;
            }
            const double norm_dist = std::sqrt(sq_norm / static_cast<double>(dims));
            if (l_inf <= 1 || (dims > 4u && l_inf <= 2 && norm_dist <= 0.30)) {
                strict_neighbors.push_back({j, norm_dist});
            }
            if (norm_dist <= 0.45) {
                knn_pool.push_back({j, norm_dist});
            }
        }

        std::vector<NeighborDist>* selected = &strict_neighbors;
        if (strict_neighbors.size() < cfg.min_neighbors && !knn_pool.empty()) {
            std::sort(
                knn_pool.begin(),
                knn_pool.end(),
                [](const NeighborDist& a, const NeighborDist& b) { return a.norm_dist < b.norm_dist; });
            if (knn_pool.size() > 10u) {
                knn_pool.resize(10u);
            }
            selected = &knn_pool;
        }

        ci.neighbor_count = selected->size();
        if (selected->empty()) {
            ci.neighbor_mean_pf = ci.pf;
            ci.neighbor_mean_pnl = ci.net_pnl;
            ci.neighbor_profitable_pct = (ci.pf >= 1.05 && ci.net_pnl > 0.0) ? 1.0 : 0.0;
        } else {
            double sum_pf = ci.pf;
            double sum_pnl = ci.net_pnl;
            std::size_t prof_cnt = (ci.pf >= 1.05 && ci.net_pnl > 0.0) ? 1u : 0u;
            for (const auto& nb : *selected) {
                const auto& e = evals[nb.idx];
                sum_pf += std::min(e.pf, 5.0);
                sum_pnl += e.net_pnl;
                if (e.pf >= 1.05 && e.net_pnl > 0.0) {
                    ++prof_cnt;
                }
            }
            const double total_n = static_cast<double>(selected->size() + 1u);
            ci.neighbor_mean_pf = sum_pf / total_n;
            ci.neighbor_mean_pnl = sum_pnl / total_n;
            ci.neighbor_profitable_pct = static_cast<double>(prof_cnt) / total_n;
        }

        double sum_sq = 0.0;
        if (!selected->empty()) {
            for (const auto& nb : *selected) {
                const double diff = std::min(evals[nb.idx].pf, 5.0) - ci.neighbor_mean_pf;
                sum_sq += diff * diff;
            }
            const double self_diff = std::min(ci.pf, 5.0) - ci.neighbor_mean_pf;
            sum_sq += self_diff * self_diff;
        }
        const double pf_std = selected->empty()
                                  ? 0.0
                                  : std::sqrt(sum_sq / static_cast<double>(selected->size() + 1u));
        const double cv_pf = (ci.neighbor_mean_pf > 1e-6) ? (pf_std / ci.neighbor_mean_pf) : 1.0;

        // Penalizzazione esplicita sotto soglie minime (non azzeramento totale in fallback test brevi)
        double penalty = 0.0;
        if (ci.trades < cfg.min_trades) {
            penalty += 20.0 + static_cast<double>(cfg.min_trades - ci.trades) * 0.25;
        }
        if (ci.max_dd_pct > cfg.max_dd_pct) {
            penalty += 15.0 + (ci.max_dd_pct - cfg.max_dd_pct);
        }
        if (ci.pf < cfg.min_pf) {
            penalty += 10.0 * (cfg.min_pf - ci.pf);
        }

        const double stability_w = (0.35 + 0.65 * ci.neighbor_profitable_pct) / (1.0 + 0.25 * cv_pf);
        const double dd_w = std::max(0.05, 1.0 - (ci.max_dd_pct / 100.0));
        const double trade_w = std::log10(static_cast<double>(std::max<std::uint64_t>(10u, ci.trades)));
        const double pnl_w = (ci.neighbor_mean_pnl > 0.0) ? (1.0 + 0.12 * std::log10(1.0 + ci.neighbor_mean_pnl))
                                                          : 0.35;

        ci.plateau_score = (std::min(ci.neighbor_mean_pf, 5.0) * stability_w * dd_w * trade_w * pnl_w) - penalty;
    }
}

CandidateEval select_plateau_winner(std::vector<CandidateEval>& evals) {
    if (evals.empty()) {
        return {};
    }
    auto best_it = std::max_element(
        evals.begin(),
        evals.end(),
        [](const CandidateEval& a, const CandidateEval& b) {
            if (a.valid != b.valid) {
                return !a.valid;
            }
            if (std::abs(a.plateau_score - b.plateau_score) > 1e-9) {
                return a.plateau_score < b.plateau_score;
            }
            return a.fitness < b.fitness;
        });
    return *best_it;
}

std::vector<strategy::ParamRangeSpec> build_fine_ranges_around(
    const CandidateEval& center,
    const std::vector<strategy::ParamRangeSpec>& coarse_ranges) {
    std::vector<strategy::ParamRangeSpec> fine;
    fine.reserve(coarse_ranges.size());
    for (const auto& cr : coarse_ranges) {
        if (cr.step <= 0.0 || !center.params.contains(cr.json_key) || !center.params.at(cr.json_key).is_number()) {
            fine.push_back(cr);
            continue;
        }
        const double cval = center.params.at(cr.json_key).get<double>();
        strategy::ParamRangeSpec fr = cr;
        fr.start = std::max(cr.start, cval - cr.step);
        fr.stop = std::min(cr.stop, cval + cr.step);
        if (cr.is_int) {
            fr.step = std::max(1.0, std::floor(cr.step * 0.5));
            fr.start = static_cast<double>(std::llround(fr.start));
            fr.stop = static_cast<double>(std::llround(fr.stop));
        } else {
            fr.step = std::max(1e-4, std::round(cr.step * 0.5 * 10000.0) / 10000.0);
        }
        fr.blur_step = fr.step;
        fine.push_back(std::move(fr));
    }
    return fine;
}

void write_evals_csv(const std::filesystem::path& path, const std::vector<CandidateEval>& evals) {
    if (evals.empty()) {
        return;
    }
    std::vector<std::string> param_keys;
    for (const auto& e : evals) {
        if (e.params.is_object()) {
            for (const auto& [k, _] : e.params.items()) {
                (void)_;
                param_keys.push_back(k);
            }
            break;
        }
    }

    std::ofstream ofs(path, std::ios::out | std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return;
    }
    ofs << "valid,trades,wins,wr_pct,net_pnl,pf,max_dd_pct,sharpe,sortino,sqn,fitness,plateau_score,"
        << "neighbors,nb_mean_pf,nb_prof_pct,hash";
    for (const auto& k : param_keys) {
        ofs << "," << k;
    }
    ofs << "\n";

    std::vector<CandidateEval> sorted = evals;
    std::sort(
        sorted.begin(),
        sorted.end(),
        [](const CandidateEval& a, const CandidateEval& b) { return a.plateau_score > b.plateau_score; });

    ofs << std::fixed << std::setprecision(4);
    for (const auto& e : sorted) {
        ofs << (e.valid ? 1 : 0) << ","
            << e.trades << ","
            << e.wins << ","
            << e.wr_pct << ","
            << e.net_pnl << ","
            << e.pf << ","
            << e.max_dd_pct << ","
            << e.sharpe << ","
            << e.sortino << ","
            << e.sqn << ","
            << e.fitness << ","
            << e.plateau_score << ","
            << e.neighbor_count << ","
            << e.neighbor_mean_pf << ","
            << e.neighbor_profitable_pct << ","
            << "0x" << std::hex << std::uppercase << e.deterministic_hash << std::dec;
        for (const auto& k : param_keys) {
            ofs << ",";
            if (e.params.contains(k)) {
                const auto& v = e.params.at(k);
                if (v.is_boolean()) {
                    ofs << (v.get<bool>() ? "true" : "false");
                } else if (v.is_number_integer()) {
                    ofs << v.get<std::int64_t>();
                } else if (v.is_number_float()) {
                    ofs << v.get<double>();
                }
            }
        }
        ofs << "\n";
    }
}

nlohmann::json eval_to_json(const CandidateEval& e) {
    return nlohmann::json{
        {"valid", e.valid},
        {"invalid_reason", e.invalid_reason},
        {"trades", e.trades},
        {"wins", e.wins},
        {"wr_pct", e.wr_pct},
        {"net_pnl", e.net_pnl},
        {"gross_profit", e.gross_profit},
        {"gross_loss", e.gross_loss},
        {"pf", e.pf},
        {"max_dd_pct", e.max_dd_pct},
        {"sharpe", e.sharpe},
        {"sortino", e.sortino},
        {"sqn", e.sqn},
        {"fitness", e.fitness},
        {"plateau_score", e.plateau_score},
        {"neighbor_count", e.neighbor_count},
        {"neighbor_mean_pf", e.neighbor_mean_pf},
        {"neighbor_mean_pnl", e.neighbor_mean_pnl},
        {"neighbor_profitable_pct", e.neighbor_profitable_pct},
        {"params", e.params},
    };
}

}  // namespace

market::SymbolSpec default_symbol_spec(const std::string& symbol) {
    market::SymbolSpec spec;
    spec.symbol = symbol;
    spec.tick_value = 1.0;
    spec.volume_min = 0.01;
    spec.volume_max = 100.0;
    spec.volume_step = 0.01;
    spec.stops_level = 0;
    spec.trade_mode = 4;
    spec.currency_base = "EUR";
    spec.currency_profit = "USD";
    spec.currency_margin = "EUR";
    if (symbol.find("XAU") != std::string::npos || symbol.find("GOLD") != std::string::npos) {
        spec.digits = 2;
        spec.point = 0.01;
        spec.tick_size = 0.01;
        spec.contract_size = 100.0;
    } else if (symbol.find("DE40") != std::string::npos || symbol.find("USTEC") != std::string::npos) {
        spec.digits = 2;
        spec.point = 0.01;
        spec.tick_size = 0.01;
        spec.tick_value = 0.01;
        spec.contract_size = 1.0;
    } else if (symbol.find("JPY") != std::string::npos) {
        spec.digits = 3;
        spec.point = 0.001;
        spec.tick_size = 0.001;
        spec.contract_size = 100000.0;
    } else {
        spec.digits = 5;
        spec.point = 0.00001;
        spec.tick_size = 0.00001;
        spec.contract_size = 100000.0;
    }
    return spec;
}

std::optional<market::SymbolSpec> load_symbol_spec_from_telemetry_db(
    const std::filesystem::path& telemetry_db_path,
    const std::string& symbol) {
    std::error_code ec;
    if (telemetry_db_path.empty() || !std::filesystem::exists(telemetry_db_path, ec)) {
        return std::nullopt;
    }
    try {
        storage::SqliteDb db;
        db.open(telemetry_db_path, false);
        auto st = db.prepare(
            "SELECT digits, point, tick_size, tick_value, contract_size, "
            "volume_min, volume_max, volume_step, stops_level, trade_mode "
            "FROM symbol_specs WHERE symbol = ? ORDER BY updated_at_msc DESC LIMIT 1;");
        st.bind_text(1, symbol);
        if (!st.step_row()) {
            return std::nullopt;
        }
        market::SymbolSpec sp = default_symbol_spec(symbol);
        sp.digits = st.col_int(0);
        sp.point = st.col_double(1);
        sp.tick_size = st.col_double(2);
        sp.tick_value = st.col_double(3);
        sp.contract_size = st.col_double(4);
        sp.volume_min = st.col_double(5);
        sp.volume_max = st.col_double(6);
        sp.volume_step = st.col_double(7);
        sp.stops_level = st.col_int(8);
        sp.trade_mode = st.col_int(9);
        if (sp.point <= 0.0) {
            return std::nullopt;
        }
        return sp;
    } catch (...) {
        return std::nullopt;
    }
}

std::optional<core::TimestampMs> parse_utc_date_or_ms(std::string_view text) {
    std::string s(text);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())) != 0) {
        s.erase(s.begin());
    }
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())) != 0) {
        s.pop_back();
    }
    if (s.empty()) {
        return std::nullopt;
    }
    bool all_digits = true;
    for (char c : s) {
        if (std::isdigit(static_cast<unsigned char>(c)) == 0) {
            all_digits = false;
            break;
        }
    }
    if (all_digits) {
        try {
            std::int64_t val = std::stoll(s);
            if (val > 0 && val < 100000000000LL) {
                val *= 1000LL;
            }
            return val;
        } catch (...) {
            return std::nullopt;
        }
    }
    int y = 0;
    int m = 0;
    int d = 0;
    int hh = 0;
    int mm = 0;
    int ss = 0;
    char sep1 = 0;
    char sep2 = 0;
    std::istringstream iss(s);
    if (!(iss >> y >> sep1 >> m >> sep2 >> d)) {
        return std::nullopt;
    }
    if (!iss.eof()) {
        char tsep = 0;
        iss >> tsep;
        if (tsep == 'T' || tsep == 't' || std::isdigit(static_cast<unsigned char>(tsep)) != 0) {
            if (std::isdigit(static_cast<unsigned char>(tsep)) != 0) {
                iss.putback(tsep);
            }
            if (iss >> hh) {
                char c1 = 0;
                if (iss >> c1 >> mm) {
                    char c2 = 0;
                    (void)(iss >> c2 >> ss);
                }
            }
        }
    }
    if (y < 1970 || m < 1 || m > 12 || d < 1 || d > 31) {
        return std::nullopt;
    }
    std::tm tm_utc{};
    tm_utc.tm_year = y - 1900;
    tm_utc.tm_mon = m - 1;
    tm_utc.tm_mday = d;
    tm_utc.tm_hour = hh;
    tm_utc.tm_min = mm;
    tm_utc.tm_sec = ss;
#ifdef _WIN32
    const std::time_t sec = _mkgmtime(&tm_utc);
#else
    const std::time_t sec = timegm(&tm_utc);
#endif
    if (sec < 0) {
        return std::nullopt;
    }
    return static_cast<core::TimestampMs>(sec) * 1000LL;
}

std::vector<strategy::ParamRangeSpec> default_search_space_for(
    const std::string& strategy_type,
    const std::string& symbol) {
    const bool is_xau = (symbol.find("XAU") != std::string::npos || symbol.find("GOLD") != std::string::npos);
    if (strategy_type == "micro_scalper") {
        if (is_xau) {
            return {
                {"ema_trend_period", true, 200, 150, 50, 250, 50},
                {"min_ema_slope_pts", false, 15.0, 5.0, 10.0, 35.0, 10.0},
                {"bb_period", true, 20, 14, 6, 26, 6},
                {"bb_dev", false, 2.0, 1.8, 0.2, 2.6, 0.2},
                {"stoch_buy_level", false, 20.0, 15.0, 3.0, 24.0, 3.0},
                {"sl_pts", false, 250.0, 180.0, 30.0, 330.0, 30.0},
                {"tp_pts", false, 180.0, 120.0, 30.0, 270.0, 30.0},
                {"be_trigger_pts", false, 100.0, 60.0, 20.0, 160.0, 20.0},
                {"max_bars_open", true, 25, 15, 5, 35, 5},
            };
        }
        return {
            {"ema_trend_period", true, 200, 150, 50, 250, 50},
            {"min_ema_slope_pts", false, 3.0, 1.0, 2.0, 7.0, 2.0},
            {"bb_period", true, 20, 14, 6, 26, 6},
            {"bb_dev", false, 2.0, 1.8, 0.2, 2.4, 0.2},
            {"stoch_buy_level", false, 20.0, 15.0, 5.0, 25.0, 5.0},
            {"sl_pts", false, 80.0, 50.0, 15.0, 110.0, 15.0},
            {"tp_pts", false, 50.0, 35.0, 15.0, 95.0, 15.0},
            {"be_trigger_pts", false, 30.0, 0.0, 15.0, 45.0, 15.0},
            {"max_bars_open", true, 30, 15, 15, 45, 15},
        };
    }
    if (strategy_type == "night_owl_mr") {
        return {
            {"bb_period", true, 30, 20, 5, 45, 5},
            {"bb_dev", false, 2.5, 2.0, 0.2, 2.8, 0.2},
            {"rsi_period", true, 14, 10, 4, 22, 4},
            {"rsi_extreme", true, 20, 15, 3, 27, 3},
            {"sl_pts", false, 120.0, 80.0, 20.0, 240.0, 20.0},
            {"tp_pts", false, 60.0, 40.0, 15.0, 100.0, 15.0},
        };
    }
    return {
        {"ema_fast", true, 9, 5, 2, 15, 2},
        {"ema_slow", true, 21, 17, 4, 33, 4},
        {"sl_atr_mult", false, 1.5, 1.0, 0.5, 2.5, 0.5},
        {"tp_atr_mult", false, 2.5, 1.5, 0.5, 4.0, 0.5},
    };
}

OptimizationResult run_optimization(
    const OptimizerConfig& cfg,
    const market::SymbolSpec& spec,
    const std::vector<protocol::TickMsg>& presorted_ticks,
    const std::optional<nlohmann::json>& baseline_params) {
    const auto t_start = std::chrono::steady_clock::now();
    OptimizationResult res;
    if (presorted_ticks.empty()) {
        res.validation.rejection_reasons.push_back("Serie tick vuota");
        return res;
    }

    const core::TimestampMs min_ts =
        (cfg.from_msc > 0) ? std::max(cfg.from_msc, presorted_ticks.front().time_msc) : presorted_ticks.front().time_msc;
    const core::TimestampMs max_ts =
        (cfg.to_msc > 0) ? std::min(cfg.to_msc, presorted_ticks.back().time_msc) : presorted_ticks.back().time_msc;
    const core::TimestampMs span = std::max<core::TimestampMs>(1LL, max_ts - min_ts);

    std::uint64_t total_ticks = 0u;

    if (cfg.mode == "single") {
        res.is_from_msc = min_ts;
        res.is_to_msc = max_ts;
        res.winner = evaluate_single_params(
            cfg, spec, presorted_ticks, cfg.base_params, {}, min_ts, max_ts, true, &res.oos_replay_report);
        total_ticks += res.oos_replay_report.ticks_processed;
        res.phase1_evals.push_back(res.winner);
        res.validation.is_eval = res.winner;
        res.validation.oos_eval = res.winner;
        res.validation.promoted = res.winner.valid;
        res.total_evals = 1u;
        const auto t_end = std::chrono::steady_clock::now();
        res.elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
        res.aggregate_tps = static_cast<double>(total_ticks) / std::max(1e-6, res.elapsed_ms / 1000.0);
        return res;
    }

    const bool use_split = (cfg.mode == "auto" && cfg.is_ratio > 0.1 && cfg.is_ratio < 0.95);
    const core::TimestampMs split_ts =
        use_split ? (min_ts + static_cast<core::TimestampMs>(static_cast<double>(span) * cfg.is_ratio)) : max_ts;
    res.is_from_msc = min_ts;
    res.is_to_msc = split_ts;
    res.oos_from_msc = use_split ? split_ts : min_ts;
    res.oos_to_msc = max_ts;

    // Fase 1: Ricerca Coarse su In-Sample
    const std::string p1_mode = (cfg.mode == "auto") ? "genetic" : cfg.mode;
    res.phase1_evals = run_search_phase(
        cfg, spec, presorted_ticks, res.is_from_msc, res.is_to_msc, p1_mode, cfg.max_evals, "Fase1_Coarse", total_ticks);
    compute_plateau_scores(res.phase1_evals, cfg.ranges, cfg);
    res.winner = select_plateau_winner(res.phase1_evals);

    // Fase 2: Ricerca Fine attorno al centroide Plateau (solo in modo auto e se ci sono range)
    if (cfg.mode == "auto" && !cfg.ranges.empty() && cfg.phase2_max_evals > 0u && res.winner.valid) {
        OptimizerConfig fine_cfg = cfg;
        fine_cfg.base_params = res.winner.params;
        fine_cfg.ranges = build_fine_ranges_around(res.winner, cfg.ranges);
        fine_cfg.population_size = std::min(cfg.phase2_max_evals, std::max<std::size_t>(24u, cfg.population_size / 2u));
        fine_cfg.generations = std::max<std::size_t>(4u, cfg.generations / 2u);

        res.phase2_evals = run_search_phase(
            fine_cfg,
            spec,
            presorted_ticks,
            res.is_from_msc,
            res.is_to_msc,
            "genetic",
            cfg.phase2_max_evals,
            "Fase2_Fine",
            total_ticks);
        compute_plateau_scores(res.phase2_evals, fine_cfg.ranges, fine_cfg);
        const CandidateEval fine_win = select_plateau_winner(res.phase2_evals);
        if (fine_win.valid && fine_win.plateau_score > res.winner.plateau_score) {
            res.winner = fine_win;
        }
    }

    res.validation.is_eval = res.winner;

    // Fase 3A: Validazione Out-Of-Sample (OOS) con raccolta completa deal e equity curve HTML
    res.validation.oos_eval = evaluate_single_params(
        cfg,
        spec,
        presorted_ticks,
        res.winner.params,
        {},
        res.oos_from_msc,
        res.oos_to_msc,
        true,
        &res.oos_replay_report);
    total_ticks += res.oos_replay_report.ticks_processed;

    // Fase 3B: Stress Test (+3 pt extra spread, +3 pt slippage, 100 ms latenza, media su 3 seed) su OOS
    {
        OptimizerConfig stress_cfg = cfg;
        stress_cfg.replay_cfg.fidelity = bridge::ReplayFidelity::L2_BrokerConstraints;
        stress_cfg.replay_cfg.extra_spread_pts += 3.0;
        stress_cfg.replay_cfg.max_slippage_pts += 3.0;
        stress_cfg.replay_cfg.simulated_latency_ms = std::max(cfg.replay_cfg.simulated_latency_ms, 100);

        double pf_sum = 0.0;
        double pnl_sum = 0.0;
        double dd_max = 0.0;
        std::uint64_t trades_sum = 0u;
        const std::array<std::uint64_t, 3> seeds{cfg.seed, cfg.seed + 101u, cfg.seed + 202u};
        for (std::uint64_t s : seeds) {
            stress_cfg.replay_cfg.seed = s;
            const auto se = evaluate_single_params(
                stress_cfg, spec, presorted_ticks, res.winner.params, {}, res.oos_from_msc, res.oos_to_msc, false);
            total_ticks += (res.oos_replay_report.ticks_processed);
            pf_sum += se.pf;
            pnl_sum += se.net_pnl;
            dd_max = std::max(dd_max, se.max_dd_pct);
            trades_sum += se.trades;
        }
        res.validation.stress_eval.valid = res.validation.oos_eval.valid;
        res.validation.stress_eval.params = res.winner.params;
        res.validation.stress_eval.pf = pf_sum / 3.0;
        res.validation.stress_eval.net_pnl = pnl_sum / 3.0;
        res.validation.stress_eval.max_dd_pct = dd_max;
        res.validation.stress_eval.trades = trades_sum / 3u;
    }

    // Fase 3C: Walk-Forward Rolling (K finestre sull'intero dataset)
    if (cfg.mode == "auto" && cfg.wf_folds >= 2) {
        const core::TimestampMs fold_span = span / static_cast<core::TimestampMs>(cfg.wf_folds);
        for (int f = 0; f < cfg.wf_folds; ++f) {
            const core::TimestampMs wf_from = min_ts + static_cast<core::TimestampMs>(f) * fold_span;
            const core::TimestampMs wf_to = (f == cfg.wf_folds - 1) ? max_ts : (wf_from + fold_span);
            const auto wf_eval = evaluate_single_params(
                cfg, spec, presorted_ticks, res.winner.params, {}, wf_from, wf_to, false);
            res.validation.wf_folds.push_back(wf_eval);
        }
    }

    // Fase 3D: Confronto con Baseline Live (se fornito) su OOS
    if (baseline_params.has_value() && baseline_params->is_object()) {
        res.validation.baseline_oos_eval = evaluate_single_params(
            cfg, spec, presorted_ticks, *baseline_params, {}, res.oos_from_msc, res.oos_to_msc, false);
    }

    // Gate di Promozione Anti-Overfitting
    bool ok = res.winner.valid && res.validation.oos_eval.valid;
    if (!res.winner.valid) {
        res.validation.rejection_reasons.push_back("Nessun candidato valido in Fase 1/2");
    } else {
        if (res.winner.trades < cfg.min_trades) {
            ok = false;
            res.validation.rejection_reasons.push_back(
                "Trade IS insufficienti (" + std::to_string(res.winner.trades) + " < " + std::to_string(cfg.min_trades) + ")");
        }
        if (res.validation.oos_eval.pf < cfg.oos_min_pf) {
            ok = false;
            res.validation.rejection_reasons.push_back("OOS Profit Factor sotto soglia");
        }
        if (res.validation.oos_eval.max_dd_pct > cfg.oos_max_dd_pct) {
            ok = false;
            res.validation.rejection_reasons.push_back("OOS Max Drawdown sopra soglia");
        }
        if (res.winner.pf > 1e-6 && (res.validation.oos_eval.pf / res.winner.pf) < cfg.oos_is_pf_ratio) {
            ok = false;
            res.validation.rejection_reasons.push_back("Degrado eccessivo OOS/IS PF Ratio");
        }
        if (res.validation.stress_eval.pf < cfg.stress_min_pf) {
            ok = false;
            res.validation.rejection_reasons.push_back("Stress Test Profit Factor sotto soglia");
        }
        if (res.validation.oos_eval.net_pnl <= 0.0) {
            ok = false;
            res.validation.rejection_reasons.push_back("OOS Net PnL non positivo");
        }
    }
    res.validation.promoted = ok;

    res.total_evals = res.phase1_evals.size() + res.phase2_evals.size() + 4u + res.validation.wf_folds.size();
    const auto t_end = std::chrono::steady_clock::now();
    res.elapsed_ms = std::chrono::duration<double, std::milli>(t_end - t_start).count();
    res.aggregate_tps = static_cast<double>(total_ticks) / std::max(1e-6, res.elapsed_ms / 1000.0);
    return res;
}

void write_optimization_artifacts(
    const std::filesystem::path& out_dir,
    const OptimizerConfig& cfg,
    const OptimizationResult& res) {
    std::error_code ec;
    std::filesystem::create_directories(out_dir, ec);

    write_evals_csv(out_dir / "phase1_results.csv", res.phase1_evals);
    if (!res.phase2_evals.empty()) {
        write_evals_csv(out_dir / "phase2_results.csv", res.phase2_evals);
    }

    if (res.winner.params.is_object()) {
        strategy::save_strategy_params_to_json_file(out_dir / "winner_params.json", res.winner.params);
        strategy::save_strategy_params_to_mt5_set_file(out_dir / "winner_params.set", cfg.strategy_type, res.winner.params);
    }

    const PerformanceMetrics oos_metrics = compute_performance_metrics(res.oos_replay_report);
    write_html_report(
        out_dir / "oos_report.html",
        "OOS Validazione - " + cfg.strategy_type + " [" + cfg.symbol + "]",
        res.oos_replay_report,
        oos_metrics);

    nlohmann::json wf_arr = nlohmann::json::array();
    for (const auto& wf : res.validation.wf_folds) {
        wf_arr.push_back(eval_to_json(wf));
    }

    nlohmann::json summary{
        {"strategy", cfg.strategy_type},
        {"symbol", cfg.symbol},
        {"timeframe", std::string(market::timeframe_to_string(cfg.timeframe))},
        {"mode", cfg.mode},
        {"is_from_msc", res.is_from_msc},
        {"is_to_msc", res.is_to_msc},
        {"oos_from_msc", res.oos_from_msc},
        {"oos_to_msc", res.oos_to_msc},
        {"total_evals", res.total_evals},
        {"elapsed_ms", res.elapsed_ms},
        {"aggregate_tps", res.aggregate_tps},
        {"promoted", res.validation.promoted},
        {"rejection_reasons", res.validation.rejection_reasons},
        {"winner_is", eval_to_json(res.winner)},
        {"winner_oos", eval_to_json(res.validation.oos_eval)},
        {"winner_stress", eval_to_json(res.validation.stress_eval)},
        {"walk_forward", wf_arr},
    };
    if (res.validation.baseline_oos_eval.has_value()) {
        summary["baseline_oos"] = eval_to_json(*res.validation.baseline_oos_eval);
    }

    strategy::save_strategy_params_to_json_file(out_dir / "summary.json", summary);
}

}  // namespace cpp_terminal::analytics
