#pragma once

#include "core/types.hpp"
#include "storage/persistence_writer.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace cpp_terminal::execution {

// Stati del ciclo di vita ordine in OrderManager (tollerante a eventi fuori ordine)
enum class OrderState : std::uint8_t {
    Created = 0,
    Validated = 1,
    Sent = 2,
    CmdAcked = 3,
    Mt5Acked = 4,
    Open = 5,
    Partial = 6,
    Filled = 7,
    Canceled = 8,
    Rejected = 9,
    Expired = 10,
    Unknown = 11
};

[[nodiscard]] constexpr std::string_view order_state_to_string(OrderState s) noexcept {
    switch (s) {
        case OrderState::Created:   return "CREATED";
        case OrderState::Validated: return "VALIDATED";
        case OrderState::Sent:      return "SENT";
        case OrderState::CmdAcked:  return "CMD_ACKED";
        case OrderState::Mt5Acked:  return "MT5_ACKED";
        case OrderState::Open:      return "OPEN";
        case OrderState::Partial:   return "PARTIAL";
        case OrderState::Filled:    return "FILLED";
        case OrderState::Canceled:  return "CANCELED";
        case OrderState::Rejected:  return "REJECTED";
        case OrderState::Expired:   return "EXPIRED";
        case OrderState::Unknown:
        default:                    return "UNKNOWN";
    }
}

[[nodiscard]] inline OrderState parse_order_state(std::string_view s) noexcept {
    if (s == "CREATED")   return OrderState::Created;
    if (s == "VALIDATED") return OrderState::Validated;
    if (s == "SENT")      return OrderState::Sent;
    if (s == "CMD_ACKED") return OrderState::CmdAcked;
    if (s == "MT5_ACKED") return OrderState::Mt5Acked;
    if (s == "OPEN")      return OrderState::Open;
    if (s == "PARTIAL")   return OrderState::Partial;
    if (s == "FILLED")    return OrderState::Filled;
    if (s == "CANCELED")  return OrderState::Canceled;
    if (s == "REJECTED")  return OrderState::Rejected;
    if (s == "EXPIRED")   return OrderState::Expired;
    if (s == "UNKNOWN")   return OrderState::Unknown;
    return OrderState::Unknown;
}

[[nodiscard]] constexpr bool is_terminal_state(OrderState s) noexcept {
    return s == OrderState::Filled ||
           s == OrderState::Canceled ||
           s == OrderState::Rejected ||
           s == OrderState::Expired;
}

[[nodiscard]] constexpr bool is_inflight_state(OrderState s) noexcept {
    return !is_terminal_state(s);
}

// Classificazione retcode broker MT5 per policy di retry sicura
enum class RetcodeClass : std::uint8_t {
    Success = 0,
    UncertainTimeout = 1,
    TransientRetryable = 2,
    FatalNoRetry = 3
};

[[nodiscard]] constexpr RetcodeClass classify_mt5_retcode(std::int32_t retcode) noexcept {
    switch (retcode) {
        case 10008:  // TRADE_RETCODE_PLACED
        case 10009:  // TRADE_RETCODE_DONE
        case 10010:  // TRADE_RETCODE_DONE_PARTIAL
            return RetcodeClass::Success;

        case 10012:  // TRADE_RETCODE_TIMEOUT (divieto assoluto di retry cieco)
            return RetcodeClass::UncertainTimeout;

        case 10004:  // TRADE_RETCODE_REQUOTE
        case 10020:  // TRADE_RETCODE_PRICE_CHANGED
        case 10021:  // TRADE_RETCODE_PRICE_OFF
        case 10024:  // TRADE_RETCODE_TOO_MANY_REQUESTS
        case 10031:  // TRADE_RETCODE_CONNECTION
            return RetcodeClass::TransientRetryable;

        default:
            return RetcodeClass::FatalNoRetry;
    }
}

struct NetPnlSummary {
    std::int64_t position_id = 0;
    std::size_t deal_count = 0u;
    double gross_profit = 0.0;
    double commission = 0.0;
    double swap = 0.0;
    double fee = 0.0;
    double net_pnl = 0.0;
};

// Contabilita' netta reale aggregata per position_id su tutti i deal IN/OUT/INOUT/OUT_BY
[[nodiscard]] inline NetPnlSummary compute_position_net_pnl(
    std::int64_t position_id,
    const std::vector<storage::DealRecord>& deals) noexcept {
    NetPnlSummary sum;
    sum.position_id = position_id;
    for (const auto& d : deals) {
        if (d.position_id != position_id) {
            continue;
        }
        ++sum.deal_count;
        sum.gross_profit += d.profit;
        sum.commission += d.commission;
        sum.swap += d.swap;
        sum.fee += d.fee;
    }
    sum.net_pnl = sum.gross_profit + sum.commission + sum.swap + sum.fee;
    return sum;
}

}  // namespace cpp_terminal::execution
