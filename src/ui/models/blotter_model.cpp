#include "ui/models/blotter_model.hpp"

#include "execution/order_types.hpp"

#include <QBrush>
#include <QColor>

#include <utility>

namespace cpp_terminal::ui {

namespace {

QString format_acc_key(const core::AccountKey& k) {
    return QStringLiteral("%1:%2").arg(QString::fromStdString(k.server)).arg(k.login);
}

std::int32_t lookup_digits(
    const std::shared_ptr<market::SymbolSpecCache>& cache,
    const core::AccountKey& acc,
    const std::string& sym) {
    if (cache) {
        if (const auto spec = cache->get(acc, sym); spec.has_value()) {
            return spec->digits;
        }
    }
    return 5;
}

}  // namespace

BlotterModel::BlotterModel(QObject* parent)
    : QAbstractTableModel(parent) {}

void BlotterModel::update_from_snapshot(
    const core::UiSnapshot& snap,
    const std::shared_ptr<market::SymbolSpecCache>& spec_cache) {
    std::vector<BlotterRow> next_rows;
    next_rows.reserve(snap.positions.size() + snap.pendings.size() + snap.managed_orders.size());

    for (const auto& p : snap.positions) {
        BlotterRow r;
        r.kind = BlotterItemKind::Position;
        r.account = p.account;
        r.id = (p.position_id > 0) ? p.position_id : p.ticket;
        r.magic = p.magic;
        r.managed = p.managed;
        r.symbol = p.symbol;
        r.side = p.side;
        r.volume = p.volume;
        r.price_open = p.price_open;
        r.sl = p.sl;
        r.tp = p.tp;
        r.pnl = p.profit + p.swap;
        r.digits = lookup_digits(spec_cache, p.account, p.symbol);
        r.status_text = p.managed ? "POS APERTA" : "EA ESTERNO";
        r.comment = p.comment;
        next_rows.push_back(std::move(r));
    }

    for (const auto& o : snap.pendings) {
        BlotterRow r;
        r.kind = BlotterItemKind::Pending;
        r.account = o.account;
        r.id = o.ticket;
        r.magic = o.magic;
        r.managed = o.managed;
        r.symbol = o.symbol;
        r.side = o.type;
        r.volume = o.volume;
        r.price_open = o.price_open;
        r.sl = o.sl;
        r.tp = o.tp;
        r.pnl = 0.0;
        r.digits = lookup_digits(spec_cache, o.account, o.symbol);
        r.status_text = o.managed ? "PENDENTE" : "PEND. EST.";
        r.comment = o.comment;
        next_rows.push_back(std::move(r));
    }

    for (const auto& mo : snap.managed_orders) {
        if (!execution::is_inflight_state(mo.state)) {
            continue;
        }
        BlotterRow r;
        r.kind = BlotterItemKind::ManagedOrder;
        r.account = mo.account_key;
        r.id = static_cast<std::int64_t>(mo.client_order_id);
        r.magic = mo.magic;
        r.managed = true;
        r.symbol = mo.symbol;
        r.side = mo.side + " " + mo.type;
        r.volume = mo.volume_req;
        r.price_open = mo.price_req;
        r.sl = mo.sl;
        r.tp = mo.tp;
        r.pnl = 0.0;
        r.digits = lookup_digits(spec_cache, mo.account_key, mo.symbol);
        r.status_text = std::string(execution::order_state_to_string(mo.state));
        r.comment = mo.comment;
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

std::optional<BlotterRow> BlotterModel::row_at(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= rows_.size()) {
        return std::nullopt;
    }
    return rows_[static_cast<std::size_t>(row)];
}

int BlotterModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(rows_.size());
}

int BlotterModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 11;
}

QVariant BlotterModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
        case 0: return QStringLiteral("Tipo");
        case 1: return QStringLiteral("Origine");
        case 2: return QStringLiteral("Account");
        case 3: return QStringLiteral("ID / Ticket");
        case 4: return QStringLiteral("Simbolo");
        case 5: return QStringLiteral("Lato / Tipo");
        case 6: return QStringLiteral("Lotti");
        case 7: return QStringLiteral("Prezzo");
        case 8: return QStringLiteral("SL");
        case 9: return QStringLiteral("TP");
        case 10: return QStringLiteral("P/L / Stato");
        default: return {};
    }
}

QVariant BlotterModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || static_cast<std::size_t>(index.row()) >= rows_.size()) {
        return {};
    }
    const auto& r = rows_[static_cast<std::size_t>(index.row())];

    if (role == Qt::ForegroundRole) {
        if (index.column() == 1) {
            return r.managed ? QBrush(QColor(0, 229, 255)) : QBrush(QColor(255, 176, 0));
        }
        if (index.column() == 5) {
            if (r.side.find("BUY") != std::string::npos) {
                return QBrush(QColor(0, 240, 181));
            }
            if (r.side.find("SELL") != std::string::npos) {
                return QBrush(QColor(255, 51, 102));
            }
        }
        if (index.column() == 10 && r.kind == BlotterItemKind::Position) {
            return (r.pnl >= 0.0) ? QBrush(QColor(0, 240, 181)) : QBrush(QColor(255, 51, 102));
        }
        return {};
    }

    if (role == Qt::TextAlignmentRole) {
        if (index.column() >= 6 && index.column() <= 10) {
            return static_cast<int>(Qt::AlignRight | Qt::AlignVCenter);
        }
        return static_cast<int>(Qt::AlignLeft | Qt::AlignVCenter);
    }

    if (role != Qt::DisplayRole) {
        return {};
    }

    switch (index.column()) {
        case 0:
            switch (r.kind) {
                case BlotterItemKind::Position:     return QStringLiteral("POS");
                case BlotterItemKind::Pending:      return QStringLiteral("PEND");
                case BlotterItemKind::ManagedOrder: return QStringLiteral("ORD");
                default:                            return QStringLiteral("-");
            }
        case 1:
            return r.managed ? QStringLiteral("CT 0x4000") : QStringLiteral("ESTERNO");
        case 2:
            return format_acc_key(r.account);
        case 3:
            return QString::number(r.id);
        case 4:
            return QString::fromStdString(r.symbol);
        case 5:
            return QString::fromStdString(r.side);
        case 6:
            return QString::number(r.volume, 'f', 2);
        case 7:
            return QString::number(r.price_open, 'f', r.digits);
        case 8:
            return (r.sl > 0.0) ? QString::number(r.sl, 'f', r.digits) : QStringLiteral("-");
        case 9:
            return (r.tp > 0.0) ? QString::number(r.tp, 'f', r.digits) : QStringLiteral("-");
        case 10:
            if (r.kind == BlotterItemKind::Position) {
                return QStringLiteral("%1 (%2)")
                    .arg(r.pnl, 0, 'f', 2)
                    .arg(QString::fromStdString(r.status_text));
            }
            return QString::fromStdString(r.status_text);
        default:
            return {};
    }
}

BlotterFilterProxyModel::BlotterFilterProxyModel(QObject* parent)
    : QSortFilterProxyModel(parent) {}

void BlotterFilterProxyModel::set_only_managed(bool only_managed) {
    if (only_managed_ != only_managed) {
        only_managed_ = only_managed;
        invalidateFilter();
    }
}

void BlotterFilterProxyModel::set_account_filter(const QString& account_key) {
    const QString trimmed = account_key.trimmed();
    if (account_filter_ != trimmed) {
        account_filter_ = trimmed;
        invalidateFilter();
    }
}

void BlotterFilterProxyModel::set_text_filter(const QString& text) {
    const QString trimmed = text.trimmed();
    if (text_filter_ != trimmed) {
        text_filter_ = trimmed;
        invalidateFilter();
    }
}

bool BlotterFilterProxyModel::filterAcceptsRow(int source_row, const QModelIndex& /*source_parent*/) const {
    const auto* model = qobject_cast<const BlotterModel*>(sourceModel());
    if (model == nullptr) {
        return true;
    }
    const auto row_opt = model->row_at(source_row);
    if (!row_opt.has_value()) {
        return false;
    }
    const auto& r = *row_opt;

    if (only_managed_ && !r.managed) {
        return false;
    }
    if (!account_filter_.isEmpty() && format_acc_key(r.account) != account_filter_) {
        return false;
    }
    if (!text_filter_.isEmpty()) {
        const QString hay = QStringLiteral("%1 %2 %3 %4 %5")
                                .arg(QString::fromStdString(r.symbol),
                                     QString::fromStdString(r.side),
                                     QString::fromStdString(r.status_text),
                                     QString::fromStdString(r.comment),
                                     QString::number(r.id));
        if (!hay.contains(text_filter_, Qt::CaseInsensitive)) {
            return false;
        }
    }
    return true;
}

}  // namespace cpp_terminal::ui
