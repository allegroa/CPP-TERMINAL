#pragma once

#include <nlohmann/json.hpp>

#include <cstddef>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::strategy {

struct ParamsLoadResult {
    bool ok = false;
    nlohmann::json params = nlohmann::json::object();
    std::size_t mapped_keys_count = 0u;
    std::string source_format;  // "JSON" oppure "MT5 .set"
    std::string error;
};

struct ParamRangeSpec {
    std::string json_key;
    bool is_int = false;
    double default_val = 0.0;
    double start = 0.0;
    double step = 1.0;
    double stop = 0.0;
    double blur_step = 0.0;
};

struct SearchSpaceLoadResult {
    bool ok = false;
    nlohmann::json base_params = nlohmann::json::object();
    std::vector<ParamRangeSpec> ranges;
    std::string source_format;  // "JSON" oppure "MT5 .set"
    std::string error;
};

// Carica parametri strategia da file .set MT5 (UTF-8/UTF-16LE/BE/ottimizzazione ||) o .json,
// facendo merge sicuro sopra base_params
[[nodiscard]] ParamsLoadResult load_strategy_params_from_file(
    const std::filesystem::path& file_path,
    std::string_view type_key,
    const nlohmann::json& base_params);

// Carica base_params e spazio di ricerca (start/step/stop/Y) da file .set MT5 o JSON
[[nodiscard]] SearchSpaceLoadResult load_search_space_from_file(
    const std::filesystem::path& file_path,
    std::string_view type_key,
    const nlohmann::json& base_params);

// Esegue il parsing di testo UTF-8 in formato .set MT5 per uno specifico type_key
[[nodiscard]] ParamsLoadResult parse_mt5_set_text(
    std::string_view utf8_text,
    std::string_view type_key,
    const nlohmann::json& base_params);

// Salva atomicamente i parametri JSON su disco tramite file temporaneo .tmp
void save_strategy_params_to_json_file(
    const std::filesystem::path& file_path,
    const nlohmann::json& params);

// Salva i parametri strategia in formato MT5 .set (UTF-8) con mapping inverso delle chiavi
void save_strategy_params_to_mt5_set_file(
    const std::filesystem::path& file_path,
    std::string_view type_key,
    const nlohmann::json& params);

}  // namespace cpp_terminal::strategy
