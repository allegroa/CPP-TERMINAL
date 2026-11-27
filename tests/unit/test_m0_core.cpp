#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/logger.hpp"
#include "core/types.hpp"
#include "protocol/frame.hpp"
#include "storage/sqlite_smoke.hpp"

#include <asio.hpp>
#include <catch2/catch_test_macros.hpp>
#include <spdlog/spdlog.h>

#include <array>
#include <filesystem>
#include <memory>

namespace {

namespace ct = cpp_terminal;

struct TempDirGuard {
    std::filesystem::path path;
    explicit TempDirGuard(std::string_view suffix)
        : path(std::filesystem::temp_directory_path() / ("cpp_terminal_m0_" + std::string(suffix))) {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        std::filesystem::create_directories(path, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    }
};

}  // namespace

TEST_CASE("Magic32 isola il namespace CPP-TERMINAL da altri EA", "[core][magic32]") {
    const auto m = ct::core::make_magic32(7, 0x123456ULL);
    REQUIRE((m & ct::core::kMagicNamespaceBit) != 0u);
    REQUIRE(ct::core::is_managed_magic(m));
    REQUIRE(ct::core::extract_strategy_id(m) == 7u);
    REQUIRE(ct::core::extract_coid_low20(m) == 0x23456u);

    // Verifica assenza collisione con magic number esterni comuni
    REQUIRE_FALSE(ct::core::is_managed_magic(0));
    REQUIRE_FALSE(ct::core::is_managed_magic(2601));
    REQUIRE_FALSE(ct::core::is_managed_magic(2602));
    REQUIRE_FALSE(ct::core::is_managed_magic(26062026));
    REQUIRE_FALSE(ct::core::is_managed_magic(-1));

    // Limiti strategy_id 1..1023
    REQUIRE(ct::core::extract_strategy_id(ct::core::make_magic32(1023, 1)) == 1023u);
    REQUIRE_THROWS_AS(ct::core::make_magic32(0, 1), std::invalid_argument);
    REQUIRE_THROWS_AS(ct::core::make_magic32(1024, 1), std::invalid_argument);
}

TEST_CASE("FrameHeader 16B codifica e decodifica in little-endian con guardrail", "[protocol][frame]") {
    ct::protocol::FrameHeader in;
    in.magic = ct::protocol::kFrameMagic;
    in.version = ct::protocol::kProtocolVersion;
    in.msg_type = static_cast<std::uint8_t>(ct::protocol::MsgType::PlaceOrder);
    in.flags = ct::protocol::kFlagPriority | ct::protocol::kFlagChunkLast;
    in.channel = static_cast<std::uint8_t>(ct::protocol::Channel::Exec);
    in.epoch_lo = 0x2Au;
    in.seq_or_req_id = 0x11223344u;
    in.payload_len = 512u;

    std::array<std::uint8_t, ct::protocol::kHeaderSizeBytes> wire{};
    ct::protocol::encode_header(in, wire);

    REQUIRE(wire[0] == 0x43u);
    REQUIRE(wire[1] == 0x54u);
    REQUIRE(wire[8] == 0x44u);
    REQUIRE(wire[11] == 0x11u);

    ct::protocol::FrameHeader out;
    REQUIRE(ct::protocol::decode_header(wire, out) == ct::protocol::FrameDecodeStatus::Ok);
    REQUIRE(out.msg_type == in.msg_type);
    REQUIRE(out.flags == in.flags);
    REQUIRE(out.channel == in.channel);
    REQUIRE(out.epoch_lo == in.epoch_lo);
    REQUIRE(out.seq_or_req_id == in.seq_or_req_id);
    REQUIRE(out.payload_len == in.payload_len);

    // Payload oltre limite sicurezza
    in.payload_len = ct::protocol::kDefaultMaxFrameBytes + 1u;
    ct::protocol::encode_header(in, wire);
    REQUIRE(ct::protocol::decode_header(wire, out) == ct::protocol::FrameDecodeStatus::PayloadTooLarge);

    // Magic invalido
    wire[0] = 0x00u;
    REQUIRE(ct::protocol::decode_header(wire, out) == ct::protocol::FrameDecodeStatus::InvalidMagic);
}

TEST_CASE("SimulatedClock avanza in modo deterministico", "[core][clock]") {
    ct::core::SimulatedClock clock(1000, 100);
    REQUIRE(clock.monotonic_us() == 1000);
    REQUIRE(clock.wall_ms() == 100);

    clock.advance_ms(25);
    REQUIRE(clock.monotonic_us() == 26000);
    REQUIRE(clock.wall_ms() == 125);

    clock.advance_us(500);
    REQUIRE(clock.monotonic_us() == 26500);
}

TEST_CASE("AppConfig valida JSON e mantiene allow_live_trading false di default", "[core][config]") {
    const auto cfg = ct::core::load_config_from_string(R"({
        "server": { "port": 26500 },
        "ui": { "jarvis_backdrop_opacity": 0.25, "jarvis_fps": 60, "snapshot_hz": 25 }
    })");

    REQUIRE(cfg.server.port == 26500);
    REQUIRE_FALSE(cfg.security.allow_live_trading);
    REQUIRE(cfg.ui.jarvis_backdrop_opacity == 0.25);

    REQUIRE_THROWS_AS(ct::core::load_config_from_string("{invalid json"), std::exception);
    REQUIRE_THROWS_AS(ct::core::load_config_from_string(R"({"server":{"port":0}})"), std::runtime_error);
}

TEST_CASE("GuiLogRingBuffer e spdlog async gestiscono wraparound senza blocchi", "[core][logger]") {
    TempDirGuard tmp("logger");
    auto ring = std::make_shared<ct::core::GuiLogRingBuffer>(4);

    ct::core::LoggingConfig lcfg;
    lcfg.level = "info";
    lcfg.directory = tmp.path.string();
    lcfg.async_policy = "overrun_oldest";
    lcfg.gui_ring_buffer_lines = 4;

    ct::core::init_logging(lcfg, ring);
    for (int i = 1; i <= 6; ++i) {
        spdlog::info("Messaggio test #{}", i);
    }
    spdlog::default_logger()->flush();
    ct::core::shutdown_logging();

    REQUIRE(ring->total_pushed() == 6u);
    REQUIRE(ring->size() == 4u);
    const auto recent = ring->snapshot_recent(10);
    REQUIRE(recent.size() == 4u);
    REQUIRE(recent.front().message.find("#3") != std::string::npos);
    REQUIRE(recent.back().message.find("#6") != std::string::npos);
}

TEST_CASE("SQLite3 WAL e Standalone Asio operano correttamente in M0", "[storage][asio]") {
    TempDirGuard tmp("sqlite");
    const auto db_path = tmp.path / "test_journal.db";
    const auto res = ct::storage::verify_sqlite_wal(db_path);

    REQUIRE(res.ok);
    REQUIRE(res.journal_mode == "wal");
    REQUIRE_FALSE(res.sqlite_version.empty());

    asio::io_context io;
    int counter = 0;
    asio::post(io, [&counter]() { counter += 42; });
    io.run();
    REQUIRE(counter == 42);
}
