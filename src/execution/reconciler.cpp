#include "execution/reconciler.hpp"

#include "core/logger.hpp"
#include "protocol/codec.hpp"
#include "protocol/frame.hpp"

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <tuple>
#include <utility>

namespace cpp_terminal::execution {

namespace {

void fnv1a_mix(std::uint64_t& h, std::uint64_t v) noexcept {
    for (int b = 0; b < 8; ++b) {
        h ^= static_cast<std::uint8_t>((v >> (b * 8)) & 0xFFu);
        h *= 1099511628211ULL;
    }
}

void fnv1a_str(std::uint64_t& h, const std::string& s) noexcept {
    fnv1a_mix(h, s.size());
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
}

bool fuzzy_matches_position(const ManagedOrder& uo, const protocol::OpenPositionInfo& pos) noexcept {
    if (!core::is_managed_magic(pos.magic)) {
        return false;
    }
    const bool magic_exact = (pos.magic == uo.magic);
    const bool magic_parts = (core::extract_strategy_id(pos.magic) == uo.strategy_id &&
                              core::extract_coid_low20(pos.magic) ==
                                  static_cast<std::uint32_t>(uo.client_order_id & core::kCoidLow20Mask));
    if (!magic_exact && !magic_parts) {
        return false;
    }
    if (pos.symbol != uo.symbol || pos.side != uo.side) {
        return false;
    }
    if (std::abs(pos.volume - uo.volume_req) > 1e-6) {
        return false;
    }
    if (pos.time_msc > 0 && uo.ts_srv_msc > 0 &&
        std::abs(pos.time_msc - uo.ts_srv_msc) > 120000LL) {
        return false;
    }
    return true;
}

bool fuzzy_matches_pending(const ManagedOrder& uo, const protocol::PendingOrderInfo& ord) noexcept {
    if (!core::is_managed_magic(ord.magic)) {
        return false;
    }
    if (ord.magic != uo.magic &&
        !(core::extract_strategy_id(ord.magic) == uo.strategy_id &&
          core::extract_coid_low20(ord.magic) ==
              static_cast<std::uint32_t>(uo.client_order_id & core::kCoidLow20Mask))) {
        return false;
    }
    return ord.symbol == uo.symbol && std::abs(ord.volume - uo.volume_req) <= 1e-6;
}

}  // namespace

Reconciler::Reconciler(bridge::Mt5TcpServer& server, OrderManager& orders)
    : server_(server), orders_(orders) {}

Reconciler::~Reconciler() {
    stop_periodic();
}

std::uint64_t Reconciler::compute_positions_hash(
    const std::vector<protocol::OpenPositionInfo>& positions,
    const std::vector<protocol::PendingOrderInfo>& pendings) {
    std::vector<const protocol::OpenPositionInfo*> managed_pos;
    for (const auto& p : positions) {
        if (core::is_managed_magic(p.magic)) {
            managed_pos.push_back(&p);
        }
    }
    std::sort(
        managed_pos.begin(),
        managed_pos.end(),
        [](const auto* a, const auto* b) {
            return std::tie(a->position_id, a->ticket, a->symbol) <
                   std::tie(b->position_id, b->ticket, b->symbol);
        });

    std::vector<const protocol::PendingOrderInfo*> managed_ord;
    for (const auto& o : pendings) {
        if (core::is_managed_magic(o.magic)) {
            managed_ord.push_back(&o);
        }
    }
    std::sort(
        managed_ord.begin(),
        managed_ord.end(),
        [](const auto* a, const auto* b) {
            return std::tie(a->ticket, a->symbol) < std::tie(b->ticket, b->symbol);
        });

    std::uint64_t h = 14695981039346656037ULL;
    fnv1a_mix(h, managed_pos.size());
    for (const auto* p : managed_pos) {
        fnv1a_mix(h, static_cast<std::uint64_t>(p->position_id));
        fnv1a_mix(h, static_cast<std::uint64_t>(p->ticket));
        fnv1a_mix(h, static_cast<std::uint64_t>(p->magic));
        fnv1a_str(h, p->symbol);
        fnv1a_str(h, p->side);
        fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(p->volume * 1e6)));
        fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(p->sl * 1e6)));
        fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(p->tp * 1e6)));
    }
    fnv1a_mix(h, managed_ord.size());
    for (const auto* o : managed_ord) {
        fnv1a_mix(h, static_cast<std::uint64_t>(o->ticket));
        fnv1a_mix(h, static_cast<std::uint64_t>(o->magic));
        fnv1a_str(h, o->symbol);
        fnv1a_str(h, o->type);
        fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(o->volume * 1e6)));
        fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(o->sl * 1e6)));
        fnv1a_mix(h, static_cast<std::uint64_t>(std::llround(o->tp * 1e6)));
    }
    return h;
}

void Reconciler::start_periodic(std::chrono::milliseconds interval) {
    stop_periodic();
    {
        std::lock_guard<std::mutex> lock(timer_mutex_);
        stop_requested_ = false;
    }
    periodic_running_.store(true, std::memory_order_release);
    timer_thread_ = std::thread([this, interval]() {
        for (;;) {
            std::unique_lock<std::mutex> lock(timer_mutex_);
            if (timer_cv_.wait_for(lock, interval, [this]() { return stop_requested_; })) {
                break;
            }
            lock.unlock();
            reconcile_all_connected();
        }
    });
}

void Reconciler::stop_periodic() {
    if (!periodic_running_.load(std::memory_order_acquire) && !timer_thread_.joinable()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(timer_mutex_);
        stop_requested_ = true;
    }
    timer_cv_.notify_all();
    if (timer_thread_.joinable()) {
        timer_thread_.join();
    }
    periodic_running_.store(false, std::memory_order_release);
}

void Reconciler::reconcile_all_connected() {
    if (!server_.is_running()) {
        return;
    }
    const auto accounts = server_.registry()->snapshot_accounts();
    for (const auto& acc : accounts) {
        if (acc.exec_connected || acc.data_connected) {
            reconcile_account(acc.key);
        }
    }
}

void Reconciler::reconcile_account(
    const core::AccountKey& key,
    std::function<void(const ReconcileReport&)> on_done) {
    if (!server_.is_running()) {
        if (on_done) {
            ReconcileReport rep;
            rep.account = key;
            rep.ok = false;
            on_done(rep);
        }
        return;
    }

    server_.send_command(
        key,
        protocol::Channel::Exec,
        protocol::MsgType::GetOpenPositions,
        nlohmann::json::object(),
        [this, key, cb = std::move(on_done)](const protocol::CmdReplyMsg& pos_reply) mutable {
            if (!pos_reply.ok || !server_.is_running()) {
                if (cb) {
                    ReconcileReport rep;
                    rep.account = key;
                    rep.ok = false;
                    cb(rep);
                }
                return;
            }
            auto positions = protocol::decode_open_positions_reply(pos_reply);
            server_.send_command(
                key,
                protocol::Channel::Exec,
                protocol::MsgType::GetPendingOrders,
                nlohmann::json::object(),
                [this, key, positions = std::move(positions), cb = std::move(cb)](
                    const protocol::CmdReplyMsg& ord_reply) {
                    const auto pendings = ord_reply.ok
                                              ? protocol::decode_pending_orders_reply(ord_reply)
                                              : std::vector<protocol::PendingOrderInfo>{};
                    finalize_reconcile(key, positions, pendings, cb);
                },
                3000);
        },
        3000);
}

void Reconciler::finalize_reconcile(
    const core::AccountKey& key,
    const std::vector<protocol::OpenPositionInfo>& positions,
    const std::vector<protocol::PendingOrderInfo>& pendings,
    const std::function<void(const ReconcileReport&)>& on_done) {
    reconcile_runs_.fetch_add(1u, std::memory_order_release);

    const std::uint64_t new_hash = compute_positions_hash(positions, pendings);
    bool hash_changed = false;
    {
        std::lock_guard<std::mutex> lock(state_mutex_);
        cached_positions_[key] = positions;
        cached_pendings_[key] = pendings;
        const auto it = last_hashes_.find(key);
        if (it != last_hashes_.end() && it->second != new_hash) {
            hash_changed = true;
            drift_count_.fetch_add(1u, std::memory_order_release);
        }
        last_hashes_[key] = new_hash;
    }

    std::size_t managed_pos_cnt = 0u;
    for (const auto& p : positions) {
        if (core::is_managed_magic(p.magic)) {
            ++managed_pos_cnt;
        }
    }
    std::size_t managed_ord_cnt = 0u;
    for (const auto& o : pendings) {
        if (core::is_managed_magic(o.magic)) {
            ++managed_ord_cnt;
        }
    }

    // Risoluzione ordini UNKNOWN tramite position_id/ticket/fuzzy magic32 o GET_CMD_STATUS
    std::size_t resolved_cnt = 0u;
    const auto unknowns = orders_.unknown_orders_for(key);
    for (const auto& uo : unknowns) {
        bool matched = false;
        for (const auto& pos : positions) {
            const bool exact_id = (uo.position_id > 0 && pos.position_id == uo.position_id) ||
                                  (uo.order_ticket > 0 && pos.ticket == uo.order_ticket);
            if (exact_id || fuzzy_matches_position(uo, pos)) {
                orders_.reconcile_order_from_broker(
                    uo.client_order_id,
                    OrderState::Filled,
                    pos.ticket,
                    pos.position_id > 0 ? pos.position_id : pos.ticket,
                    pos.volume,
                    pos.price_open,
                    exact_id ? "Reconciler match diretto su posizione"
                             : "Reconciler match fuzzy (magic32+symbol+side+vol)");
                ++resolved_cnt;
                matched = true;
                break;
            }
        }
        if (matched) {
            continue;
        }
        for (const auto& ord : pendings) {
            const bool exact_id = (uo.order_ticket > 0 && ord.ticket == uo.order_ticket);
            if (exact_id || fuzzy_matches_pending(uo, ord)) {
                orders_.reconcile_order_from_broker(
                    uo.client_order_id,
                    OrderState::Open,
                    ord.ticket,
                    0,
                    0.0,
                    ord.price_open,
                    "Reconciler match su ordine pendente");
                ++resolved_cnt;
                matched = true;
                break;
            }
        }
        if (!matched) {
            orders_.query_cmd_status(uo.client_order_id);
        }
    }

    if (hash_changed) {
        spdlog::warn("Reconciler ha rilevato variazione stato posizioni/ordini su {}:{} (hash=0x{:016X})",
                     key.server,
                     key.login,
                     new_hash);
        core::log_execution_jsonl(nlohmann::json{
            {"event", "RECONCILER_DRIFT"},
            {"server", key.server},
            {"login", key.login},
            {"managed_positions", managed_pos_cnt},
            {"managed_pendings", managed_ord_cnt},
            {"unknown_resolved", resolved_cnt}}.dump());
    }

    if (on_done) {
        ReconcileReport rep;
        rep.account = key;
        rep.ok = true;
        rep.hash_changed = hash_changed;
        rep.positions_hash = new_hash;
        rep.managed_positions = managed_pos_cnt;
        rep.managed_pendings = managed_ord_cnt;
        rep.unknown_resolved = resolved_cnt;
        on_done(rep);
    }
}

std::vector<protocol::OpenPositionInfo> Reconciler::cached_positions(
    const core::AccountKey& key) const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    const auto it = cached_positions_.find(key);
    if (it == cached_positions_.end()) {
        return {};
    }
    return it->second;
}

std::vector<protocol::PendingOrderInfo> Reconciler::cached_pendings(
    const core::AccountKey& key) const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    const auto it = cached_pendings_.find(key);
    if (it == cached_pendings_.end()) {
        return {};
    }
    return it->second;
}

std::map<core::AccountKey, std::vector<protocol::OpenPositionInfo>> Reconciler::all_cached_positions() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return cached_positions_;
}

std::map<core::AccountKey, std::vector<protocol::PendingOrderInfo>> Reconciler::all_cached_pendings() const {
    std::lock_guard<std::mutex> lock(state_mutex_);
    return cached_pendings_;
}

}  // namespace cpp_terminal::execution
