#pragma once

#include "core/types.hpp"
#include "market/market_types.hpp"

#include <cstddef>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace cpp_terminal::market {

// Cache thread-safe delle specifiche simbolo per ciascun account MT5
class SymbolSpecCache {
public:
    void upsert(const core::AccountKey& account, SymbolSpec spec);
    void upsert_batch(const core::AccountKey& account, const std::vector<SymbolSpec>& specs);

    [[nodiscard]] std::optional<SymbolSpec> get(
        const core::AccountKey& account,
        const std::string& symbol) const;

    [[nodiscard]] std::vector<SymbolSpec> list_for_account(const core::AccountKey& account) const;
    [[nodiscard]] std::size_t size() const noexcept;

private:
    using Key = std::pair<core::AccountKey, std::string>;

    mutable std::mutex mutex_;
    std::map<Key, SymbolSpec> specs_;
};

}  // namespace cpp_terminal::market
