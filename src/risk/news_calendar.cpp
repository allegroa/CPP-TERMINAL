#include "risk/news_calendar.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace cpp_terminal::risk {

namespace {

std::string to_upper_ascii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::toupper(c)));
    }
    return out;
}

std::string trim_ascii(std::string s) {
    while (!s.empty() && (s.back() == '\r' || s.back() == ' ' || s.back() == '\t')) {
        s.pop_back();
    }
    std::size_t start = 0u;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t')) {
        ++start;
    }
    return s.substr(start);
}

int impact_rank(std::string_view impact) {
    const std::string u = to_upper_ascii(impact);
    if (u == "HIGH" || u == "RED") {
        return 3;
    }
    if (u == "MEDIUM" || u == "ORANGE" || u == "MED") {
        return 2;
    }
    if (u == "LOW" || u == "YELLOW") {
        return 1;
    }
    return 0;
}

std::vector<std::string> split_csv(const std::string& line) {
    std::vector<std::string> cols;
    std::stringstream ss(line);
    std::string tok;
    while (std::getline(ss, tok, ',')) {
        cols.push_back(trim_ascii(std::move(tok)));
    }
    return cols;
}

}  // namespace

void NewsCalendar::add_event(NewsEvent ev) {
    ev.currency = to_upper_ascii(trim_ascii(std::move(ev.currency)));
    ev.impact = to_upper_ascii(trim_ascii(std::move(ev.impact)));
    ev.title = trim_ascii(std::move(ev.title));
    std::lock_guard<std::mutex> lock(mutex_);
    events_.push_back(std::move(ev));
}

void NewsCalendar::clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    events_.clear();
}

std::size_t NewsCalendar::size() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_.size();
}

std::vector<NewsEvent> NewsCalendar::events() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return events_;
}

void NewsCalendar::load_from_csv(const std::filesystem::path& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        throw std::runtime_error("Impossibile aprire file calendario news CSV: " + path.string());
    }
    std::vector<NewsEvent> parsed;
    std::string line;
    while (std::getline(ifs, line)) {
        if (trim_ascii(line).empty()) {
            continue;
        }
        const auto cols = split_csv(line);
        if (cols.size() < 4u) {
            continue;
        }
        std::int64_t ts = 0;
        try {
            std::size_t idx = 0u;
            ts = std::stoll(cols[0], &idx);
            if (idx == 0u) {
                continue;
            }
        } catch (...) {
            continue;  // Salta eventuale riga header
        }
        NewsEvent ev;
        ev.time_msc = ts;
        ev.currency = to_upper_ascii(cols[1]);
        ev.impact = to_upper_ascii(cols[2]);
        ev.title = cols[3];
        parsed.push_back(std::move(ev));
    }
    std::lock_guard<std::mutex> lock(mutex_);
    events_.insert(events_.end(), parsed.begin(), parsed.end());
}

void NewsCalendar::load_from_json_string(std::string_view json_text) {
    const auto root = nlohmann::json::parse(json_text);
    const nlohmann::json* arr = nullptr;
    if (root.is_array()) {
        arr = &root;
    } else if (root.is_object() && root.contains("events") && root.at("events").is_array()) {
        arr = &root.at("events");
    } else {
        throw std::runtime_error("JSON calendario news non valido: atteso array o oggetto con campo 'events'");
    }

    std::vector<NewsEvent> parsed;
    parsed.reserve(arr->size());
    for (const auto& item : *arr) {
        if (!item.is_object()) {
            continue;
        }
        NewsEvent ev;
        ev.time_msc = item.value("time_msc", core::TimestampMs{0});
        ev.currency = to_upper_ascii(item.value("currency", std::string{}));
        ev.impact = to_upper_ascii(item.value("impact", std::string{"HIGH"}));
        ev.title = item.value("title", std::string{});
        if (ev.time_msc > 0 && !ev.currency.empty()) {
            parsed.push_back(std::move(ev));
        }
    }
    std::lock_guard<std::mutex> lock(mutex_);
    events_.insert(events_.end(), parsed.begin(), parsed.end());
}

std::optional<NewsEvent> NewsCalendar::is_blackout(
    core::TimestampMs server_time_msc,
    std::string_view base_ccy,
    std::string_view quote_ccy,
    std::int32_t pre_minutes,
    std::int32_t post_minutes,
    std::string_view min_impact) const {
    if (server_time_msc <= 0) {
        return std::nullopt;
    }
    const std::string base_u = to_upper_ascii(base_ccy);
    const std::string quote_u = to_upper_ascii(quote_ccy);
    const int min_rank = impact_rank(min_impact);
    const core::TimestampMs pre_ms = static_cast<core::TimestampMs>(std::max<std::int32_t>(0, pre_minutes)) * 60000LL;
    const core::TimestampMs post_ms = static_cast<core::TimestampMs>(std::max<std::int32_t>(0, post_minutes)) * 60000LL;

    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& ev : events_) {
        if (impact_rank(ev.impact) < min_rank) {
            continue;
        }
        const bool ccy_match =
            (ev.currency == "ALL") ||
            (!base_u.empty() && ev.currency == base_u) ||
            (!quote_u.empty() && ev.currency == quote_u);
        if (!ccy_match) {
            continue;
        }
        if (server_time_msc >= (ev.time_msc - pre_ms) && server_time_msc <= (ev.time_msc + post_ms)) {
            return ev;
        }
    }
    return std::nullopt;
}

}  // namespace cpp_terminal::risk
