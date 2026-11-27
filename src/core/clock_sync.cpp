#include "core/clock_sync.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace cpp_terminal::core {

ClockSync::ClockSync(std::size_t rtt_window)
    : max_window_(rtt_window) {
    if (max_window_ == 0u) {
        throw std::invalid_argument("ClockSync richiede rtt_window > 0");
    }
    rtts_us_.reserve(max_window_);
}

void ClockSync::on_pong(TimestampUs t_pc_send_us, TimestampMs t_srv_msc, TimestampUs t_pc_recv_us) {
    const TimestampUs rtt = std::max<TimestampUs>(0, t_pc_recv_us - t_pc_send_us);
    last_rtt_us_ = rtt;

    if (rtts_us_.size() < max_window_) {
        rtts_us_.push_back(rtt);
    } else {
        rtts_us_[head_] = rtt;
        head_ = (head_ + 1u) % max_window_;
    }

    if (t_srv_msc > 0) {
        const TimestampMs pc_mid_ms = (t_pc_send_us + t_pc_recv_us) / 2000;
        const std::int64_t sample_offset = t_srv_msc - pc_mid_ms;
        if (!synced_) {
            offset_ms_ = sample_offset;
            synced_ = true;
        } else {
            // Filtro EWMA per smorzare il jitter sui campioni ad alta latenza
            const double alpha = (rtt <= rtt_p50_us() * 2 + 1000) ? 0.25 : 0.05;
            const double blended = (1.0 - alpha) * static_cast<double>(offset_ms_) +
                                   alpha * static_cast<double>(sample_offset);
            offset_ms_ = static_cast<std::int64_t>(std::llround(blended));
        }
    }
}

TimestampUs ClockSync::rtt_p50_us() const {
    if (rtts_us_.empty()) {
        return 0;
    }
    std::vector<TimestampUs> sorted = rtts_us_;
    const std::size_t idx = sorted.size() / 2u;
    std::nth_element(sorted.begin(), sorted.begin() + static_cast<std::ptrdiff_t>(idx), sorted.end());
    return sorted[idx];
}

TimestampUs ClockSync::rtt_p99_us() const {
    if (rtts_us_.empty()) {
        return 0;
    }
    std::vector<TimestampUs> sorted = rtts_us_;
    std::sort(sorted.begin(), sorted.end());
    const std::size_t idx = std::min(
        sorted.size() - 1u,
        static_cast<std::size_t>(std::ceil(static_cast<double>(sorted.size()) * 0.99)) - 1u);
    return sorted[idx];
}

std::array<std::uint32_t, ClockSync::kRttHistogramBuckets> ClockSync::rtt_histogram() const {
    std::array<std::uint32_t, kRttHistogramBuckets> hist{};
    for (const TimestampUs rtt : rtts_us_) {
        std::size_t idx = 7u;
        if (rtt < 500) {
            idx = 0u;
        } else if (rtt < 1000) {
            idx = 1u;
        } else if (rtt < 2000) {
            idx = 2u;
        } else if (rtt < 5000) {
            idx = 3u;
        } else if (rtt < 10000) {
            idx = 4u;
        } else if (rtt < 25000) {
            idx = 5u;
        } else if (rtt < 100000) {
            idx = 6u;
        }
        ++hist[idx];
    }
    return hist;
}

TimestampMs ClockSync::estimated_server_ms(TimestampUs now_mono_us) const noexcept {
    return (now_mono_us / 1000) + offset_ms_;
}

std::int64_t ClockSync::tick_age_ms(TimestampMs tick_srv_msc, TimestampUs now_mono_us) const noexcept {
    if (!synced_ || tick_srv_msc <= 0) {
        return 0;
    }
    return std::max<std::int64_t>(0, estimated_server_ms(now_mono_us) - tick_srv_msc);
}

}  // namespace cpp_terminal::core
