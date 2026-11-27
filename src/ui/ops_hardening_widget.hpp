#pragma once

#include "core/clock.hpp"
#include "core/config.hpp"
#include "risk/news_calendar.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"

#include <QWidget>

#include <array>
#include <filesystem>
#include <memory>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace cpp_terminal::ui {

// Pannello Operativo & Hardening M6 (Backup WAL, Lease, Minidump, Benchmark, News R19, AlertService)
class OpsHardeningWidget final : public QWidget {
    Q_OBJECT

public:
    OpsHardeningWidget(
        const core::AppConfig& cfg,
        const core::IClock* clock,
        risk::RiskManager* risk_manager,
        storage::IntentJournal* journal,
        storage::PersistenceWriter* persistence,
        std::filesystem::path telemetry_path,
        QWidget* parent = nullptr);

signals:
    void newsCountChanged(int count);

private slots:
    void on_backup_db_clicked();
    void on_minidump_test_clicked();
    void on_lease_verify_clicked();
    void on_run_benchmark_clicked();
    void on_load_news_clicked();
    void on_add_test_news_clicked();
    void on_clear_news_clicked();
    void on_enqueue_alert_clicked();
    void on_process_outbox_clicked();

private:
    void setup_ui();
    void refresh_news_table();
    void refresh_alert_counts();
    [[nodiscard]] const core::IClock& effective_clock() const noexcept;
    [[nodiscard]] std::filesystem::path resolve_data_dir() const;
    [[nodiscard]] std::filesystem::path resolve_telemetry_path() const;

    core::AppConfig config_;
    const core::IClock* clock_ = nullptr;
    core::SystemClock fallback_clock_;
    risk::RiskManager* risk_manager_ = nullptr;
    storage::IntentJournal* journal_ = nullptr;
    storage::PersistenceWriter* persistence_ = nullptr;
    std::filesystem::path telemetry_path_;
    std::shared_ptr<risk::NewsCalendar> calendar_;

    QLabel* backup_status_lbl_ = nullptr;
    std::array<QLabel*, 4> bench_kpi_values_{};
    QTableWidget* news_table_ = nullptr;
    QLineEdit* webhook_edit_ = nullptr;
    QCheckBox* alert_enabled_chk_ = nullptr;
    QLabel* alert_counts_lbl_ = nullptr;
};

}  // namespace cpp_terminal::ui
