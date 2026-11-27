#pragma once

#include "core/config.hpp"
#include "ops/alert_service.hpp"
#include "scheduler/scheduler_types.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::ai {

using SentimentSnapshot = bot26::scheduler::SentimentSnapshot;

/// Esito dell'operazione di parsing di un payload sentiment
struct SentimentParseResult {
    bool success{false};
    SentimentSnapshot snapshot{};
    std::string error_message{};
};

/// Parser per le risposte JSON da Ollama (es. qwen3.8:27b / qwen2.5:7b)
class SentimentParser {
public:
    /// Parsea la risposta grezza JSON di Ollama /api/generate
    /// Supporta sia il formato standard Ollama (campo "response" contenente stringa JSON),
    /// sia il JSON diretto con chiavi "scope", "score", "confidence".
    [[nodiscard]] static SentimentParseResult parse_ollama_response(
        std::string_view response_body,
        std::string_view expected_model,
        std::int64_t now_ms,
        std::int64_t ttl_ms = bot26::scheduler::kDefaultSentimentTtl);
};

/// Callback opzionale per notificare l'acquisizione di nuovi snapshot (es. persistenza su telemetry.db)
using SentimentSnapshotListener = std::function<void(const SentimentSnapshot&)>;

/// Servizio di analisi Sentiment C++20 (Zero Python)
/// Client REST asincrono su WinHTTP verso Ollama PC-109, cache thread-safe con TTL e fallback neutro
class SentimentService {
public:
    explicit SentimentService(
        const bot26::core::ClusterConfig& config = {},
        std::shared_ptr<ops::IHttpTransport> transport = nullptr);

    ~SentimentService() = default;
    SentimentService(const SentimentService&) = delete;
    SentimentService& operator=(const SentimentService&) = delete;

    /// Configurazione attiva
    [[nodiscard]] const bot26::core::ClusterConfig& config() const noexcept { return config_; }
    void update_config(const bot26::core::ClusterConfig& config);

    /// Interroga il nodo AI Ollama in modo sincrono/bloccante (da eseguire su thread dedicato)
    /// Invia richiesta POST a Ollama /api/generate con format:"json" e temperature:0
    [[nodiscard]] SentimentParseResult query_sentiment_sync(
        std::string_view scope,
        std::string_view prompt_text,
        std::int64_t now_ms);

    /// Inserisce o aggiorna manualmente uno snapshot nella cache
    void update_snapshot(const SentimentSnapshot& snapshot);

    /// Ottiene lo snapshot sentiment per un dato scope ("EURUSD", "EUR", ecc.)
    /// Applica verifica TTL rispetto a now_ms: se scaduto, mancante o nodo offline,
    /// restituisce snapshot neutro (score=0.0, confidence=0.0, is_stale=true)
    [[nodiscard]] SentimentSnapshot get_sentiment(
        std::string_view scope,
        std::int64_t now_ms) const;

    /// Verifica se lo snapshot per un dato scope è obsoleto (stale)
    [[nodiscard]] bool is_stale(
        std::string_view scope,
        std::int64_t now_ms) const;

    /// Ritorna copia di tutti gli snapshot memorizzati nella cache
    [[nodiscard]] std::map<std::string, SentimentSnapshot> get_all_snapshots(std::int64_t now_ms) const;

    /// Registra listener per la persistenza su database
    void set_snapshot_listener(SentimentSnapshotListener listener);

    /// Carica snapshot sentiment da file JSON (es. cryptopulse_sentiment.json)
    /// Se il file è presente e valido, popola la cache con i simboli presenti.
    /// Restituisce il numero di snapshot caricati con successo.
    std::size_t load_from_json_file(const std::string& file_path, std::int64_t now_ms);

    // =========================================================================
    // Supporto Replay Deterministico L2 (Zero Lookahead)
    // =========================================================================
    /// Attiva o disattiva la modalità replay deterministica (zero chiamate di rete)
    void set_replay_mode(bool enable) noexcept;
    [[nodiscard]] bool is_replay_mode() const noexcept;

    /// Inserisce uno snapshot storico per la simulazione L2
    void feed_historical_snapshot(const SentimentSnapshot& snapshot);

    /// Pulisce il feed storico
    void clear_historical_feed();

    /// Interroga il sentiment storico garantendo rigorosamente zero-lookahead (solo ts_msc <= sim_time_ms)
    [[nodiscard]] SentimentSnapshot get_historical_sentiment(
        std::string_view scope,
        std::int64_t sim_time_ms) const;

private:
    [[nodiscard]] SentimentSnapshot create_neutral_stale_snapshot(
        std::string_view scope,
        std::int64_t now_ms) const;

    bot26::core::ClusterConfig config_;
    std::shared_ptr<ops::IHttpTransport> transport_;
    SentimentSnapshotListener listener_{nullptr};

    mutable std::mutex mutex_;
    std::map<std::string, SentimentSnapshot> cache_{};

    // Replay deterministico
    std::atomic<bool> replay_mode_{false};
    std::vector<SentimentSnapshot> historical_feed_{};
};

} // namespace cpp_terminal::ai
