#include "ui/latency_histogram_widget.hpp"

#include <QColor>
#include <QFont>
#include <QPainter>
#include <QPaintEvent>
#include <QPen>

#include <algorithm>
#include <array>

namespace cpp_terminal::ui {

LatencyHistogramWidget::LatencyHistogramWidget(QWidget* parent)
    : QWidget(parent) {
    setMinimumHeight(110);
}

void LatencyHistogramWidget::set_metrics(
    const std::array<std::uint32_t, core::ClockSync::kRttHistogramBuckets>& histogram,
    core::TimestampUs p50_us,
    core::TimestampUs p99_us,
    std::uint64_t samples,
    int snapshot_hz,
    std::uint64_t snapshot_seq) {
    if (histogram_ == histogram &&
        p50_us_ == p50_us &&
        p99_us_ == p99_us &&
        samples_ == samples &&
        snapshot_hz_ == snapshot_hz &&
        snapshot_seq_ == snapshot_seq) {
        return;
    }
    histogram_ = histogram;
    p50_us_ = p50_us;
    p99_us_ = p99_us;
    samples_ = samples;
    snapshot_hz_ = snapshot_hz;
    snapshot_seq_ = snapshot_seq;
    update();
}

void LatencyHistogramWidget::paintEvent(QPaintEvent* /*event*/) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);

    const QRectF full(0.0, 0.0, static_cast<double>(width()), static_cast<double>(height()));
    p.fillRect(full, QColor(2, 8, 18, 220));

    QFont hdr_font(QStringLiteral("Consolas"), 8);
    hdr_font.setBold(true);
    p.setFont(hdr_font);
    p.setPen(QColor(51, 246, 255));
    const double p50_ms = static_cast<double>(p50_us_) / 1000.0;
    const double p99_ms = static_cast<double>(p99_us_) / 1000.0;
    const QString header = QStringLiteral(
        "RTT p50: %1 ms  |  p99: %2 ms  |  Campioni: %3  |  Snapshot: %4 Hz (seq #%5)")
                               .arg(p50_ms, 0, 'f', 2)
                               .arg(p99_ms, 0, 'f', 2)
                               .arg(samples_)
                               .arg(snapshot_hz_)
                               .arg(snapshot_seq_);
    p.drawText(QRectF(10.0, 4.0, full.width() - 20.0, 18.0), Qt::AlignVCenter | Qt::AlignLeft, header);

    const QRectF plot(12.0, 28.0, std::max(40.0, full.width() - 24.0), std::max(32.0, full.height() - 50.0));
    p.setPen(QPen(QColor(0, 175, 255, 70), 1.0));
    p.drawRect(plot);

    std::uint32_t max_cnt = 1u;
    for (const auto v : histogram_) {
        max_cnt = std::max(max_cnt, v);
    }

    static constexpr std::array<const char*, core::ClockSync::kRttHistogramBuckets> kLabels = {
        "<0.5ms", "0.5-1", "1-2", "2-5", "5-10", "10-25", "25-100", ">=100ms"};

    const int n = static_cast<int>(core::ClockSync::kRttHistogramBuckets);
    const double slot_w = plot.width() / static_cast<double>(n);
    const double bar_w = std::max(8.0, slot_w * 0.62);

    QFont lbl_font(QStringLiteral("Consolas"), 8);
    p.setFont(lbl_font);

    for (int i = 0; i < n; ++i) {
        const std::uint32_t cnt = histogram_[static_cast<std::size_t>(i)];
        const double frac = static_cast<double>(cnt) / static_cast<double>(max_cnt);
        const double bar_h = std::max(cnt > 0u ? 3.0 : 0.0, frac * (plot.height() - 18.0));
        const double cx = plot.left() + (static_cast<double>(i) + 0.5) * slot_w;
        const QRectF bar(cx - bar_w * 0.5, plot.bottom() - bar_h, bar_w, bar_h);

        QColor col(0, 229, 255, 190);
        if (i >= 6) {
            col = QColor(255, 51, 102, 200);
        } else if (i >= 4) {
            col = QColor(255, 176, 0, 195);
        }

        if (bar_h > 0.0) {
            p.fillRect(bar, col);
            p.setPen(col.lighter(130));
            p.drawRect(bar);
        }

        p.setPen(QColor(216, 244, 255));
        if (cnt > 0u) {
            p.drawText(
                QRectF(cx - slot_w * 0.45, plot.bottom() - bar_h - 15.0, slot_w * 0.9, 14.0),
                Qt::AlignCenter,
                QString::number(cnt));
        }

        p.setPen(QColor(124, 200, 248));
        p.drawText(
            QRectF(cx - slot_w * 0.5, plot.bottom() + 2.0, slot_w, 16.0),
            Qt::AlignCenter,
            QString::fromUtf8(kLabels[static_cast<std::size_t>(i)]));
    }
}

}  // namespace cpp_terminal::ui
