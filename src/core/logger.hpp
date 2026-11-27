#pragma once

#include "core/config.hpp"
#include "core/types.hpp"

#include <spdlog/spdlog.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cpp_terminal::core {

// Riga di log strutturata esposta al ring-buffer della GUI senza I/O su disco
struct LogEntry {
    std::uint64_t seq = 0u;
    TimestampMs ts_ms = 0;
    int level = 0;
    std::string logger_name;
    std::string message;
};

// Ring-buffer thread-safe a capacita' fissa per la Log Console Qt
class GuiLogRingBuffer {
public:
    explicit GuiLogRingBuffer(std::size_t capacity = 20000);

    void push(LogEntry entry);

    // Restituisce fino a max_rows righe piu' recenti in ordine cronologico
    [[nodiscard]] std::vector<LogEntry> snapshot_recent(std::size_t max_rows) const;

    // Restituisce in ordine cronologico le sole righe con seq > last_seq
    [[nodiscard]] std::vector<LogEntry> snapshot_since(
        std::uint64_t last_seq,
        std::size_t max_rows = 20000u) const;

    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] std::size_t capacity() const noexcept;
    [[nodiscard]] std::uint64_t total_pushed() const noexcept;

private:
    mutable std::mutex mutex_;
    std::vector<LogEntry> buffer_;
    std::size_t capacity_ = 0;
    std::size_t head_ = 0;
    std::size_t count_ = 0;
    std::uint64_t total_pushed_ = 0;
};

// Inizializza spdlog asincrono multi-sink (console + daily file + JSONL esecuzioni + ring buffer GUI)
void init_logging(const LoggingConfig& cfg, std::shared_ptr<GuiLogRingBuffer> gui_ring = nullptr);

// Scrive una riga strutturata asincrona nel log execution_YYYY-MM-DD.jsonl
void log_execution_jsonl(std::string_view json_line);

// Arresta e svuota in modo pulito i sink asincroni
void shutdown_logging();

}  // namespace cpp_terminal::core
