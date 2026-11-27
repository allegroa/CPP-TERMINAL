#pragma once

#include "core/clock_sync.hpp"
#include "core/types.hpp"

#include <QWidget>

#include <array>
#include <cstdint>

namespace cpp_terminal::ui {

// Widget grafico per istogramma latenze RTT (p50/p99 e distribuzione per fascia)
class LatencyHistogramWidget final : public QWidget {
    Q_OBJECT

public:
    explicit LatencyHistogramWidget(QWidget* parent = nullptr);

    void set_metrics(
        const std::array<std::uint32_t, core::ClockSync::kRttHistogramBuckets>& histogram,
        core::TimestampUs p50_us,
        core::TimestampUs p99_us,
        std::uint64_t samples,
        int snapshot_hz,
        std::uint64_t snapshot_seq);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    std::array<std::uint32_t, core::ClockSync::kRttHistogramBuckets> histogram_{};
    core::TimestampUs p50_us_ = 0;
    core::TimestampUs p99_us_ = 0;
    std::uint64_t samples_ = 0u;
    int snapshot_hz_ = 25;
    std::uint64_t snapshot_seq_ = 0u;
};

}  // namespace cpp_terminal::ui
