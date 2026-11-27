#include "ops/standby_lease.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace cpp_terminal::ops {

namespace {

constexpr const char* kKeyOwner = "active_lease_owner";
constexpr const char* kKeyEpoch = "active_lease_epoch";
constexpr const char* kKeyExpires = "active_lease_expires_ms";

std::uint64_t parse_u64_or(const std::optional<std::string>& v, std::uint64_t def) noexcept {
    if (!v.has_value() || v->empty()) {
        return def;
    }
    try {
        return std::stoull(*v);
    } catch (...) {
        return def;
    }
}

core::TimestampMs parse_i64_or(const std::optional<std::string>& v, core::TimestampMs def) noexcept {
    if (!v.has_value() || v->empty()) {
        return def;
    }
    try {
        return std::stoll(*v);
    } catch (...) {
        return def;
    }
}

}  // namespace

StandbyLease::StandbyLease(const core::IClock& clock)
    : clock_(clock) {}

StandbyLease::~StandbyLease() {
    close();
}

void StandbyLease::open(const std::filesystem::path& db_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.open(db_path, true);
    db_.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS engine_state (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );
    )SQL");
}

void StandbyLease::close() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.close();
}

std::optional<std::string> StandbyLease::get_state_locked(const std::string& key) const {
    auto st = db_.prepare("SELECT value FROM engine_state WHERE key=?1;");
    st.bind_text(1, key);
    if (!st.step_row()) {
        return std::nullopt;
    }
    return st.col_text(0);
}

void StandbyLease::set_state_locked(const std::string& key, const std::string& value) {
    auto st = db_.prepare(
        "INSERT INTO engine_state(key, value) VALUES(?1, ?2) "
        "ON CONFLICT(key) DO UPDATE SET value=excluded.value;");
    st.bind_text(1, key);
    st.bind_text(2, value);
    (void)st.step_row();
}

std::optional<LeaseToken> StandbyLease::try_acquire(
    const std::string& owner_id,
    std::int64_t ttl_ms) {
    if (owner_id.empty()) {
        return std::nullopt;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_.is_open()) {
        return std::nullopt;
    }

    const core::TimestampMs now_ms = clock_.wall_ms();
    const core::TimestampMs eff_ttl = std::max<core::TimestampMs>(100, ttl_ms);

    db_.exec("BEGIN IMMEDIATE;");
    try {
        const auto cur_owner = get_state_locked(kKeyOwner).value_or(std::string{});
        const std::uint64_t cur_epoch = parse_u64_or(get_state_locked(kKeyEpoch), 0u);
        const core::TimestampMs cur_exp = parse_i64_or(get_state_locked(kKeyExpires), 0);

        if (!cur_owner.empty() && cur_owner != owner_id && cur_exp > now_ms) {
            db_.exec("ROLLBACK;");
            return std::nullopt;
        }

        const std::uint64_t next_epoch = cur_epoch + 1u;
        const core::TimestampMs next_exp = now_ms + eff_ttl;
        set_state_locked(kKeyOwner, owner_id);
        set_state_locked(kKeyEpoch, std::to_string(next_epoch));
        set_state_locked(kKeyExpires, std::to_string(next_exp));
        db_.exec("COMMIT;");

        return LeaseToken{owner_id, next_epoch, next_exp};
    } catch (...) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
        throw;
    }
}

bool StandbyLease::renew(LeaseToken& token, std::int64_t ttl_ms) {
    if (token.owner_id.empty() || token.epoch == 0u) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_.is_open()) {
        return false;
    }

    const core::TimestampMs now_ms = clock_.wall_ms();
    const core::TimestampMs eff_ttl = std::max<core::TimestampMs>(100, ttl_ms);

    db_.exec("BEGIN IMMEDIATE;");
    try {
        const auto cur_owner = get_state_locked(kKeyOwner).value_or(std::string{});
        const std::uint64_t cur_epoch = parse_u64_or(get_state_locked(kKeyEpoch), 0u);
        const core::TimestampMs cur_exp = parse_i64_or(get_state_locked(kKeyExpires), 0);

        if (cur_owner != token.owner_id || cur_epoch != token.epoch || cur_exp < now_ms) {
            db_.exec("ROLLBACK;");
            return false;
        }

        const core::TimestampMs next_exp = now_ms + eff_ttl;
        set_state_locked(kKeyExpires, std::to_string(next_exp));
        db_.exec("COMMIT;");
        token.expires_at_ms = next_exp;
        return true;
    } catch (...) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
        throw;
    }
}

bool StandbyLease::release(const LeaseToken& token) {
    if (token.owner_id.empty() || token.epoch == 0u) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_.is_open()) {
        return false;
    }

    db_.exec("BEGIN IMMEDIATE;");
    try {
        const auto cur_owner = get_state_locked(kKeyOwner).value_or(std::string{});
        const std::uint64_t cur_epoch = parse_u64_or(get_state_locked(kKeyEpoch), 0u);
        if (cur_owner != token.owner_id || cur_epoch != token.epoch) {
            db_.exec("ROLLBACK;");
            return false;
        }

        set_state_locked(kKeyOwner, "");
        set_state_locked(kKeyExpires, "0");
        db_.exec("COMMIT;");
        return true;
    } catch (...) {
        try {
            db_.exec("ROLLBACK;");
        } catch (...) {
        }
        throw;
    }
}

bool StandbyLease::is_active_owner(const LeaseToken& token) const {
    if (token.owner_id.empty() || token.epoch == 0u) {
        return false;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_.is_open()) {
        return false;
    }
    const auto cur_owner = get_state_locked(kKeyOwner).value_or(std::string{});
    const std::uint64_t cur_epoch = parse_u64_or(get_state_locked(kKeyEpoch), 0u);
    const core::TimestampMs cur_exp = parse_i64_or(get_state_locked(kKeyExpires), 0);
    return cur_owner == token.owner_id &&
           cur_epoch == token.epoch &&
           cur_exp >= clock_.wall_ms();
}

}  // namespace cpp_terminal::ops
