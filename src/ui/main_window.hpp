#pragma once

#include "bridge/session_registry.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/logger.hpp"
#include "core/snapshot_publisher.hpp"
#include "core/types.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/market_types.hpp"
#include "market/symbol_spec_cache.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"
#include "strategy/strategy_host.hpp"
#include "ai/sentiment_service.hpp"

#include <QByteArray>
#include <QMainWindow>
#include <QPixmap>
#include <QTimer>

#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QTabWidget;
class QTableView;
class QTableWidget;

namespace cpp_terminal::ui {

class AccountsModel;
class BlotterTicketWidget;
class FinancialChartWidget;
class LatencyHistogramWidget;
class LogFilterProxyModel;
class LogModel;
class OpsHardeningWidget;
class StrategyDockWidget;
class AgentTimelineDock;

// Finestra principale dockabile tema J.A.R.V.I.S. (Qt 6.8.3 C++20, M6 completo)
class MainWindow final : public QMainWindow {
    Q_OBJECT

public:
    MainWindow(const core::AppConfig& cfg,
               std::shared_ptr<core::GuiLogRingBuffer> log_ring,
               std::shared_ptr<bridge::SessionRegistry> session_registry,
               std::string hmac_secret,
               std::uint16_t bound_port,
               bool smoke_mode = false,
               std::shared_ptr<market::SymbolSpecCache> spec_cache = nullptr,
               std::shared_ptr<market::MarketDataStore> market_data = nullptr,
               storage::PersistenceWriter* persistence = nullptr,
               std::uint64_t journal_epoch = 1u,
               bridge::Mt5TcpServer* tcp_server = nullptr,
               execution::OrderManager* order_manager = nullptr,
               execution::Reconciler* reconciler = nullptr,
               core::SnapshotPublisher* snapshot_publisher = nullptr,
               strategy::StrategyHost* strategy_host = nullptr,
               const core::IClock* clock = nullptr,
               risk::RiskManager* risk_manager = nullptr,
               storage::IntentJournal* journal = nullptr,
               std::filesystem::path telemetry_path = {},
               QWidget* parent = nullptr,
               std::filesystem::path config_path = {});

    void select_control_hub_tab(int index);
    [[nodiscard]] QPixmap capture_window_with_gl();

protected:
    void closeEvent(QCloseEvent* event) override;

private slots:
    void refresh_ui_snapshot();
    void on_status_combo_changed(int index);
    void on_copy_hmac_clicked();
    void on_manage_accounts_clicked();
    void on_live_trading_toggled();
    void on_pause_toggled(bool paused);
    void on_kill_switch_clicked();
    void on_reset_kill_switch_clicked();
    void on_reset_layout_clicked();
    void on_symbol_combo_changed(const QString& symbol);
    void on_timeframe_selected(int tf_value);
    void on_indicator_toggled();
    void on_subchart_combo_changed(int index);
    void on_sync_chart_clicked();
    void on_quick_preview_side(const QString& side);
    void on_clear_preview_clicked();
    void on_log_filter_changed();
    void on_export_logs_clicked();

private:
    void setup_toolbar();
    void setup_central_workspace();
    void setup_docks();
    void setup_shortcuts();
    void open_accounts_manager(std::optional<core::AccountKey> initial_select = std::nullopt);
    void populate_initial_symbols();
    void update_status_badges(const core::UiSnapshot& snap);
    void update_live_trading_button_ui();
    void update_market_watch();
    void update_chart_series(const core::UiSnapshot& snap);
    void request_selected_chart_history(bool force_request);
    [[nodiscard]] std::optional<core::AccountKey> active_account_key() const;
    void restore_saved_layout();
    void save_current_layout();

    core::AppConfig config_;
    std::shared_ptr<core::GuiLogRingBuffer> log_ring_;
    std::shared_ptr<bridge::SessionRegistry> session_registry_;
    std::shared_ptr<market::SymbolSpecCache> spec_cache_;
    std::shared_ptr<market::MarketDataStore> market_data_;
    storage::PersistenceWriter* persistence_ = nullptr;
    bridge::Mt5TcpServer* tcp_server_ = nullptr;
    execution::OrderManager* order_manager_ = nullptr;
    execution::Reconciler* reconciler_ = nullptr;
    core::SnapshotPublisher* snapshot_publisher_ = nullptr;
    strategy::StrategyHost* strategy_host_ = nullptr;
    const core::IClock* clock_ = nullptr;
    risk::RiskManager* risk_manager_ = nullptr;
    storage::IntentJournal* journal_ = nullptr;
    std::filesystem::path telemetry_path_;
    std::filesystem::path config_path_;
    core::UiSnapshot fallback_snapshot_{};

    std::uint64_t journal_epoch_ = 1u;
    std::string hmac_secret_;
    std::uint16_t bound_port_ = 0u;
    bool smoke_mode_ = false;
    bool manual_status_override_ = false;
    std::uint64_t last_seen_log_seq_ = 0u;
    core::TimestampMs last_strategy_timer_ms_ = 0;
    QByteArray default_layout_state_;

    std::optional<core::AccountKey> selected_account_;
    std::string selected_symbol_;
    market::Timeframe selected_tf_ = market::Timeframe::M1;
    std::map<std::string, double> last_market_bids_;

    FinancialChartWidget* chart_widget_ = nullptr;
    QLabel* status_badge_ = nullptr;
    QLabel* dd_badge_ = nullptr;
    QLabel* news_badge_ = nullptr;
    QComboBox* status_selector_ = nullptr;
    QSlider* opacity_slider_ = nullptr;
    QPushButton* reset_layout_btn_ = nullptr;
    QPushButton* copy_hmac_btn_ = nullptr;
    QPushButton* live_trading_btn_ = nullptr;
    QPushButton* pause_btn_ = nullptr;
    QPushButton* kill_switch_btn_ = nullptr;
    QPushButton* reset_ks_btn_ = nullptr;

    QComboBox* symbol_combo_ = nullptr;
    QButtonGroup* tf_group_ = nullptr;
    QPushButton* ind_sma20_btn_ = nullptr;
    QPushButton* ind_ema20_btn_ = nullptr;
    QPushButton* ind_ema50_btn_ = nullptr;
    QPushButton* ind_bb_btn_ = nullptr;
    QPushButton* ind_vwap_btn_ = nullptr;
    QComboBox* subchart_combo_ = nullptr;
    QPushButton* jarvis_only_btn_ = nullptr;

    AccountsModel* accounts_model_ = nullptr;
    QTableView* accounts_view_ = nullptr;
    QPushButton* manage_accounts_btn_ = nullptr;
    QTableWidget* market_watch_table_ = nullptr;
    QTableWidget* telemetry_table_ = nullptr;
    BlotterTicketWidget* blotter_ticket_ = nullptr;
    QTabWidget* control_hub_tabs_ = nullptr;
    StrategyDockWidget* strategy_host_widget_ = nullptr;
    OpsHardeningWidget* ops_hardening_widget_ = nullptr;
    AgentTimelineDock* agent_timeline_dock_ = nullptr;

    LogModel* log_model_ = nullptr;
    LogFilterProxyModel* log_proxy_ = nullptr;
    QTableView* log_view_ = nullptr;
    LatencyHistogramWidget* latency_widget_ = nullptr;
    QComboBox* log_level_combo_ = nullptr;
    QLineEdit* log_filter_edit_ = nullptr;
    QCheckBox* log_autoscroll_chk_ = nullptr;
    QTimer snapshot_timer_;

    // AI Sentiment & Cluster State (ARC-02 / D10)
    std::unique_ptr<cpp_terminal::ai::SentimentService> sentiment_service_;
    std::int64_t last_sentiment_file_check_ms_{0};
};

}  // namespace cpp_terminal::ui
