#pragma once

#include "core/clock.hpp"
#include "core/types.hpp"
#include "storage/sqlite_db.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>

namespace cpp_terminal::ops {

struct LeaseToken {
    std::string owner_id;
    std::uint64_t epoch = 0u;
    core::TimestampMs expires_at_ms = 0;
};

// Gestore lease Hot-Standby con fencing monotonico epoch persistito su SQLite WAL
class StandbyLease final {
public:
    explicit StandbyLease(const core::IClock& clock);
    ~StandbyLease();

    StandbyLease(const StandbyLease&) = delete;
    StandbyLease& operator=(const StandbyLease&) = delete;

    void open(const std::filesystem::path& db_path);
    void close() noexcept;

    [[nodiscard]] std::optional<LeaseToken> try_acquire(
        const std::string& owner_id,
        std::int64_t ttl_ms);
    [[nodiscard]] bool renew(LeaseToken& token, std::int64_t ttl_ms);
    bool release(const LeaseToken& token);
    [[nodiscard]] bool is_active_owner(const LeaseToken& token) const;

private:
    [[nodiscard]] std::optional<std::string> get_state_locked(const std::string& key) const;
    void set_state_locked(const std::string& key, const std::string& value);

    const core::IClock& clock_;
    mutable std::mutex mutex_;
    storage::SqliteDb db_;
};

}  // namespace cpp_terminal::ops
