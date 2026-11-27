#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

namespace cpp_terminal::core {

// Triple-buffer SPSC lock-free per consegna snapshot verso GUI a 20-30 Hz senza allocazioni
template <typename T>
class TripleBuffer final {
public:
    TripleBuffer() = default;

    TripleBuffer(const TripleBuffer&) = delete;
    TripleBuffer& operator=(const TripleBuffer&) = delete;

    // Accesso esclusivo al buffer di scrittura lato produttore (Core / I/O)
    [[nodiscard]] T& write_buffer() noexcept { return slots_[write_idx_]; }

    // Pubblica atomicamente lo snapshot scritto rendendolo visibile al consumatore
    void publish() noexcept {
        const std::uint8_t published = static_cast<std::uint8_t>((write_idx_ & 0x03u) | kDirtyBit);
        const std::uint8_t prev = middle_state_.exchange(published, std::memory_order_acq_rel);
        write_idx_ = static_cast<std::size_t>(prev & 0x03u);
    }

    // Verifica lock-free se esiste uno snapshot non ancora consumato
    [[nodiscard]] bool has_unread() const noexcept {
        return (middle_state_.load(std::memory_order_acquire) & kDirtyBit) != 0u;
    }

    // Acquisisce l'ultimo snapshot pubblicato lato consumatore (GUI) e lo restituisce
    [[nodiscard]] const T& read_latest() noexcept {
        if ((middle_state_.load(std::memory_order_acquire) & kDirtyBit) != 0u) {
            const std::uint8_t recycle = static_cast<std::uint8_t>(read_idx_ & 0x03u);
            const std::uint8_t taken = middle_state_.exchange(recycle, std::memory_order_acq_rel);
            read_idx_ = static_cast<std::size_t>(taken & 0x03u);
        }
        return slots_[read_idx_];
    }

    [[nodiscard]] const T& current_read() const noexcept { return slots_[read_idx_]; }

private:
    static constexpr std::uint8_t kDirtyBit = 0x04u;

    std::array<T, 3> slots_{};
    std::size_t write_idx_ = 0u;
    std::size_t read_idx_ = 1u;
    std::atomic<std::uint8_t> middle_state_{2u};
};

}  // namespace cpp_terminal::core
