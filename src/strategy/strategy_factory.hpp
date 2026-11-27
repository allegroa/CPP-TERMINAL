#pragma once

#include "core/config.hpp"
#include "core/types.hpp"
#include "market/market_data_store.hpp"
#include "market/market_types.hpp"
#include "strategy/strategy.hpp"
#include "strategy/strategy_host.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::strategy {

struct StrategyPreset {
    std::string preset_id;
    std::string display_name;
    std::string symbol;
    market::Timeframe timeframe = market::Timeframe::M5;
    nlohmann::json params = nlohmann::json::object();
};

struct StrategyDescriptor {
    std::string type_key;
    std::string display_name;
    std::string description;
    market::Timeframe default_tf = market::Timeframe::M5;
    std::vector<StrategyPreset> presets;
};

// Catalogo e factory deterministica dei bot C++20 supportati (100% Qt-free)
class StrategyFactory final {
public:
    [[nodiscard]] static const std::vector<StrategyDescriptor>& catalog();
    [[nodiscard]] static std::optional<StrategyDescriptor> find_descriptor(std::string_view type_key);

    [[nodiscard]] static std::unique_ptr<IStrategy> create(
        std::string_view type_key,
        core::StrategyId id);

    // Carica su StrategyHost le strategie da cfg.strategies (o fallback EmaAtrStrategy ID=1 se vuoto)
    static std::size_t load_configured_strategies(
        const core::AppConfig& cfg,
        StrategyHost& host,
        market::MarketDataStore* market_data,
        bool force_disabled);
};

}  // namespace cpp_terminal::strategy
