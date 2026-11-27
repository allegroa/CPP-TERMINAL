#include "ui/models/accounts_model.hpp"

#include "core/types.hpp"

#include <QBrush>
#include <QColor>

#include <algorithm>
#include <utility>

namespace cpp_terminal::ui {

AccountsModel::AccountsModel(bool allow_live_trading, QObject* parent)
    : QAbstractTableModel(parent),
      allow_live_trading_(allow_live_trading) {}

void AccountsModel::set_allow_live_trading(bool allow) noexcept {
    allow_live_trading_ = allow;
}

void AccountsModel::update_accounts(
    const core::AppConfig& cfg,
    const std::vector<bridge::AccountSessionSnapshot>& live,
    const std::map<core::AccountKey, bool>& manual_trading_map) {
    std::vector<AccountUiRow> next_rows;
    next_rows.reserve(live.size() + cfg.accounts.size());

    for (const auto& s : live) {
        AccountUiRow r;
        r.snap = s;
        const auto it = manual_trading_map.find(s.key);
        const bool manual_ok = (it != manual_trading_map.end()) ? it->second : true;
        r.live_locked = (s.trade_mode == core::TradeMode::Live && !allow_live_trading_);
        r.manual_trading_allowed = manual_ok && !r.live_locked && s.trading_allowed;
        next_rows.push_back(std::move(r));
    }

    for (const auto& acc : cfg.accounts) {
        const bool already_live = std::any_of(live.begin(), live.end(), [&](const auto& s) {
            return s.key.server == acc.server && (acc.login == 0 || s.key.login == acc.login);
        });
        if (already_live) {
            continue;
        }
        AccountUiRow r;
        r.snap.key = core::AccountKey{acc.server, acc.login};
        r.snap.label = acc.label.empty() ? acc.server : acc.label;
        r.snap.health = bridge::SessionHealth::Disconnected;
        r.manual_trading_allowed = false;
        r.live_locked = true;
        next_rows.push_back(std::move(r));
    }

    if (next_rows.size() == rows_.size()) {
        rows_ = std::move(next_rows);
        if (!rows_.empty()) {
            emit dataChanged(index(0, 0), index(static_cast<int>(rows_.size()) - 1, columnCount() - 1));
        }
        return;
    }

    beginResetModel();
    rows_ = std::move(next_rows);
    endResetModel();
}

std::optional<AccountUiRow> AccountsModel::account_at(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= rows_.size()) {
        return std::nullopt;
    }
    return rows_[static_cast<std::size_t>(row)];
}

int AccountsModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int AccountsModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 11;
}

QVariant AccountsModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
        case 0: return QStringLiteral("Account");
        case 1: return QStringLiteral("Login");
        case 2: return QStringLiteral("Modo");
        case 3: return QStringLiteral("Margin");
        case 4: return QStringLiteral("Canali");
        case 5: return QStringLiteral("Stato");
        case 6: return QStringLiteral("RTT p50/p99");
        case 7: return QStringLiteral("Balance");
        case 8: return QStringLiteral("Equity");
        case 9: return QStringLiteral("DD% / Tick");
        case 10: return QStringLiteral("Trading");
        default: return {};
    }
}

Qt::ItemFlags AccountsModel::flags(const QModelIndex& index) const {
    if (!index.isValid()) {
        return Qt::NoItemFlags;
    }
    Qt::ItemFlags f = Qt::ItemIsEnabled | Qt::ItemIsSelectable;
    if (index.column() == 10 && static_cast<std::size_t>(index.row()) < rows_.size()) {
        const auto& r = rows_[static_cast<std::size_t>(index.row())];
        if (!r.live_locked && (r.snap.data_connected || r.snap.exec_connected)) {
            f |= Qt::ItemIsUserCheckable;
        }
    }
    return f;
}

QVariant AccountsModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || static_cast<std::size_t>(index.row()) >= rows_.size()) {
        return {};
    }
    const auto& r = rows_[static_cast<std::size_t>(index.row())];
    const auto& s = r.snap;
    const bool online = (s.data_connected || s.exec_connected);

    if (role == Qt::CheckStateRole && index.column() == 10) {
        return r.manual_trading_allowed ? Qt::Checked : Qt::Unchecked;
    }

    if (role == Qt::ForegroundRole) {
        if (index.column() == 2) {
            return (s.trade_mode == core::TradeMode::Live)
                       ? QBrush(QColor(255, 176, 0))
                       : QBrush(QColor(0, 229, 255));
        }
        if (index.column() == 5) {
            if (!online || s.health == bridge::SessionHealth::Disconnected) {
                return QBrush(QColor(255, 85, 110));
            }
            if (s.health == bridge::SessionHealth::Ready && s.terminal_connected) {
                return QBrush(QColor(0, 240, 181));
            }
            return QBrush(QColor(255, 176, 0));
        }
        if (index.column() == 10) {
            return r.manual_trading_allowed ? QBrush(QColor(0, 240, 181)) : QBrush(QColor(255, 176, 0));
        }
        return {};
    }

    if (role == Qt::TextAlignmentRole) {
        if (index.column() >= 6 && index.column() <= 9) {
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        }
        if (index.column() >= 2 && index.column() <= 5) {
            return static_cast<int>(Qt::AlignCenter);
        }
        return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    }

    if (role != Qt::DisplayRole) {
        return {};
    }

    switch (index.column()) {
        case 0:
            return QString::fromStdString(s.label);
        case 1:
            return QString::number(s.key.login);
        case 2:
            if (!online) {
                return QStringLiteral("-");
            }
            return (s.trade_mode == core::TradeMode::Live) ? QStringLiteral("LIVE") : QStringLiteral("DEMO");
        case 3: {
            if (!online) {
                return QStringLiteral("-");
            }
            switch (s.margin_mode) {
                case core::MarginMode::Netting:  return QStringLiteral("NETTING");
                case core::MarginMode::Exchange: return QStringLiteral("EXCHANGE");
                case core::MarginMode::Hedging:
                default:                         return QStringLiteral("HEDGING");
            }
        }
        case 4:
            return QStringLiteral("%1|%2")
                .arg(s.data_connected ? QStringLiteral("D") : QStringLiteral("-"))
                .arg(s.exec_connected ? QStringLiteral("E") : QStringLiteral("-"));
        case 5: {
            if (!online) {
                return QStringLiteral("ATTESA MT5");
            }
            QString st = QString::fromUtf8(bridge::session_health_to_string(s.health));
            if (s.trade_allowed_flags.all_allowed() && s.terminal_connected) {
                st += QStringLiteral(" [OK]");
            } else {
                st += QStringLiteral(" [LOCK]");
            }
            return st;
        }
        case 6: {
            if (!online) {
                return QStringLiteral("-");
            }
            const double p50 = static_cast<double>(s.rtt_p50_us) / 1000.0;
            const double p99 = static_cast<double>(s.rtt_p99_us) / 1000.0;
            return QStringLiteral("%1/%2ms").arg(p50, 0, 'f', 1).arg(p99, 0, 'f', 1);
        }
        case 7:
            return online ? QString::number(s.balance, 'f', 2) : QStringLiteral("-");
        case 8:
            return online ? QString::number(s.equity, 'f', 2) : QStringLiteral("-");
        case 9:
            return online ? QStringLiteral("%1% | %2")
                                .arg(s.daily_dd_pct, 0, 'f', 2)
                                .arg(s.ticks_received)
                          : QStringLiteral("-");
        case 10:
            if (r.live_locked) {
                return QStringLiteral("SOLA LETT.");
            }
            return r.manual_trading_allowed ? QStringLiteral("ATTIVO") : QStringLiteral("PAUSA");
        default:
            return {};
    }
}

bool AccountsModel::setData(const QModelIndex& index, const QVariant& value, int role) {
    if (!index.isValid() || index.column() != 10 || role != Qt::CheckStateRole ||
        static_cast<std::size_t>(index.row()) >= rows_.size()) {
        return false;
    }
    auto& r = rows_[static_cast<std::size_t>(index.row())];
    if (r.live_locked || (!r.snap.data_connected && !r.snap.exec_connected)) {
        return false;
    }
    const bool enabled = (value.toInt() == Qt::Checked);
    r.manual_trading_allowed = enabled;
    emit dataChanged(index, index, {Qt::CheckStateRole, Qt::DisplayRole, Qt::ForegroundRole});
    emit accountTradingToggled(
        QString::fromStdString(r.snap.key.server),
        static_cast<qint64>(r.snap.key.login),
        enabled);
    return true;
}

}  // namespace cpp_terminal::ui
