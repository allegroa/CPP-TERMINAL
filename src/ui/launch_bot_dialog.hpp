#pragma once

#include "bridge/session_registry.hpp"
#include "core/config.hpp"
#include "core/types.hpp"
#include "market/market_types.hpp"
#include "strategy/strategy_host.hpp"

#include <nlohmann/json.hpp>

#include <QDialog>
#include <QString>

#include <optional>
#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QSpinBox;

namespace cpp_terminal::ui {

struct LaunchBotRequest {
    core::StrategyId strategy_id = 1u;
    std::string type_key;
    std::string label;
    core::AccountKey account;
    std::string symbol;
    market::Timeframe timeframe = market::Timeframe::M5;
    nlohmann::json params = nlohmann::json::object();
    bool enable_immediately = false;
};

// Finestra modale per configurare e lanciare un nuovo bot dal catalogo StrategyFactory
class LaunchBotDialog final : public QDialog {
    Q_OBJECT

public:
    LaunchBotDialog(
        const core::AppConfig& cfg,
        const strategy::StrategyHost* strategy_host,
        const std::vector<bridge::AccountSessionSnapshot>& live_accounts,
        QWidget* parent = nullptr,
        std::optional<strategy::StrategyInfo> edit_existing = std::nullopt);

    [[nodiscard]] LaunchBotRequest request() const;

private slots:
    void on_type_changed(int index);
    void on_preset_changed(int index);
    void on_account_changed(int index);
    void on_id_changed(int value);
    void on_load_params_file_clicked();
    void on_accept_clicked();

private:
    void setup_ui();
    void apply_existing_bot_fields();
    void populate_accounts();
    void populate_symbols_for_selected_account();
    void update_id_warning();

    core::AppConfig config_;
    const strategy::StrategyHost* strategy_host_ = nullptr;
    std::vector<bridge::AccountSessionSnapshot> live_accounts_;
    std::optional<strategy::StrategyInfo> edit_existing_;
    bool edit_mode_ = false;
    LaunchBotRequest result_{};

    QComboBox* type_combo_ = nullptr;
    QComboBox* preset_combo_ = nullptr;
    QComboBox* account_combo_ = nullptr;
    QComboBox* symbol_combo_ = nullptr;
    QComboBox* tf_combo_ = nullptr;
    QSpinBox* id_spin_ = nullptr;
    QLineEdit* label_edit_ = nullptr;
    QPlainTextEdit* params_edit_ = nullptr;
    QCheckBox* enable_chk_ = nullptr;
    QLabel* desc_label_ = nullptr;
    QLabel* warning_label_ = nullptr;
};

}  // namespace cpp_terminal::ui
