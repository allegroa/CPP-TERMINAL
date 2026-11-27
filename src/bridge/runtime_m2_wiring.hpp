#pragma once

#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "market/market_data_store.hpp"
#include "market/market_types.hpp"
#include "market/symbol_spec_cache.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace cpp_terminal::execution {
class OrderManager;
class Reconciler;
}  // namespace cpp_terminal::execution

namespace cpp_terminal::strategy {
class StrategyHost;
}  // namespace cpp_terminal::strategy

namespace cpp_terminal::bridge {

// Contesto runtime M2/M3/M5 condiviso tra app_headless e app_gui (100% Qt-free)
struct RuntimeM2Context {
    const core::AppConfig& config;
    const core::IClock& clock;
    Mt5TcpServer& server;
    storage::IntentJournal& journal;
    storage::PersistenceWriter& persistence;
    std::shared_ptr<market::SymbolSpecCache> spec_cache;
    std::shared_ptr<market::MarketDataStore> market_data;
    execution::OrderManager* order_manager = nullptr;
    execution::Reconciler* reconciler = nullptr;
    strategy::StrategyHost* strategy_host = nullptr;
};

// Restituisce i simboli configurati per uno specifico account MT5
[[nodiscard]] std::vector<std::string> resolve_account_symbols(
    const core::AppConfig& config,
    const core::AccountKey& key);

// Richiede storico candele asincrono con buffering live e stitching su MarketDataStore (+ warm-up bot)
void request_history_bars_async(
    Mt5TcpServer& server,
    const std::shared_ptr<market::MarketDataStore>& market_data,
    const core::AccountKey& key,
    const std::string& symbol,
    market::Timeframe tf,
    int count = 250,
    std::function<void()> on_done = nullptr,
    strategy::StrategyHost* strategy_host = nullptr);

// Assicura il timeframe nello store e avvia backfill/warm-up per un bot registrato a caldo
void ensure_and_backfill_strategy_stream(
    Mt5TcpServer* server,
    const std::shared_ptr<market::MarketDataStore>& market_data,
    strategy::StrategyHost* strategy_host,
    const core::AccountKey& slot_account,
    const std::string& symbol,
    market::Timeframe tf,
    int count = 300);

// Collega al bridge MT5 i sottosistemi M2 (Specs, Backfill sequenziale/stitch, Ticks, Telemetry Dual-DB)
void install_m2_runtime_hooks(const RuntimeM2Context& ctx);

}  // namespace cpp_terminal::bridge
