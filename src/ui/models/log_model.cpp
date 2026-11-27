#include "ui/models/log_model.hpp"

#include <QBrush>
#include <QColor>
#include <QDateTime>
#include <QFile>
#include <QTextStream>
#include <QTimeZone>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <utility>

namespace cpp_terminal::ui {

namespace {

QString level_label(int level) {
    switch (level) {
        case static_cast<int>(spdlog::level::trace):    return QStringLiteral("TRACE");
        case static_cast<int>(spdlog::level::debug):    return QStringLiteral("DEBUG");
        case static_cast<int>(spdlog::level::info):     return QStringLiteral("INFO");
        case static_cast<int>(spdlog::level::warn):     return QStringLiteral("WARN");
        case static_cast<int>(spdlog::level::err):      return QStringLiteral("ERROR");
        case static_cast<int>(spdlog::level::critical): return QStringLiteral("CRITICAL");
        default:                                        return QStringLiteral("INFO");
    }
}

}  // namespace

LogModel::LogModel(std::size_t max_rows, QObject* parent)
    : QAbstractTableModel(parent),
      max_rows_(std::max<std::size_t>(100u, max_rows)) {}

void LogModel::sync_from_ring(const core::GuiLogRingBuffer& ring) {
    const auto delta = ring.snapshot_since(last_seq_, max_rows_);
    if (delta.empty()) {
        return;
    }

    last_seq_ = delta.back().seq;

    if (delta.size() >= max_rows_) {
        beginResetModel();
        entries_.clear();
        for (const auto& e : delta) {
            entries_.push_back(e);
        }
        while (entries_.size() > max_rows_) {
            entries_.pop_front();
        }
        endResetModel();
        return;
    }

    const std::size_t overflow =
        (entries_.size() + delta.size() > max_rows_)
            ? (entries_.size() + delta.size() - max_rows_)
            : 0u;
    if (overflow > 0u) {
        const int rm_count = static_cast<int>(std::min(overflow, entries_.size()));
        beginRemoveRows(QModelIndex(), 0, rm_count - 1);
        for (int i = 0; i < rm_count; ++i) {
            entries_.pop_front();
        }
        endRemoveRows();
    }

    const int first = static_cast<int>(entries_.size());
    const int last = first + static_cast<int>(delta.size()) - 1;
    beginInsertRows(QModelIndex(), first, last);
    for (const auto& e : delta) {
        entries_.push_back(e);
    }
    endInsertRows();
}

std::optional<core::LogEntry> LogModel::entry_at(int row) const {
    if (row < 0 || static_cast<std::size_t>(row) >= entries_.size()) {
        return std::nullopt;
    }
    return entries_[static_cast<std::size_t>(row)];
}

int LogModel::rowCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : static_cast<int>(entries_.size());
}

int LogModel::columnCount(const QModelIndex& parent) const {
    return parent.isValid() ? 0 : 4;
}

QVariant LogModel::headerData(int section, Qt::Orientation orientation, int role) const {
    if (orientation != Qt::Horizontal || role != Qt::DisplayRole) {
        return {};
    }
    switch (section) {
        case 0: return QStringLiteral("Ora");
        case 1: return QStringLiteral("Livello");
        case 2: return QStringLiteral("Modulo");
        case 3: return QStringLiteral("Messaggio");
        default: return {};
    }
}

QVariant LogModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || static_cast<std::size_t>(index.row()) >= entries_.size()) {
        return {};
    }
    const auto& e = entries_[static_cast<std::size_t>(index.row())];

    if (role == Qt::ForegroundRole) {
        if (e.level >= static_cast<int>(spdlog::level::err)) {
            return QBrush(QColor(255, 85, 110));
        }
        if (e.level == static_cast<int>(spdlog::level::warn)) {
            return QBrush(QColor(255, 186, 56));
        }
        if (index.column() == 0 || index.column() == 2) {
            return QBrush(QColor(124, 200, 248));
        }
        return {};
    }

    if (role != Qt::DisplayRole) {
        return {};
    }

    switch (index.column()) {
        case 0: {
            const QDateTime dt = QDateTime::fromMSecsSinceEpoch(e.ts_ms, QTimeZone::LocalTime);
            return dt.toString(QStringLiteral("HH:mm:ss.zzz"));
        }
        case 1:
            return level_label(e.level);
        case 2:
            return QString::fromStdString(e.logger_name);
        case 3:
            return QString::fromStdString(e.message);
        default:
            return {};
    }
}

LogFilterProxyModel::LogFilterProxyModel(QObject* parent)
    : QSortFilterProxyModel(parent) {}

void LogFilterProxyModel::set_min_level(int min_level) {
    if (min_level_ != min_level) {
        min_level_ = min_level;
        invalidateFilter();
    }
}

void LogFilterProxyModel::set_pattern(const QString& pattern) {
    const QString trimmed = pattern.trimmed();
    if (pattern_ == trimmed) {
        return;
    }
    pattern_ = trimmed;
    if (pattern_.isEmpty()) {
        regex_ = QRegularExpression();
        use_regex_ = false;
    } else {
        regex_ = QRegularExpression(pattern_, QRegularExpression::CaseInsensitiveOption);
        use_regex_ = regex_.isValid();
    }
    invalidateFilter();
}

bool LogFilterProxyModel::filterAcceptsRow(int source_row, const QModelIndex& /*source_parent*/) const {
    const auto* model = qobject_cast<const LogModel*>(sourceModel());
    if (model == nullptr) {
        return true;
    }
    const auto entry_opt = model->entry_at(source_row);
    if (!entry_opt.has_value()) {
        return false;
    }
    const auto& e = *entry_opt;
    if (e.level < min_level_) {
        return false;
    }
    if (pattern_.isEmpty()) {
        return true;
    }
    const QString hay = QString::fromStdString(e.logger_name + " " + e.message);
    if (use_regex_) {
        return regex_.match(hay).hasMatch();
    }
    return hay.contains(pattern_, Qt::CaseInsensitive);
}

bool LogFilterProxyModel::export_visible_to_file(const QString& file_path) const {
    QFile file(file_path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
        return false;
    }
    QTextStream ts(&file);
    const int n = rowCount();
    for (int r = 0; r < n; ++r) {
        ts << data(index(r, 0)).toString() << '\t'
           << data(index(r, 1)).toString() << '\t'
           << data(index(r, 2)).toString() << '\t'
           << data(index(r, 3)).toString() << '\n';
    }
    return true;
}

}  // namespace cpp_terminal::ui
