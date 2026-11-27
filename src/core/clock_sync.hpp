#pragma once

#include "core/types.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace cpp_terminal::core {

// Sincronizzazione orologio server MT5 vs orologio monotonico locale (stile NTP a 4 timestamp)
class ClockSync {
public:
    static constexpr std::size_t kRttHistogramBuckets = 8u;

    explicit ClockSync(std::size_t rtt_window = 256u);

    // Registra un campione PING/PONG e aggiorna offset server e statistiche RTT
    void on_pong(TimestampUs t_pc_send_us, TimestampMs t_srv_msc, TimestampUs t_pc_recv_us);

    [[nodiscard]] bool has_sync() const noexcept { return synced_; }
    [[nodiscard]] std::int64_t offset_ms() const noexcept { return offset_ms_; }
    [[nodiscard]] TimestampUs last_rtt_us() const noexcept { return last_rtt_us_; }

    [[nodiscard]] TimestampUs rtt_p50_us() const;
    [[nodiscard]] TimestampUs rtt_p99_us() const;
    [[nodiscard]] std::array<std::uint32_t, kRttHistogramBuckets> rtt_histogram() const;

    // Stima l'orario corrente del server broker in millisecondi partendo da monotonic_us()
    [[nodiscard]] TimestampMs estimated_server_ms(TimestampUs now_mono_us) const noexcept;

    // Eta' stimata in ms dell'ultimo tick rispetto all'orario server
    [[nodiscard]] std::int64_t tick_age_ms(TimestampMs tick_srv_msc, TimestampUs now_mono_us) const noexcept;

    [[nodiscard]] std::size_t sample_count() const noexcept { return rtts_us_.size(); }

private:
    std::size_t max_window_ = 256u;
    std::vector<TimestampUs> rtts_us_;
    std::size_t head_ = 0u;
    bool synced_ = false;
    std::int64_t offset_ms_ = 0;
    TimestampUs last_rtt_us_ = 0;
};

}  // namespace cpp_terminal::core
