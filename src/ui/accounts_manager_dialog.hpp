#pragma once

#include "core/config.hpp"
#include "core/types.hpp"
#include "strategy/strategy.hpp"

#include <QDialog>

#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTableWidget;

namespace cpp_terminal::ui {

// Dialog modale per aggiungere, modificare ed eliminare account MT5 configurati (config/app.json)
class AccountsManagerDialog final : public QDialog {
    Q_OBJECT

public:
    AccountsManagerDialog(
        std::vector<core::AccountConfig> accounts,
        const std::vector<strategy::StrategyInfo>& active_strategies,
        QWidget* parent = nullptr,
        std::optional<core::AccountKey> initial_select = std::nullopt);

    [[nodiscard]] const std::vector<core::AccountConfig>& accounts() const noexcept {
        return accounts_;
    }

private slots:
    void on_table_selection_changed();
    void on_new_account_clicked();
    void on_delete_account_clicked();
    void on_save_entry_clicked();
    void on_accept_clicked();

private:
    void setup_ui();
    void render_table(int select_row = -1);
    void load_form_from_index(int index);
    void reset_form_for_new();
    void mark_form_dirty();
    [[nodiscard]] bool apply_form_to_accounts(QString* ok_msg_out = nullptr);

    std::vector<core::AccountConfig> accounts_;
    std::vector<strategy::StrategyInfo> active_strategies_;
    std::optional<core::AccountKey> initial_select_;

    int editing_index_ = -1;
    bool populating_form_ = false;
    bool dirty_form_ = false;

    QTableWidget* table_ = nullptr;
    QPushButton* new_btn_ = nullptr;
    QPushButton* delete_btn_ = nullptr;
    QPushButton* save_entry_btn_ = nullptr;

    QLineEdit* label_edit_ = nullptr;
    QLineEdit* server_edit_ = nullptr;
    QLineEdit* login_edit_ = nullptr;
    QLineEdit* symbols_edit_ = nullptr;
    QLineEdit* strategy_ids_edit_ = nullptr;
    QComboBox* failsafe_combo_ = nullptr;
    QSpinBox* ping_timeout_spin_ = nullptr;
    QCheckBox* enabled_chk_ = nullptr;
    QCheckBox* trading_chk_ = nullptr;
    QLabel* feedback_label_ = nullptr;
};

}  // namespace cpp_terminal::ui
