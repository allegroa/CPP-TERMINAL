#include "market/symbol_spec_cache.hpp"

#include <utility>

namespace cpp_terminal::market {

void SymbolSpecCache::upsert(const core::AccountKey& account, SymbolSpec spec) {
    if (spec.symbol.empty()) {
        return;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    Key key{account, spec.symbol};
    specs_[std::move(key)] = std::move(spec);
}

void SymbolSpecCache::upsert_batch(
    const core::AccountKey& account,
    const std::vector<SymbolSpec>& specs) {
    std::lock_guard<std::mutex> lock(mutex_);
    for (const auto& spec : specs) {
        if (spec.symbol.empty()) {
            continue;
        }
        specs_[Key{account, spec.symbol}] = spec;
    }
}

std::optional<SymbolSpec> SymbolSpecCache::get(
    const core::AccountKey& account,
    const std::string& symbol) const {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto it = specs_.find(Key{account, symbol});
    if (it == specs_.end()) {
        return std::nullopt;
    }
    return it->second;
}

std::vector<SymbolSpec> SymbolSpecCache::list_for_account(const core::AccountKey& account) const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<SymbolSpec> out;
    for (const auto& [k, v] : specs_) {
        if (k.first == account) {
            out.push_back(v);
        }
    }
    return out;
}

std::size_t SymbolSpecCache::size() const noexcept {
    std::lock_guard<std::mutex> lock(mutex_);
    return specs_.size();
}

}  // namespace cpp_terminal::market
