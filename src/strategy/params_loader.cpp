#include "strategy/params_loader.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace cpp_terminal::strategy {

namespace {

enum class ParamKind : std::uint8_t {
    Int = 0,
    Double = 1,
    Bool = 2
};

struct Mt5KeyMapping {
    const char* mt5_key;
    const char* json_key;
    ParamKind kind;
};

std::string trim_sv(std::string_view sv) {
    std::size_t b = 0u;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b])) != 0) {
        ++b;
    }
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1u])) != 0) {
        --e;
    }
    return std::string(sv.substr(b, e - b));
}

std::string to_lower_ascii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

void append_utf8_codepoint(std::uint32_t cp, std::string& out) {
    if (cp <= 0x7Fu) {
        out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FFu) {
        out.push_back(static_cast<char>(0xC0u | ((cp >> 6u) & 0x1Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0xFFFFu) {
        out.push_back(static_cast<char>(0xE0u | ((cp >> 12u) & 0x0Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp <= 0x10FFFFu) {
        out.push_back(static_cast<char>(0xF0u | ((cp >> 18u) & 0x07u)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
}

std::string decode_raw_bytes_to_utf8(const std::string& bytes) {
    if (bytes.size() >= 2u) {
        const auto b0 = static_cast<unsigned char>(bytes[0]);
        const auto b1 = static_cast<unsigned char>(bytes[1]);
        const bool is_le = (b0 == 0xFFu && b1 == 0xFEu);
        const bool is_be = (b0 == 0xFEu && b1 == 0xFFu);
        if (is_le || is_be) {
            std::string out;
            out.reserve(bytes.size() / 2u);
            for (std::size_t i = 2u; i + 1u < bytes.size(); i += 2u) {
                const auto lo = static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[i]));
                const auto hi = static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[i + 1u]));
                const std::uint16_t u1 = is_le ? static_cast<std::uint16_t>(lo | (hi << 8u))
                                               : static_cast<std::uint16_t>((lo << 8u) | hi);
                if (u1 >= 0xD800u && u1 <= 0xDBFFu && (i + 3u) < bytes.size()) {
                    const auto lo2 = static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[i + 2u]));
                    const auto hi2 = static_cast<std::uint16_t>(static_cast<unsigned char>(bytes[i + 3u]));
                    const std::uint16_t u2 = is_le ? static_cast<std::uint16_t>(lo2 | (hi2 << 8u))
                                                   : static_cast<std::uint16_t>((lo2 << 8u) | hi2);
                    if (u2 >= 0xDC00u && u2 <= 0xDFFFu) {
                        const std::uint32_t cp =
                            0x10000u +
                            ((static_cast<std::uint32_t>(u1 - 0xD800u) << 10u) |
                             static_cast<std::uint32_t>(u2 - 0xDC00u));
                        append_utf8_codepoint(cp, out);
                        i += 2u;
                        continue;
                    }
                }
                append_utf8_codepoint(u1, out);
            }
            return out;
        }
    }

    if (bytes.size() >= 3u &&
        static_cast<unsigned char>(bytes[0]) == 0xEFu &&
        static_cast<unsigned char>(bytes[1]) == 0xBBu &&
        static_cast<unsigned char>(bytes[2]) == 0xBFu) {
        return bytes.substr(3u);
    }
    return bytes;
}

bool try_parse_bool(std::string_view raw, bool& out) {
    const std::string low = to_lower_ascii(trim_sv(raw));
    if (low == "true" || low == "1" || low == "yes" || low == "on") {
        out = true;
        return true;
    }
    if (low == "false" || low == "0" || low == "no" || low == "off") {
        out = false;
        return true;
    }
    return false;
}

bool try_parse_double(std::string_view raw, double& out) {
    const std::string s = trim_sv(raw);
    if (s.empty()) {
        return false;
    }
    try {
        std::size_t idx = 0u;
        const double val = std::stod(s, &idx);
        if (idx != s.size() || !std::isfinite(val)) {
            return false;
        }
        out = val;
        return true;
    } catch (...) {
        return false;
    }
}

bool try_parse_int(std::string_view raw, int& out) {
    const std::string s = trim_sv(raw);
    if (s.empty()) {
        return false;
    }
    try {
        std::size_t idx = 0u;
        const long long val = std::stoll(s, &idx, 10);
        if (idx == s.size()) {
            out = static_cast<int>(val);
            return true;
        }
    } catch (...) {
    }
    double d = 0.0;
    if (try_parse_double(s, d)) {
        out = static_cast<int>(std::llround(d));
        return true;
    }
    return false;
}

const Mt5KeyMapping* find_mapping(std::string_view type_key, std::string_view mt5_key) {
    static constexpr Mt5KeyMapping kNightOwlMap[] = {
        {"Periodo_Bande_di_Bollinger", "bb_period", ParamKind::Int},
        {"Deviazioni_Standard_Bande", "bb_dev", ParamKind::Double},
        {"Periodo_RSI", "rsi_period", ParamKind::Int},
        {"Soglia_RSI_Estremo", "rsi_extreme", ParamKind::Int},
        {"Massimo_ATR_Punti", "max_atr_pts", ParamKind::Double},
        {"Stop_Loss_in_punti", "sl_pts", ParamKind::Double},
        {"Take_Profit_in_punti", "tp_pts", ParamKind::Double},
        {"BreakEven_in_punti", "be_trigger_pts", ParamKind::Double},
        {"BreakEven_Buffer_punti", "be_buffer_pts", ParamKind::Double},
        {"Trailing_Stop_in_punti", "trailing_stop_pts", ParamKind::Double},
        {"Ora_inizio_GMT", "start_hour", ParamKind::Int},
        {"Ora_fine_GMT", "end_hour", ParamKind::Int},
        {"Chiudi_a_Fine_Sessione", "close_at_session_end", ParamKind::Bool},
        {"Ora_Protezione_Londra_GMT", "london_protection_hour", ParamKind::Int},
        {"Filtro_Venerdi_Rollover", "friday_rollover_filter", ParamKind::Bool},
        {"Massimo_Spread_consentito", "max_spread_pts", ParamKind::Double},
        {"Lotto_Fisso", "fixed_lot", ParamKind::Double},
        {"Rischio_per_trade_perc", "risk_pct", ParamKind::Double},
        {"Lotti_Massimi", "max_lots", ParamKind::Double},
        {"Max_Perdita_Giornaliera_Euro", "max_daily_loss_money", ParamKind::Double},
        {"Max_SL_Consecutivi_Giorno", "max_consecutive_sl", ParamKind::Int},
    };

    static constexpr Mt5KeyMapping kMicroScalperMap[] = {
        {"Periodo_EMA_Trend", "ema_trend_period", ParamKind::Int},
        {"Periodo_EMA_Fast", "ema_fast_period", ParamKind::Int},
        {"Min_Pendenza_EMA_Trend_Punti", "min_ema_slope_pts", ParamKind::Double},
        {"Periodo_Bande_Bollinger", "bb_period", ParamKind::Int},
        {"Periodo_Bande_di_Bollinger", "bb_period", ParamKind::Int},
        {"Deviazioni_Bande", "bb_dev", ParamKind::Double},
        {"Deviazioni_Standard_Bande", "bb_dev", ParamKind::Double},
        {"Periodo_Stocastico_K", "stoch_k", ParamKind::Int},
        {"Periodo_Stocastico_D", "stoch_d", ParamKind::Int},
        {"Rallentamento_Stocastico", "stoch_slowing", ParamKind::Int},
        {"Soglia_Stocastico_Ipervenduto", "stoch_buy_level", ParamKind::Double},
        {"Massimo_ATR_Punti", "max_atr_pts", ParamKind::Double},
        {"Massimo_Spread_consentito", "max_spread_pts", ParamKind::Double},
        {"Stop_Loss_in_punti", "sl_pts", ParamKind::Double},
        {"Take_Profit_in_punti", "tp_pts", ParamKind::Double},
        {"BreakEven_in_punti", "be_trigger_pts", ParamKind::Double},
        {"BreakEven_Buffer_punti", "be_buffer_pts", ParamKind::Double},
        {"Max_Barre_Aperta", "max_bars_open", ParamKind::Int},
        {"Ora_inizio_Mattina_GMT", "start_hour", ParamKind::Int},
        {"Start_Hour", "start_hour", ParamKind::Int},
        {"Ora_inizio_GMT", "start_hour", ParamKind::Int},
        {"Ora_fine_Mattina_GMT", "morning_end_hour", ParamKind::Int},
        {"Ora_inizio_Pomeriggio_GMT", "afternoon_start_hour", ParamKind::Int},
        {"Ora_fine_Pomeriggio_GMT", "end_hour", ParamKind::Int},
        {"End_Hour", "end_hour", ParamKind::Int},
        {"Ora_fine_GMT", "end_hour", ParamKind::Int},
        {"Friday_Close_Hour", "friday_entry_cutoff_hour", ParamKind::Int},
        {"Chiudi_Venerdi_Fine_Sessione", "close_friday_eod", ParamKind::Bool},
        {"Lotto_Fisso", "fixed_lot", ParamKind::Double},
        {"Rischio_per_trade_perc", "risk_pct", ParamKind::Double},
        {"Lotti_Massimi", "max_lots", ParamKind::Double},
        {"Max_Perdita_Giornaliera_Euro", "max_daily_loss_money", ParamKind::Double},
        {"Max_SL_Consecutivi_Giorno", "max_consecutive_sl", ParamKind::Int},
    };

    if (type_key == "night_owl_mr" || type_key == "NightOwl MR v1.52") {
        for (const auto& m : kNightOwlMap) {
            if (mt5_key == m.mt5_key) {
                return &m;
            }
        }
    } else if (type_key == "micro_scalper" || type_key == "MicroScalper v1.20") {
        for (const auto& m : kMicroScalperMap) {
            if (mt5_key == m.mt5_key) {
                return &m;
            }
        }
    }
    return nullptr;
}

bool apply_typed_value(
    nlohmann::json& target,
    const std::string& json_key,
    ParamKind kind,
    std::string_view raw_val) {
    if (kind == ParamKind::Bool) {
        bool b = false;
        if (!try_parse_bool(raw_val, b)) {
            return false;
        }
        target[json_key] = b;
        return true;
    }
    if (kind == ParamKind::Int) {
        int iv = 0;
        if (!try_parse_int(raw_val, iv)) {
            return false;
        }
        target[json_key] = iv;
        return true;
    }
    double dv = 0.0;
    if (!try_parse_double(raw_val, dv)) {
        return false;
    }
    target[json_key] = dv;
    return true;
}

}  // namespace

ParamsLoadResult parse_mt5_set_text(
    std::string_view utf8_text,
    std::string_view type_key,
    const nlohmann::json& base_params) {
    ParamsLoadResult res;
    res.source_format = "MT5 .set";
    res.params = base_params.is_object() ? base_params : nlohmann::json::object();

    std::istringstream iss{std::string(utf8_text)};
    std::string line;
    while (std::getline(iss, line)) {
        const std::string trimmed = trim_sv(line);
        if (trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '#') {
            continue;
        }
        const std::size_t eq_pos = trimmed.find('=');
        if (eq_pos == std::string::npos || eq_pos == 0u) {
            continue;
        }

        const std::string mt5_key = trim_sv(std::string_view(trimmed).substr(0u, eq_pos));
        std::string raw_val = trim_sv(std::string_view(trimmed).substr(eq_pos + 1u));
        if (const std::size_t opt_pos = raw_val.find("||"); opt_pos != std::string::npos) {
            raw_val = trim_sv(std::string_view(raw_val).substr(0u, opt_pos));
        }
        if (mt5_key.empty() || raw_val.empty()) {
            continue;
        }

        if (const auto* mapping = find_mapping(type_key, mt5_key)) {
            if (apply_typed_value(res.params, mapping->json_key, mapping->kind, raw_val)) {
                ++res.mapped_keys_count;
                if (std::string_view(mapping->mt5_key) == "Soglia_Stocastico_Ipervenduto") {
                    const double buy_lvl = res.params.at("stoch_buy_level").get<double>();
                    res.params["stoch_sell_level"] = 100.0 - buy_lvl;
                }
            }
            continue;
        }

        // Fallback: accetta chiavi canoniche JSON gia' presenti in base_params
        if (res.params.contains(mt5_key)) {
            const auto& existing = res.params.at(mt5_key);
            ParamKind k = ParamKind::Double;
            if (existing.is_boolean()) {
                k = ParamKind::Bool;
            } else if (existing.is_number_integer()) {
                k = ParamKind::Int;
            }
            if (apply_typed_value(res.params, mt5_key, k, raw_val)) {
                ++res.mapped_keys_count;
            }
        }
    }

    if (res.mapped_keys_count == 0u) {
        res.ok = false;
        res.error = "Nessun parametro compatibile trovato nel file .set per '" + std::string(type_key) + "'";
        return res;
    }

    res.ok = true;
    return res;
}

ParamsLoadResult load_strategy_params_from_file(
    const std::filesystem::path& file_path,
    std::string_view type_key,
    const nlohmann::json& base_params) {
    ParamsLoadResult res;
    std::ifstream ifs(file_path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        res.error = "Impossibile aprire il file parametri: " + file_path.string();
        return res;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string utf8_text = decode_raw_bytes_to_utf8(oss.str());
    const std::string trimmed = trim_sv(utf8_text);
    if (trimmed.empty()) {
        res.error = "File parametri vuoto";
        return res;
    }

    const std::string ext = to_lower_ascii(file_path.extension().string());
    if (ext == ".json" || trimmed[0] == '{') {
        res.source_format = "JSON";
        try {
            nlohmann::json parsed = nlohmann::json::parse(trimmed);
            if (!parsed.is_object()) {
                res.error = "JSON non valido: atteso oggetto";
                return res;
            }
            if (parsed.contains("params") && parsed.at("params").is_object()) {
                bool overlaps_base = false;
                if (base_params.is_object()) {
                    for (const auto& [k, _] : parsed.items()) {
                        (void)_;
                        if (base_params.contains(k)) {
                            overlaps_base = true;
                            break;
                        }
                    }
                }
                if (!overlaps_base) {
                    parsed = parsed.at("params");
                }
            }

            nlohmann::json merged = base_params.is_object() ? base_params : nlohmann::json::object();
            for (const auto& [k, v] : parsed.items()) {
                merged[k] = v;
                ++res.mapped_keys_count;
            }
            res.params = std::move(merged);
            res.ok = true;
            return res;
        } catch (const std::exception& ex) {
            res.error = std::string("Errore parsing JSON: ") + ex.what();
            return res;
        }
    }

    return parse_mt5_set_text(utf8_text, type_key, base_params);
}

void save_strategy_params_to_json_file(
    const std::filesystem::path& file_path,
    const nlohmann::json& params) {
    if (!params.is_object()) {
        throw std::runtime_error("I parametri da esportare devono essere un oggetto JSON");
    }
    if (file_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }
    std::filesystem::path tmp = file_path;
    tmp += ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            throw std::runtime_error("Impossibile creare file temporaneo: " + tmp.string());
        }
        ofs << params.dump(2) << "\n";
        ofs.flush();
        if (!ofs.good()) {
            throw std::runtime_error("Errore scrittura file temporaneo: " + tmp.string());
        }
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file_path, ec);
    if (ec) {
        std::filesystem::remove(file_path, ec);
        ec.clear();
        std::filesystem::rename(tmp, file_path, ec);
        if (ec) {
            throw std::runtime_error("Errore salvataggio atomico JSON: " + ec.message());
        }
    }
}

namespace {

std::vector<std::string> split_double_pipe(std::string_view sv) {
    std::vector<std::string> out;
    std::size_t pos = 0u;
    while (pos <= sv.size()) {
        const std::size_t next = sv.find("||", pos);
        if (next == std::string_view::npos) {
            out.push_back(trim_sv(sv.substr(pos)));
            break;
        }
        out.push_back(trim_sv(sv.substr(pos, next - pos)));
        pos = next + 2u;
    }
    return out;
}

std::string find_reverse_mt5_key(std::string_view type_key, std::string_view json_key) {
    if (type_key == "night_owl_mr" || type_key == "NightOwl MR v1.52") {
        struct Pair { const char* j; const char* m; };
        static constexpr Pair kRev[] = {
            {"bb_period", "Periodo_Bande_di_Bollinger"},
            {"bb_dev", "Deviazioni_Standard_Bande"},
            {"rsi_period", "Periodo_RSI"},
            {"rsi_extreme", "Soglia_RSI_Estremo"},
            {"max_atr_pts", "Massimo_ATR_Punti"},
            {"sl_pts", "Stop_Loss_in_punti"},
            {"tp_pts", "Take_Profit_in_punti"},
            {"be_trigger_pts", "BreakEven_in_punti"},
            {"be_buffer_pts", "BreakEven_Buffer_punti"},
            {"trailing_stop_pts", "Trailing_Stop_in_punti"},
            {"start_hour", "Ora_inizio_GMT"},
            {"end_hour", "Ora_fine_GMT"},
            {"close_at_session_end", "Chiudi_a_Fine_Sessione"},
            {"london_protection_hour", "Ora_Protezione_Londra_GMT"},
            {"friday_rollover_filter", "Filtro_Venerdi_Rollover"},
            {"max_spread_pts", "Massimo_Spread_consentito"},
            {"fixed_lot", "Lotto_Fisso"},
            {"risk_pct", "Rischio_per_trade_perc"},
            {"max_lots", "Lotti_Massimi"},
            {"max_daily_loss_money", "Max_Perdita_Giornaliera_Euro"},
            {"max_consecutive_sl", "Max_SL_Consecutivi_Giorno"},
        };
        for (const auto& p : kRev) {
            if (json_key == p.j) {
                return p.m;
            }
        }
    } else if (type_key == "micro_scalper" || type_key == "MicroScalper v1.20") {
        struct Pair { const char* j; const char* m; };
        static constexpr Pair kRev[] = {
            {"ema_trend_period", "Periodo_EMA_Trend"},
            {"ema_fast_period", "Periodo_EMA_Fast"},
            {"min_ema_slope_pts", "Min_Pendenza_EMA_Trend_Punti"},
            {"bb_period", "Periodo_Bande_Bollinger"},
            {"bb_dev", "Deviazioni_Bande"},
            {"stoch_k", "Periodo_Stocastico_K"},
            {"stoch_d", "Periodo_Stocastico_D"},
            {"stoch_slowing", "Rallentamento_Stocastico"},
            {"stoch_buy_level", "Soglia_Stocastico_Ipervenduto"},
            {"max_atr_pts", "Massimo_ATR_Punti"},
            {"max_spread_pts", "Massimo_Spread_consentito"},
            {"sl_pts", "Stop_Loss_in_punti"},
            {"tp_pts", "Take_Profit_in_punti"},
            {"be_trigger_pts", "BreakEven_in_punti"},
            {"be_buffer_pts", "BreakEven_Buffer_punti"},
            {"max_bars_open", "Max_Barre_Aperta"},
            {"start_hour", "Ora_inizio_Mattina_GMT"},
            {"morning_end_hour", "Ora_fine_Mattina_GMT"},
            {"afternoon_start_hour", "Ora_inizio_Pomeriggio_GMT"},
            {"end_hour", "Ora_fine_Pomeriggio_GMT"},
            {"friday_entry_cutoff_hour", "Friday_Close_Hour"},
            {"close_friday_eod", "Chiudi_Venerdi_Fine_Sessione"},
            {"fixed_lot", "Lotto_Fisso"},
            {"risk_pct", "Rischio_per_trade_perc"},
            {"max_lots", "Lotti_Massimi"},
            {"max_daily_loss_money", "Max_Perdita_Giornaliera_Euro"},
            {"max_consecutive_sl", "Max_SL_Consecutivi_Giorno"},
        };
        for (const auto& p : kRev) {
            if (json_key == p.j) {
                return p.m;
            }
        }
    }
    return std::string(json_key);
}

}  // namespace

SearchSpaceLoadResult load_search_space_from_file(
    const std::filesystem::path& file_path,
    std::string_view type_key,
    const nlohmann::json& base_params) {
    SearchSpaceLoadResult res;
    res.base_params = base_params.is_object() ? base_params : nlohmann::json::object();

    std::ifstream ifs(file_path, std::ios::in | std::ios::binary);
    if (!ifs.is_open()) {
        res.error = "Impossibile aprire file spazio ricerca: " + file_path.string();
        return res;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    const std::string utf8_text = decode_raw_bytes_to_utf8(oss.str());
    const std::string trimmed = trim_sv(utf8_text);
    if (trimmed.empty()) {
        res.error = "File spazio ricerca vuoto";
        return res;
    }

    const std::string ext = to_lower_ascii(file_path.extension().string());
    if (ext == ".json" || trimmed[0] == '{') {
        res.source_format = "JSON";
        try {
            const nlohmann::json j = nlohmann::json::parse(trimmed);
            if (!j.is_object()) {
                res.error = "Spazio ricerca JSON deve essere un oggetto";
                return res;
            }
            if (j.contains("base_params") && j.at("base_params").is_object()) {
                for (const auto& [k, v] : j.at("base_params").items()) {
                    res.base_params[k] = v;
                }
            }
            if (j.contains("ranges") && j.at("ranges").is_array()) {
                for (const auto& rj : j.at("ranges")) {
                    if (!rj.is_object() || !rj.contains("key")) {
                        continue;
                    }
                    ParamRangeSpec spec;
                    spec.json_key = rj.at("key").get<std::string>();
                    spec.is_int = rj.value("is_int", false);
                    spec.start = rj.value("start", 0.0);
                    spec.step = rj.value("step", 1.0);
                    spec.stop = rj.value("stop", spec.start);
                    spec.blur_step = rj.value("blur_step", spec.step);
                    if (res.base_params.contains(spec.json_key) && res.base_params.at(spec.json_key).is_number()) {
                        spec.default_val = res.base_params.at(spec.json_key).get<double>();
                    } else {
                        spec.default_val = spec.start;
                    }
                    if (spec.step > 0.0 && spec.stop >= spec.start) {
                        res.ranges.push_back(std::move(spec));
                    }
                }
            }
            res.ok = true;
            return res;
        } catch (const std::exception& ex) {
            res.error = std::string("Errore parsing JSON search space: ") + ex.what();
            return res;
        }
    }

    res.source_format = "MT5 .set";
    std::istringstream iss{utf8_text};
    std::string line;
    std::size_t mapped_count = 0u;
    while (std::getline(iss, line)) {
        const std::string tline = trim_sv(line);
        if (tline.empty() || tline[0] == ';' || tline[0] == '#') {
            continue;
        }
        const std::size_t eq_pos = tline.find('=');
        if (eq_pos == std::string::npos || eq_pos == 0u) {
            continue;
        }
        const std::string mt5_key = trim_sv(std::string_view(tline).substr(0u, eq_pos));
        const std::string rhs = trim_sv(std::string_view(tline).substr(eq_pos + 1u));
        const auto tokens = split_double_pipe(rhs);
        if (tokens.empty() || tokens[0].empty()) {
            continue;
        }

        std::string json_key;
        ParamKind kind = ParamKind::Double;
        if (const auto* m = find_mapping(type_key, mt5_key)) {
            json_key = m->json_key;
            kind = m->kind;
        } else if (res.base_params.contains(mt5_key)) {
            json_key = mt5_key;
            const auto& existing = res.base_params.at(mt5_key);
            if (existing.is_boolean()) {
                kind = ParamKind::Bool;
            } else if (existing.is_number_integer()) {
                kind = ParamKind::Int;
            }
        } else {
            continue;
        }

        if (apply_typed_value(res.base_params, json_key, kind, tokens[0])) {
            ++mapped_count;
            if (mt5_key == "Soglia_Stocastico_Ipervenduto") {
                const double buy_lvl = res.base_params.at("stoch_buy_level").get<double>();
                res.base_params["stoch_sell_level"] = 100.0 - buy_lvl;
            }
        }

        if (tokens.size() >= 5u && to_lower_ascii(tokens[4]) == "y" && kind != ParamKind::Bool) {
            double start_v = 0.0;
            double step_v = 0.0;
            double stop_v = 0.0;
            double def_v = 0.0;
            if (try_parse_double(tokens[1], start_v) &&
                try_parse_double(tokens[2], step_v) &&
                try_parse_double(tokens[3], stop_v) &&
                step_v > 0.0 && stop_v >= start_v) {
                (void)try_parse_double(tokens[0], def_v);
                ParamRangeSpec spec;
                spec.json_key = json_key;
                spec.is_int = (kind == ParamKind::Int);
                spec.default_val = def_v;
                spec.start = start_v;
                spec.step = step_v;
                spec.stop = stop_v;
                spec.blur_step = step_v;
                res.ranges.push_back(std::move(spec));
            }
        }
    }

    if (mapped_count == 0u) {
        res.ok = false;
        res.error = "Nessun parametro compatibile trovato in " + file_path.string();
        return res;
    }
    res.ok = true;
    return res;
}

void save_strategy_params_to_mt5_set_file(
    const std::filesystem::path& file_path,
    std::string_view type_key,
    const nlohmann::json& params) {
    if (!params.is_object()) {
        throw std::runtime_error("I parametri da esportare in .set devono essere un oggetto JSON");
    }
    if (file_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(file_path.parent_path(), ec);
    }
    std::filesystem::path tmp = file_path;
    tmp += ".tmp";
    {
        std::ofstream ofs(tmp, std::ios::out | std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) {
            throw std::runtime_error("Impossibile creare file .set temporaneo: " + tmp.string());
        }
        ofs << "; Esportato da CPP-TERMINAL (" << type_key << ")\r\n";
        for (const auto& [k, v] : params.items()) {
            const std::string mt5_k = find_reverse_mt5_key(type_key, k);
            ofs << mt5_k << "=";
            if (v.is_boolean()) {
                ofs << (v.get<bool>() ? "true" : "false");
            } else if (v.is_number_integer()) {
                ofs << v.get<std::int64_t>();
            } else if (v.is_number_float()) {
                ofs << v.get<double>();
            } else if (v.is_string()) {
                ofs << v.get<std::string>();
            }
            ofs << "\r\n";
        }
        ofs.flush();
    }
    std::error_code ec;
    std::filesystem::rename(tmp, file_path, ec);
    if (ec) {
        std::filesystem::remove(file_path, ec);
        ec.clear();
        std::filesystem::rename(tmp, file_path, ec);
        if (ec) {
            throw std::runtime_error("Errore salvataggio atomico .set: " + ec.message());
        }
    }
}

}  // namespace cpp_terminal::strategy
