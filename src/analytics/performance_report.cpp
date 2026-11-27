#include "analytics/performance_report.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <map>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <vector>

namespace cpp_terminal::analytics {

namespace {

std::string html_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) {
        switch (c) {
            case '&':  out += "&amp;"; break;
            case '<':  out += "&lt;"; break;
            case '>':  out += "&gt;"; break;
            case '"':  out += "&quot;"; break;
            default:   out.push_back(c); break;
        }
    }
    return out;
}

std::string fmt_fixed(double v, int prec = 2) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(prec) << v;
    return oss.str();
}

std::string fmt_hex64(std::uint64_t v) {
    std::ostringstream oss;
    oss << "0x" << std::hex << std::uppercase << std::setw(16) << std::setfill('0') << v;
    return oss.str();
}

}  // namespace

PerformanceMetrics compute_performance_metrics(const bridge::ReplayReport& rep) {
    PerformanceMetrics m;
    m.net_pnl = rep.net_pnl;
    m.max_drawdown_pct = rep.max_drawdown_pct;
    m.deterministic_hash = rep.deterministic_hash;

    std::map<std::int64_t, double> entry_comm_by_pos;
    std::vector<double> trade_pnls;
    double best_trade = 0.0;
    double worst_trade = 0.0;

    if (!rep.deals.empty()) {
        for (const auto& d : rep.deals) {
            if (d.entry == "IN") {
                entry_comm_by_pos[d.position_id] += d.commission;
            } else if (d.entry == "OUT" || d.entry == "OUT_BY" || d.entry == "INOUT") {
                double comm_in = 0.0;
                if (const auto it = entry_comm_by_pos.find(d.position_id); it != entry_comm_by_pos.end()) {
                    comm_in = it->second;
                    it->second = 0.0;
                }
                const double pnl = d.profit + d.commission + d.swap + d.fee + comm_in;
                trade_pnls.push_back(pnl);
                ++m.trades_total;
                if (pnl >= 0.0) {
                    ++m.wins;
                    m.gross_profit += pnl;
                    best_trade = std::max(best_trade, pnl);
                } else {
                    ++m.losses;
                    m.gross_loss += (-pnl);
                    worst_trade = std::max(worst_trade, -pnl);
                }
            }
        }
    } else if (!rep.closed_trade_pnls.empty()) {
        trade_pnls = rep.closed_trade_pnls;
        for (double pnl : trade_pnls) {
            ++m.trades_total;
            if (pnl >= 0.0) {
                ++m.wins;
                m.gross_profit += pnl;
                best_trade = std::max(best_trade, pnl);
            } else {
                ++m.losses;
                m.gross_loss += (-pnl);
                worst_trade = std::max(worst_trade, -pnl);
            }
        }
    } else if (rep.closed_trades > 0u) {
        m.trades_total = rep.closed_trades;
        m.wins = rep.winning_trades;
        m.losses = (m.trades_total >= m.wins) ? (m.trades_total - m.wins) : 0u;
        m.gross_profit = rep.gross_profit;
        m.gross_loss = rep.gross_loss;
    }

    if (m.trades_total > 0u) {
        m.win_rate_pct = (static_cast<double>(m.wins) * 100.0) / static_cast<double>(m.trades_total);
        m.expectancy = m.net_pnl / static_cast<double>(m.trades_total);
    }
    if (m.wins > 0u) {
        m.avg_win = m.gross_profit / static_cast<double>(m.wins);
    }
    if (m.losses > 0u) {
        m.avg_loss = m.gross_loss / static_cast<double>(m.losses);
    }
    if (m.gross_loss > 1e-12) {
        m.profit_factor = m.gross_profit / m.gross_loss;
    } else if (m.gross_profit > 1e-12) {
        m.profit_factor = 99.99;
    }

    if (trade_pnls.size() >= 2u) {
        const double n = static_cast<double>(trade_pnls.size());
        double sum = 0.0;
        for (double x : trade_pnls) {
            sum += x;
        }
        const double mean = sum / n;
        double var_sum = 0.0;
        double down_sq_sum = 0.0;
        for (double x : trade_pnls) {
            const double diff = x - mean;
            var_sum += diff * diff;
            if (x < 0.0) {
                down_sq_sum += x * x;
            }
        }
        const double stddev = std::sqrt(var_sum / (n - 1.0));
        const double down_std = std::sqrt(down_sq_sum / (n - 1.0));
        if (stddev > 1e-12) {
            m.sqn = (std::sqrt(n) * mean) / stddev;
            m.sharpe_ratio = m.sqn;
        }
        if (down_std > 1e-12) {
            m.sortino_ratio = (std::sqrt(n) * mean) / down_std;
        } else if (mean > 0.0) {
            m.sortino_ratio = 99.99;
        }
    }

    double max_eq_up = best_trade;
    double max_eq_dd = worst_trade;
    double rolling_peak = rep.initial_balance;
    for (double eq : rep.equity_curve) {
        rolling_peak = std::max(rolling_peak, eq);
        max_eq_up = std::max(max_eq_up, eq - rep.initial_balance);
        max_eq_dd = std::max(max_eq_dd, rolling_peak - eq);
    }
    m.max_favorable_excursion = std::max(0.0, max_eq_up);
    m.max_adverse_excursion = std::max(0.0, max_eq_dd);
    return m;
}

std::string render_html_report(
    const std::string& title,
    const bridge::ReplayReport& rep,
    const PerformanceMetrics& metrics) {
    constexpr double kW = 920.0;
    constexpr double kH = 260.0;
    constexpr double kPad = 24.0;

    std::vector<double> curve = rep.equity_curve;
    if (curve.empty()) {
        curve.push_back(rep.initial_balance);
        curve.push_back(rep.final_equity);
    } else if (curve.size() == 1u) {
        curve.push_back(curve.front());
    }

    const auto [min_it, max_it] = std::minmax_element(curve.begin(), curve.end());
    const double min_eq = *min_it;
    const double max_eq = *max_it;
    const double span_eq = std::max(1.0, max_eq - min_eq);

    std::ostringstream poly;
    for (std::size_t i = 0u; i < curve.size(); ++i) {
        const double tx = static_cast<double>(i) / static_cast<double>(curve.size() - 1u);
        const double ty = (curve[i] - min_eq) / span_eq;
        const double x = kPad + tx * (kW - 2.0 * kPad);
        const double y = (kH - kPad) - ty * (kH - 2.0 * kPad);
        if (i > 0u) {
            poly << ' ';
        }
        poly << fmt_fixed(x, 1) << ',' << fmt_fixed(y, 1);
    }

    std::ostringstream html;
    html << "<!DOCTYPE html>\n<html lang=\"it\">\n<head>\n<meta charset=\"utf-8\">\n"
         << "<title>" << html_escape(title) << "</title>\n"
         << "<style>"
         << "body{background:#020408;color:#D6F6FF;font-family:Consolas,monospace;margin:24px;}"
         << "h1{color:#00E5FF;letter-spacing:1.5px;font-size:20px;margin-bottom:8px;}"
         << ".grid{display:grid;grid-template-columns:repeat(4,minmax(160px,1fr));gap:10px;margin:14px 0;}"
         << ".card{background:#061224;border:1px solid #0088FF;padding:10px;border-radius:4px;}"
         << ".lbl{font-size:11px;color:#7BA8C7;text-transform:uppercase;}"
         << ".val{font-size:17px;color:#33F6FF;margin-top:4px;font-weight:bold;}"
         << ".pos{color:#00FFAA;} .neg{color:#FF3355;}"
         << "svg{width:100%;max-width:920px;background:#040C18;border:1px solid #0066AA;border-radius:4px;}"
         << "table{width:100%;border-collapse:collapse;margin-top:16px;font-size:12px;}"
         << "th,td{border:1px solid #0B2A4A;padding:5px 8px;text-align:right;}"
         << "th{background:#071830;color:#00E5FF;text-align:center;}"
         << "td.txt{text-align:left;}"
         << "</style>\n</head>\n<body>\n";

    html << "<h1>CPP-TERMINAL // " << html_escape(title) << "</h1>\n";
    html << "<div>Hash deterministico FNV-1a: <strong>" << fmt_hex64(metrics.deterministic_hash)
         << "</strong> | Ticks: " << rep.ticks_processed
         << " | Barre: " << rep.bars_closed
         << " | Ordini Fill/Sub/Rej: " << rep.orders_filled << "/" << rep.orders_submitted << "/" << rep.orders_rejected
         << "</div>\n";

    const char* pnl_cls = (metrics.net_pnl >= 0.0) ? "val pos" : "val neg";
    html << "<div class=\"grid\">"
         << "<div class=\"card\"><div class=\"lbl\">Balance / Equity</div><div class=\"val\">"
         << fmt_fixed(rep.final_balance) << " / " << fmt_fixed(rep.final_equity) << "</div></div>"
         << "<div class=\"card\"><div class=\"lbl\">Net P&amp;L</div><div class=\"" << pnl_cls << "\">"
         << fmt_fixed(metrics.net_pnl) << "</div></div>"
         << "<div class=\"card\"><div class=\"lbl\">Trades / WR% / PF</div><div class=\"val\">"
         << metrics.trades_total << " / " << fmt_fixed(metrics.win_rate_pct, 1) << "% / "
         << fmt_fixed(metrics.profit_factor) << "</div></div>"
         << "<div class=\"card\"><div class=\"lbl\">Max Drawdown</div><div class=\"val\">"
         << fmt_fixed(metrics.max_drawdown_pct) << "%</div></div>"
         << "<div class=\"card\"><div class=\"lbl\">Sharpe / Sortino</div><div class=\"val\">"
         << fmt_fixed(metrics.sharpe_ratio) << " / " << fmt_fixed(metrics.sortino_ratio) << "</div></div>"
         << "<div class=\"card\"><div class=\"lbl\">SQN / Expectancy</div><div class=\"val\">"
         << fmt_fixed(metrics.sqn) << " / " << fmt_fixed(metrics.expectancy) << "</div></div>"
         << "<div class=\"card\"><div class=\"lbl\">MFE / MAE</div><div class=\"val\">"
         << fmt_fixed(metrics.max_favorable_excursion) << " / " << fmt_fixed(metrics.max_adverse_excursion) << "</div></div>"
         << "<div class=\"card\"><div class=\"lbl\">Commissioni / Swap</div><div class=\"val\">"
         << fmt_fixed(rep.total_commission) << " / " << fmt_fixed(rep.total_swap) << "</div></div>"
         << "</div>\n";

    html << "<div><svg viewBox=\"0 0 920 260\" xmlns=\"http://www.w3.org/2000/svg\">"
         << "<line x1=\"24\" y1=\"24\" x2=\"24\" y2=\"236\" stroke=\"#12406A\" stroke-width=\"1\"/>"
         << "<line x1=\"24\" y1=\"236\" x2=\"896\" y2=\"236\" stroke=\"#12406A\" stroke-width=\"1\"/>"
         << "<polyline fill=\"none\" stroke=\"#00E5FF\" stroke-width=\"2\" points=\"" << poly.str() << "\"/>"
         << "</svg></div>\n";

    html << "<table><thead><tr><th>Deal</th><th>PosID</th><th>Entry</th><th>Motivo</th>"
         << "<th>Vol</th><th>Prezzo</th><th>Profitto</th><th>Comm</th><th>TimeMs</th></tr></thead><tbody>\n";
    for (const auto& d : rep.deals) {
        html << "<tr>"
             << "<td>" << d.ticket << "</td>"
             << "<td>" << d.position_id << "</td>"
             << "<td class=\"txt\">" << html_escape(d.entry) << "</td>"
             << "<td class=\"txt\">" << html_escape(d.reason) << "</td>"
             << "<td>" << fmt_fixed(d.volume, 2) << "</td>"
             << "<td>" << fmt_fixed(d.price, 5) << "</td>"
             << "<td>" << fmt_fixed(d.profit, 2) << "</td>"
             << "<td>" << fmt_fixed(d.commission, 2) << "</td>"
             << "<td>" << d.time_msc << "</td>"
             << "</tr>\n";
    }
    html << "</tbody></table>\n</body>\n</html>\n";
    return html.str();
}

void write_html_report(
    const std::filesystem::path& output_path,
    const std::string& title,
    const bridge::ReplayReport& rep,
    const PerformanceMetrics& metrics) {
    std::error_code ec;
    if (output_path.has_parent_path()) {
        std::filesystem::create_directories(output_path.parent_path(), ec);
    }
    std::ofstream ofs(output_path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        throw std::runtime_error("Impossibile scrivere report HTML in: " + output_path.string());
    }
    const std::string html = render_html_report(title, rep, metrics);
    ofs.write(html.data(), static_cast<std::streamsize>(html.size()));
    ofs.flush();
}

}  // namespace cpp_terminal::analytics
