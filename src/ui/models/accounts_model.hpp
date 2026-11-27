#pragma once

#include "bridge/session_registry.hpp"
#include "core/config.hpp"

#include <QAbstractTableModel>
#include <QString>

#include <cstdint>
#include <map>
#include <optional>
#include <vector>

namespace cpp_terminal::ui {

struct AccountUiRow {
    bridge::AccountSessionSnapshot snap;
    bool manual_trading_allowed = true;
    bool live_locked = false;
};

// Modello virtualizzato per il pannello Account Manager (11 colonne + toggle trading per login)
class AccountsModel final : public QAbstractTableModel {
    Q_OBJECT

public:
    explicit AccountsModel(bool allow_live_trading, QObject* parent = nullptr);

    void set_allow_live_trading(bool allow) noexcept;

    void update_accounts(
        const core::AppConfig& cfg,
        const std::vector<bridge::AccountSessionSnapshot>& live,
        const std::map<core::AccountKey, bool>& manual_trading_map);

    [[nodiscard]] std::optional<AccountUiRow> account_at(int row) const;

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    int columnCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex& index) const override;
    bool setData(const QModelIndex& index, const QVariant& value, int role = Qt::EditRole) override;

signals:
    void accountTradingToggled(const QString& server, qint64 login, bool enabled);

private:
    bool allow_live_trading_ = false;
    std::vector<AccountUiRow> rows_;
};

}  // namespace cpp_terminal::ui
