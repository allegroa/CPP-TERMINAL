#pragma once

#include "market/market_types.hpp"
#include "protocol/frame.hpp"
#include "protocol/messages.hpp"

#include <nlohmann/json.hpp>

#include <compare>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::protocol {

// Serializzazione JSON v1 per tutti i messaggi del protocollo M1
[[nodiscard]] nlohmann::json to_json(const AuthChallengeMsg& m);
[[nodiscard]] nlohmann::json to_json(const HelloMsg& m);
[[nodiscard]] nlohmann::json to_json(const HelloAckMsg& m);
[[nodiscard]] nlohmann::json to_json(const PingPongMsg& m);
[[nodiscard]] nlohmann::json to_json(const TickMsg& m);
[[nodiscard]] nlohmann::json to_json(const AccountSnapshotMsg& m);
[[nodiscard]] nlohmann::json to_json(const CmdAckMsg& m);
[[nodiscard]] nlohmann::json to_json(const CmdReplyMsg& m);

[[nodiscard]] AuthChallengeMsg decode_auth_challenge(const nlohmann::json& j);
[[nodiscard]] HelloMsg decode_hello(const nlohmann::json& j);
[[nodiscard]] HelloAckMsg decode_hello_ack(const nlohmann::json& j);
[[nodiscard]] PingPongMsg decode_ping_pong(const nlohmann::json& j);
[[nodiscard]] TickMsg decode_tick(const nlohmann::json& j);
[[nodiscard]] AccountSnapshotMsg decode_account_snapshot(const nlohmann::json& j);
[[nodiscard]] CmdAckMsg decode_cmd_ack(const nlohmann::json& j);
[[nodiscard]] CmdReplyMsg decode_cmd_reply(const nlohmann::json& j);

// Serializzazione e decodifica M2 per specifiche simbolo e barre storiche
[[nodiscard]] nlohmann::json to_json(const market::SymbolSpec& s);
[[nodiscard]] market::SymbolSpec decode_symbol_spec(const nlohmann::json& j);
[[nodiscard]] std::vector<market::SymbolSpec> decode_symbol_specs_reply(const CmdReplyMsg& reply);

[[nodiscard]] nlohmann::json to_json(const market::Bar& b);
[[nodiscard]] market::Bar decode_bar(const nlohmann::json& j);
[[nodiscard]] std::vector<market::Bar> decode_history_bars_reply(const CmdReplyMsg& reply);

// Serializzazione e decodifica M3 per comandi esecuzione, trade events e riconciliazione
[[nodiscard]] nlohmann::json to_json(const PlaceOrderMsg& m);
[[nodiscard]] PlaceOrderMsg decode_place_order(const nlohmann::json& j);
[[nodiscard]] nlohmann::json to_json(const ModifyPositionMsg& m);
[[nodiscard]] nlohmann::json to_json(const ClosePositionMsg& m);
[[nodiscard]] nlohmann::json to_json(const CancelOrderMsg& m);
[[nodiscard]] nlohmann::json to_json(const TradeEventMsg& m);
[[nodiscard]] TradeEventMsg decode_trade_event(const nlohmann::json& j);
[[nodiscard]] std::vector<OpenPositionInfo> decode_open_positions_reply(const CmdReplyMsg& reply);
[[nodiscard]] std::vector<PendingOrderInfo> decode_pending_orders_reply(const CmdReplyMsg& reply);
[[nodiscard]] std::vector<DealInfo> decode_deals_reply(const CmdReplyMsg& reply);
[[nodiscard]] OrderCheckResultMsg decode_order_check_reply(const CmdReplyMsg& reply);

// Costruisce un singolo frame wire completo (16B header + payload)
[[nodiscard]] std::vector<std::uint8_t> build_wire_frame(
    MsgType msg_type,
    Channel channel,
    std::uint16_t flags,
    std::uint8_t epoch_lo,
    std::uint32_t seq_or_req_id,
    std::string_view payload);

[[nodiscard]] std::vector<std::uint8_t> build_json_frame(
    MsgType msg_type,
    Channel channel,
    std::uint16_t flags,
    std::uint8_t epoch_lo,
    std::uint32_t seq_or_req_id,
    const nlohmann::json& payload);

// Divide payload JSON grandi in piu' frame <= max_frame_bytes con flag CHUNK_CONT / CHUNK_LAST
[[nodiscard]] std::vector<std::vector<std::uint8_t>> build_chunked_json_frames(
    MsgType msg_type,
    Channel channel,
    std::uint16_t flags,
    std::uint8_t epoch_lo,
    std::uint32_t seq_or_req_id,
    const nlohmann::json& payload,
    std::uint32_t max_frame_bytes = kDefaultMaxFrameBytes);

// Messaggio decodificato e gia' riassemblato da eventuali chunk
struct DecodedMessage {
    FrameHeader header;
    std::vector<std::uint8_t> payload;

    [[nodiscard]] std::string_view payload_text() const noexcept {
        return std::string_view(reinterpret_cast<const char*>(payload.data()), payload.size());
    }
};

// Parser incrementale da flusso TCP con resync automatico su magic 0x5443 e chunk reassembly
class FrameStreamParser {
public:
    explicit FrameStreamParser(
        std::uint32_t max_frame_bytes = kDefaultMaxFrameBytes,
        std::size_t max_assembled_bytes = 4u * 1024u * 1024u);

    void feed(std::span<const std::uint8_t> bytes);

    // Estrae il prossimo messaggio completo. Ritorna false se servono altri byte o su errore fatale
    [[nodiscard]] bool next_message(DecodedMessage& out, std::string& error_out);

    void set_max_frame_bytes(std::uint32_t limit) noexcept { max_frame_bytes_ = limit; }
    [[nodiscard]] std::uint64_t resync_events() const noexcept { return resync_events_; }
    [[nodiscard]] std::uint64_t frames_decoded() const noexcept { return frames_decoded_; }

private:
    struct ChunkKey {
        std::uint8_t channel = 0u;
        std::uint8_t msg_type = 0u;
        std::uint32_t seq_or_req_id = 0u;

        auto operator<=>(const ChunkKey&) const = default;
    };

    std::uint32_t max_frame_bytes_;
    std::size_t max_assembled_bytes_;
    std::vector<std::uint8_t> rx_buf_;
    std::map<ChunkKey, std::vector<std::uint8_t>> chunk_buffers_;
    std::uint64_t resync_events_ = 0u;
    std::uint64_t frames_decoded_ = 0u;
};

}  // namespace cpp_terminal::protocol
