#include "ai/sentiment_service.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace cpp_terminal::ai {

namespace {

void safe_copy_str(char* dest, std::size_t dest_size, std::string_view src) noexcept {
    if (dest_size == 0) return;
    const std::size_t n = std::min(dest_size - 1, src.size());
    std::memcpy(dest, src.data(), n);
    dest[n] = '\0';
}

} // namespace

SentimentParseResult SentimentParser::parse_ollama_response(
    std::string_view response_body,
    std::string_view expected_model,
    std::int64_t now_ms,
    std::int64_t ttl_ms) {
    SentimentParseResult res;
    res.snapshot.ts_msc = now_ms;
    res.snapshot.ttl_ms = ttl_ms;
    res.snapshot.score = 0.0;
    res.snapshot.confidence = 0.0;
    res.snapshot.is_stale = true;
    safe_copy_str(res.snapshot.source.data(), res.snapshot.source.size(), "OLLAMA_PC109");
    safe_copy_str(res.snapshot.model_version.data(), res.snapshot.model_version.size(), expected_model);

    if (response_body.empty()) {
        res.error_message = "Empty response body";
        return res;
    }

    nlohmann::json root;
    try {
        root = nlohmann::json::parse(response_body);
    } catch (const std::exception& e) {
        res.error_message = std::string("JSON parse error: ") + e.what();
        return res;
    }

    nlohmann::json payload;
    // Se Ollama restituisce { "response": "{...}", "done": true }
    if (root.contains("response")) {
        const auto& resp_field = root["response"];
        if (resp_field.is_string()) {
            try {
                payload = nlohmann::json::parse(resp_field.get<std::string>());
            } catch (const std::exception& e) {
                res.error_message = std::string("Inner Ollama response JSON error: ") + e.what();
                return res;
            }
        } else if (resp_field.is_object()) {
            payload = resp_field;
        } else {
            res.error_message = "Ollama response field is not a JSON object or string";
            return res;
        }
    } else {
        // Possibile JSON diretto { "scope": "EURUSD", "score": 0.5, "confidence": 0.8 }
        payload = root;
    }

    if (!payload.contains("scope") || !payload["scope"].is_string()) {
        res.error_message = "Missing or invalid 'scope' field";
        return res;
    }
    const std::string scope_str = payload["scope"].get<std::string>();
    safe_copy_str(res.snapshot.scope.data(), res.snapshot.scope.size(), scope_str);

    if (!payload.contains("score") || !payload["score"].is_number()) {
        res.error_message = "Missing or invalid 'score' field";
        return res;
    }
    const double raw_score = payload["score"].get<double>();
    if (std::isnan(raw_score) || std::isinf(raw_score)) {
        res.error_message = "Score is NaN or Inf";
        return res;
    }
    if (raw_score < -1.0 || raw_score > 1.0) {
        res.error_message = "Score out of range [-1.0, 1.0]";
        return res;
    }

    if (!payload.contains("confidence") || !payload["confidence"].is_number()) {
        res.error_message = "Missing or invalid 'confidence' field";
        return res;
    }
    const double raw_conf = payload["confidence"].get<double>();
    if (std::isnan(raw_conf) || std::isinf(raw_conf)) {
        res.error_message = "Confidence is NaN or Inf";
        return res;
    }
    if (raw_conf < 0.0 || raw_conf > 1.0) {
        res.error_message = "Confidence out of range [0.0, 1.0]";
        return res;
    }

    if (root.contains("model") && root["model"].is_string()) {
        safe_copy_str(res.snapshot.model_version.data(), res.snapshot.model_version.size(), root["model"].get<std::string>());
    }

    res.snapshot.score = raw_score;
    res.snapshot.confidence = raw_conf;
    res.snapshot.is_stale = false;
    res.success = true;
    return res;
}

SentimentService::SentimentService(
    const bot26::core::ClusterConfig& config,
    std::shared_ptr<ops::IHttpTransport> transport)
    : config_(config),
      transport_(transport ? std::move(transport) : std::make_shared<ops::WinHttpTransport>()) {}

void SentimentService::update_config(const bot26::core::ClusterConfig& config) {
    std::lock_guard lock(mutex_);
    config_ = config;
}

SentimentParseResult SentimentService::query_sentiment_sync(
    std::string_view scope,
    std::string_view prompt_text,
    std::int64_t now_ms) {
    if (replay_mode_.load(std::memory_order_relaxed)) {
        // In replay deterministico, nessuna operazione di rete consentita
        SentimentParseResult r;
        r.snapshot = get_historical_sentiment(scope, now_ms);
        r.success = !r.snapshot.is_stale;
        return r;
    }

    if (!transport_) {
        SentimentParseResult r;
        r.snapshot = create_neutral_stale_snapshot(scope, now_ms);
        r.error_message = "HTTP transport not initialized";
        return r;
    }

    bot26::core::ClusterConfig cfg;
    {
        std::lock_guard lock(mutex_);
        cfg = config_;
    }

    // Costruzione payload Ollama /api/generate
    nlohmann::json req;
    req["model"] = cfg.model;
    req["format"] = cfg.format.empty() ? "json" : cfg.format;
    req["stream"] = false;
    req["options"] = {
        {"temperature", cfg.temperature},
        {"seed", 42}
    };
    req["prompt"] = prompt_text;

    const std::string json_body = req.dump();
    const auto resp = transport_->post_json(cfg.primary_url, json_body, 5000);

    if (resp.status_code != 200 || !resp.error.empty()) {
        SentimentParseResult r;
        r.snapshot = create_neutral_stale_snapshot(scope, now_ms);
        r.error_message = resp.error.empty() ? ("HTTP " + std::to_string(resp.status_code)) : resp.error;
        return r;
    }

    auto parse_res = SentimentParser::parse_ollama_response(resp.body, cfg.model, now_ms, cfg.ttl_ms);
    if (parse_res.success) {
        update_snapshot(parse_res.snapshot);
    }
    return parse_res;
}

void SentimentService::update_snapshot(const SentimentSnapshot& snapshot) {
    SentimentSnapshotListener cb = nullptr;
    {
        std::lock_guard lock(mutex_);
        const std::string scope_str(snapshot.scope.data());
        cache_[scope_str] = snapshot;
        cb = listener_;
    }
    if (cb) {
        cb(snapshot);
    }
}

SentimentSnapshot SentimentService::get_sentiment(
    std::string_view scope,
    std::int64_t now_ms) const {
    if (replay_mode_.load(std::memory_order_relaxed)) {
        return get_historical_sentiment(scope, now_ms);
    }

    std::lock_guard lock(mutex_);
    const auto it = cache_.find(std::string(scope));
    if (it == cache_.end()) {
        return create_neutral_stale_snapshot(scope, now_ms);
    }

    auto snap = it->second;
    const std::int64_t elapsed = now_ms - snap.ts_msc;
    if (elapsed > snap.ttl_ms || elapsed < 0) {
        snap.is_stale = true;
        snap.score = 0.0;
        snap.confidence = 0.0;
    } else {
        snap.is_stale = false;
    }
    return snap;
}

bool SentimentService::is_stale(
    std::string_view scope,
    std::int64_t now_ms) const {
    const auto snap = get_sentiment(scope, now_ms);
    return snap.is_stale;
}

std::map<std::string, SentimentSnapshot> SentimentService::get_all_snapshots(std::int64_t now_ms) const {
    std::lock_guard lock(mutex_);
    std::map<std::string, SentimentSnapshot> out;
    for (const auto& [k, v] : cache_) {
        auto snap = v;
        const std::int64_t elapsed = now_ms - snap.ts_msc;
        if (elapsed > snap.ttl_ms || elapsed < 0) {
            snap.is_stale = true;
            snap.score = 0.0;
            snap.confidence = 0.0;
        } else {
            snap.is_stale = false;
        }
        out[k] = snap;
    }
    return out;
}

void SentimentService::set_snapshot_listener(SentimentSnapshotListener listener) {
    std::lock_guard lock(mutex_);
    listener_ = std::move(listener);
}

std::size_t SentimentService::load_from_json_file(const std::string& file_path, std::int64_t now_ms) {
    std::size_t loaded_count = 0;
    try {
        std::ifstream ifs(file_path);
        if (!ifs.is_open()) {
            return 0;
        }
        nlohmann::json root = nlohmann::json::parse(ifs);
        if (!root.contains("symbols") || !root["symbols"].is_object()) {
            return 0;
        }

        std::string model = root.value("model", "qwen3.8:27b");

        for (auto& [sym, val] : root["symbols"].items()) {
            if (!val.is_object()) continue;

            SentimentSnapshot snap;
            snap.ts_msc = now_ms;
            snap.ttl_ms = config_.ttl_ms > 0 ? config_.ttl_ms : bot26::scheduler::kDefaultSentimentTtl;
            safe_copy_str(snap.scope.data(), snap.scope.size(), sym);
            safe_copy_str(snap.source.data(), snap.source.size(), "JSON_FALLBACK");
            safe_copy_str(snap.model_version.data(), snap.model_version.size(), model);

            snap.score = val.value("score", 0.0);
            snap.confidence = val.value("confidence", 0.5);
            snap.is_stale = false;

            update_snapshot(snap);
            ++loaded_count;
        }
    } catch (...) {
        return 0;
    }
    return loaded_count;
}

void SentimentService::set_replay_mode(bool enable) noexcept {
    replay_mode_.store(enable, std::memory_order_relaxed);
}

bool SentimentService::is_replay_mode() const noexcept {
    return replay_mode_.load(std::memory_order_relaxed);
}

void SentimentService::feed_historical_snapshot(const SentimentSnapshot& snapshot) {
    std::lock_guard lock(mutex_);
    historical_feed_.push_back(snapshot);
    std::sort(historical_feed_.begin(), historical_feed_.end(), [](const auto& a, const auto& b) {
        return a.ts_msc < b.ts_msc;
    });
}

void SentimentService::clear_historical_feed() {
    std::lock_guard lock(mutex_);
    historical_feed_.clear();
}

SentimentSnapshot SentimentService::get_historical_sentiment(
    std::string_view scope,
    std::int64_t sim_time_ms) const {
    std::lock_guard lock(mutex_);

    SentimentSnapshot best{};
    bool found = false;

    // Rigorosa garanzia di zero lookahead: solo snapshot con ts_msc <= sim_time_ms
    for (const auto& s : historical_feed_) {
        if (std::string_view(s.scope.data()) == scope && s.ts_msc <= sim_time_ms) {
            if (!found || s.ts_msc > best.ts_msc) {
                best = s;
                found = true;
            }
        }
    }

    if (!found) {
        return create_neutral_stale_snapshot(scope, sim_time_ms);
    }

    const std::int64_t elapsed = sim_time_ms - best.ts_msc;
    if (elapsed > best.ttl_ms || elapsed < 0) {
        best.is_stale = true;
        best.score = 0.0;
        best.confidence = 0.0;
    } else {
        best.is_stale = false;
    }
    return best;
}

SentimentSnapshot SentimentService::create_neutral_stale_snapshot(
    std::string_view scope,
    std::int64_t now_ms) const {
    SentimentSnapshot snap;
    safe_copy_str(snap.scope.data(), snap.scope.size(), scope);
    snap.score = 0.0;
    snap.confidence = 0.0;
    snap.ts_msc = now_ms;
    snap.ttl_ms = config_.ttl_ms;
    safe_copy_str(snap.model_version.data(), snap.model_version.size(), config_.model);
    safe_copy_str(snap.source.data(), snap.source.size(), "FALLBACK_NEUTRAL");
    snap.is_stale = true;
    return snap;
}

} // namespace cpp_terminal::ai
