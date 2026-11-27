#pragma once

#include "core/config.hpp"
#include "protocol/frame.hpp"
#include "protocol/hmac_auth.hpp"
#include "scheduler/scheduler_types.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::ai {

using ClusterNodeState = bot26::scheduler::ClusterNodeState;
using ClusterNodeStatus = bot26::scheduler::ClusterNodeStatus;

/// Esito di elaborazione di un messaggio sul canale WORKER
enum class WorkerMessageStatus : std::uint8_t {
    Accepted               = 0,
    ForbiddenOrderRejected = 1, // Violazione strutturale: tentativo di emettere ordini
    InvalidFraming         = 2,
    Unauthorized           = 3,
    MalformedPayload       = 4
};

struct WorkerDispatchResult {
    WorkerMessageStatus status{WorkerMessageStatus::Accepted};
    std::string error_message{};
    std::vector<std::uint8_t> reply_payload{};
};

/// Listener per transizioni di stato dei nodi cluster (es. STA-09, ERR-12)
using ClusterNodeStateListener = std::function<void(const ClusterNodeStatus&, ClusterNodeState old_state)>;

/// Client del protocollo LAN AI-Link (100% C++20, Zero Python)
/// Gestisce framing 16B, handshake HMAC-SHA256 su canale WORKER, allowlist IP LAN privata,
/// monitoraggio heartbeat (Online/Degraded/Offline) e divieto strutturale di ordini di trading.
class AiLinkClient {
public:
    explicit AiLinkClient(
        const bot26::core::ClusterConfig& config = {},
        std::string shared_secret = "");

    ~AiLinkClient() = default;
    AiLinkClient(const AiLinkClient&) = delete;
    AiLinkClient& operator=(const AiLinkClient&) = delete;

    /// Configurazione attiva
    [[nodiscard]] const bot26::core::ClusterConfig& config() const noexcept { return config_; }
    void update_config(const bot26::core::ClusterConfig& config);
    void set_shared_secret(std::string secret);

    // =========================================================================
    // Sicurezza di Rete e Validazione Allowlist (CTR-01-PRM-21)
    // =========================================================================
    /// Verifica se l'host/IP specificato è autorizzato.
    /// Blocca categoricamente 0.0.0.0 e richiede presenza esplicita in allowlist.
    [[nodiscard]] bool is_host_allowed(std::string_view host_or_endpoint) const noexcept;

    // =========================================================================
    // Framing Wire Binario (Canale WORKER, Header 16 Byte)
    // =========================================================================
    /// Costruisce un frame binario su Channel::Worker
    [[nodiscard]] static std::vector<std::uint8_t> build_worker_frame(
        protocol::MsgType type,
        std::uint32_t req_id,
        std::span<const std::uint8_t> payload = {});

    /// Valida un header binario ricevuto su Channel::Worker
    [[nodiscard]] static bool validate_worker_header(
        const protocol::FrameHeader& header,
        std::size_t total_received_bytes) noexcept;

    // =========================================================================
    // Handshake e Autenticazione HMAC-SHA256 (INT-01)
    // =========================================================================
    /// Calcola HMAC challenge response per nodo WORKER:
    /// HMAC-SHA256(secret, nonce_hex || "|" || node_id || "|" || role || "|WORKER")
    [[nodiscard]] std::string calculate_worker_auth_hmac(
        std::string_view nonce_hex,
        std::string_view node_id,
        std::string_view role) const;

    /// Verifica HMAC challenge response ricevuta in tempo costante
    [[nodiscard]] bool verify_worker_auth(
        std::string_view nonce_hex,
        std::string_view node_id,
        std::string_view role,
        std::string_view received_hmac) const;

    // =========================================================================
    // Monitoraggio Nodi e Heartbeat (CTR-01-STA-09, ERR-12)
    // =========================================================================
    /// Registra un nodo nel registro cluster
    bool register_node(std::string_view node_id, std::string_view host);

    /// Registra ricezione heartbeat con latenza RTT
    void record_heartbeat(std::string_view node_id, std::int64_t now_ms, std::int64_t rtt_us = 0);

    /// Valuta lo stato di salute di tutti i nodi registrati in base al tempo corrente
    /// Transizione a Degraded dopo degraded_threshold (es. 3) heartbeat mancati,
    /// e a Offline dopo offline_threshold (es. 10) heartbeat mancati.
    void evaluate_health(std::int64_t now_ms);

    /// Ritorna true se tutti i nodi registrati sono in stato Online
    [[nodiscard]] bool is_cluster_healthy() const;

    /// Ritorna true se almeno un nodo è in stato Degraded o Offline (CTR-01-STA-09)
    [[nodiscard]] bool has_degraded_or_offline_nodes() const;

    /// Ottiene lo stato di un nodo specifico
    [[nodiscard]] std::optional<ClusterNodeStatus> get_node_status(std::string_view node_id) const;

    /// Ottiene elenco di tutti i nodi registrati
    [[nodiscard]] std::vector<ClusterNodeStatus> get_all_node_statuses() const;

    /// Imposta listener per transizioni di stato nodi
    void set_state_listener(ClusterNodeStateListener listener);

    // =========================================================================
    // Divieto Strutturale Ordini di Trading (ARC-02 / ALG-06)
    // =========================================================================
    /// Processa un frame ricevuto sul canale WORKER.
    /// RIGETTA CATEGORICAMENTE messaggi di tipo PlaceOrder, ModifyPosition, ClosePosition, CancelOrder.
    [[nodiscard]] WorkerDispatchResult process_worker_message(
        const protocol::FrameHeader& header,
        std::span<const std::uint8_t> payload);

private:
    bot26::core::ClusterConfig config_;
    std::string shared_secret_{};
    ClusterNodeStateListener listener_{nullptr};

    mutable std::mutex mutex_;
    std::map<std::string, ClusterNodeStatus> nodes_{};
};

} // namespace cpp_terminal::ai
