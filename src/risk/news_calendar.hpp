#pragma once

#include "core/types.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::risk {

struct NewsEvent {
    core::TimestampMs time_msc = 0;
    std::string currency;  // EUR | USD | GBP | JPY | ALL
    std::string impact;    // LOW | MEDIUM | HIGH
    std::string title;
};

// Calendario economico locale offline (CSV/JSON) per blocco automatico R19_NEWS_BLACKOUT
class NewsCalendar final {
public:
    void add_event(NewsEvent ev);
    void clear();
    [[nodiscard]] std::size_t size() const noexcept;
    [[nodiscard]] std::vector<NewsEvent> events() const;

    void load_from_csv(const std::filesystem::path& path);
    void load_from_json_string(std::string_view json_text);

    [[nodiscard]] std::optional<NewsEvent> is_blackout(
        core::TimestampMs server_time_msc,
        std::string_view base_ccy,
        std::string_view quote_ccy,
        std::int32_t pre_minutes = 15,
        std::int32_t post_minutes = 15,
        std::string_view min_impact = "HIGH") const;

private:
    mutable std::mutex mutex_;
    std::vector<NewsEvent> events_;
};

}  // namespace cpp_terminal::risk
