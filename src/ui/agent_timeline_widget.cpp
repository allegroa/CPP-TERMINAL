#include "ui/agent_timeline_widget.hpp"

#include <QDateTime>
#include <QMouseEvent>
#include <QPainter>
#include <QPen>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace cpp_terminal::ui {

namespace {

QString format_money(double val) {
    const QString sign = val >= 0.0 ? QStringLiteral("+") : QString();
    return sign + QString::asprintf("%.2f", val) + QStringLiteral("€");
}

QString state_pill_text(bot26::scheduler::AgentScheduleState st) {
    using S = bot26::scheduler::AgentScheduleState;
    switch (st) {
        case S::WarmingUp:       return QStringLiteral("WUP");
        case S::ArmedWaiting:    return QStringLiteral("WAI");
        case S::SlotReserved:    return QStringLiteral("RES");
        case S::ActiveInTrade:   return QStringLiteral("ACT");
        case S::LockedUnknown:   return QStringLiteral("LCK");
        case S::SuspendedNoSlot: return QStringLiteral("SUS");
        case S::Cooldown:        return QStringLiteral("COO");
        case S::PausedManual:    return QStringLiteral("PAU");
        case S::Quarantined:     return QStringLiteral("QUA");
    }
    return QStringLiteral("???");
}

QColor state_pill_color(bot26::scheduler::AgentScheduleState st) {
    using S = bot26::scheduler::AgentScheduleState;
    switch (st) {
        case S::ActiveInTrade:   return QColor(0, 255, 170);   // #00FFAA verde attivo
        case S::ArmedWaiting:    return QColor(0, 195, 255);   // #00C3FF azzurro attesa
        case S::SlotReserved:    return QColor(0, 229, 255);   // ciano riservato
        case S::SuspendedNoSlot: return QColor(255, 176, 0);   // #FFB000 ambra
        case S::Cooldown:        return QColor(140, 160, 180); // grigio azzurro
        case S::LockedUnknown:   return QColor(255, 120, 0);   // arancio
        case S::PausedManual:    return QColor(100, 116, 139); // grigio
        case S::Quarantined:     return QColor(255, 34, 68);   // #FF2244 rosso allarme
        case S::WarmingUp:       return QColor(180, 140, 255); // viola
    }
    return QColor(100, 116, 139);
}

} // namespace

AgentTimelineWidget::AgentTimelineWidget(QWidget* parent)
    : QOpenGLWidget(parent) {
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAutoFillBackground(false);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    elapsed_.start();
    connect(&frame_timer_, &QTimer::timeout, this, [this]() {
        update();
    });
    set_target_fps(25);
}

void AgentTimelineWidget::set_target_fps(int fps) {
    const int eff_fps = std::clamp(fps, 10, 60);
    frame_timer_.setInterval(1000 / eff_fps);
    if (!frame_timer_.isActive()) {
        frame_timer_.start();
    }
}

void AgentTimelineWidget::initializeGL() {
    // Inizializzazione contesto OpenGL
}

void AgentTimelineWidget::update_snapshot(const core::UiSnapshot& snap, std::int64_t server_time_msc) {
    raw_rows_ = snap.agents;
    segments_ = snap.activity_segments;
    current_server_time_msc_ = server_time_msc > 0 ? server_time_msc : snap.published_mono_us / 1000;

    // Regola Anti-Jitter: riordina solo se cambia rank_epoch o la lista è vuota
    // e se l'utente non sta attivamente trascinando/interagendo
    if (!is_interacting_ && (snap.rank_epoch != last_rank_epoch_ || sorted_rows_.empty())) {
        last_rank_epoch_ = snap.rank_epoch;
        apply_sorting_and_filtering();
    } else {
        // Aggiorna metriche numeriche delle righe preservando l'ordine
        for (auto& s : sorted_rows_) {
            for (const auto& r : raw_rows_) {
                if (s.strategy_id == r.strategy_id) {
                    s.state = r.state;
                    s.capital_ci_eur = r.capital_ci_eur;
                    s.net_pnl_eur = r.net_pnl_eur;
                    s.trade_count = r.trade_count;
                    s.open_trade_floating_pnl = r.open_trade_floating_pnl;
                    break;
                }
            }
        }
    }

    update();
}

void AgentTimelineWidget::set_sort_mode(core::TimelineSortMode mode) {
    if (sort_mode_ != mode) {
        sort_mode_ = mode;
        apply_sorting_and_filtering();
        update();
    }
}

void AgentTimelineWidget::set_filter_mode(core::TimelineFilterMode mode) {
    if (filter_mode_ != mode) {
        filter_mode_ = mode;
        apply_sorting_and_filtering();
        update();
    }
}

void AgentTimelineWidget::set_group_mode(core::TimelineGroupMode mode) {
    if (group_mode_ != mode) {
        group_mode_ = mode;
        apply_sorting_and_filtering();
        update();
    }
}

void AgentTimelineWidget::set_zoom_window_ms(std::int64_t window_ms) {
    if (window_ms >= 60000 && window_ms <= 7 * 86400 * 1000) {
        zoom_window_ms_ = window_ms;
        update();
    }
}

void AgentTimelineWidget::set_live_follow(bool follow) {
    live_follow_ = follow;
    update();
}

void AgentTimelineWidget::apply_sorting_and_filtering() {
    auto filtered = core::filter_agent_rows(raw_rows_, filter_mode_);
    core::sort_agent_rows(filtered, sort_mode_);

    if (group_mode_ == core::TimelineGroupMode::Symbol) {
        std::stable_sort(filtered.begin(), filtered.end(), [](const auto& a, const auto& b) {
            return a.symbol < b.symbol;
        });
    } else if (group_mode_ == core::TimelineGroupMode::State) {
        std::stable_sort(filtered.begin(), filtered.end(), [](const auto& a, const auto& b) {
            return static_cast<std::uint8_t>(a.state) < static_cast<std::uint8_t>(b.state);
        });
    }

    sorted_rows_ = std::move(filtered);
}

double AgentTimelineWidget::time_to_x(std::int64_t ts, const QRect& timeline_rect) const noexcept {
    const std::int64_t t_end = current_server_time_msc_;
    const std::int64_t t_start = t_end - zoom_window_ms_;
    if (zoom_window_ms_ <= 0) return timeline_rect.left();

    const double ratio = static_cast<double>(ts - t_start) / static_cast<double>(zoom_window_ms_);
    return timeline_rect.left() + (ratio * timeline_rect.width());
}

std::int64_t AgentTimelineWidget::x_to_time(double x, const QRect& timeline_rect) const noexcept {
    if (timeline_rect.width() <= 0) return current_server_time_msc_;
    const double ratio = (x - timeline_rect.left()) / static_cast<double>(timeline_rect.width());
    const std::int64_t t_end = current_server_time_msc_;
    const std::int64_t t_start = t_end - zoom_window_ms_;
    return t_start + static_cast<std::int64_t>(ratio * zoom_window_ms_);
}

void AgentTimelineWidget::resizeEvent(QResizeEvent* /*event*/) {
    update();
}

void AgentTimelineWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::TextAntialiasing, true);

    const QRect full_rect(0, 0, width(), height());
    p.fillRect(full_rect, QColor(2, 4, 8)); // #020408 HUD Theme background

    const int w = width();
    const int h = height();
    const int timeline_w = std::max(50, w - kLeftColWidth - kRightColWidth);

    const QRect time_axis_rect(kLeftColWidth, 0, timeline_w, kTimeAxisHeight);
    const QRect left_rect(0, kTimeAxisHeight, kLeftColWidth, h - kTimeAxisHeight);
    const QRect timeline_rect(kLeftColWidth, kTimeAxisHeight, timeline_w, h - kTimeAxisHeight);
    const QRect right_rect(w - kRightColWidth, kTimeAxisHeight, kRightColWidth, h - kTimeAxisHeight);

    // Asse temporale in alto
    render_time_axis(p, time_axis_rect);

    // Calcolo righe visibili per virtualizzazione (solo righe in viewport + 5 buffer)
    const int total = static_cast<int>(sorted_rows_.size());
    const auto [first_row, last_row] = core::calculate_visible_row_range(
        scroll_y_, timeline_rect.height(), total, kRowHeight, 5);

    // Render colonne e corsie
    render_left_column(p, first_row, last_row, scroll_y_);
    render_timeline(p, first_row, last_row, scroll_y_, timeline_rect);
    render_right_column(p, first_row, last_row, scroll_y_, right_rect);

    // Bordo separatore verticale tra colonna sx, timeline e colonna dx
    p.setPen(QColor(13, 25, 41)); // #0D1929
    p.drawLine(kLeftColWidth, 0, kLeftColWidth, h);
    p.drawLine(w - kRightColWidth, 0, w - kRightColWidth, h);

    // Linea NOW sul bordo destro della timeline
    p.setPen(QPen(QColor(0, 229, 255, 180), 1.5, Qt::DashLine));
    p.drawLine(timeline_rect.right(), 0, timeline_rect.right(), h);
}

void AgentTimelineWidget::render_time_axis(QPainter& p, const QRect& timeline_rect) {
    p.fillRect(QRect(0, 0, width(), kTimeAxisHeight), QColor(4, 9, 18));
    p.setPen(QColor(13, 25, 41));
    p.drawLine(0, kTimeAxisHeight, width(), kTimeAxisHeight);

    p.setFont(QFont(QStringLiteral("Segoe UI"), 8));
    p.setPen(QColor(148, 163, 184)); // #94A3B8

    // Disegna 6 intervalli temporali
    const int steps = 6;
    for (int i = 0; i <= steps; ++i) {
        const double x = timeline_rect.left() + (i * timeline_rect.width() / static_cast<double>(steps));
        const std::int64_t t = x_to_time(x, timeline_rect);
        const QString t_str = QDateTime::fromMSecsSinceEpoch(t).toString(QStringLiteral("HH:mm"));

        p.setPen(QColor(13, 25, 41, 150));
        p.drawLine(static_cast<int>(x), kTimeAxisHeight, static_cast<int>(x), height());

        p.setPen(QColor(148, 163, 184));
        p.drawText(QRect(static_cast<int>(x) - 25, 2, 50, kTimeAxisHeight - 4), Qt::AlignCenter, t_str);
    }
}

void AgentTimelineWidget::render_left_column(QPainter& p, int first_row, int last_row, int scroll_y) {
    const int start_y = kTimeAxisHeight - scroll_y;
    QFont font_mono(QStringLiteral("Consolas"), 8);
    QFont font_std(QStringLiteral("Segoe UI"), 8);

    for (int i = first_row; i <= last_row && i < static_cast<int>(sorted_rows_.size()); ++i) {
        const auto& r = sorted_rows_[static_cast<std::size_t>(i)];
        const int y = start_y + (i * kRowHeight);
        const QRect row_rect(0, y, kLeftColWidth, kRowHeight);

        // Alternanza riga e hover highlight
        const bool hovered = (hovered_row_ == i);
        if (hovered) {
            p.fillRect(row_rect, QColor(0, 229, 255, 25));
        } else if (i % 2 == 1) {
            p.fillRect(row_rect, QColor(6, 12, 22));
        }

        // Bordo inferiore sottile
        p.setPen(QColor(13, 25, 41));
        p.drawLine(0, y + kRowHeight - 1, kLeftColWidth, y + kRowHeight - 1);

        // Rank (#1..#N o --)
        p.setFont(font_mono);
        if (r.bucket == core::RankingBucket::Ranked) {
            p.setPen(QColor(0, 229, 255)); // #00E5FF
            p.drawText(QRect(6, y, 26, kRowHeight), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("#%1").arg(r.efficiency_rank));
        } else {
            p.setPen(QColor(100, 116, 139));
            p.drawText(QRect(6, y, 26, kRowHeight), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("--"));
        }

        // Badge [D] o [L]
        p.setFont(font_std);
        const bool is_live = (r.pool == bot26::scheduler::PoolId::Live);
        p.setPen(is_live ? QColor(0, 255, 170) : QColor(255, 176, 0));
        p.drawText(QRect(34, y, 16, kRowHeight), Qt::AlignVCenter | Qt::AlignLeft, is_live ? QStringLiteral("[L]") : QStringLiteral("[D]"));

        // Strategy ID + Simbolo
        p.setPen(QColor(226, 232, 240));
        p.drawText(QRect(52, y, 86, kRowHeight), Qt::AlignVCenter | Qt::AlignLeft, QStringLiteral("#%1 %2").arg(r.strategy_id).arg(QString::fromStdString(r.symbol)));

        // Status Pill (ACT, WAI, SUS, QUA, ecc.)
        const QString pill = state_pill_text(r.state);
        const QColor pill_col = state_pill_color(r.state);
        const QRect pill_rect(142, y + 3, 28, 15);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(pill_col.red(), pill_col.green(), pill_col.blue(), 40));
        p.drawRoundedRect(pill_rect, 3, 3);
        p.setPen(pill_col);
        p.drawText(pill_rect, Qt::AlignCenter, pill);

        // Capitale C_i (es. 1045€)
        p.setFont(font_mono);
        p.setPen(QColor(148, 163, 184));
        const QString ci_str = QString::asprintf("%.0f€", r.capital_ci_eur);
        p.drawText(QRect(174, y, 50, kRowHeight), Qt::AlignVCenter | Qt::AlignRight, ci_str);
    }
}

void AgentTimelineWidget::render_timeline(QPainter& p, int first_row, int last_row, int scroll_y, const QRect& timeline_rect) {
    p.save();
    p.setClipRect(timeline_rect);

    const int start_y = kTimeAxisHeight - scroll_y;
    QFont font_mono(QStringLiteral("Consolas"), 7);
    p.setFont(font_mono);

    for (int i = first_row; i <= last_row && i < static_cast<int>(sorted_rows_.size()); ++i) {
        const auto& r = sorted_rows_[static_cast<std::size_t>(i)];
        const int y = start_y + (i * kRowHeight);
        const int y_mid = y + (kRowHeight / 2);

        // Bordo inferiore riga
        p.setPen(QColor(13, 25, 41, 100));
        p.drawLine(timeline_rect.left(), y + kRowHeight - 1, timeline_rect.right(), y + kRowHeight - 1);

        // Stato operativo di fondo sulla corsia
        if (r.state == bot26::scheduler::AgentScheduleState::ArmedWaiting) {
            // Linea continua azzurra 1 px
            p.setPen(QColor(0, 136, 255, 90));
            p.drawLine(timeline_rect.left(), y_mid, timeline_rect.right(), y_mid);
        } else if (r.state == bot26::scheduler::AgentScheduleState::SuspendedNoSlot) {
            // Banda ambra traslucida + linea tratteggiata
            p.fillRect(QRect(timeline_rect.left(), y + 1, timeline_rect.width(), kRowHeight - 2), QColor(255, 176, 0, 13));
            p.setPen(QPen(QColor(255, 176, 0, 90), 1, Qt::DashLine));
            p.drawLine(timeline_rect.left(), y_mid, timeline_rect.right(), y_mid);
        }

        // Render segmenti di trade storici e aperti per questa strategia
        for (const auto& seg : segments_) {
            if (seg.strategy_id != r.strategy_id) continue;

            const double x1 = time_to_x(seg.open_ts_msc, timeline_rect);
            const double x2 = seg.close_ts_msc > 0
                ? time_to_x(seg.close_ts_msc, timeline_rect)
                : time_to_x(current_server_time_msc_, timeline_rect);

            if (x2 < timeline_rect.left() || x1 > timeline_rect.right()) continue;

            const double seg_x = std::max(x1, static_cast<double>(timeline_rect.left()));
            const double seg_w = std::max(2.0, std::min(x2, static_cast<double>(timeline_rect.right())) - seg_x);
            const QRectF bar_rect(seg_x, y_mid - 3, seg_w, 6);

            const bool is_profit = (seg.net_pnl >= 0.0);
            const QColor bar_col = is_profit ? QColor(0, 255, 170) : QColor(255, 34, 68);

            // Glow bar del segmento
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(bar_col.red(), bar_col.green(), bar_col.blue(), 180));
            p.drawRoundedRect(bar_rect, 2, 2);

            // Etichetta P&L (visibile solo se la barra è >= 48 px)
            if (seg_w >= 48.0) {
                const QString pnl_lbl = format_money(seg.net_pnl);
                p.setPen(QColor(241, 245, 249));
                p.drawText(QRectF(seg_x + 3, y + 2, seg_w - 6, kRowHeight - 4), Qt::AlignCenter, pnl_lbl);
            }
        }
    }

    p.restore();
}

void AgentTimelineWidget::render_right_column(QPainter& p, int first_row, int last_row, int scroll_y, const QRect& right_rect) {
    const int start_y = kTimeAxisHeight - scroll_y;
    QFont font_mono(QStringLiteral("Consolas"), 8);
    QFont font_std(QStringLiteral("Segoe UI"), 8);

    for (int i = first_row; i <= last_row && i < static_cast<int>(sorted_rows_.size()); ++i) {
        const auto& r = sorted_rows_[static_cast<std::size_t>(i)];
        const int y = start_y + (i * kRowHeight);
        const QRect row_rect(right_rect.left(), y, kRightColWidth, kRowHeight);

        if (hovered_row_ == i) {
            p.fillRect(row_rect, QColor(0, 229, 255, 25));
        } else if (i % 2 == 1) {
            p.fillRect(row_rect, QColor(6, 12, 22));
        }

        p.setPen(QColor(13, 25, 41));
        p.drawLine(right_rect.left(), y + kRowHeight - 1, right_rect.right(), y + kRowHeight - 1);

        // P&L Netto finestra
        p.setFont(font_mono);
        const bool pnl_pos = (r.net_pnl_eur >= 0.0);
        p.setPen(pnl_pos ? QColor(0, 255, 170) : QColor(255, 34, 68));
        p.drawText(QRect(right_rect.left() + 4, y, 60, kRowHeight), Qt::AlignVCenter | Qt::AlignLeft, format_money(r.net_pnl_eur));

        // Conteggio Trade / W-L o avanzamento gate (22/30)
        p.setFont(font_std);
        p.setPen(QColor(148, 163, 184));
        const QString trade_info = (r.maturity == bot26::scheduler::AgentMaturityState::DemoProbation)
            ? QStringLiteral("%1/30").arg(r.trade_count)
            : QStringLiteral("%1W %2L").arg(r.win_count).arg(r.loss_count);
        p.drawText(QRect(right_rect.left() + 66, y, 52, kRowHeight), Qt::AlignVCenter | Qt::AlignRight, trade_info);
    }
}

void AgentTimelineWidget::mouseMoveEvent(QMouseEvent* event) {
    hover_pos_ = event->pos();
    const int y = event->position().toPoint().y() - kTimeAxisHeight + scroll_y_;
    const int row = y >= 0 ? (y / kRowHeight) : -1;

    if (row >= 0 && row < static_cast<int>(sorted_rows_.size())) {
        if (hovered_row_ != row) {
            hovered_row_ = row;
            update();

            const auto& r = sorted_rows_[static_cast<std::size_t>(row)];
            const QString tip = QStringLiteral(
                "Bot #%1 [%2]\n"
                "Simbolo: %3 | Stato: %4\n"
                "Capitale C_i: %5€ | P&L Netto: %6€\n"
                "Trade Totali: %7 (W: %8, L: %9)\n"
                "SQN: %10 | Profit Factor: %11\n"
                "Rank Efficienza: #%12 (Score: %13)")
                .arg(r.strategy_id)
                .arg(r.pool == bot26::scheduler::PoolId::Live ? "LIVE" : "DEMO")
                .arg(QString::fromStdString(r.symbol))
                .arg(state_pill_text(r.state))
                .arg(QString::asprintf("%.2f", r.capital_ci_eur))
                .arg(QString::asprintf("%.2f", r.net_pnl_eur))
                .arg(r.trade_count).arg(r.win_count).arg(r.loss_count)
                .arg(QString::asprintf("%.2f", r.sqn))
                .arg(QString::asprintf("%.2f", r.pf_net))
                .arg(r.efficiency_rank > 0 ? QString::number(r.efficiency_rank) : "--")
                .arg(QString::asprintf("%.1f", r.efficiency_score));
            QToolTip::showText(event->globalPosition().toPoint(), tip, this);
        }
    } else {
        if (hovered_row_ != -1) {
            hovered_row_ = -1;
            update();
        }
    }
}

void AgentTimelineWidget::leaveEvent(QEvent* /*event*/) {
    hover_pos_ = QPoint(-1, -1);
    hovered_row_ = -1;
    update();
}

void AgentTimelineWidget::mousePressEvent(QMouseEvent* event) {
    const int y = event->position().toPoint().y() - kTimeAxisHeight + scroll_y_;
    const int row = y >= 0 ? (y / kRowHeight) : -1;

    if (row >= 0 && row < static_cast<int>(sorted_rows_.size())) {
        const auto& r = sorted_rows_[static_cast<std::size_t>(row)];
        emit agent_inspected(r.strategy_id, 0, QString::fromStdString(r.symbol));
    }
}

void AgentTimelineWidget::wheelEvent(QWheelEvent* event) {
    if (event->modifiers() & Qt::ControlModifier) {
        // Zoom orizzontale finestra temporale
        const int delta = event->angleDelta().y();
        if (delta > 0) {
            set_zoom_window_ms(zoom_window_ms_ / 1.5);
        } else {
            set_zoom_window_ms(zoom_window_ms_ * 1.5);
        }
    } else {
        // Scroll verticale righe
        const int delta = event->angleDelta().y();
        const int max_scroll = std::max(0, static_cast<int>(sorted_rows_.size() * kRowHeight) - (height() - kTimeAxisHeight));
        scroll_y_ = std::clamp(scroll_y_ - (delta / 2), 0, max_scroll);
        update();
    }
    event->accept();
}

} // namespace cpp_terminal::ui
