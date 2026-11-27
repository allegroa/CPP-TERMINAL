#include "strategy/strategy_factory.hpp"

#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategies/micro_scalper.hpp"
#include "strategy/strategies/night_owl_mr.hpp"

#include <spdlog/spdlog.h>

#include <utility>

namespace cpp_terminal::strategy {

namespace {

std::vector<StrategyDescriptor> build_catalog() {
    std::vector<StrategyDescriptor> cat;

    // 1. EMA ATR Breakout (strategia di riferimento M5/M6)
    {
        StrategyDescriptor d;
        d.type_key = "ema_atr_breakout";
        d.display_name = "EMA ATR Breakout";
        d.description = "Incrocio EMA(9)/EMA(21) con Stop/Target dinamici ATR(14) e sizing automatico.";
        d.default_tf = market::Timeframe::M1;

        EmaAtrStrategy proto(1u);
        d.presets.push_back(StrategyPreset{
            "default_eurusd_m1",
            "Default (EURUSD M1)",
            "EURUSD",
            market::Timeframe::M1,
            proto.default_params()});
        cat.push_back(std::move(d));
    }

    // 2. NightOwl MR v1.52 (Mean Reversion Asiatica)
    {
        StrategyDescriptor d;
        d.type_key = "night_owl_mr";
        d.display_name = "NightOwl MR v1.52";
        d.description = "Mean reversion notturna BB+RSI con Protezione Londra 08:00 GMT, filtro rollover e circuit breaker.";
        d.default_tf = market::Timeframe::M5;

        NightOwlMrStrategy proto(2u);
        nlohmann::json eurusd_p = proto.default_params();
        eurusd_p["bb_period"] = 30;
        eurusd_p["bb_dev"] = 2.50;
        eurusd_p["rsi_period"] = 18;
        eurusd_p["rsi_extreme"] = 22;
        eurusd_p["sl_pts"] = 110.0;
        eurusd_p["tp_pts"] = 50.0;
        eurusd_p["max_atr_pts"] = 80.0;
        eurusd_p["max_spread_pts"] = 20.0;
        d.presets.push_back(StrategyPreset{
            "eurusd_m5_plateau_v152",
            "EURUSD M5 Plateau v1.52",
            "EURUSD",
            market::Timeframe::M5,
            std::move(eurusd_p)});

        nlohmann::json gbpusd_p = proto.default_params();
        gbpusd_p["bb_period"] = 40;
        gbpusd_p["bb_dev"] = 2.40;
        gbpusd_p["rsi_period"] = 10;
        gbpusd_p["rsi_extreme"] = 18;
        gbpusd_p["sl_pts"] = 240.0;
        gbpusd_p["tp_pts"] = 80.0;
        gbpusd_p["max_atr_pts"] = 80.0;
        gbpusd_p["max_spread_pts"] = 25.0;
        d.presets.push_back(StrategyPreset{
            "gbpusd_m5_plateau_v152",
            "GBPUSD M5 Plateau v1.52",
            "GBPUSD",
            market::Timeframe::M5,
            std::move(gbpusd_p)});

        cat.push_back(std::move(d));
    }

    // 3. MicroScalper v1.20 (Trend Pullback M5)
    {
        StrategyDescriptor d;
        d.type_key = "micro_scalper";
        d.display_name = "MicroScalper v1.20";
        d.description = "Trend pullback EMA200+slope, BB/EMA21, Stochastic(5,3,3), BE RAW, Time-Stop e chiusura venerdi 20:30.";
        d.default_tf = market::Timeframe::M5;

        MicroScalperStrategy proto(4u);
        nlohmann::json eurusd_p = proto.default_params();
        d.presets.push_back(StrategyPreset{
            "eurusd_m5_v120",
            "EURUSD M5 v1.20",
            "EURUSD",
            market::Timeframe::M5,
            std::move(eurusd_p)});

        nlohmann::json xauusd_p = proto.default_params();
        xauusd_p["min_ema_slope_pts"] = 15.0;
        xauusd_p["max_atr_pts"] = 450.0;
        xauusd_p["max_spread_pts"] = 25.0;
        xauusd_p["sl_pts"] = 250.0;
        xauusd_p["tp_pts"] = 180.0;
        xauusd_p["be_trigger_pts"] = 100.0;
        xauusd_p["be_buffer_pts"] = 25.0;
        xauusd_p["max_bars_open"] = 25;
        xauusd_p["max_daily_loss_money"] = 35.0;
        d.presets.push_back(StrategyPreset{
            "xauusd_m5_v120",
            "XAUUSD M5 v1.20",
            "XAUUSD",
            market::Timeframe::M5,
            std::move(xauusd_p)});

        cat.push_back(std::move(d));
    }

    return cat;
}

}  // namespace

const std::vector<StrategyDescriptor>& StrategyFactory::catalog() {
    static const std::vector<StrategyDescriptor> kCatalog = build_catalog();
    return kCatalog;
}

std::optional<StrategyDescriptor> StrategyFactory::find_descriptor(std::string_view type_key) {
    for (const auto& d : catalog()) {
        if (d.type_key == type_key) {
            return d;
        }
    }
    return std::nullopt;
}

std::unique_ptr<IStrategy> StrategyFactory::create(
    std::string_view type_key,
    core::StrategyId id) {
    if (type_key == "ema_atr_breakout" || type_key == "EMA_ATR_BREAKOUT") {
        return std::make_unique<EmaAtrStrategy>(id);
    }
    if (type_key == "night_owl_mr" || type_key == "NightOwl MR v1.52") {
        return std::make_unique<NightOwlMrStrategy>(id);
    }
    if (type_key == "micro_scalper" || type_key == "MicroScalper v1.20") {
        return std::make_unique<MicroScalperStrategy>(id);
    }
    return nullptr;
}

std::size_t StrategyFactory::load_configured_strategies(
    const core::AppConfig& cfg,
    StrategyHost& host,
    market::MarketDataStore* market_data,
    bool force_disabled) {
    if (cfg.strategies.empty()) {
        auto strat = std::make_unique<EmaAtrStrategy>(1u);
        const auto default_params = strat->default_params();
        std::string default_sym = "EURUSD";
        for (const auto& acc : cfg.accounts) {
            if (!acc.symbol_whitelist.empty()) {
                default_sym = acc.symbol_whitelist.front();
                break;
            }
        }
        std::string err;
        if (!host.register_strategy(
                std::move(strat),
                core::AccountKey{},
                default_sym,
                market::Timeframe::M1,
                default_params,
                false,
                err)) {
            spdlog::warn("Registrazione strategia fallback default fallita: {}", err);
            return 0u;
        }
        return 1u;
    }

    std::size_t loaded = 0u;
    for (const auto& sc : cfg.strategies) {
        auto strat = create(sc.type, sc.strategy_id);
        if (!strat) {
            spdlog::warn("Tipo strategia sconosciuto in config: '{}' (id={})", sc.type, sc.strategy_id);
            continue;
        }
        const market::Timeframe tf = market::parse_timeframe(sc.timeframe);
        const core::AccountKey acc{sc.account_server, sc.account_login};
        const nlohmann::json params = sc.params.is_object() ? sc.params : strat->default_params();
        const bool eff_enabled = force_disabled ? false : sc.enabled;
        std::string err;
        if (!host.register_strategy(
                std::move(strat),
                acc,
                sc.symbol.empty() ? std::string("EURUSD") : sc.symbol,
                tf,
                params,
                eff_enabled,
                err,
                sc.label)) {
            spdlog::warn("Registrazione strategia config id={} ({}) fallita: {}",
                         sc.strategy_id,
                         sc.type,
                         err);
            continue;
        }
        if (market_data != nullptr && !acc.server.empty() && !sc.symbol.empty()) {
            market_data->ensure_timeframe(acc, sc.symbol, tf);
        }
        ++loaded;
    }
    return loaded;
}

}  // namespace cpp_terminal::strategy
