#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "ai/ai_link_client.hpp"
#include "ai/sentiment_service.hpp"
#include "ops/alert_service.hpp"

#include <memory>
#include <string>
#include <vector>

namespace {

class MockHttpTransport final : public cpp_terminal::ops::IHttpTransport {
public:
    cpp_terminal::ops::HttpResponse response_to_return{200, "{}", ""};
    std::string last_requested_url{};
    std::string last_sent_body{};
    int call_count{0};

    [[nodiscard]] cpp_terminal::ops::HttpResponse post_json(
        const std::string& url,
        const std::string& json_body,
        int /*timeout_ms*/) override {
        ++call_count;
        last_requested_url = url;
        last_sent_body = json_body;
        return response_to_return;
    }
};

} // namespace

TEST_CASE("S6-TC1: SentimentParser parse Ollama JSON response and fallback on error", "[s6][sentiment]") {
    using namespace cpp_terminal::ai;

    SECTION("Valid Ollama response format (nested JSON in response string)") {
        const std::string raw_ollama = R"({
            "model": "qwen3.8:27b",
            "created_at": "2026-11-27T12:00:00Z",
            "response": "{\"scope\": \"EURUSD\", \"score\": 0.65, \"confidence\": 0.85}",
            "done": true
        })";

        const auto res = SentimentParser::parse_ollama_response(raw_ollama, "qwen3.8:27b", 1000000, 900000);
        REQUIRE(res.success);
        REQUIRE(std::string(res.snapshot.scope.data()) == "EURUSD");
        REQUIRE_THAT(res.snapshot.score, Catch::Matchers::WithinAbs(0.65, 1e-4));
        REQUIRE_THAT(res.snapshot.confidence, Catch::Matchers::WithinAbs(0.85, 1e-4));
        REQUIRE_FALSE(res.snapshot.is_stale);
        REQUIRE(res.snapshot.ts_msc == 1000000);
        REQUIRE(res.snapshot.ttl_ms == 900000);
    }

    SECTION("Direct JSON format without outer Ollama wrapper") {
        const std::string direct_json = R"({
            "scope": "GBP",
            "score": -0.40,
            "confidence": 0.90
        })";

        const auto res = SentimentParser::parse_ollama_response(direct_json, "qwen3.8:27b", 2000000, 900000);
        REQUIRE(res.success);
        REQUIRE(std::string(res.snapshot.scope.data()) == "GBP");
        REQUIRE_THAT(res.snapshot.score, Catch::Matchers::WithinAbs(-0.40, 1e-4));
        REQUIRE_THAT(res.snapshot.confidence, Catch::Matchers::WithinAbs(0.90, 1e-4));
        REQUIRE_FALSE(res.snapshot.is_stale);
    }

    SECTION("Rejection of NaN, Infinity or out-of-range values") {
        const std::string invalid_score = R"({
            "scope": "USDJPY",
            "score": 1.50,
            "confidence": 0.50
        })";

        const auto res = SentimentParser::parse_ollama_response(invalid_score, "qwen3.8:27b", 1000, 900000);
        REQUIRE_FALSE(res.success);
        REQUIRE(res.snapshot.is_stale);
        REQUIRE(res.snapshot.score == 0.0);
        REQUIRE(res.snapshot.confidence == 0.0);
    }

    SECTION("HTTP Failure or node unreachable falls back to neutral stale score") {
        auto mock = std::make_shared<MockHttpTransport>();
        mock->response_to_return = {500, "", "Connection refused by peer (node offline)"};

        bot26::core::ClusterConfig cfg;
        cfg.primary_url = "http://192.168.1.109:11434/api/generate";
        cfg.model = "qwen3.8:27b";

        SentimentService service(cfg, mock);
        const auto res = service.query_sentiment_sync("EURUSD", "Analyze ECB press release", 1000);

        REQUIRE_FALSE(res.success);
        REQUIRE(res.snapshot.is_stale);
        REQUIRE(res.snapshot.score == 0.0);
        REQUIRE(res.snapshot.confidence == 0.0);

        // Verifica che get_sentiment ritorni lo snapshot neutro (ERR-13 fallback)
        const auto snap = service.get_sentiment("EURUSD", 1000);
        REQUIRE(snap.is_stale);
        REQUIRE(snap.score == 0.0);
    }
}

TEST_CASE("S6-TC2: Sentiment TTL Expiration (900.000 ms) and Stale Fallback", "[s6][sentiment]") {
    using namespace cpp_terminal::ai;

    bot26::core::ClusterConfig cfg;
    cfg.ttl_ms = 900000; // 15 minuti

    SentimentService service(cfg, nullptr);

    SentimentSnapshot snap;
    std::memcpy(snap.scope.data(), "EURUSD", 6);
    snap.scope[6] = '\0';
    snap.score = 0.80;
    snap.confidence = 0.95;
    snap.ts_msc = 1000000;
    snap.ttl_ms = 900000;
    snap.is_stale = false;

    service.update_snapshot(snap);

    // 1. Entro il TTL: sentiment attivo e valido
    const auto active_snap = service.get_sentiment("EURUSD", 1000000 + 899000);
    REQUIRE_FALSE(active_snap.is_stale);
    REQUIRE_THAT(active_snap.score, Catch::Matchers::WithinAbs(0.80, 1e-4));
    REQUIRE_THAT(active_snap.confidence, Catch::Matchers::WithinAbs(0.95, 1e-4));
    REQUIRE_FALSE(service.is_stale("EURUSD", 1000000 + 899000));

    // 2. Oltre il TTL: transizione a STALE e fallback neutro 0.0
    const auto expired_snap = service.get_sentiment("EURUSD", 1000000 + 900001);
    REQUIRE(expired_snap.is_stale);
    REQUIRE(expired_snap.score == 0.0);
    REQUIRE(expired_snap.confidence == 0.0);
    REQUIRE(service.is_stale("EURUSD", 1000000 + 900001));

    // 3. Simbolo mai inserito: snapshot neutro
    const auto unknown_snap = service.get_sentiment("GBPJPY", 1000000);
    REQUIRE(unknown_snap.is_stale);
    REQUIRE(unknown_snap.score == 0.0);
}

TEST_CASE("S6-TC3: ReplayAdapter Determinism with Zero Lookahead", "[s6][replay]") {
    using namespace cpp_terminal::ai;

    SentimentService service;
    service.set_replay_mode(true);

    auto make_snap = [](const char* scope, double score, std::int64_t ts) {
        SentimentSnapshot s;
        std::memcpy(s.scope.data(), scope, std::strlen(scope));
        s.scope[std::strlen(scope)] = '\0';
        s.score = score;
        s.confidence = 0.90;
        s.ts_msc = ts;
        s.ttl_ms = 900000;
        s.is_stale = false;
        return s;
    };

    // Alimenta feed storico in ordine sparso
    service.feed_historical_snapshot(make_snap("EURUSD", 0.30, 2000000));
    service.feed_historical_snapshot(make_snap("EURUSD", 0.50, 1000000));
    service.feed_historical_snapshot(make_snap("EURUSD", 0.70, 3000000));

    // Al tempo 500.000: nessuno snapshot disponibile -> neutro
    auto s0 = service.get_sentiment("EURUSD", 500000);
    REQUIRE(s0.is_stale);
    REQUIRE(s0.score == 0.0);

    // Al tempo 1.500.000: vede solo snapshot 1.000.000 (score 0.50); snapshot futuri invisibili
    auto s1 = service.get_sentiment("EURUSD", 1500000);
    REQUIRE_FALSE(s1.is_stale);
    REQUIRE_THAT(s1.score, Catch::Matchers::WithinAbs(0.50, 1e-4));
    REQUIRE(s1.ts_msc == 1000000);

    // Al tempo 2.500.000: vede snapshot 2.000.000 (score 0.30); snapshot 3.000.000 ancora invisibile
    auto s2 = service.get_sentiment("EURUSD", 2500000);
    REQUIRE_FALSE(s2.is_stale);
    REQUIRE_THAT(s2.score, Catch::Matchers::WithinAbs(0.30, 1e-4));
    REQUIRE(s2.ts_msc == 2000000);

    // Al tempo 3.500.000: snapshot 3.000.000 (score 0.70, entro TTL di 900.000 ms)
    auto s3 = service.get_sentiment("EURUSD", 3500000);
    REQUIRE_FALSE(s3.is_stale);
    REQUIRE_THAT(s3.score, Catch::Matchers::WithinAbs(0.70, 1e-4));
    REQUIRE(s3.ts_msc == 3000000);

    // Al tempo 4.000.000: snapshot 3.000.000 è scaduto (elapsed 1.000.000 ms > 900.000 ms) -> stale
    auto s4 = service.get_sentiment("EURUSD", 4000000);
    REQUIRE(s4.is_stale);
    REQUIRE(s4.score == 0.0);

    // Ripetibilità deterministica: rieseguendo la query con gli stessi timestamp, i risultati sono bit-identici
    auto s1_again = service.get_sentiment("EURUSD", 1500000);
    REQUIRE(s1_again.score == s1.score);
    REQUIRE(s1_again.ts_msc == s1.ts_msc);
}

TEST_CASE("S6-TC4: AiLinkClient Framing 16B & HMAC-SHA256 Handshake", "[s6][ailink]") {
    using namespace cpp_terminal::ai;
    using namespace cpp_terminal::protocol;

    bot26::core::ClusterConfig cfg;
    AiLinkClient client(cfg, "super_secret_key_12345");

    // 1. Framing 16B su Channel::Worker
    const std::vector<std::uint8_t> payload = {0x01, 0x02, 0x03, 0x04};
    const auto frame = AiLinkClient::build_worker_frame(MsgType::SentimentQuery, 42u, payload);

    REQUIRE(frame.size() == sizeof(FrameHeader) + payload.size());
    const auto* hdr = reinterpret_cast<const FrameHeader*>(frame.data());
    REQUIRE(hdr->magic == kFrameMagic);
    REQUIRE(hdr->version == kProtocolVersion);
    REQUIRE(hdr->channel == static_cast<std::uint8_t>(Channel::Worker));
    REQUIRE(hdr->msg_type == static_cast<std::uint8_t>(MsgType::SentimentQuery));
    REQUIRE(hdr->seq_or_req_id == 42u);
    REQUIRE(hdr->payload_len == payload.size());

    REQUIRE(AiLinkClient::validate_worker_header(*hdr, frame.size()));

    // 2. Handshake HMAC challenge-response
    const std::string nonce = "A1B2C3D4E5F60718293A4B5C6D7E8F90";
    const std::string hmac_val = client.calculate_worker_auth_hmac(nonce, "PC-109", "INFERENCE_WORKER");
    REQUIRE(hmac_val.size() == 64); // 32 byte hex

    // Verifica valida
    REQUIRE(client.verify_worker_auth(nonce, "PC-109", "INFERENCE_WORKER", hmac_val));

    // Rifiuto su chiave/nonce/ruolo errato
    REQUIRE_FALSE(client.verify_worker_auth(nonce, "PC-109", "MALICIOUS_WORKER", hmac_val));
    REQUIRE_FALSE(client.verify_worker_auth("DIFFERENT_NONCE_1234567890ABCDEF", "PC-109", "INFERENCE_WORKER", hmac_val));
}

TEST_CASE("S6-TC5: AiLinkClient Allowlist Security & Prohibition of 0.0.0.0", "[s6][security]") {
    using namespace cpp_terminal::ai;

    bot26::core::ClusterConfig cfg;
    cfg.allowlist = {"192.168.1.109", "127.0.0.1"};

    AiLinkClient client(cfg, "secret");

    // 1. Rifiuto categorico di bind/connessione a 0.0.0.0
    REQUIRE_FALSE(client.is_host_allowed("0.0.0.0"));
    REQUIRE_FALSE(client.is_host_allowed("0.0.0.0:11434"));
    REQUIRE_FALSE(client.is_host_allowed("tcp://0.0.0.0:26500"));
    REQUIRE_FALSE(client.register_node("ROGUE_NODE", "0.0.0.0:11434"));

    // 2. Rifiuto di IP pubblici o non in allowlist
    REQUIRE_FALSE(client.is_host_allowed("8.8.8.8:11434"));
    REQUIRE_FALSE(client.is_host_allowed("192.168.1.200:11434"));
    REQUIRE_FALSE(client.register_node("PUBLIC_NODE", "8.8.8.8:11434"));

    // 3. Ammissione di host esplicitamente registrati in allowlist
    REQUIRE(client.is_host_allowed("192.168.1.109"));
    REQUIRE(client.is_host_allowed("http://192.168.1.109:11434/api/generate"));
    REQUIRE(client.is_host_allowed("127.0.0.1:26500"));
    REQUIRE(client.register_node("PC-109", "192.168.1.109:11434"));
}

TEST_CASE("S6-TC6: Structural Prohibition of Trading Orders on WORKER Channel", "[s6][structural_safety]") {
    using namespace cpp_terminal::ai;
    using namespace cpp_terminal::protocol;

    AiLinkClient client;

    // Tentativo di inviare ordini tramite canale WORKER
    const std::vector<MsgType> forbidden_types = {
        MsgType::PlaceOrder,
        MsgType::ModifyPosition,
        MsgType::ClosePosition,
        MsgType::CancelOrder
    };

    for (const auto forbidden : forbidden_types) {
        FrameHeader hdr;
        hdr.magic = kFrameMagic;
        hdr.version = kProtocolVersion;
        hdr.channel = static_cast<std::uint8_t>(Channel::Worker);
        hdr.msg_type = static_cast<std::uint8_t>(forbidden);
        hdr.seq_or_req_id = 999;
        hdr.payload_len = 0;

        const auto res = client.process_worker_message(hdr, {});
        // Tassativamente respinto con status ForbiddenOrderRejected!
        REQUIRE(res.status == WorkerMessageStatus::ForbiddenOrderRejected);
        REQUIRE_FALSE(res.error_message.empty());
    }

    // Messaggi consentiti sul canale WORKER
    {
        FrameHeader ping_hdr;
        ping_hdr.magic = kFrameMagic;
        ping_hdr.version = kProtocolVersion;
        ping_hdr.channel = static_cast<std::uint8_t>(Channel::Worker);
        ping_hdr.msg_type = static_cast<std::uint8_t>(MsgType::Ping);
        ping_hdr.seq_or_req_id = 100;
        ping_hdr.payload_len = 0;

        const auto res = client.process_worker_message(ping_hdr, {});
        REQUIRE(res.status == WorkerMessageStatus::Accepted);
        REQUIRE_FALSE(res.reply_payload.empty()); // Genera Pong
    }
}

TEST_CASE("S6-TC7: Cluster Node Lifecycle Heartbeat & State Transitions", "[s6][lifecycle]") {
    using namespace cpp_terminal::ai;

    bot26::core::ClusterConfig cfg;
    cfg.heartbeat_ms = 1000;
    cfg.degraded_threshold = 3;  // >= 3000 ms -> Degraded
    cfg.offline_threshold = 10;  // >= 10000 ms -> Offline
    cfg.allowlist = {"192.168.1.109"};

    AiLinkClient client(cfg);
    REQUIRE(client.register_node("PC-109", "192.168.1.109:11434"));

    int transitions_count = 0;
    client.set_state_listener([&](const ClusterNodeStatus& /*st*/, ClusterNodeState /*old_st*/) {
        ++transitions_count;
    });

    // 1. Stato iniziale: Offline
    auto st0 = client.get_node_status("PC-109");
    REQUIRE(st0.has_value());
    REQUIRE(st0->state == ClusterNodeState::Offline);
    REQUIRE_FALSE(client.is_cluster_healthy());
    REQUIRE(client.has_degraded_or_offline_nodes());

    // 2. Ricezione heartbeat a t=10.000 ms -> passa a Online
    client.record_heartbeat("PC-109", 10000, 1500);
    auto st1 = client.get_node_status("PC-109");
    REQUIRE(st1->state == ClusterNodeState::Online);
    REQUIRE(st1->rtt_us == 1500);
    REQUIRE(client.is_cluster_healthy());

    // 3. A t=12.000 ms (elapsed 2000 ms < 3000 ms): rimane Online
    client.evaluate_health(12000);
    REQUIRE(client.get_node_status("PC-109")->state == ClusterNodeState::Online);

    // 4. A t=13.500 ms (elapsed 3500 ms >= 3000 ms): passa a Degraded (CTR-01-STA-09)
    client.evaluate_health(13500);
    REQUIRE(client.get_node_status("PC-109")->state == ClusterNodeState::Degraded);
    REQUIRE(client.has_degraded_or_offline_nodes());
    REQUIRE_FALSE(client.is_cluster_healthy());

    // 5. A t=20.500 ms (elapsed 10500 ms >= 10000 ms): passa a Offline (CTR-01-ERR-12)
    client.evaluate_health(20500);
    REQUIRE(client.get_node_status("PC-109")->state == ClusterNodeState::Offline);

    // 6. Nuovo heartbeat a t=25.000 ms -> ritorna immediatamente Online
    client.record_heartbeat("PC-109", 25000, 1200);
    REQUIRE(client.get_node_status("PC-109")->state == ClusterNodeState::Online);
    REQUIRE(client.is_cluster_healthy());
}
