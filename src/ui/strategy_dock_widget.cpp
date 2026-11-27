#include "ui/strategy_dock_widget.hpp"

#include "bridge/runtime_m2_wiring.hpp"
#include "bridge/tcp_server.hpp"
#include "market/market_types.hpp"
#include "strategy/params_loader.hpp"
#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategy_factory.hpp"
#include "ui/launch_bot_dialog.hpp"

#include <QColor>
#include <QComboBox>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFont>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QUrl>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <memory>
#include <string>
#include <utility>

namespace cpp_terminal::ui {

namespace {

market::SymbolSpec build_replay_spec(const std::string& symbol, double& out_start_price) {
    market::SymbolSpec spec;
    spec.symbol = symbol.empty() ? std::string("EURUSD") : symbol;
    if (spec.symbol.find("XAU") != std::string::npos || spec.symbol.find("GOLD") != std::string::npos) {
        spec.digits = 2;
        spec.point = 0.01;
        spec.tick_size = 0.01;
        spec.tick_value = 1.0;
        spec.contract_size = 100.0;
        out_start_price = 2650.0;
    } else if (spec.symbol.find("JPY") != std::string::npos) {
        spec.digits = 3;
        spec.point = 0.001;
        spec.tick_size = 0.001;
        spec.tick_value = 1.0;
        spec.contract_size = 100000.0;
        out_start_price = 152.000;
    } else {
        spec.digits = 5;
        spec.point = 0.00001;
        spec.tick_size = 0.00001;
        spec.tick_value = 1.0;
        spec.contract_size = 100000.0;
        out_start_price = 1.10000;
    }
    spec.volume_min = 0.01;
    spec.volume_max = 100.0;
    spec.volume_step = 0.01;
    spec.stops_level = 10;
    spec.trade_mode = 4;
    spec.currency_base = "EUR";
    spec.currency_profit = "USD";
    spec.currency_margin = "EUR";
    return spec;
}

}  // namespace

StrategyDockWidget::StrategyDockWidget(
    const core::AppConfig& cfg,
    strategy::StrategyHost* strategy_host,
    QWidget* parent,
    std::filesystem::path config_path,
    bridge::Mt5TcpServer* tcp_server,
    std::shared_ptr<market::MarketDataStore> market_data)
    : QWidget(parent),
      config_(cfg),
      strategy_host_(strategy_host),
      config_path_(std::move(config_path)),
      tcp_server_(tcp_server),
      market_data_(std::move(market_data)) {
    setup_ui();
    if (strategy_host_ != nullptr) {
        render_strategies(strategy_host_->list_strategies());
    }
}

void StrategyDockWidget::setup_ui() {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    auto* scroll = new QScrollArea(this);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    auto* content = new QWidget(scroll);
    content->setMinimumWidth(0);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(4, 4, 4, 4);
    root->setSpacing(6);

    auto* hdr = new QLabel(QStringLiteral("BOT LAUNCHER, STRATEGY SDK C++20 E REPLAY M7"), content);
    hdr->setObjectName(QStringLiteral("SectionTitle"));
    root->addWidget(hdr);

    // Tabella compatta a 7 colonne senza overflow orizzontale
    table_ = new QTableWidget(0, 7, content);
    table_->setHorizontalHeaderLabels({
        QStringLiteral("ID"),
        QStringLiteral("Bot"),
        QStringLiteral("Sym/TF"),
        QStringLiteral("Stato"),
        QStringLiteral("Trd"),
        QStringLiteral("WR%"),
        QStringLiteral("P&L"),
    });
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setAlternatingRowColors(true);
    table_->verticalHeader()->setVisible(false);
    table_->verticalHeader()->setDefaultSectionSize(20);
    {
        auto* hh = table_->horizontalHeader();
        hh->setSectionResizeMode(QHeaderView::ResizeToContents);
        hh->setSectionResizeMode(1, QHeaderView::Stretch);
    }
    table_->setMinimumHeight(86);
    table_->setMaximumHeight(138);
    root->addWidget(table_);

    // Micro-riga 0: Bot Launcher & Persistenza
    auto* row_launcher = new QHBoxLayout();
    row_launcher->setSpacing(4);
    launch_btn_ = new QPushButton(QStringLiteral("+ NUOVO BOT"), content);
    launch_btn_->setObjectName(QStringLiteral("ActionAccentBtn"));
    launch_btn_->setToolTip(QStringLiteral("Configura e lancia un nuovo bot dal catalogo StrategyFactory"));
    remove_btn_ = new QPushButton(QStringLiteral("RIMUOVI"), content);
    remove_btn_->setObjectName(QStringLiteral("CompactBtn"));
    remove_btn_->setToolTip(QStringLiteral("Rimuove il bot selezionato da StrategyHost"));
    close_pos_btn_ = new QPushButton(QStringLiteral("CHIUDI POS"), content);
    close_pos_btn_->setObjectName(QStringLiteral("SellBtn"));
    close_pos_btn_->setToolTip(QStringLiteral("Chiude le sole posizioni aperte dal bot selezionato (isolamento magic32)"));
    save_cfg_btn_ = new QPushButton(QStringLiteral("SALVA CFG"), content);
    save_cfg_btn_->setObjectName(QStringLiteral("CompactBtn"));
    save_cfg_btn_->setToolTip(QStringLiteral("Salva la lista bot corrente in config/app.json"));
    row_launcher->addWidget(launch_btn_, 1);
    row_launcher->addWidget(remove_btn_);
    row_launcher->addWidget(close_pos_btn_);
    row_launcher->addWidget(save_cfg_btn_);
    root->addLayout(row_launcher);

    // Micro-riga 1: Controllo Live SDK
    auto* row_live = new QHBoxLayout();
    row_live->setSpacing(4);
    toggle_btn_ = new QPushButton(QStringLiteral("ABILITA / DISABILITA"), content);
    toggle_btn_->setObjectName(QStringLiteral("BuyBtn"));
    reload_btn_ = new QPushButton(QStringLiteral("HOT-RELOAD JSON"), content);
    reload_btn_->setObjectName(QStringLiteral("CompactBtn"));
    row_live->addWidget(toggle_btn_, 1);
    row_live->addWidget(reload_btn_, 1);
    root->addLayout(row_live);

    // Micro-riga 2: Parametri Replay L0-L2 + Sorgente CSV + Esecuzione
    auto* row_replay = new QHBoxLayout();
    row_replay->setSpacing(4);
    fidelity_combo_ = new QComboBox(content);
    fidelity_combo_->setObjectName(QStringLiteral("CompactCombo"));
    fidelity_combo_->addItem(QStringLiteral("L0 Basic"), static_cast<int>(bridge::ReplayFidelity::L0_BasicBidAsk));
    fidelity_combo_->addItem(QStringLiteral("L1 Lat+Slip"), static_cast<int>(bridge::ReplayFidelity::L1_LatencyAndSlippage));
    fidelity_combo_->addItem(QStringLiteral("L2 Broker"), static_cast<int>(bridge::ReplayFidelity::L2_BrokerConstraints));
    fidelity_combo_->setCurrentIndex(2);

    bars_combo_ = new QComboBox(content);
    bars_combo_->setObjectName(QStringLiteral("CompactCombo"));
    bars_combo_->addItem(QStringLiteral("120 bar"), 120);
    bars_combo_->addItem(QStringLiteral("180 bar"), 180);
    bars_combo_->addItem(QStringLiteral("250 bar"), 250);
    bars_combo_->addItem(QStringLiteral("500 bar"), 500);
    bars_combo_->setCurrentIndex(1);

    csv_btn_ = new QPushButton(QStringLiteral("CSV..."), content);
    csv_btn_->setObjectName(QStringLiteral("CompactBtn"));
    csv_btn_->setToolTip(QStringLiteral("Carica un CSV tick/M1 reale per il Replay (clicca di nuovo per tornare a Sintetico)"));

    replay_btn_ = new QPushButton(QStringLiteral("REPLAY"), content);
    replay_btn_->setObjectName(QStringLiteral("ActionAccentBtn"));
    report_btn_ = new QPushButton(QStringLiteral("HTML"), content);
    report_btn_->setObjectName(QStringLiteral("CompactBtn"));

    row_replay->addWidget(fidelity_combo_);
    row_replay->addWidget(bars_combo_);
    row_replay->addWidget(csv_btn_);
    row_replay->addWidget(replay_btn_, 1);
    row_replay->addWidget(report_btn_);
    root->addLayout(row_replay);

    // Griglia KPI Analytics M6 (2x4 QFrame#KpiCard)
    auto* kpi_grid = new QGridLayout();
    kpi_grid->setSpacing(4);
    const std::array<QString, 8> kpi_titles = {
        QStringLiteral("NET P&L"),
        QStringLiteral("WR / PF"),
        QStringLiteral("MAX DD%"),
        QStringLiteral("SHARPE/SQN"),
        QStringLiteral("SORTINO"),
        QStringLiteral("MFE / MAE"),
        QStringLiteral("FILL / REJ"),
        QStringLiteral("HASH FNV1A"),
    };
    for (int i = 0; i < 8; ++i) {
        auto* card = new QFrame(content);
        card->setObjectName(QStringLiteral("KpiCard"));
        auto* cv = new QVBoxLayout(card);
        cv->setContentsMargins(6, 4, 6, 4);
        cv->setSpacing(1);

        auto* t = new QLabel(kpi_titles[static_cast<std::size_t>(i)], card);
        t->setObjectName(QStringLiteral("KpiTitle"));
        auto* v = new QLabel(QStringLiteral("—"), card);
        v->setObjectName(QStringLiteral("KpiValue"));
        cv->addWidget(t);
        cv->addWidget(v);

        kpi_values_[static_cast<std::size_t>(i)] = v;
        kpi_grid->addWidget(card, i / 4, i % 4);
    }
    root->addLayout(kpi_grid);

    auto* row_params_hdr = new QHBoxLayout();
    row_params_hdr->setSpacing(4);
    auto* params_lbl = new QLabel(QStringLiteral("Parametri JSON:"), content);
    params_lbl->setObjectName(QStringLiteral("HudCaption"));
    load_params_btn_ = new QPushButton(QStringLiteral("CARICA (.set/.json)"), content);
    load_params_btn_->setObjectName(QStringLiteral("CompactBtn"));
    load_params_btn_->setToolTip(QStringLiteral("Carica parametri da file MT5 .set (UTF-8/UTF-16) o .json con Hot-Reload immediato"));
    export_params_btn_ = new QPushButton(QStringLiteral("ESPORTA"), content);
    export_params_btn_->setObjectName(QStringLiteral("CompactBtn"));
    export_params_btn_->setToolTip(QStringLiteral("Esporta i parametri correnti in un file .json"));
    row_params_hdr->addWidget(params_lbl);
    row_params_hdr->addStretch(1);
    row_params_hdr->addWidget(load_params_btn_);
    row_params_hdr->addWidget(export_params_btn_);
    root->addLayout(row_params_hdr);

    params_edit_ = new QPlainTextEdit(content);
    QFont mono(QStringLiteral("Consolas"));
    mono.setPointSize(8);
    params_edit_->setFont(mono);
    params_edit_->setMinimumHeight(74);
    params_edit_->setMaximumHeight(112);
    root->addWidget(params_edit_);

    status_label_ = new QLabel(
        QStringLiteral("Bot Launcher pronto (tutti i bot partono FERMI per sicurezza). Premi + NUOVO BOT o REPLAY."),
        content);
    status_label_->setWordWrap(true);
    status_label_->setStyleSheet(QStringLiteral("color: #7CE7FF; padding: 2px; font-size: 8.5pt;"));
    root->addWidget(status_label_);

    root->addStretch(1);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    connect(table_, &QTableWidget::itemSelectionChanged, this, &StrategyDockWidget::on_table_selection_changed);
    connect(table_, &QTableWidget::cellDoubleClicked, this, &StrategyDockWidget::on_table_cell_double_clicked);
    connect(launch_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_launch_new_bot_clicked);
    connect(remove_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_remove_bot_clicked);
    connect(close_pos_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_close_bot_positions_clicked);
    connect(save_cfg_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_save_config_clicked);
    connect(toggle_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_toggle_enabled_clicked);
    connect(reload_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_apply_hot_reload_clicked);
    connect(load_params_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_load_params_file_clicked);
    connect(export_params_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_export_params_file_clicked);
    connect(csv_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_select_csv_clicked);
    connect(replay_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_run_replay_verify_clicked);
    connect(report_btn_, &QPushButton::clicked, this, &StrategyDockWidget::on_export_html_report_clicked);
}

void StrategyDockWidget::set_kpi_card(int index, const QString& text, const QString& color_css) {
    if (index < 0 || index >= 8) {
        return;
    }
    QLabel* lbl = kpi_values_[static_cast<std::size_t>(index)];
    if (lbl == nullptr) {
        return;
    }
    lbl->setText(text);
    if (!color_css.isEmpty()) {
        lbl->setStyleSheet(QStringLiteral("color: %1;").arg(color_css));
    } else {
        lbl->setStyleSheet(QString{});
    }
}

void StrategyDockWidget::update_config(const core::AppConfig& cfg) {
    config_ = cfg;
}

void StrategyDockWidget::update_from_snapshot(const core::UiSnapshot& snap) {
    last_live_accounts_ = snap.accounts;
    render_strategies(snap.strategies);
}

void StrategyDockWidget::render_strategies(const std::vector<strategy::StrategyInfo>& strategies) {
    last_strategies_ = strategies;
    const auto prev_sel = selected_strategy_id();

    table_->blockSignals(true);
    table_->setRowCount(static_cast<int>(strategies.size()));
    int row_to_select = -1;

    for (int r = 0; r < static_cast<int>(strategies.size()); ++r) {
        const auto& s = strategies[static_cast<std::size_t>(r)];
        if (prev_sel.has_value() && *prev_sel == s.strategy_id) {
            row_to_select = r;
        }
        const auto tf_sv = market::timeframe_to_string(s.timeframe);
        const QString tf_q = QString::fromUtf8(tf_sv.data(), static_cast<int>(tf_sv.size()));
        const QString acc_q = s.account.server.empty()
                                  ? QStringLiteral("WILDCARD")
                                  : QStringLiteral("%1:%2")
                                        .arg(QString::fromStdString(s.account.server))
                                        .arg(s.account.login);
        const QString tip = QStringLiteral("Tipo: %1\nAccount: %2\nWarm-up: %3 barre\nErrore: %4\n(Doppio click per modificare)")
                                .arg(QString::fromStdString(s.type_key))
                                .arg(acc_q)
                                .arg(s.warmup_bars_fed)
                                .arg(s.last_error.empty() ? QStringLiteral("-") : QString::fromStdString(s.last_error));

        auto* id_item = new QTableWidgetItem(QString::number(s.strategy_id));
        id_item->setData(Qt::UserRole, static_cast<int>(s.strategy_id));
        id_item->setToolTip(tip);

        const std::string& disp_name = s.label.empty() ? s.name : s.label;
        auto* name_item = new QTableWidgetItem(QString::fromStdString(disp_name));
        name_item->setToolTip(tip);

        auto* sym_item = new QTableWidgetItem(
            QStringLiteral("%1/%2").arg(QString::fromStdString(s.symbol)).arg(tf_q));
        sym_item->setToolTip(tip);

        auto* state_item = new QTableWidgetItem(s.enabled ? QStringLiteral("ATTIVA") : QStringLiteral("FERMA"));
        state_item->setForeground(QColor(s.enabled ? "#00E676" : "#FFB300"));
        auto* tr_item = new QTableWidgetItem(QString::number(s.metrics.trades_total));
        auto* wr_item = new QTableWidgetItem(QString::number(s.metrics.win_rate_pct(), 'f', 1));
        auto* pnl_item = new QTableWidgetItem(QString::number(s.metrics.net_pnl, 'f', 2));
        pnl_item->setForeground(QColor(s.metrics.net_pnl >= 0.0 ? "#00E676" : "#FF5252"));

        table_->setItem(r, 0, id_item);
        table_->setItem(r, 1, name_item);
        table_->setItem(r, 2, sym_item);
        table_->setItem(r, 3, state_item);
        table_->setItem(r, 4, tr_item);
        table_->setItem(r, 5, wr_item);
        table_->setItem(r, 6, pnl_item);
    }

    if (row_to_select >= 0) {
        table_->selectRow(row_to_select);
    } else if (!strategies.empty()) {
        table_->selectRow(0);
    }
    table_->blockSignals(false);

    if (!strategies.empty()) {
        const auto active_id = selected_strategy_id().value_or(strategies.front().strategy_id);
        if (!editor_strategy_id_.has_value() || *editor_strategy_id_ != active_id) {
            for (const auto& s : strategies) {
                if (s.strategy_id == active_id) {
                    params_edit_->setPlainText(QString::fromStdString(s.params_json.dump(2)));
                    editor_strategy_id_ = active_id;
                    break;
                }
            }
        }
    } else {
        editor_strategy_id_.reset();
    }
}

std::optional<core::StrategyId> StrategyDockWidget::selected_strategy_id() const {
    const int row = table_->currentRow();
    if (row < 0) {
        if (!last_strategies_.empty()) {
            return last_strategies_.front().strategy_id;
        }
        return std::nullopt;
    }
    const auto* item = table_->item(row, 0);
    if (item == nullptr) {
        return std::nullopt;
    }
    return static_cast<core::StrategyId>(item->data(Qt::UserRole).toInt());
}

void StrategyDockWidget::on_table_selection_changed() {
    const auto sid = selected_strategy_id();
    if (!sid.has_value()) {
        return;
    }
    for (const auto& s : last_strategies_) {
        if (s.strategy_id == *sid) {
            if (!params_edit_->hasFocus() || !editor_strategy_id_.has_value() || *editor_strategy_id_ != *sid) {
                params_edit_->setPlainText(QString::fromStdString(s.params_json.dump(2)));
                editor_strategy_id_ = *sid;
            }
            break;
        }
    }
}

void StrategyDockWidget::on_table_cell_double_clicked(int row, int /*column*/) {
    if (strategy_host_ == nullptr || row < 0) {
        return;
    }
    const auto* item = table_->item(row, 0);
    if (item == nullptr) {
        return;
    }
    const auto sid = static_cast<core::StrategyId>(item->data(Qt::UserRole).toInt());
    const auto cur = strategy_host_->find_strategy(sid);
    if (!cur.has_value()) {
        return;
    }

    LaunchBotDialog dlg(config_, strategy_host_, last_live_accounts_, this, *cur);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    const LaunchBotRequest req = dlg.request();

    std::unique_ptr<strategy::IStrategy> replacement;
    if (req.type_key != cur->type_key) {
        replacement = strategy::StrategyFactory::create(req.type_key, req.strategy_id);
        if (!replacement) {
            status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
            status_label_->setText(QStringLiteral("Tipo bot non valido."));
            return;
        }
    }

    bool stream_changed = false;
    std::string err;
    if (!strategy_host_->update_strategy(
            req.strategy_id,
            std::move(replacement),
            req.account,
            req.symbol,
            req.timeframe,
            req.params,
            req.enable_immediately,
            req.label,
            stream_changed,
            err)) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Aggiornamento bot fallito: %1").arg(QString::fromStdString(err)));
        return;
    }

    if (stream_changed) {
        bridge::ensure_and_backfill_strategy_stream(
            tcp_server_,
            market_data_,
            strategy_host_,
            req.account,
            req.symbol,
            req.timeframe,
            300);
    }

    editor_strategy_id_ = req.strategy_id;
    params_edit_->setPlainText(QString::fromStdString(req.params.dump(2)));
    render_strategies(strategy_host_->list_strategies());
    for (int r = 0; r < table_->rowCount(); ++r) {
        if (auto* it = table_->item(r, 0);
            it != nullptr && it->data(Qt::UserRole).toInt() == static_cast<int>(req.strategy_id)) {
            table_->selectRow(r);
            break;
        }
    }

    QString persist_err;
    const bool persisted = auto_persist_strategies(&persist_err);
    const auto tf_sv = market::timeframe_to_string(req.timeframe);
    status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Bot #%1 aggiornato [%2/%3]%4.")
            .arg(req.strategy_id)
            .arg(QString::fromStdString(req.symbol))
            .arg(QString::fromUtf8(tf_sv.data(), static_cast<int>(tf_sv.size())))
            .arg(persisted ? QStringLiteral(" (salvato su app.json)")
                           : (persist_err.isEmpty() ? QString{} : QStringLiteral(" [salv. fallito: %1]").arg(persist_err))));
}

bool StrategyDockWidget::auto_persist_strategies(QString* err_out) {
    if (strategy_host_ == nullptr || config_path_.empty()) {
        return false;
    }
    try {
        core::save_strategies_to_config_file(config_path_, strategy_host_->export_configs());
        return true;
    } catch (const std::exception& ex) {
        spdlog::warn("Auto-persistenza strategies su {} fallita: {}", config_path_.string(), ex.what());
        if (err_out != nullptr) {
            *err_out = QString::fromUtf8(ex.what());
        }
        return false;
    }
}

void StrategyDockWidget::on_launch_new_bot_clicked() {
    if (strategy_host_ == nullptr) {
        return;
    }
    LaunchBotDialog dlg(config_, strategy_host_, last_live_accounts_, this);
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }
    const LaunchBotRequest req = dlg.request();
    auto strat = strategy::StrategyFactory::create(req.type_key, req.strategy_id);
    if (!strat) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Tipo bot non valido."));
        return;
    }

    std::string err;
    if (!strategy_host_->register_strategy(
            std::move(strat),
            req.account,
            req.symbol,
            req.timeframe,
            req.params,
            req.enable_immediately,
            err,
            req.label)) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Lancio bot fallito: %1").arg(QString::fromStdString(err)));
        return;
    }

    bridge::ensure_and_backfill_strategy_stream(
        tcp_server_,
        market_data_,
        strategy_host_,
        req.account,
        req.symbol,
        req.timeframe,
        300);

    editor_strategy_id_.reset();
    render_strategies(strategy_host_->list_strategies());
    for (int r = 0; r < table_->rowCount(); ++r) {
        if (auto* it = table_->item(r, 0); it != nullptr && it->data(Qt::UserRole).toInt() == static_cast<int>(req.strategy_id)) {
            table_->selectRow(r);
            break;
        }
    }
    QString persist_err;
    const bool persisted = auto_persist_strategies(&persist_err);
    status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Bot #%1 (%2 %3) lanciato in stato %4%5.")
            .arg(req.strategy_id)
            .arg(QString::fromStdString(req.symbol))
            .arg(QString::fromUtf8(market::timeframe_to_string(req.timeframe).data(),
                                   static_cast<int>(market::timeframe_to_string(req.timeframe).size())))
            .arg(req.enable_immediately ? QStringLiteral("ATTIVA") : QStringLiteral("FERMA"))
            .arg(persisted ? QStringLiteral(" (salvato su app.json)")
                           : (persist_err.isEmpty() ? QString{} : QStringLiteral(" [salv. fallito: %1]").arg(persist_err))));
}

void StrategyDockWidget::on_remove_bot_clicked() {
    if (strategy_host_ == nullptr) {
        return;
    }
    const auto sid = selected_strategy_id();
    if (!sid.has_value()) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Nessun bot selezionato."));
        return;
    }

    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Rimuovi Bot"),
        QStringLiteral("Rimuovere il bot #%1 da StrategyHost?\nPremi Yes per rimuoverlo chiudendo anche eventuali posizioni aperte, No per annullare.")
            .arg(*sid),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }

    std::string err;
    if (!strategy_host_->unregister_strategy(*sid, true, err)) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Rimozione bot fallita: %1").arg(QString::fromStdString(err)));
        return;
    }
    editor_strategy_id_.reset();
    render_strategies(strategy_host_->list_strategies());
    QString persist_err;
    const bool persisted = auto_persist_strategies(&persist_err);
    status_label_->setStyleSheet(QStringLiteral("color: #FFB300; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Bot #%1 rimosso da StrategyHost%2.")
            .arg(*sid)
            .arg(persisted ? QStringLiteral(" (salvato su app.json)")
                           : (persist_err.isEmpty() ? QString{} : QStringLiteral(" [salv. fallito: %1]").arg(persist_err))));
}

void StrategyDockWidget::on_close_bot_positions_clicked() {
    if (strategy_host_ == nullptr) {
        return;
    }
    const auto sid = selected_strategy_id();
    if (!sid.has_value()) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Nessun bot selezionato."));
        return;
    }
    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Chiudi Posizioni Bot"),
        QStringLiteral("Inviare chiusura immediata per le sole posizioni aperte del bot #%1?").arg(*sid),
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }

    std::optional<core::AccountKey> fallback_acc;
    if (!last_live_accounts_.empty()) {
        fallback_acc = last_live_accounts_.front().key;
    }
    const std::size_t closed_reqs = strategy_host_->close_strategy_positions(*sid, fallback_acc);
    status_label_->setStyleSheet(QStringLiteral("color: #7CE7FF; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Bot #%1: inviate %2 richieste chiusura (isolamento magic32).").arg(*sid).arg(closed_reqs));
}

void StrategyDockWidget::on_save_config_clicked() {
    if (strategy_host_ == nullptr) {
        return;
    }
    const std::filesystem::path target =
        config_path_.empty() ? std::filesystem::path("config/app.json") : config_path_;
    try {
        core::save_strategies_to_config_file(target, strategy_host_->export_configs());
        status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
        status_label_->setText(
            QStringLiteral("Configurazione bot salvata in %1.").arg(QString::fromStdString(target.string())));
    } catch (const std::exception& ex) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Errore salvataggio config: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void StrategyDockWidget::on_toggle_enabled_clicked() {
    if (strategy_host_ == nullptr) {
        return;
    }
    const auto sid = selected_strategy_id();
    if (!sid.has_value()) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Nessuna strategia selezionata."));
        return;
    }
    const auto cur = strategy_host_->find_strategy(*sid);
    if (!cur.has_value()) {
        return;
    }
    const bool next_state = !cur->enabled;
    strategy_host_->set_strategy_enabled(*sid, next_state);
    render_strategies(strategy_host_->list_strategies());
    QString persist_err;
    const bool persisted = auto_persist_strategies(&persist_err);
    status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Bot #%1 -> %2%3")
            .arg(*sid)
            .arg(next_state ? QStringLiteral("ATTIVA") : QStringLiteral("DISABILITATA"))
            .arg(persisted ? QStringLiteral(" (salvato su app.json)")
                           : (persist_err.isEmpty() ? QString{} : QStringLiteral(" [salv. fallito: %1]").arg(persist_err))));
}

void StrategyDockWidget::on_apply_hot_reload_clicked() {
    if (strategy_host_ == nullptr) {
        return;
    }
    const auto sid = selected_strategy_id();
    if (!sid.has_value()) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Nessuna strategia selezionata."));
        return;
    }
    try {
        const nlohmann::json parsed = nlohmann::json::parse(params_edit_->toPlainText().toStdString());
        std::string err;
        if (!strategy_host_->reload_strategy_params(*sid, parsed, err)) {
            status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
            status_label_->setText(QStringLiteral("Hot-reload rifiutato: %1").arg(QString::fromStdString(err)));
            return;
        }
        editor_strategy_id_ = *sid;
        params_edit_->setPlainText(QString::fromStdString(parsed.dump(2)));
        render_strategies(strategy_host_->list_strategies());
        QString persist_err;
        const bool persisted = auto_persist_strategies(&persist_err);
        status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
        status_label_->setText(
            QStringLiteral("Hot-reload JSON applicato su bot #%1%2.")
                .arg(*sid)
                .arg(persisted ? QStringLiteral(" (salvato su app.json)")
                               : (persist_err.isEmpty() ? QString{} : QStringLiteral(" [salv. fallito: %1]").arg(persist_err))));
    } catch (const std::exception& ex) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("JSON non valido: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void StrategyDockWidget::on_load_params_file_clicked() {
    if (strategy_host_ == nullptr) {
        return;
    }
    const auto sid = selected_strategy_id();
    if (!sid.has_value()) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Seleziona prima un bot dalla tabella."));
        return;
    }
    const auto cur = strategy_host_->find_strategy(*sid);
    if (!cur.has_value()) {
        return;
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Carica Parametri Bot (.set MT5 o .json)"),
        QString(),
        QStringLiteral("Parametri Bot (*.set *.json);;Preset MT5 (*.set);;File JSON (*.json)"));
    if (path.isEmpty()) {
        return;
    }

    const std::filesystem::path fs_path(path.toStdWString());
    const auto load_res = strategy::load_strategy_params_from_file(
        fs_path,
        cur->type_key,
        cur->params_json);
    if (!load_res.ok) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QString::fromStdString(load_res.error));
        return;
    }

    std::string err;
    if (!strategy_host_->reload_strategy_params(*sid, load_res.params, err)) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(
            QStringLiteral("Parametri da %1 rifiutati: %2")
                .arg(QString::fromStdString(fs_path.filename().string()))
                .arg(QString::fromStdString(err)));
        return;
    }

    editor_strategy_id_ = *sid;
    params_edit_->setPlainText(QString::fromStdString(load_res.params.dump(2)));
    render_strategies(strategy_host_->list_strategies());
    QString persist_err;
    const bool persisted = auto_persist_strategies(&persist_err);
    status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Caricati %1 parametri (%2) da %3 + Hot-Reload su bot #%4%5.")
            .arg(load_res.mapped_keys_count)
            .arg(QString::fromStdString(load_res.source_format))
            .arg(QString::fromStdString(fs_path.filename().string()))
            .arg(*sid)
            .arg(persisted ? QStringLiteral(" (salvato su app.json)")
                           : (persist_err.isEmpty() ? QString{} : QStringLiteral(" [salv. fallito: %1]").arg(persist_err))));
}

void StrategyDockWidget::on_export_params_file_clicked() {
    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(params_edit_->toPlainText().toStdString());
    } catch (const std::exception& ex) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Impossibile esportare: JSON non valido (%1)").arg(QString::fromUtf8(ex.what())));
        return;
    }

    const QString save_path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("Esporta Parametri Bot JSON"),
        QStringLiteral("strategy_params.json"),
        QStringLiteral("File JSON (*.json)"));
    if (save_path.isEmpty()) {
        return;
    }
    try {
        strategy::save_strategy_params_to_json_file(std::filesystem::path(save_path.toStdWString()), parsed);
        status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Parametri JSON esportati in %1").arg(save_path));
    } catch (const std::exception& ex) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Errore esportazione JSON: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void StrategyDockWidget::on_select_csv_clicked() {
    if (replay_csv_path_.has_value()) {
        replay_csv_path_.reset();
        csv_btn_->setText(QStringLiteral("CSV..."));
        csv_btn_->setToolTip(QStringLiteral("Carica un CSV tick/M1 reale per il Replay"));
        status_label_->setStyleSheet(QStringLiteral("color: #7CE7FF; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Sorgente Replay ripristinata a serie sintetica."));
        return;
    }

    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Seleziona CSV Tick o Barre M1 per Replay L0-L2"),
        QString(),
        QStringLiteral("CSV Files (*.csv *.txt)"));
    if (path.isEmpty()) {
        return;
    }
    replay_csv_path_ = std::filesystem::path(path.toStdString());
    csv_btn_->setText(QStringLiteral("CSV ON"));
    csv_btn_->setToolTip(QStringLiteral("CSV attivo: %1 (clicca per tornare a Sintetico)").arg(path));
    status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Sorgente Replay CSV impostata: %1")
            .arg(QString::fromStdString(replay_csv_path_->filename().string())));
}

bool StrategyDockWidget::run_replay_internal() {
    core::StrategyId sid = 1u;
    std::string type_key = "ema_atr_breakout";
    std::string sym = "EURUSD";
    market::Timeframe tf = market::Timeframe::M1;
    nlohmann::json default_p;

    if (strategy_host_ != nullptr) {
        if (const auto sel_id = selected_strategy_id(); sel_id.has_value()) {
            if (const auto info = strategy_host_->find_strategy(*sel_id); info.has_value()) {
                sid = info->strategy_id;
                type_key = info->type_key.empty() ? std::string("ema_atr_breakout") : info->type_key;
                sym = info->symbol.empty() ? std::string("EURUSD") : info->symbol;
                tf = info->timeframe;
                default_p = info->params_json;
            }
        }
    }

    nlohmann::json replay_params;
    try {
        const auto txt = params_edit_->toPlainText().trimmed();
        if (!txt.isEmpty()) {
            replay_params = nlohmann::json::parse(txt.toStdString());
        } else if (default_p.is_object()) {
            replay_params = default_p;
        } else if (auto proto = strategy::StrategyFactory::create(type_key, sid)) {
            replay_params = proto->default_params();
        } else {
            replay_params = strategy::EmaAtrStrategy(1u).default_params();
        }
    } catch (const std::exception& ex) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Parametri JSON non validi per Replay: %1").arg(QString::fromUtf8(ex.what())));
        return false;
    }

    bridge::ReplayConfig rc;
    rc.fidelity = static_cast<bridge::ReplayFidelity>(fidelity_combo_->currentData().toInt());
    rc.seed = 42u;
    rc.account = core::AccountKey{"TickmillEU-Replay", 100001};

    const int num_bars = bars_combo_->currentData().toInt();
    double start_price = 1.10000;
    const market::SymbolSpec spec = build_replay_spec(sym, start_price);

    std::vector<protocol::TickMsg> ticks;
    if (replay_csv_path_.has_value()) {
        ticks = bridge::ReplayAdapter::load_ticks_csv(*replay_csv_path_, spec.symbol);
        if (ticks.empty()) {
            ticks = bridge::ReplayAdapter::load_bars_m1_csv_as_ticks(*replay_csv_path_, spec.symbol);
        }
        if (ticks.empty()) {
            status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
            status_label_->setText(QStringLiteral("CSV Replay vuoto o formato non riconosciuto."));
            return false;
        }
    } else {
        const int synth_m1_bars = (tf == market::Timeframe::M1)
                                      ? num_bars
                                      : std::max(num_bars, 250) * static_cast<int>(std::max<std::int64_t>(1, static_cast<std::int64_t>(tf) / 60LL));
        const int capped_m1 = std::min(synth_m1_bars, 3000);
        ticks = bridge::ReplayAdapter::generate_synthetic_trend_ticks(
            spec.symbol, 1764000000000LL, capped_m1, start_price, spec.point);
    }

    auto run_once = [&](std::string& reg_err) -> std::optional<bridge::ReplayReport> {
        bridge::ReplayAdapter adapter(rc, config_);
        adapter.register_symbol_spec(spec);
        strategy::StrategyHost host(adapter.clock(), adapter);
        adapter.set_order_update_callback(
            [&host](const core::AccountKey& acc, const strategy::StrategyOrderUpdate& upd) {
                host.on_order_update(acc, upd);
            });
        auto strat = strategy::StrategyFactory::create(type_key, sid);
        if (!strat) {
            reg_err = "Tipo bot sconosciuto: " + type_key;
            return std::nullopt;
        }
        if (!host.register_strategy(
                std::move(strat),
                rc.account,
                spec.symbol,
                tf,
                replay_params,
                true,
                reg_err)) {
            return std::nullopt;
        }
        return adapter.run_ticks(spec.symbol, tf, ticks, host);
    };

    std::string reg_err;
    const auto r1_opt = run_once(reg_err);
    if (!r1_opt.has_value()) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Parametri Replay non validi: %1").arg(QString::fromStdString(reg_err)));
        return false;
    }
    const auto r2_opt = run_once(reg_err);
    const auto& r1 = *r1_opt;
    const auto& r2 = *r2_opt;
    const bool identical = r2_opt.has_value() &&
                           (r1.deterministic_hash == r2.deterministic_hash) &&
                           (r1.net_pnl == r2.net_pnl);

    const auto pm = analytics::compute_performance_metrics(r1);
    last_report_ = r1;
    last_metrics_ = pm;

    const QString pnl_col = (r1.net_pnl >= 0.0) ? QStringLiteral("#00FFAA") : QStringLiteral("#FF3355");
    set_kpi_card(0, QStringLiteral("%1").arg(r1.net_pnl, 0, 'f', 2), pnl_col);
    set_kpi_card(1, QStringLiteral("%1% / %2").arg(r1.win_rate_pct, 0, 'f', 1).arg(r1.profit_factor, 0, 'f', 2));
    set_kpi_card(2, QStringLiteral("%1%").arg(r1.max_drawdown_pct, 0, 'f', 2), QStringLiteral("#FFB000"));
    set_kpi_card(3, QStringLiteral("%1 / %2").arg(pm.sharpe_ratio, 0, 'f', 2).arg(pm.sqn, 0, 'f', 2));
    set_kpi_card(4, QString::number(pm.sortino_ratio, 'f', 2));
    set_kpi_card(5, QStringLiteral("%1 / %2").arg(pm.max_favorable_excursion, 0, 'f', 1).arg(pm.max_adverse_excursion, 0, 'f', 1));
    set_kpi_card(6, QStringLiteral("%1 / %2").arg(r1.orders_filled).arg(r1.orders_rejected));
    set_kpi_card(
        7,
        QStringLiteral("0x%1").arg(QString::number(r1.deterministic_hash, 16).toUpper().right(8)),
        identical ? QStringLiteral("#00FFAA") : QStringLiteral("#FF3355"));

    status_label_->setStyleSheet(QString::fromLatin1(
        identical ? "color: #00E676; font-size: 8.5pt;" : "color: #FF5252; font-size: 8.5pt;"));
    status_label_->setText(
        QStringLiteral("Replay %1 [%2 %3/%4] (%5 bar): Deals=%6 | Hash=0x%7 (%8)")
            .arg(fidelity_combo_->currentText())
            .arg(QString::fromStdString(type_key))
            .arg(QString::fromStdString(spec.symbol))
            .arg(QString::fromUtf8(market::timeframe_to_string(tf).data(),
                                   static_cast<int>(market::timeframe_to_string(tf).size())))
            .arg(r1.bars_closed)
            .arg(r1.deals.size())
            .arg(QString::number(r1.deterministic_hash, 16).toUpper())
            .arg(identical ? QStringLiteral("BIT-IDENTICO OK") : QStringLiteral("MISMATCH!")));
    return true;
}

void StrategyDockWidget::on_run_replay_verify_clicked() {
    (void)run_replay_internal();
}

void StrategyDockWidget::on_export_html_report_clicked() {
    if (!last_report_.has_value()) {
        if (!run_replay_internal()) {
            return;
        }
    }
    const std::filesystem::path default_dir = config_.logging.directory.empty()
                                                  ? std::filesystem::path("logs")
                                                  : std::filesystem::path(config_.logging.directory);
    const QString default_file = QString::fromStdString((default_dir / "replay_report_m6.html").string());
    const QString save_path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("Salva Report Performance HTML+SVG (M6)"),
        default_file,
        QStringLiteral("HTML Report (*.html *.htm)"));
    if (save_path.isEmpty()) {
        return;
    }

    try {
        analytics::write_html_report(
            std::filesystem::path(save_path.toStdString()),
            "Replay Deterministico " + fidelity_combo_->currentText().toStdString(),
            *last_report_,
            last_metrics_);
        status_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Report HTML+SVG salvato: %1").arg(save_path));
        QDesktopServices::openUrl(QUrl::fromLocalFile(save_path));
    } catch (const std::exception& ex) {
        status_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        status_label_->setText(QStringLiteral("Errore salvataggio HTML: %1").arg(QString::fromUtf8(ex.what())));
    }
}

}  // namespace cpp_terminal::ui
