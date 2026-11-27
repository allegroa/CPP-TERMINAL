#include "ops/alert_service.hpp"

#include <algorithm>
#include <array>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winhttp.h>
#endif

namespace cpp_terminal::ops {

namespace {

#ifdef _WIN32
struct WinHttpHandleGuard {
    HINTERNET handle = nullptr;
    explicit WinHttpHandleGuard(HINTERNET h = nullptr) noexcept : handle(h) {}
    ~WinHttpHandleGuard() {
        if (handle != nullptr) {
            ::WinHttpCloseHandle(handle);
        }
    }
    WinHttpHandleGuard(const WinHttpHandleGuard&) = delete;
    WinHttpHandleGuard& operator=(const WinHttpHandleGuard&) = delete;
};

std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) {
        return {};
    }
    const int needed = ::MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (needed <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(needed), L'\0');
    (void)::MultiByteToWideChar(
        CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), needed);
    return out;
}
#endif

}  // namespace

HttpResponse WinHttpTransport::post_json(
    const std::string& url,
    const std::string& json_body,
    int timeout_ms) {
    HttpResponse resp;
#ifndef _WIN32
    (void)url;
    (void)json_body;
    (void)timeout_ms;
    resp.error = "WinHttpTransport supportato solo su Windows";
    return resp;
#else
    const std::wstring wurl = utf8_to_wide(url);
    if (wurl.empty()) {
        resp.error = "URL webhook vuoto o UTF-8 non valido";
        return resp;
    }

    std::array<wchar_t, 256> host{};
    std::array<wchar_t, 2048> path{};
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = host.data();
    uc.dwHostNameLength = static_cast<DWORD>(host.size());
    uc.lpszUrlPath = path.data();
    uc.dwUrlPathLength = static_cast<DWORD>(path.size());

    if (!::WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0u, &uc)) {
        resp.error = "URL webhook malformato";
        return resp;
    }

    WinHttpHandleGuard h_session(::WinHttpOpen(
        L"CPP-TERMINAL/1.0",
        WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
        WINHTTP_NO_PROXY_NAME,
        WINHTTP_NO_PROXY_BYPASS,
        0u));
    if (h_session.handle == nullptr) {
        resp.error = "WinHttpOpen fallita";
        return resp;
    }

    const int eff_timeout = std::max(500, timeout_ms);
    (void)::WinHttpSetTimeouts(h_session.handle, eff_timeout, eff_timeout, eff_timeout, eff_timeout);

    WinHttpHandleGuard h_connect(::WinHttpConnect(h_session.handle, host.data(), uc.nPort, 0u));
    if (h_connect.handle == nullptr) {
        resp.error = "WinHttpConnect fallita";
        return resp;
    }

    const wchar_t* req_path = (path[0] != L'\0') ? path.data() : L"/";
    const DWORD req_flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0u;
    WinHttpHandleGuard h_request(::WinHttpOpenRequest(
        h_connect.handle,
        L"POST",
        req_path,
        nullptr,
        WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES,
        req_flags));
    if (h_request.handle == nullptr) {
        resp.error = "WinHttpOpenRequest fallita";
        return resp;
    }

    const wchar_t* headers = L"Content-Type: application/json; charset=utf-8\r\n";
    const DWORD body_bytes = static_cast<DWORD>(json_body.size());
    void* body_ptr = body_bytes > 0u ? const_cast<char*>(json_body.data()) : WINHTTP_NO_REQUEST_DATA;

    if (!::WinHttpSendRequest(
            h_request.handle,
            headers,
            static_cast<DWORD>(-1L),
            body_ptr,
            body_bytes,
            body_bytes,
            0u)) {
        resp.error = "WinHttpSendRequest fallita (err=" + std::to_string(::GetLastError()) + ")";
        return resp;
    }

    if (!::WinHttpReceiveResponse(h_request.handle, nullptr)) {
        resp.error = "WinHttpReceiveResponse fallita (err=" + std::to_string(::GetLastError()) + ")";
        return resp;
    }

    DWORD status = 0u;
    DWORD status_sz = sizeof(status);
    if (::WinHttpQueryHeaders(
            h_request.handle,
            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
            WINHTTP_HEADER_NAME_BY_INDEX,
            &status,
            &status_sz,
            WINHTTP_NO_HEADER_INDEX)) {
        resp.status_code = static_cast<int>(status);
    }

    DWORD avail = 0u;
    while (::WinHttpQueryDataAvailable(h_request.handle, &avail) && avail > 0u) {
        std::string chunk(avail, '\0');
        DWORD read_bytes = 0u;
        if (!::WinHttpReadData(h_request.handle, chunk.data(), avail, &read_bytes)) {
            break;
        }
        chunk.resize(read_bytes);
        resp.body.append(chunk);
    }
    return resp;
#endif
}

AlertService::AlertService(
    AlertConfig cfg,
    const core::IClock& clock,
    std::shared_ptr<IHttpTransport> transport)
    : cfg_(std::move(cfg)),
      clock_(clock),
      transport_(transport ? std::move(transport) : std::make_shared<WinHttpTransport>()) {}

AlertService::~AlertService() {
    close();
}

void AlertService::open_outbox(const std::filesystem::path& telemetry_db_path) {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.open(telemetry_db_path, false);
    db_.exec(R"SQL(
        CREATE TABLE IF NOT EXISTS alerts_outbox (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            created_ms INTEGER NOT NULL,
            alert_key TEXT NOT NULL,
            severity TEXT NOT NULL,
            payload_json TEXT NOT NULL,
            status TEXT NOT NULL,
            retry_count INTEGER NOT NULL,
            last_error TEXT NOT NULL
        );
    )SQL");
}

void AlertService::close() noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    db_.close();
}

bool AlertService::enqueue_alert(
    const std::string& alert_key,
    const std::string& severity,
    const std::string& title,
    const std::string& message,
    const nlohmann::json& extra) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_.is_open() || alert_key.empty()) {
        return false;
    }

    const core::TimestampMs now_ms = clock_.wall_ms();
    if (cfg_.dedup_window_ms > 0) {
        if (const auto it = dedup_last_ms_.find(alert_key); it != dedup_last_ms_.end()) {
            if ((now_ms - it->second) < cfg_.dedup_window_ms) {
                return false;
            }
        }
    }
    dedup_last_ms_[alert_key] = now_ms;

    const nlohmann::json payload{
        {"alert_key", alert_key},
        {"severity", severity},
        {"title", title},
        {"message", message},
        {"timestamp_ms", now_ms},
        {"extra", extra}};

    auto st = db_.prepare(
        "INSERT INTO alerts_outbox(created_ms, alert_key, severity, payload_json, status, retry_count, last_error) "
        "VALUES(?1, ?2, ?3, ?4, 'PENDING', 0, '');");
    st.bind_int64(1, now_ms);
    st.bind_text(2, alert_key);
    st.bind_text(3, severity);
    st.bind_text(4, payload.dump());
    (void)st.step_row();
    return true;
}

std::size_t AlertService::process_pending_once() {
    struct OutboxRow {
        std::int64_t id = 0;
        std::string payload_json;
        std::string status;
        std::int32_t retry_count = 0;
    };

    if (!cfg_.enabled || cfg_.webhook_url.empty()) {
        return 0u;
    }

    std::vector<OutboxRow> rows;
    core::TimestampMs now_ms = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!db_.is_open()) {
            return 0u;
        }
        now_ms = clock_.wall_ms();
        auto st = db_.prepare(
            "SELECT id, payload_json, status, retry_count FROM alerts_outbox "
            "WHERE status IN ('PENDING', 'RETRY') ORDER BY id ASC;");
        while (st.step_row()) {
            OutboxRow r;
            r.id = st.col_int64(0);
            r.payload_json = st.col_text(1);
            r.status = st.col_text(2);
            r.retry_count = static_cast<std::int32_t>(st.col_int(3));
            if (r.status == "RETRY") {
                if (const auto it = next_attempt_by_id_.find(r.id); it != next_attempt_by_id_.end()) {
                    if (now_ms < it->second) {
                        continue;
                    }
                }
            }
            rows.push_back(std::move(r));
        }
    }

    std::size_t sent_ok = 0u;
    for (const auto& r : rows) {
        const HttpResponse resp = transport_->post_json(
            cfg_.webhook_url, r.payload_json, cfg_.http_timeout_ms);

        std::lock_guard<std::mutex> lock(mutex_);
        if (!db_.is_open()) {
            break;
        }
        if (resp.status_code >= 200 && resp.status_code < 300) {
            auto upd = db_.prepare(
                "UPDATE alerts_outbox SET status='SENT', last_error='' WHERE id=?1;");
            upd.bind_int64(1, r.id);
            (void)upd.step_row();
            next_attempt_by_id_.erase(r.id);
            ++sent_ok;
        } else {
            const std::int32_t next_retry = r.retry_count + 1;
            const std::string next_status = (next_retry >= cfg_.max_retries) ? "FAILED" : "RETRY";
            const std::string err = resp.error.empty()
                                        ? ("HTTP " + std::to_string(resp.status_code))
                                        : resp.error;
            auto upd = db_.prepare(
                "UPDATE alerts_outbox SET status=?1, retry_count=?2, last_error=?3 WHERE id=?4;");
            upd.bind_text(1, next_status);
            upd.bind_int(2, next_retry);
            upd.bind_text(3, err);
            upd.bind_int64(4, r.id);
            (void)upd.step_row();

            if (next_status == "RETRY") {
                const std::int32_t shift = std::clamp<std::int32_t>(r.retry_count, 0, 10);
                const core::TimestampMs delay =
                    std::max<core::TimestampMs>(100, cfg_.base_backoff_ms) * (1LL << shift);
                next_attempt_by_id_[r.id] = clock_.wall_ms() + delay;
            } else {
                next_attempt_by_id_.erase(r.id);
            }
        }
    }
    return sent_ok;
}

std::int64_t AlertService::count_by_status(const std::string& status) const {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!db_.is_open()) {
        return 0;
    }
    auto st = db_.prepare("SELECT COUNT(*) FROM alerts_outbox WHERE status=?1;");
    st.bind_text(1, status);
    return st.step_row() ? st.col_int64(0) : 0;
}

}  // namespace cpp_terminal::ops
