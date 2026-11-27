#pragma once

#include "core/types.hpp"

#include <atomic>
#include <chrono>

namespace cpp_terminal::core {

// Interfaccia temporale astratta per garantire determinismo tra Live e Replay
class IClock {
public:
    virtual ~IClock() = default;

    // Timestamp monotonico ad alta risoluzione per delta latenze (immune a salti NTP/orologio)
    [[nodiscard]] virtual TimestampUs monotonic_us() const noexcept = 0;

    // Timestamp wall-clock UTC in millisecondi
    [[nodiscard]] virtual TimestampMs wall_ms() const noexcept = 0;
};

// Orologio reale di sistema per esecuzione Live/Demo
class SystemClock final : public IClock {
public:
    [[nodiscard]] TimestampUs monotonic_us() const noexcept override {
        const auto now = std::chrono::steady_clock::now().time_since_epoch();
        return std::chrono::duration_cast<std::chrono::microseconds>(now).count();
    }

    [[nodiscard]] TimestampMs wall_ms() const noexcept override {
        const auto now = std::chrono::system_clock::now().time_since_epoch();
        return std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    }
};

// Orologio simulato deterministico per unit test e Replay backtester
class SimulatedClock final : public IClock {
public:
    explicit SimulatedClock(TimestampUs initial_mono_us = 0, TimestampMs initial_wall_ms = 0) noexcept
        : mono_us_(initial_mono_us), wall_ms_(initial_wall_ms) {}

    [[nodiscard]] TimestampUs monotonic_us() const noexcept override {
        return mono_us_.load(std::memory_order_acquire);
    }

    [[nodiscard]] TimestampMs wall_ms() const noexcept override {
        return wall_ms_.load(std::memory_order_acquire);
    }

    void set_time(TimestampUs mono_us, TimestampMs wall_ms) noexcept {
        mono_us_.store(mono_us, std::memory_order_release);
        wall_ms_.store(wall_ms, std::memory_order_release);
    }

    void advance_us(std::int64_t delta_us) noexcept {
        mono_us_.fetch_add(delta_us, std::memory_order_acq_rel);
        wall_ms_.fetch_add(delta_us / 1000, std::memory_order_acq_rel);
    }

    void advance_ms(std::int64_t delta_ms) noexcept {
        mono_us_.fetch_add(delta_ms * 1000, std::memory_order_acq_rel);
        wall_ms_.fetch_add(delta_ms, std::memory_order_acq_rel);
    }

private:
    std::atomic<TimestampUs> mono_us_;
    std::atomic<TimestampMs> wall_ms_;
};

}  // namespace cpp_terminal::core
