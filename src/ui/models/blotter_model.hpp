#pragma once

#include "core/types.hpp"
#include "core/ui_snapshot.hpp"
#include "market/symbol_spec_cache.hpp"

#include <QAbstractTableModel>
#include <QSortFilterProxyModel>
#include <QString>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace cpp_terminal::ui {

enum class BlotterItemKind : std::uint8_t {
    Position = 0,
    Pending = 1,
    ManagedOrder = 2
};

struct BlotterRow {
    BlotterItemKind kind = BlotterItemKind::Position;
    core::AccountKey account;
    std::int64_t id = 0;  // position_id, order_ticket oppure client_order_id
    std::int64_t magic = 0;
    bool managed = false;
    std::string symbol;
    std::string side;
    double volume = 0.0;
    double price_open = 0.0;
    double sl = 0.0;
    double tp = 0.0;
    double pnl = 0.0;
    std::int32_t digits = 5;
    std::string status_text;
    std::string comment;
};

// Modello virtualizzato unificato per posizioni aperte, ordini pendenti e ordini gestiti M3
class BlotterModel final : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit BlotterModel(QObject* parent = nullptr);

    void update_from_snapshot(
        const core::UiSnapshot& snap,
        const std::shared_ptr<market::SymbolSpecCache>& spec_cache);

    [[nodiscard]] std::optional<BlotterRow> row_at(int row) const;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;

private:
    std::vector<BlotterRow> rows_;
};

// Proxy filtro per isolamento namespace 0x40000000, login e ricerca testuale
class BlotterFilterProxyModel final : public QSortFilterProxyModel {
    Q_OBJECT

public:
    explicit BlotterFilterProxyModel(QObject* parent = nullptr);

    void set_only_managed(bool only_managed);
    void set_account_filter(const QString& account_key);
    void set_text_filter(const QString& text);

protected:
    bool filterAcceptsRow(int source_row, const QModelIndex& source_parent) const override;

private:
    bool only_managed_ = false;
    QString account_filter_;
    QString text_filter_;
};

}  // namespace cpp_terminal::ui
