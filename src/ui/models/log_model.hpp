#pragma once

#include "core/logger.hpp"

#include <QAbstractTableModel>
#include <QRegularExpression>
#include <QSortFilterProxyModel>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>

namespace cpp_terminal::ui {

// Modello virtualizzato su 20.000 righe per la console log asincrona
class LogModel final : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit LogModel(std::size_t max_rows = 20000u, QObject* parent = nullptr);

    void sync_from_ring(const core::GuiLogRingBuffer& ring);

    [[nodiscard]] std::optional<core::LogEntry> entry_at(int row) const;
    [[nodiscard]] std::uint64_t last_seq() const noexcept { return last_seq_; }

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

private:
    std::size_t max_rows_ = 20000u;
    std::uint64_t last_seq_ = 0u;
    std::deque<core::LogEntry> entries_;
};

// Filtro istantaneo per livello e regex/testo sulla coda log virtualizzata
class LogFilterProxyModel final : public QSortFilterProxyModel {
    Q_OBJECT

public:
    explicit LogFilterProxyModel(QObject* parent = nullptr);

    void set_min_level(int min_level);
    void set_pattern(const QString& pattern);

    [[nodiscard]] bool export_visible_to_file(const QString& file_path) const;

protected:
    bool filterAcceptsRow(int source_row, const QModelIndex& source_parent) const override;

private:
    int min_level_ = 0;
    QString pattern_;
    QRegularExpression regex_;
    bool use_regex_ = false;
};

}  // namespace cpp_terminal::ui
