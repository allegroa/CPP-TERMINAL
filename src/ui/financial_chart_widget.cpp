#include "ui/financial_chart_widget.hpp"

#include "ui/jarvis_backdrop_widget.hpp"

#include <QColor>
#include <QDateTime>
#include <QFont>
#include <QFontMetricsF>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPaintEvent>
#include <QPen>
#include <QTimeZone>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace cpp_terminal::ui {

namespace {

constexpr int kMinVisibleBars = 20;
constexpr int kMaxVisibleBars = 600;

QString format_bar_time(core::TimestampMs open_time_msc, market::Timeframe tf) {
    const QDateTime dt = QDateTime::fromMSecsSinceEpoch(open_time_msc, QTimeZone::utc());
    if (tf == market::Timeframe::H4 || tf == market::Timeframe::D1) {
        return dt.toString(QStringLiteral("dd/MM HH:mm"));
    }
    return dt.toString(QStringLiteral("HH:mm"));
}

}  // namespace

FinancialChartWidget::FinancialChartWidget(QWidget* parent)
    : QOpenGLWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    elapsed_.start();
    connect(&frame_timer_, &QTimer::timeout, this, &FinancialChartWidget::on_frame_tick);
    set_target_fps(30);
}

void FinancialChartWidget::set_target_fps(int fps) {
    const int clamped = std::clamp(fps, 1, 120);
    const int interval_ms = std::max(8, 1000 / clamped);
    frame_timer_.start(interval_ms);
}

void FinancialChartWidget::set_hud_opacity(double opacity) {
    hud_opacity_ = std::clamp(opacity, 0.05, 1.0);
    update();
}

void FinancialChartWidget::set_engine_status(core::EngineStatus status) {
    if (status_ == status && status != core::EngineStatus::OrderPulse) {
        return;
    }
    status_ = status;
    if (status == core::EngineStatus::OrderPulse) {
        pulse_intensity_ = 1.0;
    }
    update();
}

void FinancialChartWidget::trigger_order_pulse() {
    pulse_intensity_ = 1.0;
    update();
}

void FinancialChartWidget::set_chart_visible(bool visible) {
    if (chart_visible_ != visible) {
        chart_visible_ = visible;
        update();
    }
}

void FinancialChartWidget::set_indicator_flags(const ChartIndicatorFlags& flags) {
    ind_flags_ = flags;
    update();
}

void FinancialChartWidget::reset_view() {
    view_count_ = 120;
    auto_scroll_ = true;
    view_right_idx_ = static_cast<int>(bars_.size());
    update();
}

void FinancialChartWidget::set_order_preview(const ChartOrderPreview& preview) {
    order_preview_ = preview;
    update();
}

void FinancialChartWidget::clear_order_preview() {
    order_preview_ = ChartOrderPreview{};
    drag_line_ = DragLineTarget::None;
    unsetCursor();
    update();
}

void FinancialChartWidget::set_open_positions_overlay(const std::vector<core::UiPositionRow>& positions) {
    open_positions_ = positions;
    update();
}

FinancialChartWidget::DragLineTarget FinancialChartWidget::hit_test_preview_line(double y) const noexcept {
    if (!order_preview_.active || last_price_rect_.height() <= 1.0 || last_span_p_ <= 0.0) {
        return DragLineTarget::None;
    }
    auto y_for = [&](double px) -> double {
        const double norm = (px - last_min_p_) / last_span_p_;
        return last_price_rect_.bottom() - norm * last_price_rect_.height();
    };
    constexpr double kTolPx = 7.0;
    if (order_preview_.sl > 0.0 && std::abs(y - y_for(order_preview_.sl)) <= kTolPx) {
        return DragLineTarget::Sl;
    }
    if (order_preview_.tp > 0.0 && std::abs(y - y_for(order_preview_.tp)) <= kTolPx) {
        return DragLineTarget::Tp;
    }
    if (order_preview_.type != "MARKET" &&
        order_preview_.entry > 0.0 &&
        std::abs(y - y_for(order_preview_.entry)) <= kTolPx) {
        return DragLineTarget::Entry;
    }
    return DragLineTarget::None;
}

double FinancialChartWidget::y_to_clamped_price(double y) const noexcept {
    if (last_price_rect_.height() <= 1.0) {
        return 0.0;
    }
    const double cy = std::clamp(y, last_price_rect_.top() + 2.0, last_price_rect_.bottom() - 2.0);
    const double norm = (last_price_rect_.bottom() - cy) / last_price_rect_.height();
    const double raw = last_min_p_ + norm * last_span_p_;
    const double scale = std::pow(10.0, std::clamp(digits_, 0, 8));
    return std::round(raw * scale) / scale;
}

bool FinancialChartWidget::series_matches(
    const std::string& symbol,
    market::Timeframe tf,
    const std::vector<market::Bar>& bars) const noexcept {
    if (symbol_ != symbol || tf_ != tf || bars_.size() != bars.size()) {
        return false;
    }
    if (bars.empty()) {
        return true;
    }
    const auto& a_front = bars_.front();
    const auto& b_front = bars.front();
    const auto& a_back = bars_.back();
    const auto& b_back = bars.back();
    return a_front.open_time_msc == b_front.open_time_msc &&
           a_back.open_time_msc == b_back.open_time_msc &&
           a_back.high == b_back.high &&
           a_back.low == b_back.low &&
           a_back.close == b_back.close &&
           a_back.tick_volume == b_back.tick_volume;
}

void FinancialChartWidget::set_series(
    const std::string& symbol,
    market::Timeframe tf,
    std::int32_t digits,
    double point,
    const std::vector<market::Bar>& bars,
    const std::optional<protocol::TickMsg>& latest_tick) {
    const bool sym_or_tf_changed = (symbol_ != symbol || tf_ != tf);
    const bool bars_changed = !series_matches(symbol, tf, bars);
    bool tick_changed = false;
    if (latest_tick_.has_value() != latest_tick.has_value()) {
        tick_changed = true;
    } else if (latest_tick_.has_value() && latest_tick.has_value()) {
        tick_changed = (latest_tick_->time_msc != latest_tick->time_msc ||
                        latest_tick_->bid != latest_tick->bid ||
                        latest_tick_->ask != latest_tick->ask);
    }

    if (!bars_changed && !tick_changed && digits_ == digits && point_ == point) {
        return;
    }

    symbol_ = symbol;
    tf_ = tf;
    digits_ = std::clamp(digits, 0, 8);
    point_ = (point > 0.0) ? point : 0.00001;
    latest_tick_ = latest_tick;

    if (bars_changed) {
        bars_ = bars;
        recompute_indicators();
        if (sym_or_tf_changed || auto_scroll_) {
            auto_scroll_ = true;
            view_right_idx_ = static_cast<int>(bars_.size());
        } else {
            view_right_idx_ = std::clamp(view_right_idx_, 0, static_cast<int>(bars_.size()));
        }
    }
    update();
}

void FinancialChartWidget::recompute_indicators() {
    const std::size_t n = bars_.size();
    sma20_.assign(n, std::nullopt);
    ema20_.assign(n, std::nullopt);
    ema50_.assign(n, std::nullopt);
    bb_.assign(n, std::nullopt);
    vwap_.assign(n, std::nullopt);
    rsi_.assign(n, std::nullopt);
    atr14_.assign(n, std::nullopt);

    if (n == 0u) {
        return;
    }

    market::SmaIndicator sma20_ind(20u);
    market::EmaIndicator ema20_ind(20u);
    market::EmaIndicator ema50_ind(50u);
    market::BollingerBandsIndicator bb_ind(20u, 2.0);
    market::RsiIndicator rsi_ind(14u);
    market::AtrIndicator atr14_ind(14u);
    market::VwapIndicator vwap_ind;

    std::int64_t current_day = bars_[0].open_time_msc / 86400000LL;
    for (std::size_t i = 0u; i < n; ++i) {
        const auto& b = bars_[i];
        const std::int64_t day = b.open_time_msc / 86400000LL;
        if (day != current_day) {
            current_day = day;
            vwap_ind.reset();
        }
        sma20_[i] = sma20_ind.update(b.close);
        ema20_[i] = ema20_ind.update(b.close);
        ema50_[i] = ema50_ind.update(b.close);
        bb_[i] = bb_ind.update(b.close);
        rsi_[i] = rsi_ind.update(b.close);
        atr14_[i] = atr14_ind.update(b.high, b.low, b.close);
        const double vol = static_cast<double>(b.real_volume > 0 ? b.real_volume : std::max<std::int64_t>(1, b.tick_volume));
        vwap_[i] = vwap_ind.update(b.high, b.low, b.close, vol);
    }
}

void FinancialChartWidget::visible_range(int& first_idx, int& last_idx) const noexcept {
    const int n = static_cast<int>(bars_.size());
    if (n <= 0) {
        first_idx = 0;
        last_idx = 0;
        return;
    }
    const int right = auto_scroll_ ? n : std::clamp(view_right_idx_, 1, n);
    last_idx = right;
    first_idx = std::max(0, last_idx - view_count_);
}

void FinancialChartWidget::initializeGL() {
}

void FinancialChartWidget::on_frame_tick() {
    if (!isVisible()) {
        return;
    }
    const double now_sec = static_cast<double>(elapsed_.elapsed()) * 0.001;
    const double dt = std::clamp(now_sec - time_sec_, 0.0, 0.1);
    time_sec_ = now_sec;
    if (pulse_intensity_ > 0.0) {
        pulse_intensity_ = std::max(0.0, pulse_intensity_ - dt * 1.4);
    }
    update();
}

void FinancialChartWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    const QRectF full_rect(0.0, 0.0, static_cast<double>(width()), static_cast<double>(height()));
    paint_jarvis_scene(p, full_rect, time_sec_, hud_opacity_, status_, pulse_intensity_);

    if (!chart_visible_) {
        return;
    }

    // Velo traslucido per mantenere visibili gli anelli J.A.R.V.I.S. senza ridurre contrasto candele
    p.fillRect(full_rect, QColor(2, 6, 14, 155));

    const double w = full_rect.width();
    const double h = full_rect.height();
    if (w < 180.0 || h < 140.0) {
        return;
    }

    const double left_pad = 12.0;
    const double top_pad = 30.0;
    const double right_axis_w = 78.0;
    const double bottom_axis_h = 24.0;

    const double total_plot_h = h - top_pad - bottom_axis_h;
    const bool draw_subchart = (ind_flags_.subchart_mode != ChartSubchartMode::Off) && (total_plot_h >= 210.0);
    const double rsi_h = draw_subchart ? std::max(64.0, total_plot_h * 0.22) : 0.0;
    const double rsi_gap = draw_subchart ? 8.0 : 0.0;
    const double price_h = std::max(60.0, total_plot_h - rsi_h - rsi_gap);
    const double plot_w = std::max(40.0, w - left_pad - right_axis_w);

    const QRectF price_rect(left_pad, top_pad, plot_w, price_h);
    const QRectF rsi_rect(left_pad, top_pad + price_h + rsi_gap, plot_w, rsi_h);

    p.setRenderHint(QPainter::Antialiasing, false);
    p.setPen(QPen(QColor(0, 180, 255, 70), 1.0));
    p.drawRect(price_rect);
    if (draw_subchart) {
        p.drawRect(rsi_rect);
    }

    const QString tf_label = QString::fromUtf8(
        market::timeframe_to_string(tf_).data(),
        static_cast<int>(market::timeframe_to_string(tf_).size()));

    if (bars_.empty()) {
        last_price_rect_ = QRectF();
        QFont msg_font(QStringLiteral("Consolas"), 10, QFont::Bold);
        p.setFont(msg_font);
        p.setPen(QColor(124, 200, 248));
        QString waiting = QStringLiteral("%1 [%2] — In attesa di storico / candele da MT5...")
                              .arg(QString::fromStdString(symbol_), tf_label);
        if (latest_tick_.has_value()) {
            waiting += QStringLiteral("\nBid: %1  |  Ask: %2")
                           .arg(latest_tick_->bid, 0, 'f', digits_)
                           .arg(latest_tick_->ask, 0, 'f', digits_);
        }
        p.drawText(price_rect, Qt::AlignCenter, waiting);
        return;
    }

    int first_idx = 0;
    int last_idx = 0;
    visible_range(first_idx, last_idx);
    const int vis_n = std::max(1, last_idx - first_idx);

    double min_p = std::numeric_limits<double>::max();
    double max_p = std::numeric_limits<double>::lowest();
    for (int i = first_idx; i < last_idx; ++i) {
        const auto& b = bars_[static_cast<std::size_t>(i)];
        min_p = std::min(min_p, b.low);
        max_p = std::max(max_p, b.high);
        if (ind_flags_.show_sma20 && sma20_[static_cast<std::size_t>(i)].has_value()) {
            const double v = *sma20_[static_cast<std::size_t>(i)];
            min_p = std::min(min_p, v);
            max_p = std::max(max_p, v);
        }
        if (ind_flags_.show_ema20 && ema20_[static_cast<std::size_t>(i)].has_value()) {
            const double v = *ema20_[static_cast<std::size_t>(i)];
            min_p = std::min(min_p, v);
            max_p = std::max(max_p, v);
        }
        if (ind_flags_.show_ema50 && ema50_[static_cast<std::size_t>(i)].has_value()) {
            const double v = *ema50_[static_cast<std::size_t>(i)];
            min_p = std::min(min_p, v);
            max_p = std::max(max_p, v);
        }
        if (ind_flags_.show_bollinger && bb_[static_cast<std::size_t>(i)].has_value()) {
            const auto& bv = *bb_[static_cast<std::size_t>(i)];
            min_p = std::min(min_p, bv.lower);
            max_p = std::max(max_p, bv.upper);
        }
        if (ind_flags_.show_vwap && vwap_[static_cast<std::size_t>(i)].has_value()) {
            const double v = *vwap_[static_cast<std::size_t>(i)];
            min_p = std::min(min_p, v);
            max_p = std::max(max_p, v);
        }
    }
    if (auto_scroll_ && latest_tick_.has_value()) {
        if (latest_tick_->bid > 0.0) {
            min_p = std::min(min_p, latest_tick_->bid);
            max_p = std::max(max_p, latest_tick_->bid);
        }
        if (latest_tick_->ask > 0.0) {
            min_p = std::min(min_p, latest_tick_->ask);
            max_p = std::max(max_p, latest_tick_->ask);
        }
    }
    if (order_preview_.active) {
        if (order_preview_.entry > 0.0) {
            min_p = std::min(min_p, order_preview_.entry);
            max_p = std::max(max_p, order_preview_.entry);
        }
        if (order_preview_.sl > 0.0) {
            min_p = std::min(min_p, order_preview_.sl);
            max_p = std::max(max_p, order_preview_.sl);
        }
        if (order_preview_.tp > 0.0) {
            min_p = std::min(min_p, order_preview_.tp);
            max_p = std::max(max_p, order_preview_.tp);
        }
    }

    const double raw_span = std::max(point_ * 20.0, max_p - min_p);
    min_p -= raw_span * 0.06;
    max_p += raw_span * 0.06;
    const double span_p = std::max(1e-9, max_p - min_p);

    last_price_rect_ = price_rect;
    last_min_p_ = min_p;
    last_span_p_ = span_p;

    auto y_for_price = [&](double px) -> double {
        const double norm = (px - min_p) / span_p;
        return price_rect.bottom() - norm * price_rect.height();
    };
    auto price_for_y = [&](double y) -> double {
        const double norm = (price_rect.bottom() - y) / std::max(1.0, price_rect.height());
        return min_p + norm * span_p;
    };

    QFont axis_font(QStringLiteral("Consolas"), 8);
    p.setFont(axis_font);

    // Griglia orizzontale e asse Y prezzi
    const int y_lines = 5;
    for (int g = 0; g <= y_lines; ++g) {
        const double frac = static_cast<double>(g) / static_cast<double>(y_lines);
        const double y = price_rect.bottom() - frac * price_rect.height();
        const double px = min_p + frac * span_p;
        p.setPen(QPen(QColor(0, 145, 255, 36), 1.0, Qt::DotLine));
        p.drawLine(QPointF(price_rect.left(), y), QPointF(price_rect.right(), y));

        p.setPen(QColor(135, 210, 245));
        p.drawText(
            QRectF(price_rect.right() + 4.0, y - 9.0, right_axis_w - 6.0, 18.0),
            Qt::AlignVCenter | Qt::AlignLeft,
            QString::number(px, 'f', digits_));
    }

    const double slot_w = price_rect.width() / static_cast<double>(vis_n);
    auto x_center_for_vis = [&](int vis_offset) -> double {
        return price_rect.left() + (static_cast<double>(vis_offset) + 0.5) * slot_w;
    };

    // Griglia verticale e asse X orario server
    const int x_step = std::max(1, vis_n / 6);
    for (int v = 0; v < vis_n; v += x_step) {
        const double x = x_center_for_vis(v);
        p.setPen(QPen(QColor(0, 145, 255, 30), 1.0, Qt::DotLine));
        p.drawLine(QPointF(x, price_rect.top()), QPointF(x, draw_subchart ? rsi_rect.bottom() : price_rect.bottom()));

        const auto& b = bars_[static_cast<std::size_t>(first_idx + v)];
        p.setPen(QColor(124, 200, 248));
        p.drawText(
            QRectF(x - 36.0, (draw_subchart ? rsi_rect.bottom() : price_rect.bottom()) + 3.0, 72.0, 18.0),
            Qt::AlignCenter,
            format_bar_time(b.open_time_msc, tf_));
    }

    p.save();
    p.setClipRect(price_rect);

    // Bollinger Bands (area traslucido + linee)
    if (ind_flags_.show_bollinger) {
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath upper_path;
        QPainterPath mid_path;
        std::vector<QPointF> lower_pts;
        lower_pts.reserve(static_cast<std::size_t>(vis_n));
        bool started = false;
        for (int i = first_idx; i < last_idx; ++i) {
            const auto& bv = bb_[static_cast<std::size_t>(i)];
            if (!bv.has_value()) {
                continue;
            }
            const double x = x_center_for_vis(i - first_idx);
            const QPointF pu(x, y_for_price(bv->upper));
            const QPointF pm(x, y_for_price(bv->middle));
            const QPointF pl(x, y_for_price(bv->lower));
            if (!started) {
                upper_path.moveTo(pu);
                mid_path.moveTo(pm);
                started = true;
            } else {
                upper_path.lineTo(pu);
                mid_path.lineTo(pm);
            }
            lower_pts.push_back(pl);
        }
        if (started && !lower_pts.empty()) {
            QPainterPath fill_path = upper_path;
            for (auto it = lower_pts.rbegin(); it != lower_pts.rend(); ++it) {
                fill_path.lineTo(*it);
            }
            fill_path.closeSubpath();
            p.fillPath(fill_path, QColor(0, 136, 255, 24));
            p.setPen(QPen(QColor(0, 150, 255, 185), 1.2));
            p.drawPath(upper_path);
            QPainterPath lower_path;
            lower_path.moveTo(lower_pts.front());
            for (std::size_t k = 1u; k < lower_pts.size(); ++k) {
                lower_path.lineTo(lower_pts[k]);
            }
            p.drawPath(lower_path);
            p.setPen(QPen(QColor(0, 185, 255, 130), 1.0, Qt::DashLine));
            p.drawPath(mid_path);
        }
        p.setRenderHint(QPainter::Antialiasing, false);
    }

    // Candele OHLCV: decimazione min/max per colonna quando vis_n > plot_width, altrimenti individuali
    const QColor bull_col(0, 240, 181);
    const QColor bear_col(255, 51, 102);

    if (static_cast<double>(vis_n) > price_rect.width()) {
        const int pix_w = std::max(1, static_cast<int>(std::floor(price_rect.width())));
        for (int px = 0; px < pix_w; ++px) {
            const int b0 = first_idx + (px * vis_n) / pix_w;
            const int b1 = std::min(last_idx, first_idx + ((px + 1) * vis_n) / pix_w);
            if (b0 >= b1) {
                continue;
            }
            double col_hi = bars_[static_cast<std::size_t>(b0)].high;
            double col_lo = bars_[static_cast<std::size_t>(b0)].low;
            const double col_open = bars_[static_cast<std::size_t>(b0)].open;
            const double col_close = bars_[static_cast<std::size_t>(b1 - 1)].close;
            for (int k = b0 + 1; k < b1; ++k) {
                col_hi = std::max(col_hi, bars_[static_cast<std::size_t>(k)].high);
                col_lo = std::min(col_lo, bars_[static_cast<std::size_t>(k)].low);
            }
            const double x = price_rect.left() + static_cast<double>(px) + 0.5;
            const QColor c = (col_close >= col_open) ? bull_col : bear_col;
            p.setPen(QPen(c, 1.0));
            p.drawLine(QPointF(x, y_for_price(col_hi)), QPointF(x, y_for_price(col_lo)));
        }
    } else {
        const double body_w = std::clamp(slot_w * 0.66, 2.0, 18.0);
        for (int i = first_idx; i < last_idx; ++i) {
            const auto& b = bars_[static_cast<std::size_t>(i)];
            const double x = x_center_for_vis(i - first_idx);
            const bool bull = (b.close >= b.open);
            const QColor col = bull ? bull_col : bear_col;

            const double y_hi = y_for_price(b.high);
            const double y_lo = y_for_price(b.low);
            const double y_op = y_for_price(b.open);
            const double y_cl = y_for_price(b.close);

            p.setPen(QPen(col, 1.1));
            p.drawLine(QPointF(x, y_hi), QPointF(x, y_lo));

            const double top_y = std::min(y_op, y_cl);
            const double body_h = std::max(1.2, std::abs(y_cl - y_op));
            p.fillRect(QRectF(x - body_w * 0.5, top_y, body_w, body_h), col);
        }
    }

    auto draw_overlay_line = [&](const std::vector<std::optional<double>>& series, const QPen& pen) {
        p.setRenderHint(QPainter::Antialiasing, true);
        QPainterPath path;
        bool has_prev = false;
        for (int i = first_idx; i < last_idx; ++i) {
            const auto& val = series[static_cast<std::size_t>(i)];
            if (!val.has_value()) {
                has_prev = false;
                continue;
            }
            const QPointF pt(x_center_for_vis(i - first_idx), y_for_price(*val));
            if (!has_prev) {
                path.moveTo(pt);
                has_prev = true;
            } else {
                path.lineTo(pt);
            }
        }
        p.setPen(pen);
        p.drawPath(path);
        p.setRenderHint(QPainter::Antialiasing, false);
    };

    if (ind_flags_.show_sma20) {
        draw_overlay_line(sma20_, QPen(QColor(115, 255, 195, 205), 1.5));
    }
    if (ind_flags_.show_ema20) {
        draw_overlay_line(ema20_, QPen(QColor(0, 229, 255), 1.6));
    }
    if (ind_flags_.show_ema50) {
        draw_overlay_line(ema50_, QPen(QColor(255, 176, 0), 1.6));
    }
    if (ind_flags_.show_vwap) {
        draw_overlay_line(vwap_, QPen(QColor(179, 136, 255), 1.4, Qt::DashLine));
    }

    // Overlay posizioni aperte sul simbolo attivo (isolate per namespace 0x40000000 vs esterno)
    for (const auto& pos : open_positions_) {
        if (pos.symbol != symbol_ || pos.price_open <= 0.0) {
            continue;
        }
        const QColor pos_col = !pos.managed
                                   ? QColor(145, 165, 190, 175)
                                   : ((pos.side == "BUY") ? QColor(0, 240, 181, 220) : QColor(255, 65, 110, 220));
        if (pos.price_open >= min_p && pos.price_open <= max_p) {
            const double yp = y_for_price(pos.price_open);
            p.setPen(QPen(pos_col, 1.3, pos.managed ? Qt::SolidLine : Qt::DashLine));
            p.drawLine(QPointF(price_rect.left(), yp), QPointF(price_rect.right(), yp));
            const QString tag = QStringLiteral("[%1 #%2 %3 %4 | %5]")
                                    .arg(pos.managed ? QStringLiteral("CT") : QStringLiteral("EXT"))
                                    .arg(pos.position_id > 0 ? pos.position_id : pos.ticket)
                                    .arg(QString::fromStdString(pos.side))
                                    .arg(pos.volume, 0, 'f', 2)
                                    .arg(pos.profit + pos.swap, 0, 'f', 2);
            const QRectF badge(price_rect.left() + 6.0, yp - 16.0, 235.0, 15.0);
            p.fillRect(badge, QColor(4, 14, 28, 210));
            p.setPen(pos_col);
            p.drawText(badge, Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral(" ") + tag);
        }
        if (pos.sl > 0.0 && pos.sl >= min_p && pos.sl <= max_p) {
            const double ysl = y_for_price(pos.sl);
            p.setPen(QPen(QColor(255, 60, 100, 170), 1.0, Qt::DotLine));
            p.drawLine(QPointF(price_rect.left(), ysl), QPointF(price_rect.right(), ysl));
        }
        if (pos.tp > 0.0 && pos.tp >= min_p && pos.tp <= max_p) {
            const double ytp = y_for_price(pos.tp);
            p.setPen(QPen(QColor(0, 240, 181, 170), 1.0, Qt::DotLine));
            p.drawLine(QPointF(price_rect.left(), ytp), QPointF(price_rect.right(), ytp));
        }
    }

    const double cur_bid = latest_tick_.has_value() ? latest_tick_->bid : bars_.back().close;
    const double cur_ask = latest_tick_.has_value() ? latest_tick_->ask : bars_.back().close;

    // Linee Order-Entry visive trascinabili (Preview Entry / SL / TP)
    if (order_preview_.active) {
        auto draw_preview_line = [&](double px, const QColor& col, const QString& label, Qt::PenStyle st) {
            if (px <= 0.0) {
                return;
            }
            const double yy = y_for_price(px);
            p.setPen(QPen(col, 1.8, st));
            p.drawLine(QPointF(price_rect.left(), yy), QPointF(price_rect.right(), yy));
            const QRectF lbl_r(price_rect.left() + 8.0, yy - 17.0, 260.0, 16.0);
            p.fillRect(lbl_r, QColor(2, 10, 24, 225));
            p.setPen(QPen(col, 1.0));
            p.drawRect(lbl_r);
            p.drawText(lbl_r, Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral(" ") + label);
        };

        const double ref_entry = order_preview_.entry > 0.0
                                     ? order_preview_.entry
                                     : ((order_preview_.side == "BUY") ? cur_ask : cur_bid);
        draw_preview_line(
            order_preview_.entry,
            QColor(51, 246, 255),
            QStringLiteral("PREVIEW %1 %2 | %3 lotti")
                .arg(QString::fromStdString(order_preview_.side),
                     QString::fromStdString(order_preview_.type))
                .arg(order_preview_.calc_volume, 0, 'f', 2),
            order_preview_.type == "MARKET" ? Qt::DotLine : Qt::SolidLine);

        if (order_preview_.sl > 0.0 && point_ > 0.0) {
            const double sl_pts = std::abs(ref_entry - order_preview_.sl) / point_;
            draw_preview_line(
                order_preview_.sl,
                QColor(255, 51, 95),
                QStringLiteral("SL -%1 pts | Rischio %2 (%3%)")
                    .arg(sl_pts, 0, 'f', 1)
                    .arg(order_preview_.calc_risk_ccy, 0, 'f', 2)
                    .arg(order_preview_.risk_pct, 0, 'f', 2),
                Qt::DashLine);
        }
        if (order_preview_.tp > 0.0 && point_ > 0.0) {
            const double tp_pts = std::abs(order_preview_.tp - ref_entry) / point_;
            draw_preview_line(
                order_preview_.tp,
                QColor(0, 240, 181),
                QStringLiteral("TP +%1 pts").arg(tp_pts, 0, 'f', 1),
                Qt::DashLine);
        }
    }

    // Linee Bid / Ask live
    if (cur_bid > 0.0) {
        const double yb = y_for_price(cur_bid);
        p.setPen(QPen(QColor(0, 240, 181, 200), 1.0, Qt::DashLine));
        p.drawLine(QPointF(price_rect.left(), yb), QPointF(price_rect.right(), yb));
    }
    if (cur_ask > 0.0 && cur_ask >= cur_bid) {
        const double ya = y_for_price(cur_ask);
        p.setPen(QPen(QColor(255, 176, 0, 170), 1.0, Qt::DotLine));
        p.drawLine(QPointF(price_rect.left(), ya), QPointF(price_rect.right(), ya));
    }
    p.restore();  // Fine clip price_rect

    // Tag prezzi sull'asse destro per Order Preview
    if (order_preview_.active) {
        auto draw_axis_tag = [&](double px, const QColor& bg, const QColor& fg) {
            if (px <= 0.0) {
                return;
            }
            const double yy = std::clamp(y_for_price(px), price_rect.top() + 8.0, price_rect.bottom() - 8.0);
            const QRectF r(price_rect.right() + 2.0, yy - 8.0, right_axis_w - 4.0, 16.0);
            p.fillRect(r, bg);
            p.setPen(fg);
            p.drawText(r, Qt::AlignCenter, QString::number(px, 'f', digits_));
        };
        draw_axis_tag(order_preview_.sl, QColor(200, 30, 65), QColor(255, 255, 255));
        draw_axis_tag(order_preview_.tp, QColor(0, 175, 125), QColor(2, 6, 14));
        if (order_preview_.type != "MARKET") {
            draw_axis_tag(order_preview_.entry, QColor(0, 195, 235), QColor(2, 6, 14));
        }
    }

    // Tag prezzo Bid corrente sull'asse Y destro + Badge Spread in alto a destra
    if (cur_bid > 0.0) {
        const double yb = std::clamp(y_for_price(cur_bid), price_rect.top() + 8.0, price_rect.bottom() - 8.0);
        const QRectF tag_r(price_rect.right() + 2.0, yb - 9.0, right_axis_w - 4.0, 18.0);
        p.fillRect(tag_r, QColor(0, 185, 140));
        p.setPen(QColor(2, 6, 14));
        p.drawText(tag_r, Qt::AlignCenter, QString::number(cur_bid, 'f', digits_));
    }

    const double spread_pts = (cur_ask >= cur_bid && point_ > 0.0)
                                  ? ((cur_ask - cur_bid) / point_)
                                  : bars_.back().spread_pts;
    const QString spread_txt = QStringLiteral("SPREAD: %1 pts").arg(spread_pts, 0, 'f', 1);
    const QRectF spr_box(price_rect.right() - 122.0, price_rect.top() + 6.0, 114.0, 20.0);
    p.fillRect(spr_box, QColor(4, 16, 36, 200));
    p.setPen(QPen(QColor(0, 229, 255, 140), 1.0));
    p.drawRect(spr_box);
    p.setPen(QColor(51, 246, 255));
    p.drawText(spr_box, Qt::AlignCenter, spread_txt);

    // Sub-chart inferiore: RSI(14) oppure ATR(14)
    if (draw_subchart) {
        p.save();
        p.setClipRect(rsi_rect);
        if (ind_flags_.subchart_mode == ChartSubchartMode::Rsi14) {
            auto y_for_rsi = [&](double val) -> double {
                const double norm = std::clamp(val, 0.0, 100.0) / 100.0;
                return rsi_rect.bottom() - norm * rsi_rect.height();
            };

            p.setPen(QPen(QColor(255, 51, 102, 110), 1.0, Qt::DashLine));
            p.drawLine(QPointF(rsi_rect.left(), y_for_rsi(70.0)), QPointF(rsi_rect.right(), y_for_rsi(70.0)));
            p.setPen(QPen(QColor(0, 165, 255, 80), 1.0, Qt::DotLine));
            p.drawLine(QPointF(rsi_rect.left(), y_for_rsi(50.0)), QPointF(rsi_rect.right(), y_for_rsi(50.0)));
            p.setPen(QPen(QColor(0, 240, 181, 110), 1.0, Qt::DashLine));
            p.drawLine(QPointF(rsi_rect.left(), y_for_rsi(30.0)), QPointF(rsi_rect.right(), y_for_rsi(30.0)));

            p.setRenderHint(QPainter::Antialiasing, true);
            QPainterPath rsi_path;
            bool rsi_started = false;
            for (int i = first_idx; i < last_idx; ++i) {
                const auto& rv = rsi_[static_cast<std::size_t>(i)];
                if (!rv.has_value()) {
                    continue;
                }
                const QPointF pt(x_center_for_vis(i - first_idx), y_for_rsi(*rv));
                if (!rsi_started) {
                    rsi_path.moveTo(pt);
                    rsi_started = true;
                } else {
                    rsi_path.lineTo(pt);
                }
            }
            p.setPen(QPen(QColor(51, 246, 255), 1.5));
            p.drawPath(rsi_path);
            p.restore();

            p.setPen(QColor(135, 210, 245));
            p.drawText(QRectF(rsi_rect.right() + 4.0, y_for_rsi(70.0) - 8.0, 40.0, 16.0), Qt::AlignLeft, QStringLiteral("70"));
            p.drawText(QRectF(rsi_rect.right() + 4.0, y_for_rsi(30.0) - 8.0, 40.0, 16.0), Qt::AlignLeft, QStringLiteral("30"));
            p.drawText(QRectF(rsi_rect.left() + 6.0, rsi_rect.top() + 2.0, 90.0, 16.0), Qt::AlignLeft, QStringLiteral("RSI(14)"));
        } else {
            double max_atr = 0.0;
            for (int i = first_idx; i < last_idx; ++i) {
                if (atr14_[static_cast<std::size_t>(i)].has_value()) {
                    max_atr = std::max(max_atr, *atr14_[static_cast<std::size_t>(i)]);
                }
            }
            max_atr = std::max(point_ * 5.0, max_atr * 1.12);
            auto y_for_atr = [&](double val) -> double {
                const double norm = std::clamp(val / max_atr, 0.0, 1.0);
                return rsi_rect.bottom() - norm * rsi_rect.height();
            };

            p.setRenderHint(QPainter::Antialiasing, true);
            QPainterPath atr_path;
            bool atr_started = false;
            for (int i = first_idx; i < last_idx; ++i) {
                const auto& av = atr14_[static_cast<std::size_t>(i)];
                if (!av.has_value()) {
                    continue;
                }
                const QPointF pt(x_center_for_vis(i - first_idx), y_for_atr(*av));
                if (!atr_started) {
                    atr_path.moveTo(pt);
                    atr_started = true;
                } else {
                    atr_path.lineTo(pt);
                }
            }
            p.setPen(QPen(QColor(255, 190, 64), 1.5));
            p.drawPath(atr_path);
            p.restore();

            p.setPen(QColor(255, 190, 64));
            p.drawText(
                QRectF(rsi_rect.right() + 4.0, rsi_rect.top(), right_axis_w - 6.0, 16.0),
                Qt::AlignLeft,
                QString::number(max_atr, 'f', digits_));
            p.drawText(
                QRectF(rsi_rect.left() + 6.0, rsi_rect.top() + 2.0, 90.0, 16.0),
                Qt::AlignLeft,
                QStringLiteral("ATR(14)"));
        }
    }

    // Crosshair + barra HUD OHLCV in alto
    int inspect_idx = last_idx - 1;
    if (hover_active_ && (price_rect.contains(hover_pos_) || (draw_subchart && rsi_rect.contains(hover_pos_)))) {
        const int rel = std::clamp(
            static_cast<int>(std::floor((hover_pos_.x() - price_rect.left()) / slot_w)),
            0,
            vis_n - 1);
        inspect_idx = first_idx + rel;
        const double cx = x_center_for_vis(rel);

        p.setPen(QPen(QColor(180, 235, 255, 130), 1.0, Qt::DashLine));
        p.drawLine(QPointF(cx, price_rect.top()), QPointF(cx, draw_subchart ? rsi_rect.bottom() : price_rect.bottom()));

        if (price_rect.contains(hover_pos_)) {
            p.drawLine(QPointF(price_rect.left(), hover_pos_.y()), QPointF(price_rect.right(), hover_pos_.y()));
            const double hover_px = price_for_y(hover_pos_.y());
            const QRectF h_tag(price_rect.right() + 2.0, hover_pos_.y() - 9.0, right_axis_w - 4.0, 18.0);
            p.fillRect(h_tag, QColor(12, 42, 78));
            p.setPen(QPen(QColor(0, 229, 255), 1.0));
            p.drawRect(h_tag);
            p.setPen(QColor(224, 248, 255));
            p.drawText(h_tag, Qt::AlignCenter, QString::number(hover_px, 'f', digits_));
        }

        const QRectF t_tag(
            std::clamp(cx - 40.0, price_rect.left(), price_rect.right() - 80.0),
            (draw_subchart ? rsi_rect.bottom() : price_rect.bottom()) + 2.0,
            80.0,
            18.0);
        p.fillRect(t_tag, QColor(12, 42, 78));
        p.setPen(QColor(224, 248, 255));
        p.drawText(t_tag, Qt::AlignCenter, format_bar_time(bars_[static_cast<std::size_t>(inspect_idx)].open_time_msc, tf_));
    }

    const auto& ib = bars_[static_cast<std::size_t>(inspect_idx)];
    QString hud_line = QStringLiteral("%1 [%2]  O:%3  H:%4  L:%5  C:%6  Vol:%7")
                           .arg(QString::fromStdString(symbol_), tf_label)
                           .arg(ib.open, 0, 'f', digits_)
                           .arg(ib.high, 0, 'f', digits_)
                           .arg(ib.low, 0, 'f', digits_)
                           .arg(ib.close, 0, 'f', digits_)
                           .arg(ib.tick_volume);
    if (ind_flags_.show_sma20 && sma20_[static_cast<std::size_t>(inspect_idx)].has_value()) {
        hud_line += QStringLiteral("  SMA20:%1").arg(*sma20_[static_cast<std::size_t>(inspect_idx)], 0, 'f', digits_);
    }
    if (ind_flags_.show_ema20 && ema20_[static_cast<std::size_t>(inspect_idx)].has_value()) {
        hud_line += QStringLiteral("  EMA20:%1").arg(*ema20_[static_cast<std::size_t>(inspect_idx)], 0, 'f', digits_);
    }
    if (ind_flags_.show_ema50 && ema50_[static_cast<std::size_t>(inspect_idx)].has_value()) {
        hud_line += QStringLiteral("  EMA50:%1").arg(*ema50_[static_cast<std::size_t>(inspect_idx)], 0, 'f', digits_);
    }
    if (ind_flags_.subchart_mode == ChartSubchartMode::Rsi14 &&
        rsi_[static_cast<std::size_t>(inspect_idx)].has_value()) {
        hud_line += QStringLiteral("  RSI:%1").arg(*rsi_[static_cast<std::size_t>(inspect_idx)], 0, 'f', 1);
    } else if (ind_flags_.subchart_mode == ChartSubchartMode::Atr14 &&
               atr14_[static_cast<std::size_t>(inspect_idx)].has_value()) {
        hud_line += QStringLiteral("  ATR:%1").arg(*atr14_[static_cast<std::size_t>(inspect_idx)], 0, 'f', digits_);
    }

    QFont hud_font(QStringLiteral("Consolas"), 8);
    hud_font.setBold(true);
    p.setFont(hud_font);
    p.setPen(QColor(51, 246, 255));
    p.drawText(QRectF(left_pad + 4.0, 5.0, w - left_pad - 12.0, 22.0), Qt::AlignVCenter | Qt::AlignLeft, hud_line);
}

void FinancialChartWidget::wheelEvent(QWheelEvent* event) {
    const int delta = event->angleDelta().y();
    if (delta == 0) {
        return;
    }
    const double factor = (delta > 0) ? 0.85 : 1.18;
    view_count_ = std::clamp(
        static_cast<int>(std::lround(static_cast<double>(view_count_) * factor)),
        kMinVisibleBars,
        kMaxVisibleBars);
    event->accept();
    update();
}

void FinancialChartWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && chart_visible_ && last_price_rect_.contains(event->position())) {
        const auto hit = hit_test_preview_line(event->position().y());
        if (hit != DragLineTarget::None) {
            drag_line_ = hit;
            setCursor(Qt::SizeVerCursor);
            return;
        }
    }
    if (event->button() == Qt::LeftButton && !bars_.empty()) {
        panning_ = true;
        pan_start_x_ = event->position().x();
        pan_start_right_idx_ = auto_scroll_ ? static_cast<int>(bars_.size()) : view_right_idx_;
        setCursor(Qt::ClosedHandCursor);
    }
}

void FinancialChartWidget::mouseMoveEvent(QMouseEvent* event) {
    hover_pos_ = event->position();
    hover_active_ = true;

    if (drag_line_ != DragLineTarget::None && order_preview_.active) {
        const double raw_px = y_to_clamped_price(event->position().y());
        const double min_gap = std::max(point_, point_ * 5.0);
        const bool is_buy = (order_preview_.side == "BUY");
        if (raw_px > 0.0) {
            if (drag_line_ == DragLineTarget::Entry && order_preview_.type != "MARKET") {
                order_preview_.entry = raw_px;
            } else if (drag_line_ == DragLineTarget::Sl) {
                order_preview_.sl = is_buy ? std::min(raw_px, order_preview_.entry - min_gap)
                                           : std::max(raw_px, order_preview_.entry + min_gap);
            } else if (drag_line_ == DragLineTarget::Tp) {
                order_preview_.tp = is_buy ? std::max(raw_px, order_preview_.entry + min_gap)
                                           : std::min(raw_px, order_preview_.entry - min_gap);
            }
            emit previewLevelsChanged(order_preview_.entry, order_preview_.sl, order_preview_.tp);
        }
        update();
        return;
    }

    if (panning_ && !bars_.empty()) {
        const double plot_w = std::max(40.0, static_cast<double>(width()) - 90.0);
        const double px_per_bar = plot_w / static_cast<double>(std::max(1, view_count_));
        const double dx = event->position().x() - pan_start_x_;
        const int shift_bars = static_cast<int>(std::lround(dx / std::max(0.5, px_per_bar)));
        const int n = static_cast<int>(bars_.size());
        const int target_right = std::clamp(pan_start_right_idx_ - shift_bars, std::min(n, kMinVisibleBars), n);
        view_right_idx_ = target_right;
        auto_scroll_ = (target_right >= n);
    } else if (chart_visible_ && last_price_rect_.contains(hover_pos_)) {
        if (hit_test_preview_line(hover_pos_.y()) != DragLineTarget::None) {
            setCursor(Qt::SizeVerCursor);
        } else {
            unsetCursor();
        }
    }
    update();
}

void FinancialChartWidget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && drag_line_ != DragLineTarget::None) {
        drag_line_ = DragLineTarget::None;
        unsetCursor();
        return;
    }
    if (event->button() == Qt::LeftButton && panning_) {
        panning_ = false;
        unsetCursor();
    }
}

void FinancialChartWidget::mouseDoubleClickEvent(QMouseEvent* /*event*/) {
    reset_view();
}

void FinancialChartWidget::leaveEvent(QEvent* /*event*/) {
    hover_active_ = false;
    panning_ = false;
    drag_line_ = DragLineTarget::None;
    unsetCursor();
    update();
}

}  // namespace cpp_terminal::ui
