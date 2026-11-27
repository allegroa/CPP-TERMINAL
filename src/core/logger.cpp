#include "core/logger.hpp"

#include <spdlog/async.h>
#include <spdlog/sinks/base_sink.h>
#include <spdlog/sinks/daily_file_sink.h>
#include <spdlog/sinks/stdout_color_sinks.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace cpp_terminal::core {

namespace {

class GuiRingBufferSink final : public spdlog::sinks::base_sink<std::mutex> {
public:
    explicit GuiRingBufferSink(std::shared_ptr<GuiLogRingBuffer> ring)
        : ring_(std::move(ring)) {}

protected:
    void sink_it_(const spdlog::details::log_msg& msg) override {
        if (!ring_) {
            return;
        }
        spdlog::memory_buf_t formatted;
        formatter_->format(msg, formatted);
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            msg.time.time_since_epoch())
                            .count();

        LogEntry entry;
        entry.ts_ms = ms;
        entry.level = static_cast<int>(msg.level);
        entry.logger_name = std::string(msg.logger_name.data(), msg.logger_name.size());
        entry.message = fmt::to_string(formatted);
        while (!entry.message.empty() &&
               (entry.message.back() == '\n' || entry.message.back() == '\r')) {
            entry.message.pop_back();
        }
        ring_->push(std::move(entry));
    }

    void flush_() override {}

private:
    std::shared_ptr<GuiLogRingBuffer> ring_;
};

spdlog::level::level_enum parse_log_level(const std::string& level_str) {
    if (level_str == "trace") return spdlog::level::trace;
    if (level_str == "debug") return spdlog::level::debug;
    if (level_str == "info") return spdlog::level::info;
    if (level_str == "warn" || level_str == "warning") return spdlog::level::warn;
    if (level_str == "error" || level_str == "err") return spdlog::level::err;
    if (level_str == "critical") return spdlog::level::critical;
    if (level_str == "off") return spdlog::level::off;
    return spdlog::level::info;
}

}  // namespace

GuiLogRingBuffer::GuiLogRingBuffer(std::size_t capacity)
    : buffer_(capacity), capacity_(capacity) {
    if (capacity_ == 0) {
        throw std::invalid_argument("GuiLogRingBuffer richiede capacity > 0");
    }
}

void GuiLogRingBuffer::push(LogEntry entry) {
    std::lock_guard<std::mutex> lock(mutex_);
    ++total_pushed_;
    entry.seq = total_pushed_;
    buffer_[head_] = std::move(entry);
    head_ = (head_ + 1u) % capacity_;
    if (count_ < capacity_) {
        ++count_;
    }
}

std::vector<LogEntry> GuiLogRingBuffer::snapshot_recent(std::size_t max_rows) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const std::size_t to_copy = std::min(count_, max_rows);
    std::vector<LogEntry> out;
    out.reserve(to_copy);

    if (to_copy == 0) {
        return out;
    }

    // L'elemento piu' vecchio tra i `to_copy` recenti parte da (head_ - to_copy) mod capacity_
    const std::size_t start_idx = (head_ + capacity_ - to_copy) % capacity_;
    for (std::size_t i = 0; i < to_copy; ++i) {
        out.push_back(buffer_[(start_idx + i) % capacity_]);
    }
    return out;
}

std::vector<LogEntry> GuiLogRingBuffer::snapshot_since(
    std::uint64_t last_seq,
    std::size_t max_rows) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogEntry> out;
    if (count_ == 0u || max_rows == 0u || total_pushed_ <= last_seq) {
        return out;
    }

    const std::size_t oldest_idx = (head_ + capacity_ - count_) % capacity_;
    std::size_t first_match = count_;
    for (std::size_t i = 0u; i < count_; ++i) {
        if (buffer_[(oldest_idx + i) % capacity_].seq > last_seq) {
            first_match = i;
            break;
        }
    }
    if (first_match >= count_) {
        return out;
    }

    const std::size_t available = count_ - first_match;
    const std::size_t start_offset = (available > max_rows) ? (count_ - max_rows) : first_match;
    out.reserve(count_ - start_offset);
    for (std::size_t i = start_offset; i < count_; ++i) {
        out.push_back(buffer_[(oldest_idx + i) % capacity_]);
    }
    return out;
}

std::size_t GuiLogRingBuffer::size() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return count_;
}

std::size_t GuiLogRingBuffer::capacity() const noexcept {
    return capacity_;
}

std::uint64_t GuiLogRingBuffer::total_pushed() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return total_pushed_;
}

void init_logging(const LoggingConfig& cfg, std::shared_ptr<GuiLogRingBuffer> gui_ring) {
    shutdown_logging();

    std::filesystem::path log_dir(cfg.directory);
    if (!log_dir.empty()) {
        std::filesystem::create_directories(log_dir);
    }

    spdlog::init_thread_pool(8192, 1);

    std::vector<spdlog::sink_ptr> sinks;
    auto console_sink = std::make_shared<spdlog::sinks::stdout_color_sink_mt>();
    sinks.push_back(console_sink);

    const auto file_path = (log_dir / "terminal.log").string();
    auto daily_sink = std::make_shared<spdlog::sinks::daily_file_sink_mt>(file_path, 0, 0);
    sinks.push_back(daily_sink);

    if (gui_ring) {
        sinks.push_back(std::make_shared<GuiRingBufferSink>(std::move(gui_ring)));
    }

    const auto overflow = (cfg.async_policy == "block")
                              ? spdlog::async_overflow_policy::block
                              : spdlog::async_overflow_policy::overrun_oldest;

    auto logger = std::make_shared<spdlog::async_logger>(
        "cpp_terminal",
        sinks.begin(),
        sinks.end(),
        spdlog::thread_pool(),
        overflow);

    logger->set_level(parse_log_level(cfg.level));
    logger->set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [%n] %v");
    logger->flush_on(spdlog::level::warn);

    // Logger asincrono dedicato per eventi strutturati JSONL (execution_YYYY-MM-DD.jsonl)
    const auto jsonl_path = (log_dir / "execution.jsonl").string();
    auto jsonl_sink = std::make_shared<spdlog::sinks::daily_file_sink_mt>(jsonl_path, 0, 0);
    auto jsonl_logger = std::make_shared<spdlog::async_logger>(
        "execution_jsonl",
        spdlog::sinks_init_list{jsonl_sink},
        spdlog::thread_pool(),
        overflow);
    jsonl_logger->set_level(spdlog::level::info);
    jsonl_logger->set_pattern("%v");
    spdlog::register_logger(jsonl_logger);

    spdlog::set_default_logger(logger);
    spdlog::flush_every(std::chrono::seconds(2));
}

void log_execution_jsonl(std::string_view json_line) {
    if (auto jl = spdlog::get("execution_jsonl")) {
        jl->info("{}", json_line);
    }
}

void shutdown_logging() {
    spdlog::drop_all();
    spdlog::shutdown();
}

}  // namespace cpp_terminal::core
