#include "ai/ai_link_client.hpp"

#include <algorithm>
#include <cstring>

namespace cpp_terminal::ai {

namespace {

void safe_copy_str(char* dest, std::size_t dest_size, std::string_view src) noexcept {
    if (dest_size == 0) return;
    const std::size_t n = std::min(dest_size - 1, src.size());
    std::memcpy(dest, src.data(), n);
    dest[n] = '\0';
}

std::string_view extract_host_ip(std::string_view endpoint) noexcept {
    // Rimuove eventuale prefisso http://, https://, tcp://
    constexpr std::string_view kHttp = "http://";
    constexpr std::string_view kHttps = "https://";
    constexpr std::string_view kTcp = "tcp://";

    if (endpoint.starts_with(kHttp)) {
        endpoint.remove_prefix(kHttp.size());
    } else if (endpoint.starts_with(kHttps)) {
        endpoint.remove_prefix(kHttps.size());
    } else if (endpoint.starts_with(kTcp)) {
        endpoint.remove_prefix(kTcp.size());
    }

    // Isola host rimuovendo eventuale path (/api/generate)
    const auto slash_pos = endpoint.find('/');
    if (slash_pos != std::string_view::npos) {
        endpoint = endpoint.substr(0, slash_pos);
    }

    // Isola eventuale porta (:11434)
    const auto colon_pos = endpoint.find(':');
    if (colon_pos != std::string_view::npos) {
        endpoint = endpoint.substr(0, colon_pos);
    }

    return endpoint;
}

} // namespace

AiLinkClient::AiLinkClient(
    const bot26::core::ClusterConfig& config,
    std::string shared_secret)
    : config_(config),
      shared_secret_(std::move(shared_secret)) {}

void AiLinkClient::update_config(const bot26::core::ClusterConfig& config) {
    std::lock_guard lock(mutex_);
    config_ = config;
}

void AiLinkClient::set_shared_secret(std::string secret) {
    std::lock_guard lock(mutex_);
    shared_secret_ = std::move(secret);
}

bool AiLinkClient::is_host_allowed(std::string_view host_or_endpoint) const noexcept {
    // 1. Divieto categorico di bind o destinazione verso INADDR_ANY (0.0.0.0)
    if (host_or_endpoint.find("0.0.0.0") != std::string_view::npos) {
        return false;
    }

    const auto host_ip = extract_host_ip(host_or_endpoint);
    if (host_ip.empty()) {
        return false;
    }

    // 2. Controllo presenza esplicita nell'allowlist di configurazione
    for (const auto& allowed : config_.allowlist) {
        const auto allowed_ip = extract_host_ip(allowed);
        if (host_ip == allowed || host_ip == allowed_ip) {
            return true;
        }
    }

    // 3. Verifica per loopback standard
    if (host_ip == "127.0.0.1" || host_ip == "localhost") {
        return true;
    }

    // Host pubblico o non presente in allowlist -> respinto
    return false;
}

std::vector<std::uint8_t> AiLinkClient::build_worker_frame(
    protocol::MsgType type,
    std::uint32_t req_id,
    std::span<const std::uint8_t> payload) {
    protocol::FrameHeader hdr;
    hdr.magic = protocol::kFrameMagic;
    hdr.version = protocol::kProtocolVersion;
    hdr.msg_type = static_cast<std::uint8_t>(type);
    hdr.flags = 0u;
    hdr.channel = static_cast<std::uint8_t>(protocol::Channel::Worker);
    hdr.epoch_lo = 0u;
    hdr.seq_or_req_id = req_id;
    hdr.payload_len = static_cast<std::uint32_t>(payload.size());

    std::vector<std::uint8_t> frame(sizeof(protocol::FrameHeader) + payload.size());
    std::memcpy(frame.data(), &hdr, sizeof(protocol::FrameHeader));
    if (!payload.empty()) {
        std::memcpy(frame.data() + sizeof(protocol::FrameHeader), payload.data(), payload.size());
    }
    return frame;
}

bool AiLinkClient::validate_worker_header(
    const protocol::FrameHeader& header,
    std::size_t total_received_bytes) noexcept {
    if (header.magic != protocol::kFrameMagic) return false;
    if (header.version != protocol::kProtocolVersion) return false;
    if (header.channel != static_cast<std::uint8_t>(protocol::Channel::Worker)) return false;
    if (total_received_bytes < sizeof(protocol::FrameHeader) + header.payload_len) return false;
    return true;
}

std::string AiLinkClient::calculate_worker_auth_hmac(
    std::string_view nonce_hex,
    std::string_view node_id,
    std::string_view role) const {
    std::string sec;
    {
        std::lock_guard lock(mutex_);
        sec = shared_secret_;
    }
    const std::string input = std::string(nonce_hex) + "|" + std::string(node_id) + "|" +
                              std::string(role) + "|WORKER";
    return protocol::hmac_sha256_hex(sec, input);
}

bool AiLinkClient::verify_worker_auth(
    std::string_view nonce_hex,
    std::string_view node_id,
    std::string_view role,
    std::string_view received_hmac) const {
    const std::string expected = calculate_worker_auth_hmac(nonce_hex, node_id, role);
    return protocol::constant_time_equals(expected, received_hmac);
}

bool AiLinkClient::register_node(std::string_view node_id, std::string_view host) {
    if (!is_host_allowed(host)) {
        return false;
    }

    std::lock_guard lock(mutex_);
    ClusterNodeStatus st;
    safe_copy_str(st.node_id.data(), st.node_id.size(), node_id);
    safe_copy_str(st.host.data(), st.host.size(), host);
    st.state = ClusterNodeState::Offline;
    st.last_heartbeat_ms = 0;
    st.rtt_us = 0;

    nodes_[std::string(node_id)] = st;
    return true;
}

void AiLinkClient::record_heartbeat(std::string_view node_id, std::int64_t now_ms, std::int64_t rtt_us) {
    ClusterNodeState old_st = ClusterNodeState::Offline;
    ClusterNodeStatus updated_node{};
    bool state_changed = false;
    ClusterNodeStateListener cb = nullptr;

    {
        std::lock_guard lock(mutex_);
        const auto it = nodes_.find(std::string(node_id));
        if (it != nodes_.end()) {
            old_st = it->second.state;
            it->second.last_heartbeat_ms = now_ms;
            it->second.rtt_us = rtt_us;
            if (it->second.state != ClusterNodeState::Online) {
                it->second.state = ClusterNodeState::Online;
                state_changed = true;
            }
            updated_node = it->second;
        }
        cb = listener_;
    }

    if (state_changed && cb) {
        cb(updated_node, old_st);
    }
}

void AiLinkClient::evaluate_health(std::int64_t now_ms) {
    std::vector<std::pair<ClusterNodeStatus, ClusterNodeState>> transitions;
    ClusterNodeStateListener cb = nullptr;

    {
        std::lock_guard lock(mutex_);
        cb = listener_;
        const std::int64_t degraded_threshold_ms = static_cast<std::int64_t>(config_.degraded_threshold) * config_.heartbeat_ms;
        const std::int64_t offline_threshold_ms = static_cast<std::int64_t>(config_.offline_threshold) * config_.heartbeat_ms;

        for (auto& [id, st] : nodes_) {
            const ClusterNodeState old_st = st.state;
            const std::int64_t elapsed = now_ms - st.last_heartbeat_ms;

            ClusterNodeState new_st = ClusterNodeState::Online;
            if (st.last_heartbeat_ms == 0 || elapsed >= offline_threshold_ms) {
                new_st = ClusterNodeState::Offline;
            } else if (elapsed >= degraded_threshold_ms) {
                new_st = ClusterNodeState::Degraded;
            } else {
                new_st = ClusterNodeState::Online;
            }

            if (new_st != old_st) {
                st.state = new_st;
                transitions.emplace_back(st, old_st);
            }
        }
    }

    if (cb) {
        for (const auto& [node, old_st] : transitions) {
            cb(node, old_st);
        }
    }
}

bool AiLinkClient::is_cluster_healthy() const {
    std::lock_guard lock(mutex_);
    if (nodes_.empty()) return false;
    for (const auto& [id, st] : nodes_) {
        if (st.state != ClusterNodeState::Online) {
            return false;
        }
    }
    return true;
}

bool AiLinkClient::has_degraded_or_offline_nodes() const {
    std::lock_guard lock(mutex_);
    for (const auto& [id, st] : nodes_) {
        if (st.state != ClusterNodeState::Online) {
            return true;
        }
    }
    return false;
}

std::optional<ClusterNodeStatus> AiLinkClient::get_node_status(std::string_view node_id) const {
    std::lock_guard lock(mutex_);
    const auto it = nodes_.find(std::string(node_id));
    if (it != nodes_.end()) {
        return it->second;
    }
    return std::nullopt;
}

std::vector<ClusterNodeStatus> AiLinkClient::get_all_node_statuses() const {
    std::lock_guard lock(mutex_);
    std::vector<ClusterNodeStatus> list;
    list.reserve(nodes_.size());
    for (const auto& [id, st] : nodes_) {
        list.push_back(st);
    }
    return list;
}

void AiLinkClient::set_state_listener(ClusterNodeStateListener listener) {
    std::lock_guard lock(mutex_);
    listener_ = std::move(listener);
}

WorkerDispatchResult AiLinkClient::process_worker_message(
    const protocol::FrameHeader& header,
    std::span<const std::uint8_t> payload) {
    (void)payload;
    WorkerDispatchResult res;

    // 1. Verifica canale di appartenenza
    if (header.channel != static_cast<std::uint8_t>(protocol::Channel::Worker)) {
        res.status = WorkerMessageStatus::InvalidFraming;
        res.error_message = "Frame is not on WORKER channel";
        return res;
    }

    // 2. DIVIETO STRUTTURALE TASSATIVO: Nessun ordine di trading ammesso sul canale WORKER
    const auto msg_type = static_cast<protocol::MsgType>(header.msg_type);
    if (msg_type == protocol::MsgType::PlaceOrder ||
        msg_type == protocol::MsgType::ModifyPosition ||
        msg_type == protocol::MsgType::ClosePosition ||
        msg_type == protocol::MsgType::CancelOrder) {
        res.status = WorkerMessageStatus::ForbiddenOrderRejected;
        res.error_message = "Trading orders strictly forbidden on WORKER channel (ARC-02/ALG-06 rule INT-01)";
        return res;
    }

    // 3. Gestione messaggi validi sul canale WORKER
    switch (msg_type) {
        case protocol::MsgType::Ping: {
            res.status = WorkerMessageStatus::Accepted;
            res.reply_payload = build_worker_frame(protocol::MsgType::Pong, header.seq_or_req_id);
            break;
        }
        case protocol::MsgType::Pong:
        case protocol::MsgType::SentimentQuery:
        case protocol::MsgType::InferRequest:
        case protocol::MsgType::JobSubmit:
        case protocol::MsgType::JobResult:
        case protocol::MsgType::AuthChallenge:
        case protocol::MsgType::Hello:
        case protocol::MsgType::HelloAck: {
            res.status = WorkerMessageStatus::Accepted;
            break;
        }
        default: {
            res.status = WorkerMessageStatus::MalformedPayload;
            res.error_message = "Unsupported message type on WORKER channel: " + std::to_string(header.msg_type);
            break;
        }
    }

    return res;
}

} // namespace cpp_terminal::ai
