#pragma once

#include "analytics/performance_report.hpp"
#include "bridge/replay_adapter.hpp"
#include "bridge/session_registry.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "core/ui_snapshot.hpp"
#include "market/market_data_store.hpp"
#include "strategy/strategy_host.hpp"

#include <QWidget>

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <vector>

class QComboBox;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace cpp_terminal::bridge {
class Mt5TcpServer;
}  // namespace cpp_terminal::bridge

namespace cpp_terminal::ui {

// Console Bot Launcher, Strategy SDK (C++20), Replay Deterministico L0-L2, KPI Card Analytics e Report HTML+SVG
class StrategyDockWidget final : public QWidget {
    Q_OBJECT

public:
    StrategyDockWidget(
        const core::AppConfig& cfg,
        strategy::StrategyHost* strategy_host,
        QWidget* parent = nullptr,
        std::filesystem::path config_path = {},
        bridge::Mt5TcpServer* tcp_server = nullptr,
        std::shared_ptr<market::MarketDataStore> market_data = nullptr);

    void update_config(const core::AppConfig& cfg);
    void update_from_snapshot(const core::UiSnapshot& snap);

private slots:
    void on_table_selection_changed();
    void on_table_cell_double_clicked(int row, int column);
    void on_launch_new_bot_clicked();
    void on_remove_bot_clicked();
    void on_close_bot_positions_clicked();
    void on_save_config_clicked();
    void on_toggle_enabled_clicked();
    void on_apply_hot_reload_clicked();
    void on_load_params_file_clicked();
    void on_export_params_file_clicked();
    void on_select_csv_clicked();
    void on_run_replay_verify_clicked();
    void on_export_html_report_clicked();

private:
    void setup_ui();
    bool auto_persist_strategies(QString* err_out = nullptr);
    bool run_replay_internal();
    void render_strategies(const std::vector<strategy::StrategyInfo>& strategies);
    void set_kpi_card(int index, const QString& text, const QString& color_css = {});
    [[nodiscard]] std::optional<core::StrategyId> selected_strategy_id() const;

    core::AppConfig config_;
    strategy::StrategyHost* strategy_host_ = nullptr;
    std::filesystem::path config_path_;
    bridge::Mt5TcpServer* tcp_server_ = nullptr;
    std::shared_ptr<market::MarketDataStore> market_data_;

    std::vector<strategy::StrategyInfo> last_strategies_;
    std::vector<bridge::AccountSessionSnapshot> last_live_accounts_;
    std::optional<core::StrategyId> editor_strategy_id_;

    std::optional<std::filesystem::path> replay_csv_path_;
    std::optional<bridge::ReplayReport> last_report_;
    analytics::PerformanceMetrics last_metrics_{};

    QTableWidget* table_ = nullptr;
    QPushButton* launch_btn_ = nullptr;
    QPushButton* remove_btn_ = nullptr;
    QPushButton* close_pos_btn_ = nullptr;
    QPushButton* save_cfg_btn_ = nullptr;
    QPushButton* toggle_btn_ = nullptr;
    QPushButton* reload_btn_ = nullptr;
    QPushButton* load_params_btn_ = nullptr;
    QPushButton* export_params_btn_ = nullptr;
    QComboBox* fidelity_combo_ = nullptr;
    QComboBox* bars_combo_ = nullptr;
    QPushButton* csv_btn_ = nullptr;
    QPushButton* replay_btn_ = nullptr;
    QPushButton* report_btn_ = nullptr;
    QPlainTextEdit* params_edit_ = nullptr;
    QLabel* status_label_ = nullptr;

    // 8 KPI Card: NetPnl, WrPf, MaxDD, SharpeSqn, Sortino, MfeMae, Orders, Hash
    std::array<QLabel*, 8> kpi_values_{};
};

}  // namespace cpp_terminal::ui
