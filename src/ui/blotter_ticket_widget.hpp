#pragma once

#include "bridge/session_registry.hpp"
#include "core/config.hpp"
#include "core/ui_snapshot.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/symbol_spec_cache.hpp"
#include "risk/risk_manager.hpp"
#include "ui/financial_chart_widget.hpp"
#include "ui/models/blotter_model.hpp"

#include <QWidget>

#include <memory>
#include <optional>
#include <string>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;
class QTabWidget;
class QTableView;

namespace cpp_terminal::ui {

// Pannello unificato Blotter (posizioni/pendenti/ordini) + Ticket Ordini M3/M4 con Auto-Sizing e Pre-Check
class BlotterTicketWidget final : public QWidget {
    Q_OBJECT

public:
    BlotterTicketWidget(
        const core::AppConfig& cfg,
        execution::OrderManager* order_manager,
        execution::Reconciler* reconciler,
        QWidget* parent = nullptr);

    void update_from_snapshot(
        const core::UiSnapshot& snap,
        const std::shared_ptr<market::SymbolSpecCache>& spec_cache,
        const std::shared_ptr<market::MarketDataStore>& market_data);

    void set_active_context(const core::AccountKey& account, const std::string& symbol);
    void apply_chart_preview(const ChartOrderPreview& preview);
    void update_levels_from_chart(double entry, double sl, double tp);

signals:
    void previewRequested(const ChartOrderPreview& preview);
    void previewCleared();
    void orderSubmitted();

private slots:
    void on_blotter_selection_changed();
    void on_modify_selected_clicked();
    void on_close_half_clicked();
    void on_close_full_clicked();
    void on_cancel_pending_clicked();
    void on_reconcile_now_clicked();

    void on_ticket_inputs_changed();
    void on_auto_size_toggled(bool checked);
    void on_preview_chart_clicked();
    void on_precheck_clicked();
    void on_armed_toggled(bool checked);
    void on_submit_order_clicked();

private:
    void setup_ui();
    [[nodiscard]] std::optional<BlotterRow> selected_blotter_row() const;
    [[nodiscard]] std::optional<core::AccountKey> current_ticket_account() const;
    [[nodiscard]] std::string current_ticket_symbol() const;
    void refresh_ticket_accounts_and_symbols(const core::UiSnapshot& snap);
    void recalculate_sizing_and_preview(bool emit_preview_if_needed);
    void update_blotter_action_buttons();

    core::AppConfig config_;
    execution::OrderManager* order_manager_ = nullptr;
    execution::Reconciler* reconciler_ = nullptr;
    std::shared_ptr<market::SymbolSpecCache> spec_cache_;
    std::shared_ptr<market::MarketDataStore> market_data_;
    core::UiSnapshot latest_snap_;
    std::optional<risk::BrokerPrecheckData> last_precheck_;
    bool syncing_inputs_ = false;
    bool preview_sync_active_ = false;

    QTabWidget* tabs_ = nullptr;

    // Tab 1: Blotter
    BlotterModel* blotter_model_ = nullptr;
    BlotterFilterProxyModel* blotter_proxy_ = nullptr;
    QCheckBox* only_managed_chk_ = nullptr;
    QComboBox* account_filter_combo_ = nullptr;
    QLineEdit* blotter_search_edit_ = nullptr;
    QPushButton* reconcile_btn_ = nullptr;
    QTableView* blotter_view_ = nullptr;
    QLabel* selected_row_lbl_ = nullptr;
    QDoubleSpinBox* mod_sl_spin_ = nullptr;
    QDoubleSpinBox* mod_tp_spin_ = nullptr;
    QPushButton* modify_btn_ = nullptr;
    QPushButton* close_half_btn_ = nullptr;
    QPushButton* close_full_btn_ = nullptr;
    QPushButton* cancel_btn_ = nullptr;

    // Tab 2: Ticket Ordine
    QComboBox* ticket_acc_combo_ = nullptr;
    QComboBox* ticket_sym_combo_ = nullptr;
    QComboBox* ticket_side_combo_ = nullptr;
    QComboBox* ticket_type_combo_ = nullptr;
    QSpinBox* ticket_sid_spin_ = nullptr;
    QDoubleSpinBox* ticket_risk_spin_ = nullptr;
    QCheckBox* auto_size_chk_ = nullptr;
    QDoubleSpinBox* ticket_vol_spin_ = nullptr;
    QDoubleSpinBox* ticket_entry_spin_ = nullptr;
    QDoubleSpinBox* ticket_sl_spin_ = nullptr;
    QDoubleSpinBox* ticket_tp_spin_ = nullptr;
    QLabel* sizing_summary_lbl_ = nullptr;
    QLabel* precheck_status_lbl_ = nullptr;
    QPushButton* preview_btn_ = nullptr;
    QPushButton* precheck_btn_ = nullptr;
    QPushButton* armed_btn_ = nullptr;
    QPushButton* submit_btn_ = nullptr;
};

}  // namespace cpp_terminal::ui
