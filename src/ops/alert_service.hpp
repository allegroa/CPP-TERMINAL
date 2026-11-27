#pragma once

#include "core/clock.hpp"
#include "storage/sqlite_db.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace cpp_terminal::ops {

struct HttpResponse {
    int status_code = 0;
    std::string body;
    std::string error;
};

// Interfaccia astratta di trasporto HTTP POST per mock in test e WinHTTP in produzione
class IHttpTransport {
public:
    virtual ~IHttpTransport() = default;
    [[nodiscard]] virtual HttpResponse post_json(
        const std::string& url,
        const std::string& json_body,
        int timeout_ms) = 0;
};

// Trasporto HTTPS nativo Windows basato su WinHTTP (zero dipendenze OpenSSL)
class WinHttpTransport final : public IHttpTransport {
public:
    [[nodiscard]] HttpResponse post_json(
        const std::string& url,
        const std::string& json_body,
        int timeout_ms) override;
};

struct AlertConfig {
    bool enabled = false;
    std::string webhook_url;
    std::int64_t dedup_window_ms = 60000;
    std::int32_t max_retries = 4;
    std::int64_t base_backoff_ms = 1000;
    int http_timeout_ms = 5000;
};

// Servizio alert con outbox SQLite persistente, deduplicazione e backoff esponenziale
class AlertService final {
public:
    AlertService(
        AlertConfig cfg,
        const core::IClock& clock,
        std::shared_ptr<IHttpTransport> transport = nullptr);
    ~AlertService();

    AlertService(const AlertService&) = delete;
    AlertService& operator=(const AlertService&) = delete;

    void open_outbox(const std::filesystem::path& telemetry_db_path);
    void close() noexcept;

    bool enqueue_alert(
        const std::string& alert_key,
        const std::string& severity,
        const std::string& title,
        const std::string& message,
        const nlohmann::json& extra = nlohmann::json::object());

    std::size_t process_pending_once();

    [[nodiscard]] std::int64_t count_by_status(const std::string& status) const;

private:
    AlertConfig cfg_;
    const core::IClock& clock_;
    std::shared_ptr<IHttpTransport> transport_;

    mutable std::mutex mutex_;
    storage::SqliteDb db_;
    std::map<std::string, core::TimestampMs> dedup_last_ms_;
    std::map<std::int64_t, core::TimestampMs> next_attempt_by_id_;
};

}  // namespace cpp_terminal::ops
