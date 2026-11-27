#include "bridge/replay_adapter.hpp"

#include "risk/position_sizer.hpp"
#include "scheduler/multi_agent_scheduler.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstring>
#include <ctime>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace cpp_terminal::bridge {

namespace {

void fnv1a_mix(std::uint64_t& h, std::uint64_t v) noexcept {
    for (int b = 0; b < 8; ++b) {
        h ^= static_cast<std::uint8_t>((v >> (b * 8)) & 0xFFu);
        h *= 1099511628211ULL;
    }
}

void fnv1a_str(std::uint64_t& h, const std::string& s) noexcept {
    fnv1a_mix(h, s.size());
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
}

std::vector<std::string> split_csv_line(const std::string& line) {
    std::vector<std::string> cols;
    char delim = ',';
    if (line.find('\t') != std::string::npos) {
        delim = '\t';
    } else if (line.find(';') != std::string::npos) {
        delim = ';';
    }
    std::stringstream ss(line);
    std::string tok;
    while (std::getline(ss, tok, delim)) {
        if (!tok.empty() && tok.back() == '\r') {
            tok.pop_back();
        }
        cols.push_back(tok);
    }
    return cols;
}

bool try_parse_i64(const std::string& s, std::int64_t& out) noexcept {
    try {
        std::size_t idx = 0u;
        out = std::stoll(s, &idx);
        return idx > 0u;
    } catch (...) {
        return false;
    }
}

bool try_parse_double(const std::string& s, double& out) noexcept {
    try {
        std::size_t idx = 0u;
        out = std::stod(s, &idx);
        return idx > 0u && std::isfinite(out);
    } catch (...) {
        return false;
    }
}

bool try_parse_mt5_date_time_utc(
    const std::string& date_str,
    const std::string& time_str,
    core::TimestampMs& out_msc) noexcept {
    int y = 0;
    int m = 0;
    int d = 0;
    int hh = 0;
    int mm = 0;
    int ss = 0;
    char sep1 = 0;
    char sep2 = 0;
    {
        std::istringstream ds(date_str);
        if (!(ds >> y >> sep1 >> m >> sep2 >> d)) {
            return false;
        }
    }
    if (!time_str.empty()) {
        std::istringstream ts(time_str);
        if (!(ts >> hh >> sep1 >> mm)) {
            return false;
        }
        if (ts >> sep2 >> ss) {
        } else {
            ss = 0;
        }
    }
    if (y < 1970 || m < 1 || m > 12 || d < 1 || d > 31 || hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59) {
        return false;
    }
    std::tm tm_utc{};
    tm_utc.tm_year = y - 1900;
    tm_utc.tm_mon = m - 1;
    tm_utc.tm_mday = d;
    tm_utc.tm_hour = hh;
    tm_utc.tm_min = mm;
    tm_utc.tm_sec = ss;
    tm_utc.tm_isdst = 0;
#ifdef _WIN32
    const std::time_t epoch_sec = _mkgmtime(&tm_utc);
#else
    const std::time_t epoch_sec = timegm(&tm_utc);
#endif
    if (epoch_sec < 0) {
        return false;
    }
    out_msc = static_cast<core::TimestampMs>(epoch_sec) * 1000LL;
    return true;
}

#pragma pack(push, 1)
struct Mt5HccBar60 {
    std::int64_t time_sec;
    double open;
    double high;
    double low;
    double close;
    std::int64_t tick_volume;
    std::int32_t spread;
    std::int64_t real_volume;
};
#pragma pack(pop)
static_assert(sizeof(Mt5HccBar60) == 60, "Mt5HccBar60 deve essere 60 byte");

struct HccStampedBar {
    Mt5HccBar60 bar{};
    std::uint32_t prio = 0u;
};

bool matches_hcc_block_header(
    const std::vector<std::uint8_t>& buf,
    std::size_t pos,
    const std::string& symbol_upper) noexcept {
    if (pos + 6u > buf.size()) {
        return false;
    }
    if (buf[pos] != 0x81u || buf[pos + 1u] != 0x00u) {
        return false;
    }
    if (!symbol_upper.empty()) {
        const auto c0 = static_cast<std::uint8_t>(symbol_upper[0]);
        if (static_cast<std::uint8_t>(std::toupper(buf[pos + 2u])) != c0 || buf[pos + 3u] != 0x00u) {
            return false;
        }
    }
    if (symbol_upper.size() >= 2u) {
        const auto c1 = static_cast<std::uint8_t>(symbol_upper[1]);
        if (static_cast<std::uint8_t>(std::toupper(buf[pos + 4u])) != c1 || buf[pos + 5u] != 0x00u) {
            return false;
        }
    }
    return true;
}

bool read_mt5_hcc_bars(
    const std::filesystem::path& path,
    const std::string& symbol,
    std::uint32_t file_prio,
    core::TimestampMs from_msc,
    core::TimestampMs to_msc,
    std::vector<HccStampedBar>& out_bars,
    std::string& out_error) {
    out_error.clear();
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs.is_open()) {
        out_error = "Impossibile aprire file .hcc (forse bloccato da MT5): " + path.string();
        return false;
    }
    const std::ifstream::pos_type end_pos = ifs.tellg();
    if (end_pos < static_cast<std::ifstream::pos_type>(512)) {
        out_error = "File .hcc troppo corto: " + path.string();
        return false;
    }
    const auto file_size = static_cast<std::size_t>(end_pos);
    if (file_size > 512ULL * 1024ULL * 1024ULL) {
        out_error = "File .hcc oltre limite 512MB: " + path.string();
        return false;
    }
    ifs.seekg(0, std::ios::beg);
    std::vector<std::uint8_t> buf(file_size);
    if (!ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(file_size))) {
        out_error = "Errore lettura file .hcc: " + path.string();
        return false;
    }

    std::uint32_t magic = 0u;
    std::memcpy(&magic, buf.data(), sizeof(magic));
    if (magic != 502u) {
        out_error = "Magic .hcc non supportato (" + std::to_string(magic) + "): " + path.string();
        return false;
    }

    std::string symbol_upper = symbol;
    for (char& ch : symbol_upper) {
        ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    }

    const std::size_t scan_limit = std::min<std::size_t>(buf.size() - 189u, 262144u);
    std::size_t pos = buf.size();
    for (std::size_t i = 500u; i <= scan_limit; ++i) {
        if (matches_hcc_block_header(buf, i, symbol_upper)) {
            pos = i;
            break;
        }
    }
    if (pos >= buf.size()) {
        out_error = "Nessun blocco dati 0x0081 trovato in .hcc: " + path.string();
        return false;
    }

    const std::int64_t from_sec = (from_msc > 0) ? (from_msc / 1000LL) : 0LL;
    const std::int64_t to_sec = (to_msc > 0) ? (to_msc / 1000LL) : 0LL;
    const std::size_t before_count = out_bars.size();

    while (pos + 189u <= buf.size()) {
        if (buf[pos] != 0x81u || buf[pos + 1u] != 0x00u) {
            std::size_t next_pos = buf.size();
            for (std::size_t k = pos + 1u; k + 189u <= buf.size(); ++k) {
                if (matches_hcc_block_header(buf, k, symbol_upper)) {
                    next_pos = k;
                    break;
                }
            }
            if (next_pos >= buf.size()) {
                break;
            }
            pos = next_pos;
            continue;
        }

        std::uint32_t bar_count = 0u;
        std::memcpy(&bar_count, buf.data() + pos + 84u, sizeof(bar_count));
        const std::size_t block_bytes = 189u + static_cast<std::size_t>(bar_count) * sizeof(Mt5HccBar60);
        if (bar_count > 2500u || pos + block_bytes > buf.size()) {
            std::size_t next_pos = buf.size();
            for (std::size_t k = pos + 16u; k + 189u <= buf.size(); ++k) {
                if (matches_hcc_block_header(buf, k, symbol_upper)) {
                    next_pos = k;
                    break;
                }
            }
            if (next_pos >= buf.size()) {
                break;
            }
            pos = next_pos;
            continue;
        }

        for (std::uint32_t j = 0u; j < bar_count; ++j) {
            Mt5HccBar60 rec{};
            std::memcpy(
                &rec,
                buf.data() + pos + 189u + static_cast<std::size_t>(j) * sizeof(Mt5HccBar60),
                sizeof(Mt5HccBar60));
            if (rec.time_sec <= 946684800LL || rec.time_sec >= 4102444800LL) {
                continue;
            }
            if (!std::isfinite(rec.open) || !std::isfinite(rec.high) ||
                !std::isfinite(rec.low) || !std::isfinite(rec.close) ||
                rec.open <= 0.0 || rec.low <= 0.0 || rec.high < rec.low ||
                rec.close <= 0.0 || rec.spread < 0) {
                continue;
            }
            if (from_sec > 0LL && rec.time_sec < from_sec) {
                continue;
            }
            if (to_sec > 0LL && rec.time_sec > to_sec) {
                continue;
            }
            out_bars.push_back(HccStampedBar{rec, file_prio});
        }
        pos += block_bytes;
    }

    if (out_bars.size() == before_count && (from_sec <= 0LL && to_sec <= 0LL)) {
        out_error = "Nessuna barra M1 valida estratta da .hcc: " + path.string();
        return false;
    }
    return true;
}

std::vector<protocol::TickMsg> hcc_bars_to_ticks(
    std::vector<HccStampedBar>& bars,
    const std::string& symbol,
    double point) {
    if (bars.empty()) {
        return {};
    }
    std::sort(
        bars.begin(),
        bars.end(),
        [](const HccStampedBar& a, const HccStampedBar& b) {
            if (a.bar.time_sec != b.bar.time_sec) {
                return a.bar.time_sec < b.bar.time_sec;
            }
            return a.prio < b.prio;
        });
    bars.erase(
        std::unique(
            bars.begin(),
            bars.end(),
            [](const HccStampedBar& a, const HccStampedBar& b) {
                return a.bar.time_sec == b.bar.time_sec;
            }),
        bars.end());

    const double pt = (point > 0.0) ? point : 0.00001;
    std::vector<protocol::TickMsg> out;
    out.reserve(bars.size() * 4u);
    std::uint32_t seq = 0u;
    for (const auto& st : bars) {
        const auto& r = st.bar;
        const double sp_px = static_cast<double>(std::max<std::int32_t>(0, r.spread)) * pt;
        const core::TimestampMs bar_open_msc = static_cast<core::TimestampMs>(r.time_sec) * 1000LL;
        const std::array<double, 4> px_seq =
            (r.close >= r.open)
                ? std::array<double, 4>{r.open, r.low, r.high, r.close}
                : std::array<double, 4>{r.open, r.high, r.low, r.close};
        const std::int64_t qvol = std::max<std::int64_t>(1, r.tick_volume / 4);
        for (int k = 0; k < 4; ++k) {
            protocol::TickMsg tk;
            tk.symbol = symbol;
            tk.time_msc = bar_open_msc + static_cast<core::TimestampMs>(k) * 15000LL;
            tk.bid = px_seq[static_cast<std::size_t>(k)];
            tk.ask = tk.bid + sp_px;
            tk.last = tk.bid;
            tk.vol = qvol;
            tk.stream_seq = ++seq;
            out.push_back(std::move(tk));
        }
    }
    return out;
}

}  // namespace

ReplayAdapter::ReplayAdapter(ReplayConfig replay_cfg, core::AppConfig risk_app_cfg)
    : replay_cfg_(std::move(replay_cfg)),
      risk_app_cfg_(std::move(risk_app_cfg)),
      rng_(replay_cfg_.seed) {
    risk_app_cfg_.risk.rollover_blackout_server = replay_cfg_.rollover_blackout;
    reset_simulation_state();
}

void ReplayAdapter::register_symbol_spec(const market::SymbolSpec& spec) {
    specs_[spec.symbol] = spec;
    if (market_data_ && spec.point > 0.0) {
        market_data_->set_symbol_point(replay_cfg_.account, spec.symbol, spec.point);
    }
}

void ReplayAdapter::set_order_update_callback(
    std::function<void(const core::AccountKey&, const strategy::StrategyOrderUpdate&)> cb) {
    order_update_cb_ = std::move(cb);
}

std::optional<market::SymbolSpec> ReplayAdapter::find_spec(const std::string& symbol) const {
    if (fast_active_ && fast_spec_ptr_ != nullptr && symbol == fast_symbol_) {
        return *fast_spec_ptr_;
    }
    const auto it = specs_.find(symbol);
    if (it == specs_.end()) {
        return std::nullopt;
    }
    return it->second;
}

void ReplayAdapter::reset_simulation_state() {
    clock_.set_time(0, 0);
    rng_.seed(replay_cfg_.seed);
    if (!replay_cfg_.fast_mode) {
        market_data_ = std::make_unique<market::MarketDataStore>();
        for (const auto& [sym, sp] : specs_) {
            if (sp.point > 0.0) {
                market_data_->set_symbol_point(replay_cfg_.account, sym, sp.point);
            }
        }
    } else {
        market_data_.reset();
    }
    risk_ = std::make_unique<risk::RiskManager>(risk_app_cfg_);

    last_ticks_.clear();
    positions_.clear();
    pendings_.clear();
    entry_commission_by_pos_.clear();
    delayed_cmds_.clear();
    deals_.clear();
    equity_curve_.clear();
    closed_trade_pnls_.clear();
    closed_trades_ = 0u;
    winning_trades_ = 0u;

    fast_symbol_.clear();
    fast_active_ = false;
    has_fast_last_tick_ = false;
    fast_last_tick_ = protocol::TickMsg{};
    fast_spec_ptr_ = nullptr;
    fast_builder_ptr_ = nullptr;

    coid_seq_ = 0u;
    ticket_seq_ = 1000;
    position_seq_ = 5000;
    deal_seq_ = 8000;

    balance_ = replay_cfg_.initial_balance;
    equity_ = balance_;
    margin_ = 0.0;
    peak_equity_ = balance_;
    max_dd_pct_ = 0.0;
    gross_profit_ = 0.0;
    gross_loss_ = 0.0;
    total_commission_ = 0.0;
    total_swap_ = 0.0;
    orders_submitted_ = 0u;
    orders_filled_ = 0u;
    orders_rejected_ = 0u;
}

ReplayReport ReplayAdapter::run_ticks(
    const std::string& symbol,
    market::Timeframe tf,
    const std::vector<protocol::TickMsg>& ticks,
    strategy::StrategyHost& host) {
    const bool already_sorted = std::is_sorted(
        ticks.begin(),
        ticks.end(),
        [](const protocol::TickMsg& a, const protocol::TickMsg& b) {
            return a.time_msc < b.time_msc;
        });
    if (already_sorted) {
        return run_ticks_presorted(symbol, tf, ticks, host);
    }
    std::vector<protocol::TickMsg> sorted_ticks = ticks;
    std::stable_sort(
        sorted_ticks.begin(),
        sorted_ticks.end(),
        [](const protocol::TickMsg& a, const protocol::TickMsg& b) {
            return a.time_msc < b.time_msc;
        });
    return run_ticks_presorted(symbol, tf, sorted_ticks, host);
}

ReplayReport ReplayAdapter::run_ticks_presorted(
    const std::string& symbol,
    market::Timeframe tf,
    const std::vector<protocol::TickMsg>& presorted_ticks,
    strategy::StrategyHost& host) {
    reset_simulation_state();
    if (!replay_cfg_.fast_mode) {
        market_data_->ensure_timeframe(replay_cfg_.account, symbol, tf);
    }

    host.reset_all_for_run();

    const auto sp_it = specs_.find(symbol);
    const market::SymbolSpec* sp_ptr = (sp_it != specs_.end()) ? &sp_it->second : nullptr;
    const double point = (sp_ptr != nullptr && sp_ptr->point > 0.0) ? sp_ptr->point : 0.00001;
    const double extra_half =
        (replay_cfg_.fidelity != ReplayFidelity::L0_BasicBidAsk && replay_cfg_.extra_spread_pts > 0.0)
            ? (replay_cfg_.extra_spread_pts * 0.5 * point)
            : 0.0;

    market::BarBuilder fast_builder(tf, point, 400u);
    if (replay_cfg_.fast_mode) {
        fast_symbol_ = symbol;
        fast_active_ = true;
        fast_spec_ptr_ = sp_ptr;
        fast_builder_ptr_ = &fast_builder;
    }

    const core::TimestampMs from_msc = replay_cfg_.from_msc;
    const core::TimestampMs to_msc = replay_cfg_.to_msc;
    const core::TimestampMs tf_ms = std::max<core::TimestampMs>(60000LL, market::timeframe_duration_ms(tf));
    const core::TimestampMs warmup_start_msc =
        (from_msc > 0) ? std::max<core::TimestampMs>(0, from_msc - 350LL * tf_ms) : 0;

    auto start_it = presorted_ticks.begin();
    if (warmup_start_msc > 0) {
        start_it = std::lower_bound(
            presorted_ticks.begin(),
            presorted_ticks.end(),
            warmup_start_msc,
            [](const protocol::TickMsg& t, core::TimestampMs ts) { return t.time_msc < ts; });
    }

    std::vector<market::Bar> warmup_bars;
    if (from_msc > 0) {
        warmup_bars.reserve(360u);
    }
    bool warmup_flushed = (from_msc <= 0);

    std::uint64_t ticks_processed = 0u;
    std::uint64_t bars_closed = 0u;
    std::int64_t last_tick_day_id = -1;

    for (auto it = start_it; it != presorted_ticks.end(); ++it) {
        if (to_msc > 0 && it->time_msc > to_msc) {
            break;
        }
        protocol::TickMsg tk = *it;
        if (tk.symbol.empty()) {
            tk.symbol = symbol;
        }
        if (extra_half > 0.0 && tk.bid > extra_half) {
            tk.bid -= extra_half;
            tk.ask += extra_half;
        }

        // Fase di warm-up prima di from_msc: alimenta solo barre chiuse senza inviare ordini
        if (!warmup_flushed && tk.time_msc < from_msc) {
            if (replay_cfg_.fast_mode) {
                if (const auto closed_bar = fast_builder.on_tick(tk); closed_bar.has_value() && closed_bar->is_closed) {
                    warmup_bars.push_back(*closed_bar);
                }
            } else {
                const auto closed = market_data_->on_tick(replay_cfg_.account, tk);
                for (const auto& [bar_tf, bar] : closed) {
                    if (bar.is_closed && bar_tf == tf) {
                        warmup_bars.push_back(bar);
                    }
                }
            }
            continue;
        }
        if (!warmup_flushed) {
            if (!warmup_bars.empty()) {
                host.on_backfill_completed(replay_cfg_.account, symbol, tf, warmup_bars);
            }
            warmup_flushed = true;
        }

        clock_.set_time(tk.time_msc * 1000LL, tk.time_msc);
        if (replay_cfg_.fast_mode) {
            fast_last_tick_ = tk;
            has_fast_last_tick_ = true;
        } else {
            last_ticks_[tk.symbol] = tk;
        }
        ++ticks_processed;

        if (replay_cfg_.fast_mode) {
            const auto closed_bar = fast_builder.on_tick(tk);
            if (!delayed_cmds_.empty()) {
                process_delayed_commands(tk.time_msc);
            }
            if (!positions_.empty()) {
                evaluate_stops_and_equity(tk);
                host.on_tick(replay_cfg_.account, tk);
            } else {
                const std::int64_t cur_day = (tk.time_msc >= 0) ? (tk.time_msc / 86400000LL) : -1;
                if (cur_day != last_tick_day_id) {
                    last_tick_day_id = cur_day;
                    host.on_tick(replay_cfg_.account, tk);
                }
            }
            if (closed_bar.has_value() && closed_bar->is_closed) {
                ++bars_closed;
                host.on_bar_closed(replay_cfg_.account, tk.symbol, tf, *closed_bar);
                if (replay_cfg_.collect_deals) {
                    equity_curve_.push_back(equity_);
                }
            }
        } else {
            const auto closed = market_data_->on_tick(replay_cfg_.account, tk);
            process_delayed_commands(tk.time_msc);
            evaluate_stops_and_equity(tk);

            host.on_tick(replay_cfg_.account, tk);
            for (const auto& [bar_tf, bar] : closed) {
                if (bar.is_closed && bar_tf == tf) {
                    ++bars_closed;
                    host.on_bar_closed(replay_cfg_.account, tk.symbol, bar_tf, bar);
                    if (replay_cfg_.collect_deals) {
                        equity_curve_.push_back(equity_);
                    }
                }
            }
        }
    }

    ReplayReport rep;
    rep.fidelity = replay_cfg_.fidelity;
    rep.seed = replay_cfg_.seed;
    rep.ticks_processed = ticks_processed;
    rep.bars_closed = bars_closed;
    rep.orders_submitted = orders_submitted_;
    rep.orders_filled = orders_filled_;
    rep.orders_rejected = orders_rejected_;
    rep.closed_trades = closed_trades_;
    rep.winning_trades = winning_trades_;
    rep.initial_balance = replay_cfg_.initial_balance;
    rep.final_balance = balance_;
    rep.final_equity = equity_;
    rep.net_pnl = balance_ - replay_cfg_.initial_balance;
    rep.gross_profit = gross_profit_;
    rep.gross_loss = gross_loss_;
    rep.total_commission = total_commission_;
    rep.total_swap = total_swap_;
    rep.max_drawdown_pct = max_dd_pct_;
    if (replay_cfg_.collect_deals) {
        rep.deals = std::move(deals_);
        rep.equity_curve = std::move(equity_curve_);
    }
    rep.closed_trade_pnls = std::move(closed_trade_pnls_);

    rep.win_rate_pct = (closed_trades_ > 0u)
                           ? (static_cast<double>(winning_trades_) * 100.0) / static_cast<double>(closed_trades_)
                           : 0.0;
    rep.profit_factor = (gross_loss_ > 1e-12)
                            ? (gross_profit_ / gross_loss_)
                            : (gross_profit_ > 1e-12 ? 99.99 : 0.0);
    rep.deterministic_hash = compute_report_hash(rep);
    fast_builder_ptr_ = nullptr;
    fast_active_ = false;
    return rep;
}

double ReplayAdapter::sample_slippage_price(double point) {
    if (replay_cfg_.fidelity == ReplayFidelity::L0_BasicBidAsk || replay_cfg_.max_slippage_pts <= 0.0) {
        return 0.0;
    }
    std::uniform_real_distribution<double> dist(0.0, replay_cfg_.max_slippage_pts);
    return dist(rng_) * point;
}

execution::SubmitResult ReplayAdapter::submit_order(const risk::OrderIntent& intent) {
    execution::SubmitResult res;
    ++orders_submitted_;

    const auto sp_opt = find_spec(intent.symbol);
    const auto tk_opt = latest_tick(replay_cfg_.account, intent.symbol);
    if (!sp_opt.has_value() || !tk_opt.has_value()) {
        ++orders_rejected_;
        res.accepted = false;
        res.risk_decision.rule_id = "R15_SYMBOL_TRADABLE";
        res.risk_decision.reason = "SymbolSpec o Tick non disponibili in replay";
        res.initial_state = execution::OrderState::Rejected;
        return res;
    }
    const auto& spec = *sp_opt;

    if (scheduler_) {
        bot26::scheduler::OpenIntent sch_in{};
        sch_in.strategy_id = intent.strategy_id;
        sch_in.pool = (replay_cfg_.account.server.find("Live") != std::string::npos)
            ? bot26::scheduler::PoolId::Live
            : bot26::scheduler::PoolId::Demo;
        const auto sym_len = std::min(sch_in.symbol.size() - 1, intent.symbol.size());
        for (std::size_t c = 0; c < sym_len; ++c) {
            sch_in.symbol[c] = intent.symbol[c];
        }
        sch_in.symbol[sym_len] = '\0';
        sch_in.side = (intent.side == "BUY") ? 0 : 1;
        sch_in.sl_price = intent.sl;
        sch_in.tp_price = intent.tp;
        sch_in.signal_ts_msc = clock_.wall_ms();

        bot26::scheduler::SymbolSpecStub stub{};
        stub.margin_initial_001 = 33.0;
        stub.min_sl_loss_001 = 10.0;
        stub.raw_cost_pts = (tk_opt.has_value()) ? spec.spread_points(tk_opt->bid, tk_opt->ask) : 1.5;

        const double proj_ml = (margin_ > 0.0) ? (equity_ / margin_ * 100.0) : 1000.0;
        auto dec = scheduler_->submit_intent(
            sch_in,
            stub,
            equity_,
            margin_,
            stub.margin_initial_001,
            proj_ml,
            (replay_cfg_.margin_mode == core::MarginMode::Hedging),
            clock_.wall_ms());
        if (!dec.admitted) {
            ++orders_rejected_;
            res.accepted = false;
            res.risk_decision.rule_id = "ERR_SCHED_NO_SLOT_OR_BUDGET";
            res.risk_decision.reason = dec.reason_detail;
            res.initial_state = execution::OrderState::Rejected;
            return res;
        }
    }

    if (replay_cfg_.fidelity == ReplayFidelity::L2_BrokerConstraints && replay_cfg_.enable_risk_manager) {
        risk::PreTradeContext ctx;
        ctx.session = *account_snapshot(replay_cfg_.account);
        ctx.spec = spec;
        ctx.latest_tick = *tk_opt;
        ctx.open_positions = positions_;
        ctx.broker_check.has_order_check = true;
        ctx.broker_check.order_check_ok = true;
        ctx.current_epoch = 1u;
        ctx.now_mono_us = clock_.monotonic_us();
        ctx.server_time_msc = clock_.wall_ms();
        ctx.inflight_orders = static_cast<std::int32_t>(delayed_cmds_.size());
        ctx.max_spread_pts = 100.0;
        ctx.market_open = (spec.trade_mode != 0 && spec.trade_mode != 3);
        ctx.manual_trading_allowed = true;
        ctx.require_broker_order_check = true;

        res.risk_decision = risk_->evaluate(intent, ctx);
        if (!res.risk_decision.allowed) {
            ++orders_rejected_;
            res.accepted = false;
            res.initial_state = execution::OrderState::Rejected;
            return res;
        }
        risk_->record_order_dispatched(replay_cfg_.account, intent.strategy_id, clock_.monotonic_us());
    } else {
        if (!std::isfinite(intent.sl) || intent.sl <= 0.0) {
            ++orders_rejected_;
            res.accepted = false;
            res.risk_decision.rule_id = "R13_MANDATORY_SL";
            res.risk_decision.reason = "SL obbligatorio mancante";
            res.initial_state = execution::OrderState::Rejected;
            return res;
        }
        const double vol = spec.normalize_volume(intent.volume);
        if (vol <= 0.0) {
            ++orders_rejected_;
            res.accepted = false;
            res.risk_decision.rule_id = "R07_MAX_RISK_PER_TRADE";
            res.risk_decision.reason = "Volume normalizzato nullo";
            res.initial_state = execution::OrderState::Rejected;
            return res;
        }
        res.risk_decision.allowed = true;
        res.risk_decision.rule_id = "OK";
        res.risk_decision.normalized_volume = vol;
    }

    const core::ClientOrderId coid = ++coid_seq_;
    res.accepted = true;
    res.client_order_id = coid;

    risk::OrderIntent normalized_intent = intent;
    normalized_intent.volume = res.risk_decision.normalized_volume;

    if (replay_cfg_.fidelity == ReplayFidelity::L0_BasicBidAsk || replay_cfg_.simulated_latency_ms <= 0) {
        execute_place_now(normalized_intent, coid);
        res.initial_state = execution::OrderState::Filled;
    } else {
        DelayedCmd cmd;
        cmd.kind = DelayedCmdKind::Place;
        cmd.execute_at_msc = clock_.wall_ms() + replay_cfg_.simulated_latency_ms;
        cmd.coid = coid;
        cmd.intent = normalized_intent;
        delayed_cmds_.push_back(std::move(cmd));
        res.initial_state = execution::OrderState::Sent;
    }
    return res;
}

bool ReplayAdapter::modify_position(
    const core::AccountKey& /*key*/,
    std::int64_t position_id,
    const std::string& /*symbol*/,
    std::int64_t magic,
    double new_sl,
    double new_tp) {
    if (!core::is_managed_magic(magic) || position_id <= 0 || new_sl <= 0.0) {
        return false;
    }
    if (replay_cfg_.fidelity == ReplayFidelity::L0_BasicBidAsk || replay_cfg_.simulated_latency_ms <= 0) {
        execute_modify_now(position_id, new_sl, new_tp);
    } else {
        DelayedCmd cmd;
        cmd.kind = DelayedCmdKind::Modify;
        cmd.execute_at_msc = clock_.wall_ms() + replay_cfg_.simulated_latency_ms;
        cmd.position_id = position_id;
        cmd.magic = magic;
        cmd.new_sl = new_sl;
        cmd.new_tp = new_tp;
        delayed_cmds_.push_back(std::move(cmd));
    }
    return true;
}

bool ReplayAdapter::close_position(
    const core::AccountKey& /*key*/,
    std::int64_t position_id,
    const std::string& /*symbol*/,
    std::int64_t magic,
    double volume) {
    if (!core::is_managed_magic(magic) || position_id <= 0 || volume < 0.0) {
        return false;
    }
    if (replay_cfg_.fidelity == ReplayFidelity::L0_BasicBidAsk || replay_cfg_.simulated_latency_ms <= 0) {
        execute_close_now(position_id, volume, "SIGNAL_CLOSE");
    } else {
        DelayedCmd cmd;
        cmd.kind = DelayedCmdKind::Close;
        cmd.execute_at_msc = clock_.wall_ms() + replay_cfg_.simulated_latency_ms;
        cmd.position_id = position_id;
        cmd.magic = magic;
        cmd.volume = volume;
        delayed_cmds_.push_back(std::move(cmd));
    }
    return true;
}

bool ReplayAdapter::cancel_order(
    const core::AccountKey& /*key*/,
    std::int64_t order_ticket,
    std::int64_t magic) {
    if (!core::is_managed_magic(magic) || order_ticket <= 0) {
        return false;
    }
    const auto prev = pendings_.size();
    pendings_.erase(
        std::remove_if(
            pendings_.begin(),
            pendings_.end(),
            [order_ticket](const protocol::PendingOrderInfo& o) { return o.ticket == order_ticket; }),
        pendings_.end());
    return pendings_.size() < prev;
}

void ReplayAdapter::process_delayed_commands(core::TimestampMs current_msc) {
    std::vector<DelayedCmd> remaining;
    for (const auto& cmd : delayed_cmds_) {
        if (cmd.execute_at_msc <= current_msc) {
            switch (cmd.kind) {
                case DelayedCmdKind::Place:
                    execute_place_now(cmd.intent, cmd.coid);
                    break;
                case DelayedCmdKind::Close:
                    execute_close_now(cmd.position_id, cmd.volume, "SIGNAL_CLOSE");
                    break;
                case DelayedCmdKind::Modify:
                    execute_modify_now(cmd.position_id, cmd.new_sl, cmd.new_tp);
                    break;
            }
        } else {
            remaining.push_back(cmd);
        }
    }
    delayed_cmds_ = std::move(remaining);
}

void ReplayAdapter::execute_place_now(const risk::OrderIntent& intent, core::ClientOrderId coid) {
    const auto sp_opt = find_spec(intent.symbol);
    const auto tk_opt = latest_tick(replay_cfg_.account, intent.symbol);
    if (!sp_opt.has_value() || !tk_opt.has_value()) {
        return;
    }
    const auto& spec = *sp_opt;
    const auto& tk = *tk_opt;
    const double point = (spec.point > 0.0) ? spec.point : 0.00001;
    const double slip = sample_slippage_price(point);
    const double raw_px = (intent.side == "BUY") ? tk.ask : tk.bid;
    const double fill_px = (intent.side == "BUY") ? (raw_px + slip) : (raw_px - slip);

    const std::int64_t pos_id = ++position_seq_;
    const std::int64_t ord_tk = ++ticket_seq_;
    const std::int64_t deal_tk = ++deal_seq_;
    const std::int64_t magic = static_cast<std::int64_t>(core::make_magic32(intent.strategy_id, coid));

    protocol::OpenPositionInfo pos;
    pos.ticket = pos_id;
    pos.position_id = pos_id;
    pos.magic = magic;
    pos.symbol = intent.symbol;
    pos.side = intent.side;
    pos.volume = intent.volume;
    pos.price_open = fill_px;
    pos.sl = intent.sl;
    pos.tp = intent.tp;
    pos.time_msc = tk.time_msc;
    pos.comment = "REPLAY";
    positions_.push_back(pos);

    const double comm_in =
        (replay_cfg_.fidelity == ReplayFidelity::L2_BrokerConstraints)
            ? (-replay_cfg_.commission_per_lot_roundtrip * 0.5 * intent.volume)
            : 0.0;
    balance_ += comm_in;
    total_commission_ += comm_in;
    entry_commission_by_pos_[pos_id] = comm_in;

    if (replay_cfg_.collect_deals) {
        storage::DealRecord dr;
        dr.ticket = deal_tk;
        dr.order_ticket = ord_tk;
        dr.position_id = pos_id;
        dr.entry = "IN";
        dr.reason = "DEAL_REASON_EXPERT";
        dr.volume = intent.volume;
        dr.price = fill_px;
        dr.profit = 0.0;
        dr.commission = comm_in;
        dr.time_msc = tk.time_msc;
        dr.magic = magic;
        dr.comment = "REPLAY_IN";
        deals_.push_back(std::move(dr));
    }
    ++orders_filled_;

    if (scheduler_) {
        scheduler_->on_order_filled(intent.strategy_id, coid, pos_id, fill_px, intent.volume, tk.time_msc);
    }

    if (order_update_cb_) {
        strategy::StrategyOrderUpdate upd;
        upd.client_order_id = coid;
        upd.strategy_id = intent.strategy_id;
        upd.symbol = intent.symbol;
        upd.side = intent.side;
        upd.state = execution::OrderState::Filled;
        upd.order_ticket = ord_tk;
        upd.position_id = pos_id;
        upd.volume_filled = intent.volume;
        upd.price_fill = fill_px;
        upd.has_realized_pnl = false;
        upd.detail = "Eseguito in ReplayAdapter";
        order_update_cb_(replay_cfg_.account, upd);
    }
}

void ReplayAdapter::execute_modify_now(std::int64_t position_id, double new_sl, double new_tp) {
    for (auto& p : positions_) {
        if (p.position_id == position_id || p.ticket == position_id) {
            p.sl = new_sl;
            p.tp = new_tp;
            break;
        }
    }
}

void ReplayAdapter::execute_close_now(std::int64_t position_id, double volume, const char* reason_str) {
    for (std::size_t i = 0u; i < positions_.size(); ++i) {
        if (positions_[i].position_id == position_id || positions_[i].ticket == position_id) {
            const auto sp_opt = find_spec(positions_[i].symbol);
            const auto tk_opt = latest_tick(replay_cfg_.account, positions_[i].symbol);
            if (!tk_opt.has_value()) {
                return;
            }
            const double point = (sp_opt.has_value() && sp_opt->point > 0.0) ? sp_opt->point : 0.00001;
            const double slip = sample_slippage_price(point);
            const bool is_buy = (positions_[i].side == "BUY");
            const double raw_exit = is_buy ? (tk_opt->bid - slip) : (tk_opt->ask + slip);
            const double close_vol = (volume <= 0.0) ? positions_[i].volume : std::min(volume, positions_[i].volume);
            close_position_internal(i, close_vol, raw_exit, reason_str);
            break;
        }
    }
}

void ReplayAdapter::close_position_internal(
    std::size_t idx,
    double volume_to_close,
    double close_px,
    const char* reason_str) {
    const auto pos = positions_[idx];
    const auto sp_opt = find_spec(pos.symbol);
    const double tick_sz = (sp_opt.has_value() && sp_opt->tick_size > 0.0) ? sp_opt->tick_size : 0.00001;
    const double tick_val = (sp_opt.has_value() && sp_opt->tick_value > 0.0) ? sp_opt->tick_value : 1.0;

    const double price_delta = (pos.side == "BUY") ? (close_px - pos.price_open) : (pos.price_open - close_px);
    const double gross_pnl = (price_delta / tick_sz) * tick_val * volume_to_close;
    const double comm_out =
        (replay_cfg_.fidelity == ReplayFidelity::L2_BrokerConstraints)
            ? (-replay_cfg_.commission_per_lot_roundtrip * 0.5 * volume_to_close)
            : 0.0;

    const std::int64_t open_day = (pos.time_msc > 0) ? (pos.time_msc / 86400000LL) : 0;
    const std::int64_t close_day = (clock_.wall_ms() > 0) ? (clock_.wall_ms() / 86400000LL) : 0;
    const std::int64_t days_held = std::max<std::int64_t>(0, close_day - open_day);
    const double swap =
        (replay_cfg_.fidelity == ReplayFidelity::L2_BrokerConstraints)
            ? (static_cast<double>(days_held) * replay_cfg_.swap_per_lot_per_day * volume_to_close)
            : 0.0;

    balance_ += (gross_pnl + comm_out + swap);
    total_commission_ += comm_out;
    total_swap_ += swap;

    double comm_in_share = 0.0;
    if (const auto cit = entry_commission_by_pos_.find(pos.position_id);
        cit != entry_commission_by_pos_.end() && pos.volume > 0.0) {
        comm_in_share = cit->second * (volume_to_close / pos.volume);
    }
    const double net_trade_pnl = gross_pnl + comm_in_share + comm_out + swap;
    ++closed_trades_;
    if (net_trade_pnl >= 0.0) {
        gross_profit_ += net_trade_pnl;
        ++winning_trades_;
    } else {
        gross_loss_ += (-net_trade_pnl);
    }
    closed_trade_pnls_.push_back(net_trade_pnl);

    const core::StrategyId sid = core::extract_strategy_id(pos.magic);
    if (risk_) {
        risk_->record_trade_closed_pnl(replay_cfg_.account, sid, net_trade_pnl);
    }

    if (scheduler_) {
        scheduler_->on_trade_closed(
            static_cast<std::int32_t>(sid),
            pos.position_id,
            gross_pnl,
            comm_out,
            swap,
            net_trade_pnl,
            close_px,
            reason_str,
            clock_.wall_ms());
    }

    if (replay_cfg_.collect_deals) {
        storage::DealRecord dr;
        dr.ticket = ++deal_seq_;
        dr.order_ticket = ++ticket_seq_;
        dr.position_id = pos.position_id;
        dr.entry = "OUT";
        dr.reason = reason_str;
        dr.volume = volume_to_close;
        dr.price = close_px;
        dr.profit = gross_pnl;
        dr.commission = comm_out;
        dr.swap = swap;
        dr.time_msc = clock_.wall_ms();
        dr.magic = pos.magic;
        dr.comment = reason_str;
        deals_.push_back(std::move(dr));
    } else {
        ++deal_seq_;
        ++ticket_seq_;
    }

    if (volume_to_close + 1e-8 >= pos.volume) {
        positions_.erase(positions_.begin() + static_cast<std::ptrdiff_t>(idx));
        entry_commission_by_pos_.erase(pos.position_id);
    } else {
        positions_[idx].volume -= volume_to_close;
    }

    if (order_update_cb_) {
        strategy::StrategyOrderUpdate upd;
        upd.client_order_id = core::extract_coid_low20(pos.magic);
        upd.strategy_id = sid;
        upd.symbol = pos.symbol;
        upd.side = (pos.side == "BUY") ? "SELL" : "BUY";
        upd.state = execution::OrderState::Filled;
        upd.position_id = pos.position_id;
        upd.volume_filled = volume_to_close;
        upd.price_fill = close_px;
        upd.has_realized_pnl = true;
        upd.realized_net_pnl = net_trade_pnl;
        upd.detail = reason_str;
        order_update_cb_(replay_cfg_.account, upd);
    }
}

void ReplayAdapter::evaluate_stops_and_equity(const protocol::TickMsg& tick) {
    // 1. Controlla SL / TP su posizioni aperte del simbolo corrente (scansione inversa safe su erase)
    for (std::size_t idx = positions_.size(); idx > 0u; --idx) {
        const std::size_t i = idx - 1u;
        const auto& pos = positions_[i];
        if (pos.symbol != tick.symbol) {
            continue;
        }
        const auto sp_opt = find_spec(pos.symbol);
        const double point = (sp_opt.has_value() && sp_opt->point > 0.0) ? sp_opt->point : 0.00001;
        const bool is_buy = (pos.side == "BUY");
        const double mkt_exit = is_buy ? tick.bid : tick.ask;

        if (pos.sl > 0.0) {
            const bool hit_sl = is_buy ? (mkt_exit <= pos.sl) : (mkt_exit >= pos.sl);
            if (hit_sl) {
                const double slip = sample_slippage_price(point);
                const double gap_px = is_buy ? std::min(pos.sl, mkt_exit) - slip
                                             : std::max(pos.sl, mkt_exit) + slip;
                close_position_internal(i, pos.volume, gap_px, "DEAL_REASON_SL");
                continue;
            }
        }
        if (pos.tp > 0.0) {
            const bool hit_tp = is_buy ? (mkt_exit >= pos.tp) : (mkt_exit <= pos.tp);
            if (hit_tp) {
                close_position_internal(i, pos.volume, pos.tp, "DEAL_REASON_TP");
            }
        }
    }

    // 2. Aggiorna P/L flottante, margine ed equity / max DD
    double floating = 0.0;
    double used_margin = 0.0;
    for (auto& pos : positions_) {
        const auto sp_opt = find_spec(pos.symbol);
        const auto tk_opt = latest_tick(replay_cfg_.account, pos.symbol);
        const double tick_sz = (sp_opt.has_value() && sp_opt->tick_size > 0.0) ? sp_opt->tick_size : 0.00001;
        const double tick_val = (sp_opt.has_value() && sp_opt->tick_value > 0.0) ? sp_opt->tick_value : 1.0;
        const double csize = (sp_opt.has_value() && sp_opt->contract_size > 0.0) ? sp_opt->contract_size : 100000.0;
        const double cur_px = tk_opt.has_value()
                                  ? ((pos.side == "BUY") ? tk_opt->bid : tk_opt->ask)
                                  : pos.price_open;
        const double delta = (pos.side == "BUY") ? (cur_px - pos.price_open) : (pos.price_open - cur_px);
        pos.profit = (delta / tick_sz) * tick_val * pos.volume;
        floating += pos.profit;
        used_margin += (pos.volume * csize * pos.price_open) /
                       static_cast<double>(std::max<std::int32_t>(1, replay_cfg_.leverage));
    }

    margin_ = used_margin;
    equity_ = balance_ + floating;
    peak_equity_ = std::max(peak_equity_, equity_);
    if (peak_equity_ > 0.0 && equity_ < peak_equity_) {
        const double dd_pct = ((peak_equity_ - equity_) / peak_equity_) * 100.0;
        max_dd_pct_ = std::max(max_dd_pct_, dd_pct);
    }
}

std::vector<protocol::OpenPositionInfo> ReplayAdapter::open_positions(
    const core::AccountKey& key) const {
    if (key != replay_cfg_.account) {
        return {};
    }
    return positions_;
}

std::vector<protocol::PendingOrderInfo> ReplayAdapter::pending_orders(
    const core::AccountKey& key) const {
    if (key != replay_cfg_.account) {
        return {};
    }
    return pendings_;
}

std::optional<AccountSessionSnapshot> ReplayAdapter::account_snapshot(
    const core::AccountKey& key) const {
    if (key != replay_cfg_.account) {
        return std::nullopt;
    }
    AccountSessionSnapshot snap;
    snap.key = replay_cfg_.account;
    snap.label = "Replay Deterministico";
    snap.trade_mode = core::TradeMode::Demo;
    snap.margin_mode = replay_cfg_.margin_mode;
    snap.currency = replay_cfg_.currency;
    snap.leverage = replay_cfg_.leverage;
    snap.trading_allowed = true;
    snap.data_connected = true;
    snap.exec_connected = true;
    snap.terminal_connected = true;
    snap.health = SessionHealth::Ready;
    snap.trade_allowed_flags = {true, true, true, true};
    snap.balance = balance_;
    snap.equity = equity_;
    snap.margin = margin_;
    snap.free_margin = std::max(0.0, equity_ - margin_);
    snap.margin_level = (margin_ > 0.0) ? ((equity_ / margin_) * 100.0) : 0.0;
    snap.daily_equity_high = peak_equity_;
    snap.daily_dd_pct = max_dd_pct_;
    return snap;
}

std::optional<market::SymbolSpec> ReplayAdapter::symbol_spec(
    const core::AccountKey& key,
    const std::string& symbol) const {
    if (key != replay_cfg_.account) {
        return std::nullopt;
    }
    return find_spec(symbol);
}

std::optional<protocol::TickMsg> ReplayAdapter::latest_tick(
    const core::AccountKey& key,
    const std::string& symbol) const {
    if (key != replay_cfg_.account) {
        return std::nullopt;
    }
    if (fast_active_ && has_fast_last_tick_ && symbol == fast_symbol_) {
        return fast_last_tick_;
    }
    const auto it = last_ticks_.find(symbol);
    if (it == last_ticks_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::vector<market::Bar> ReplayAdapter::bars(
    const core::AccountKey& key,
    const std::string& symbol,
    market::Timeframe tf) const {
    if (key != replay_cfg_.account) {
        return {};
    }
    if (fast_active_ && fast_builder_ptr_ != nullptr && symbol == fast_symbol_ &&
        fast_builder_ptr_->timeframe() == tf) {
        return fast_builder_ptr_->all_bars(true);
    }
    if (!market_data_) {
        return {};
    }
    return market_data_->bars(key, symbol, tf, true);
}

std::uint64_t ReplayAdapter::compute_report_hash(const ReplayReport& rep) const noexcept {
    std::uint64_t h = 14695981039346656037ULL;
    fnv1a_mix(h, static_cast<std::uint64_t>(rep.fidelity));
    fnv1a_mix(h, rep.seed);
    fnv1a_mix(h, rep.ticks_processed);
    fnv1a_mix(h, rep.bars_closed);
    fnv1a_mix(h, rep.orders_submitted);
    fnv1a_mix(h, rep.orders_filled);
    fnv1a_mix(h, rep.orders_rejected);
    fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(rep.final_balance * 1e6)));
    fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(rep.final_equity * 1e6)));
    fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(rep.max_drawdown_pct * 1e6)));
    if (!rep.deals.empty()) {
        fnv1a_mix(h, rep.deals.size());
        for (const auto& d : rep.deals) {
            fnv1a_mix(h, static_cast<std::uint64_t>(d.ticket));
            fnv1a_mix(h, static_cast<std::uint64_t>(d.position_id));
            fnv1a_str(h, d.entry);
            fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(d.price * 1e6)));
            fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(d.volume * 1e6)));
            fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(d.profit * 1e6)));
            fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(d.commission * 1e6)));
            fnv1a_mix(h, static_cast<std::uint64_t>(d.time_msc));
        }
    } else {
        fnv1a_mix(h, rep.closed_trades);
        fnv1a_mix(h, rep.winning_trades);
        for (double pnl : rep.closed_trade_pnls) {
            fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(pnl * 1e6)));
        }
    }
    return h;
}

std::vector<protocol::TickMsg> ReplayAdapter::load_ticks_csv(
    const std::filesystem::path& path,
    const std::string& symbol) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        throw std::runtime_error("Impossibile aprire file CSV tick: " + path.string());
    }
    std::vector<protocol::TickMsg> out;
    std::string line;
    std::uint32_t seq = 0u;
    while (std::getline(ifs, line)) {
        if (line.empty()) {
            continue;
        }
        const auto cols = split_csv_line(line);
        if (cols.size() < 3u) {
            continue;
        }
        std::int64_t ts = 0;
        double bid = 0.0;
        double ask = 0.0;
        if (!try_parse_i64(cols[0], ts) || !try_parse_double(cols[1], bid) || !try_parse_double(cols[2], ask)) {
            continue;  // Salta eventuale header
        }
        std::int64_t vol = 1;
        if (cols.size() >= 4u) {
            (void)try_parse_i64(cols[3], vol);
        }
        protocol::TickMsg tk;
        tk.symbol = symbol;
        tk.time_msc = ts;
        tk.bid = bid;
        tk.ask = ask;
        tk.last = bid;
        tk.vol = vol;
        tk.stream_seq = ++seq;
        out.push_back(std::move(tk));
    }
    return out;
}

std::vector<protocol::TickMsg> ReplayAdapter::load_bars_m1_csv_as_ticks(
    const std::filesystem::path& path,
    const std::string& symbol,
    double spread_price,
    double point) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        throw std::runtime_error("Impossibile aprire file CSV barre M1: " + path.string());
    }
    std::vector<protocol::TickMsg> out;
    std::string line;
    std::uint32_t seq = 0u;
    while (std::getline(ifs, line)) {
        if (line.empty()) {
            continue;
        }
        const auto cols = split_csv_line(line);
        if (cols.size() < 5u) {
            continue;
        }

        std::int64_t ts = 0;
        double o = 0.0;
        double h = 0.0;
        double l = 0.0;
        double c = 0.0;
        std::int64_t vol = 10;
        double bar_spread_price = std::max(0.0, spread_price);

        // Formato 1: <DATE>,<TIME>,<OPEN>,<HIGH>,<LOW>,<CLOSE>[,<TICKVOL>,<VOL>,<SPREAD>] (export MT5)
        if (cols.size() >= 6u && try_parse_mt5_date_time_utc(cols[0], cols[1], ts) &&
            try_parse_double(cols[2], o) &&
            try_parse_double(cols[3], h) &&
            try_parse_double(cols[4], l) &&
            try_parse_double(cols[5], c)) {
            if (cols.size() >= 7u) {
                (void)try_parse_i64(cols[6], vol);
            }
            if (cols.size() >= 9u && point > 0.0) {
                double sp_pts = 0.0;
                if (try_parse_double(cols[8], sp_pts) && sp_pts >= 0.0) {
                    bar_spread_price = sp_pts * point;
                }
            }
        } else {
            // Formato 2: time_msc_or_sec,open,high,low,close[,vol[,spread_pts]]
            if (!try_parse_i64(cols[0], ts) ||
                !try_parse_double(cols[1], o) ||
                !try_parse_double(cols[2], h) ||
                !try_parse_double(cols[3], l) ||
                !try_parse_double(cols[4], c)) {
                continue;
            }
            if (ts > 0 && ts < 100000000000LL) {
                ts *= 1000LL;
            }
            if (cols.size() >= 6u) {
                (void)try_parse_i64(cols[5], vol);
            }
            if (cols.size() >= 7u && point > 0.0) {
                double sp_pts = 0.0;
                if (try_parse_double(cols[6], sp_pts) && sp_pts >= 0.0) {
                    bar_spread_price = sp_pts * point;
                }
            }
        }

        const std::array<double, 4> px_seq =
            (c >= o) ? std::array<double, 4>{o, l, h, c} : std::array<double, 4>{o, h, l, c};
        for (int k = 0; k < 4; ++k) {
            protocol::TickMsg tk;
            tk.symbol = symbol;
            tk.time_msc = ts + static_cast<std::int64_t>(k) * 15000LL;
            tk.bid = px_seq[static_cast<std::size_t>(k)];
            tk.ask = px_seq[static_cast<std::size_t>(k)] + bar_spread_price;
            tk.last = tk.bid;
            tk.vol = std::max<std::int64_t>(1, vol / 4);
            tk.stream_seq = ++seq;
            out.push_back(std::move(tk));
        }
    }
    return out;
}

std::vector<protocol::TickMsg> ReplayAdapter::load_ticks_or_bars_auto(
    const std::filesystem::path& path,
    const std::string& symbol,
    double point,
    double default_spread_price) {
    {
        std::string ext = path.extension().string();
        for (char& ch : ext) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }
        if (ext == ".hcc") {
            return load_mt5_hcc_file_as_ticks(path, symbol, point);
        }
    }

    // Rileva dall'header o dalla prima riga valida se il file contiene barre OHLC M1 oppure tick
    {
        std::ifstream ifs(path);
        if (!ifs.is_open()) {
            throw std::runtime_error("Impossibile aprire file storico CSV: " + path.string());
        }
        std::string line;
        while (std::getline(ifs, line)) {
            if (line.empty()) {
                continue;
            }
            const auto cols = split_csv_line(line);
            if (cols.size() >= 5u) {
                return load_bars_m1_csv_as_ticks(path, symbol, default_spread_price, point);
            }
            if (cols.size() >= 3u && cols.size() <= 4u) {
                double dummy1 = 0.0;
                double dummy2 = 0.0;
                std::int64_t dummy_ts = 0;
                if (try_parse_i64(cols[0], dummy_ts) &&
                    try_parse_double(cols[1], dummy1) &&
                    try_parse_double(cols[2], dummy2)) {
                    return load_ticks_csv(path, symbol);
                }
            }
        }
    }
    auto ticks = load_ticks_csv(path, symbol);
    if (!ticks.empty()) {
        return ticks;
    }
    return load_bars_m1_csv_as_ticks(path, symbol, default_spread_price, point);
}

std::vector<protocol::TickMsg> ReplayAdapter::load_mt5_hcc_file_as_ticks(
    const std::filesystem::path& path,
    const std::string& symbol,
    double point,
    core::TimestampMs from_msc,
    core::TimestampMs to_msc) {
    std::vector<HccStampedBar> bars;
    std::string err;
    if (!read_mt5_hcc_bars(path, symbol, 0u, from_msc, to_msc, bars, err)) {
        throw std::runtime_error(err);
    }
    return hcc_bars_to_ticks(bars, symbol, point);
}

std::vector<protocol::TickMsg> ReplayAdapter::load_mt5_hcc_files_as_ticks(
    const std::vector<std::filesystem::path>& paths,
    const std::string& symbol,
    double point,
    core::TimestampMs from_msc,
    core::TimestampMs to_msc) {
    std::vector<HccStampedBar> bars;
    bars.reserve(paths.size() * 260000u);
    std::string err;
    for (std::size_t idx = 0u; idx < paths.size(); ++idx) {
        (void)read_mt5_hcc_bars(
            paths[idx], symbol, static_cast<std::uint32_t>(idx), from_msc, to_msc, bars, err);
    }
    return hcc_bars_to_ticks(bars, symbol, point);
}

std::vector<protocol::TickMsg> ReplayAdapter::generate_synthetic_trend_ticks(
    const std::string& symbol,
    core::TimestampMs start_msc,
    int num_bars_m1,
    double start_price,
    double point) {
    std::vector<protocol::TickMsg> out;
    if (num_bars_m1 <= 0) {
        return out;
    }
    out.reserve(static_cast<std::size_t>(num_bars_m1) * 4u);
    const double spread = point * 12.0;
    std::uint32_t seq = 0u;
    double prev_px = start_price;

    // Genera un'onda ciclica deterministica multi-oscillazione che innesca crossover netti EMA 9/21
    for (int b = 0; b < num_bars_m1; ++b) {
        const core::TimestampMs bar_open = start_msc + static_cast<core::TimestampMs>(b) * 60000LL;
        const double phase = static_cast<double>(b) * 0.28;
        const double target_close = start_price +
                                    (std::sin(phase) * 260.0 + std::sin(phase * 0.37) * 120.0 + static_cast<double>(b) * 1.5) *
                                        point;
        const double open = prev_px;
        const double close = target_close;
        const double hi = std::max(open, close) + 35.0 * point;
        const double lo = std::min(open, close) - 35.0 * point;
        prev_px = close;

        const std::array<double, 4> seq_px =
            (close >= open) ? std::array<double, 4>{open, lo, hi, close}
                            : std::array<double, 4>{open, hi, lo, close};
        for (int k = 0; k < 4; ++k) {
            protocol::TickMsg tk;
            tk.symbol = symbol;
            tk.time_msc = bar_open + static_cast<core::TimestampMs>(k) * 15000LL;
            tk.bid = seq_px[static_cast<std::size_t>(k)];
            tk.ask = seq_px[static_cast<std::size_t>(k)] + spread;
            tk.last = tk.bid;
            tk.vol = 10;
            tk.stream_seq = ++seq;
            out.push_back(std::move(tk));
        }
    }
    return out;
}

}  // namespace cpp_terminal::bridge
