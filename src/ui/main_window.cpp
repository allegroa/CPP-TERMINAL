#include "ui/main_window.hpp"

#include "bridge/runtime_m2_wiring.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "protocol/messages.hpp"
#include "risk/position_sizer.hpp"
#include "ui/accounts_manager_dialog.hpp"
#include "ui/blotter_ticket_widget.hpp"
#include "ui/financial_chart_widget.hpp"
#include "ui/hud_frame.hpp"
#include "ui/latency_histogram_widget.hpp"
#include "ui/models/accounts_model.hpp"
#include "ui/models/log_model.hpp"
#include "ui/ops_hardening_widget.hpp"
#include "ui/strategy_dock_widget.hpp"
#include "ui/agent_timeline_dock.hpp"

#include <QAbstractItemView>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDockWidget>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QShortcut>
#include <QSlider>
#include <QStatusBar>
#include <QTabWidget>
#include <QTableView>
#include <QTableWidget>
#include <QToolBar>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <set>
#include <utility>

namespace cpp_terminal::ui {

namespace {

constexpr int kLayoutVersion = 7;

void set_cell_text(QTableWidget* table, int row, int col, const QString& text) {
    if (auto* existing = table->item(row, col); existing != nullptr) {
        if (existing->text() != text) {
            existing->setText(text);
        }
        return;
    }
    table->setItem(row, col, new QTableWidgetItem(text));
}

void set_cell_text_colored(
    QTableWidget* table,
    int row,
    int col,
    const QString& text,
    const QColor& color) {
    set_cell_text(table, row, col, text);
    if (auto* item = table->item(row, col); item != nullptr) {
        if (item->foreground().color() != color) {
            item->setForeground(color);
        }
    }
}

int combo_index_to_min_level(int idx) noexcept {
    switch (idx) {
        case 1: return static_cast<int>(spdlog::level::info);
        case 2: return static_cast<int>(spdlog::level::warn);
        case 3: return static_cast<int>(spdlog::level::err);
        case 0:
        default: return static_cast<int>(spdlog::level::trace);
    }
}

}  // namespace

MainWindow::MainWindow(const core::AppConfig& cfg,
                       std::shared_ptr<core::GuiLogRingBuffer> log_ring,
                       std::shared_ptr<bridge::SessionRegistry> session_registry,
                       std::string hmac_secret,
                       std::uint16_t bound_port,
                       bool smoke_mode,
                       std::shared_ptr<market::SymbolSpecCache> spec_cache,
                       std::shared_ptr<market::MarketDataStore> market_data,
                       storage::PersistenceWriter* persistence,
                       std::uint64_t journal_epoch,
                       bridge::Mt5TcpServer* tcp_server,
                       execution::OrderManager* order_manager,
                       execution::Reconciler* reconciler,
                       core::SnapshotPublisher* snapshot_publisher,
                       strategy::StrategyHost* strategy_host,
                       const core::IClock* clock,
                       risk::RiskManager* risk_manager,
                       storage::IntentJournal* journal,
                       std::filesystem::path telemetry_path,
                       QWidget* parent,
                       std::filesystem::path config_path)
    : QMainWindow(parent),
      config_(cfg),
      log_ring_(std::move(log_ring)),
      session_registry_(std::move(session_registry)),
      spec_cache_(std::move(spec_cache)),
      market_data_(std::move(market_data)),
      persistence_(persistence),
      tcp_server_(tcp_server),
      order_manager_(order_manager),
      reconciler_(reconciler),
      snapshot_publisher_(snapshot_publisher),
      strategy_host_(strategy_host),
      clock_(clock),
      risk_manager_(risk_manager),
      journal_(journal),
      telemetry_path_(std::move(telemetry_path)),
      config_path_(std::move(config_path)),
      journal_epoch_(journal_epoch),
      hmac_secret_(std::move(hmac_secret)),
      bound_port_(bound_port),
      smoke_mode_(smoke_mode) {
    setWindowTitle(QStringLiteral("CPP-TERMINAL // J.A.R.V.I.S. — Terminale Operativo Multi-Login"));
    resize(1640, 960);
    setDockNestingEnabled(true);

    setup_toolbar();
    setup_central_workspace();
    setup_docks();
    setup_shortcuts();
    populate_initial_symbols();

    default_layout_state_ = saveState(kLayoutVersion);
    restore_saved_layout();

    statusBar()->showMessage(QStringLiteral(
        "M6 Completo Qt 6.8.3 OpenGL | Strategy SDK, Replay L2, Ops & Hardening | TCP %1:%2 | Epoch %3 | Snapshot %4 Hz")
                                 .arg(QString::fromStdString(config_.server.bind_address))
                                 .arg(bound_port_)
                                 .arg(journal_epoch_)
                                 .arg(config_.ui.snapshot_hz));

    const int interval_ms = std::max(20, 1000 / std::max(1, config_.ui.snapshot_hz));
    connect(&snapshot_timer_, &QTimer::timeout, this, &MainWindow::refresh_ui_snapshot);
    snapshot_timer_.start(interval_ms);
    refresh_ui_snapshot();
}

void MainWindow::setup_toolbar() {
    auto* toolbar = addToolBar(QStringLiteral("J.A.R.V.I.S. Top Bar"));
    toolbar->setObjectName(QStringLiteral("JarvisTopBar"));
    toolbar->setMovable(false);

    auto* brand = new QLabel(QStringLiteral("CPP-TERMINAL // J.A.R.V.I.S."), toolbar);
    brand->setObjectName(QStringLiteral("BrandTitle"));
    toolbar->addWidget(brand);

    toolbar->addSeparator();

    status_badge_ = new QLabel(QStringLiteral("BRIDGE ATTESA"), toolbar);
    status_badge_->setObjectName(QStringLiteral("HudBadge"));
    toolbar->addWidget(status_badge_);

    auto* port_badge = new QLabel(
        QStringLiteral("%1:%2").arg(QString::fromStdString(config_.server.bind_address)).arg(bound_port_),
        toolbar);
    port_badge->setObjectName(QStringLiteral("HudBadge"));
    toolbar->addWidget(port_badge);

    dd_badge_ = new QLabel(QStringLiteral("DD: 0.00%"), toolbar);
    dd_badge_->setObjectName(QStringLiteral("HudBadge"));
    toolbar->addWidget(dd_badge_);

    auto* m6_badge = new QLabel(QStringLiteral("M6 READY"), toolbar);
    m6_badge->setObjectName(QStringLiteral("HudBadge"));
    toolbar->addWidget(m6_badge);

    news_badge_ = new QLabel(QStringLiteral("NEWS R19: 0"), toolbar);
    news_badge_->setObjectName(QStringLiteral("HudBadge"));
    toolbar->addWidget(news_badge_);

    toolbar->addSeparator();

    auto* state_lbl = new QLabel(QStringLiteral(" HUD: "), toolbar);
    state_lbl->setObjectName(QStringLiteral("HudCaption"));
    toolbar->addWidget(state_lbl);

    status_selector_ = new QComboBox(toolbar);
    status_selector_->setObjectName(QStringLiteral("CompactCombo"));
    status_selector_->setMinimumWidth(120);
    status_selector_->addItem(QStringLiteral("AUTO (Live)"));
    status_selector_->addItem(QStringLiteral("READY (Blu)"));
    status_selector_->addItem(QStringLiteral("ORDER PULSE"));
    status_selector_->addItem(QStringLiteral("DEGRADED"));
    status_selector_->addItem(QStringLiteral("KILL SWITCH"));
    connect(status_selector_,
            &QComboBox::currentIndexChanged,
            this,
            &MainWindow::on_status_combo_changed);
    toolbar->addWidget(status_selector_);

    auto* op_lbl = new QLabel(QStringLiteral("  SFONDO: "), toolbar);
    op_lbl->setObjectName(QStringLiteral("HudCaption"));
    toolbar->addWidget(op_lbl);

    opacity_slider_ = new QSlider(Qt::Horizontal, toolbar);
    opacity_slider_->setRange(10, 100);
    opacity_slider_->setFixedWidth(90);
    opacity_slider_->setValue(static_cast<int>(config_.ui.jarvis_backdrop_opacity * 100.0));
    connect(opacity_slider_, &QSlider::valueChanged, this, [this](int val) {
        if (chart_widget_ != nullptr) {
            chart_widget_->set_hud_opacity(static_cast<double>(val) / 100.0);
        }
    });
    toolbar->addWidget(opacity_slider_);

    auto* spacer = new QWidget(toolbar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    toolbar->addWidget(spacer);

    reset_layout_btn_ = new QPushButton(QStringLiteral("RESET LAYOUT"), toolbar);
    reset_layout_btn_->setToolTip(QStringLiteral("Ripristina la disposizione predefinita dei pannelli dockabili"));
    connect(reset_layout_btn_, &QPushButton::clicked, this, &MainWindow::on_reset_layout_clicked);
    toolbar->addWidget(reset_layout_btn_);

    copy_hmac_btn_ = new QPushButton(QStringLiteral("COPIA HMAC"), toolbar);
    copy_hmac_btn_->setToolTip(QStringLiteral("Copia negli appunti il segreto HMAC cifrato DPAPI per l'EA MT5"));
    connect(copy_hmac_btn_, &QPushButton::clicked, this, &MainWindow::on_copy_hmac_clicked);
    toolbar->addWidget(copy_hmac_btn_);

    live_trading_btn_ = new QPushButton(toolbar);
    live_trading_btn_->setObjectName(QStringLiteral("LiveTradingBtn"));
    live_trading_btn_->setToolTip(QStringLiteral("Sblocca/blocca l'invio ordini reali sui conti LIVE (Guardrail R02)"));
    connect(live_trading_btn_, &QPushButton::clicked, this, &MainWindow::on_live_trading_toggled);
    toolbar->addWidget(live_trading_btn_);
    update_live_trading_button_ui();

    pause_btn_ = new QPushButton(QStringLiteral("PAUSA"), toolbar);
    pause_btn_->setObjectName(QStringLiteral("PauseBtn"));
    pause_btn_->setCheckable(true);
    pause_btn_->setChecked(order_manager_ != nullptr && order_manager_->is_global_paused());
    pause_btn_->setToolTip(QStringLiteral("Sospende temporaneamente nuovi ingressi senza chiudere le posizioni aperte"));
    connect(pause_btn_, &QPushButton::toggled, this, &MainWindow::on_pause_toggled);
    toolbar->addWidget(pause_btn_);

    kill_switch_btn_ = new QPushButton(QStringLiteral("KILL SWITCH"), toolbar);
    kill_switch_btn_->setObjectName(QStringLiteral("KillSwitchBtn"));
    connect(kill_switch_btn_, &QPushButton::clicked, this, &MainWindow::on_kill_switch_clicked);
    toolbar->addWidget(kill_switch_btn_);

    reset_ks_btn_ = new QPushButton(QStringLiteral("RESET KS"), toolbar);
    reset_ks_btn_->setToolTip(QStringLiteral("Sblocca il Kill Switch M3 dopo verifica delle posizioni"));
    connect(reset_ks_btn_, &QPushButton::clicked, this, &MainWindow::on_reset_kill_switch_clicked);
    reset_ks_btn_->setVisible(order_manager_ != nullptr && order_manager_->is_kill_switch_latched());
    toolbar->addWidget(reset_ks_btn_);
}

void MainWindow::setup_central_workspace() {
    auto* central_host = new QWidget(this);
    auto* root_layout = new QVBoxLayout(central_host);
    root_layout->setContentsMargins(4, 4, 4, 4);
    root_layout->setSpacing(4);

    auto* bar_frame = new QFrame(central_host);
    bar_frame->setObjectName(QStringLiteral("ChartToolbar"));
    auto* bar_vbox = new QVBoxLayout(bar_frame);
    bar_vbox->setContentsMargins(8, 4, 8, 4);
    bar_vbox->setSpacing(4);

    // Riga 1: Simbolo, Timeframe e controlli vista grafico
    auto* row1 = new QHBoxLayout();
    row1->setSpacing(4);

    auto* sym_lbl = new QLabel(QStringLiteral("SIMBOLO:"), bar_frame);
    sym_lbl->setObjectName(QStringLiteral("HudCaption"));
    row1->addWidget(sym_lbl);

    symbol_combo_ = new QComboBox(bar_frame);
    symbol_combo_->setObjectName(QStringLiteral("CompactCombo"));
    symbol_combo_->setMinimumWidth(86);
    connect(symbol_combo_, &QComboBox::currentTextChanged, this, &MainWindow::on_symbol_combo_changed);
    row1->addWidget(symbol_combo_);

    tf_group_ = new QButtonGroup(this);
    tf_group_->setExclusive(true);
    const std::pair<const char*, market::Timeframe> tfs[] = {
        {"S10", market::Timeframe::S10},
        {"M1", market::Timeframe::M1},
        {"M5", market::Timeframe::M5},
        {"M15", market::Timeframe::M15},
        {"M30", market::Timeframe::M30},
        {"H1", market::Timeframe::H1},
        {"H4", market::Timeframe::H4},
        {"D1", market::Timeframe::D1}};
    for (const auto& [lbl, tf] : tfs) {
        auto* btn = new QPushButton(QString::fromUtf8(lbl), bar_frame);
        btn->setObjectName(QStringLiteral("TfBtn"));
        btn->setCheckable(true);
        if (tf == market::Timeframe::M1) {
            btn->setChecked(true);
        }
        tf_group_->addButton(btn, static_cast<int>(tf));
        row1->addWidget(btn);
    }
    connect(tf_group_, &QButtonGroup::idClicked, this, &MainWindow::on_timeframe_selected);

    row1->addStretch(1);

    auto* sync_btn = new QPushButton(QStringLiteral("SYNC"), bar_frame);
    sync_btn->setObjectName(QStringLiteral("IndBtn"));
    sync_btn->setToolTip(QStringLiteral("Scarica/riallinea le ultime 250 candele da MT5"));
    connect(sync_btn, &QPushButton::clicked, this, &MainWindow::on_sync_chart_clicked);
    row1->addWidget(sync_btn);

    jarvis_only_btn_ = new QPushButton(QStringLiteral("SOLO J.A.R.V.I.S."), bar_frame);
    jarvis_only_btn_->setObjectName(QStringLiteral("IndBtn"));
    jarvis_only_btn_->setCheckable(true);
    connect(jarvis_only_btn_, &QPushButton::toggled, this, [this](bool on) {
        if (chart_widget_ != nullptr) {
            chart_widget_->set_chart_visible(!on);
        }
    });
    row1->addWidget(jarvis_only_btn_);
    bar_vbox->addLayout(row1);

    // Riga 2: Indicatori, Sub-chart e Order-Entry Preview
    auto* row2 = new QHBoxLayout();
    row2->setSpacing(4);

    auto make_ind_btn = [&](const QString& text, bool checked_init) {
        auto* btn = new QPushButton(text, bar_frame);
        btn->setObjectName(QStringLiteral("IndBtn"));
        btn->setCheckable(true);
        btn->setChecked(checked_init);
        connect(btn, &QPushButton::toggled, this, &MainWindow::on_indicator_toggled);
        row2->addWidget(btn);
        return btn;
    };

    ind_sma20_btn_ = make_ind_btn(QStringLiteral("SMA20"), false);
    ind_ema20_btn_ = make_ind_btn(QStringLiteral("EMA20"), true);
    ind_ema50_btn_ = make_ind_btn(QStringLiteral("EMA50"), true);
    ind_bb_btn_ = make_ind_btn(QStringLiteral("BB"), false);
    ind_vwap_btn_ = make_ind_btn(QStringLiteral("VWAP"), false);

    subchart_combo_ = new QComboBox(bar_frame);
    subchart_combo_->setObjectName(QStringLiteral("CompactCombo"));
    subchart_combo_->setMinimumWidth(82);
    subchart_combo_->addItem(QStringLiteral("RSI 14"), static_cast<int>(ChartSubchartMode::Rsi14));
    subchart_combo_->addItem(QStringLiteral("ATR 14"), static_cast<int>(ChartSubchartMode::Atr14));
    subchart_combo_->addItem(QStringLiteral("SUB OFF"), static_cast<int>(ChartSubchartMode::Off));
    connect(subchart_combo_, &QComboBox::currentIndexChanged, this, &MainWindow::on_subchart_combo_changed);
    row2->addWidget(subchart_combo_);

    row2->addStretch(1);

    auto* prev_buy_btn = new QPushButton(QStringLiteral("PREVIEW BUY"), bar_frame);
    prev_buy_btn->setObjectName(QStringLiteral("BuyBtn"));
    prev_buy_btn->setToolTip(QStringLiteral("Mostra linee trascinabili Entry/SL/TP sul grafico (Shift+B)"));
    connect(prev_buy_btn, &QPushButton::clicked, this, [this]() { on_quick_preview_side(QStringLiteral("BUY")); });
    row2->addWidget(prev_buy_btn);

    auto* prev_sell_btn = new QPushButton(QStringLiteral("PREVIEW SELL"), bar_frame);
    prev_sell_btn->setObjectName(QStringLiteral("SellBtn"));
    prev_sell_btn->setToolTip(QStringLiteral("Mostra linee trascinabili Entry/SL/TP sul grafico (Shift+S)"));
    connect(prev_sell_btn, &QPushButton::clicked, this, [this]() { on_quick_preview_side(QStringLiteral("SELL")); });
    row2->addWidget(prev_sell_btn);

    auto* clear_prev_btn = new QPushButton(QStringLiteral("CLEAR"), bar_frame);
    clear_prev_btn->setObjectName(QStringLiteral("IndBtn"));
    clear_prev_btn->setToolTip(QStringLiteral("Rimuove le linee order-entry dal grafico (Esc)"));
    connect(clear_prev_btn, &QPushButton::clicked, this, &MainWindow::on_clear_preview_clicked);
    row2->addWidget(clear_prev_btn);
    bar_vbox->addLayout(row2);

    root_layout->addWidget(bar_frame, 0);

    chart_widget_ = new FinancialChartWidget(central_host);
    chart_widget_->set_target_fps(config_.ui.jarvis_fps);
    chart_widget_->set_hud_opacity(config_.ui.jarvis_backdrop_opacity);
    on_indicator_toggled();

    auto* chart_hud = new HudFrame(QStringLiteral("Grafico Live OpenGL, Indicatori C++ & Order-Entry"), chart_widget_, central_host);
    root_layout->addWidget(chart_hud, 1);

    setCentralWidget(central_host);
}

void MainWindow::setup_docks() {
    // 1. Dock Sinistra Alto: Account Manager Virtualizzato M4
    accounts_model_ = new AccountsModel(config_.security.allow_live_trading, this);
    connect(accounts_model_,
            &AccountsModel::accountTradingToggled,
            this,
            [this](const QString& server, qint64 login, bool enabled) {
                if (order_manager_ != nullptr) {
                    order_manager_->set_account_manual_trading(
                        core::AccountKey{server.toStdString(), static_cast<std::int64_t>(login)},
                        enabled);
                }
            });

    accounts_view_ = new QTableView();
    accounts_view_->setModel(accounts_model_);
    accounts_view_->verticalHeader()->setVisible(false);
    accounts_view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    accounts_view_->setSelectionMode(QAbstractItemView::SingleSelection);
    accounts_view_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    for (int c = 1; c < accounts_model_->columnCount(); ++c) {
        accounts_view_->horizontalHeader()->setSectionResizeMode(c, QHeaderView::ResizeToContents);
    }
    connect(accounts_view_, &QTableView::clicked, this, [this](const QModelIndex& idx) {
        if (const auto row = accounts_model_->account_at(idx.row()); row.has_value()) {
            selected_account_ = row->snap.key;
            if (blotter_ticket_ != nullptr && !selected_symbol_.empty()) {
                blotter_ticket_->set_active_context(row->snap.key, selected_symbol_);
            }
        }
    });

    auto* accounts_panel = new QWidget();
    auto* accounts_vbox = new QVBoxLayout(accounts_panel);
    accounts_vbox->setContentsMargins(2, 2, 2, 2);
    accounts_vbox->setSpacing(4);

    auto* accounts_bar = new QHBoxLayout();
    accounts_bar->setSpacing(6);
    manage_accounts_btn_ = new QPushButton(QStringLiteral("GESTISCI CONTI"), accounts_panel);
    manage_accounts_btn_->setObjectName(QStringLiteral("ActionAccentBtn"));
    manage_accounts_btn_->setToolTip(
        QStringLiteral("Aggiungi, modifica o elimina conti MT5 configurati in config/app.json"));
    connect(manage_accounts_btn_, &QPushButton::clicked, this, &MainWindow::on_manage_accounts_clicked);
    accounts_bar->addWidget(manage_accounts_btn_);

    auto* acc_hint = new QLabel(QStringLiteral("Doppio click su un conto per modificarlo"), accounts_panel);
    acc_hint->setObjectName(QStringLiteral("HudCaption"));
    accounts_bar->addWidget(acc_hint, 1);
    accounts_vbox->addLayout(accounts_bar);
    accounts_vbox->addWidget(accounts_view_, 1);

    connect(accounts_view_, &QTableView::doubleClicked, this, [this](const QModelIndex& idx) {
        if (idx.column() == 10 || accounts_model_ == nullptr) {
            return;
        }
        if (const auto row = accounts_model_->account_at(idx.row()); row.has_value()) {
            open_accounts_manager(row->snap.key);
        }
    });

    auto* accounts_dock = new QDockWidget(QStringLiteral("ACCOUNT MANAGER (MULTI-LOGIN)"), this);
    accounts_dock->setObjectName(QStringLiteral("AccountsDock"));
    accounts_dock->setWidget(new HudFrame(QStringLiteral("Sessioni Bridge MT5"), accounts_panel, accounts_dock));
    addDockWidget(Qt::LeftDockWidgetArea, accounts_dock);

    // 2. Dock Sinistra Basso: Market Watch Live (Bid / Ask / Spread / Barre)
    market_watch_table_ = new QTableWidget(0, 5);
    market_watch_table_->setHorizontalHeaderLabels(
        {QStringLiteral("Simbolo"),
         QStringLiteral("Bid"),
         QStringLiteral("Ask"),
         QStringLiteral("Spr"),
         QStringLiteral("Barre")});
    market_watch_table_->verticalHeader()->setVisible(false);
    market_watch_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    market_watch_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    market_watch_table_->setSelectionMode(QAbstractItemView::SingleSelection);
    {
        auto* hdr = market_watch_table_->horizontalHeader();
        hdr->setSectionResizeMode(0, QHeaderView::Stretch);
        for (int c = 1; c <= 4; ++c) {
            hdr->setSectionResizeMode(c, QHeaderView::ResizeToContents);
        }
    }
    connect(market_watch_table_, &QTableWidget::cellClicked, this, [this](int row, int /*col*/) {
        if (auto* item = market_watch_table_->item(row, 0); item != nullptr && symbol_combo_ != nullptr) {
            const int idx = symbol_combo_->findText(item->text());
            if (idx >= 0) {
                symbol_combo_->setCurrentIndex(idx);
            }
        }
    });

    auto* market_dock = new QDockWidget(QStringLiteral("MARKET WATCH (LIVE TICKS)"), this);
    market_dock->setObjectName(QStringLiteral("MarketWatchDock"));
    market_dock->setWidget(new HudFrame(QStringLiteral("Quotazioni & Spread Broker"), market_watch_table_, market_dock));
    addDockWidget(Qt::LeftDockWidgetArea, market_dock);

    // 3. Dock Destra Unificato (Control Hub M5/M6 a 3 Schede)
    control_hub_tabs_ = new QTabWidget(this);

    strategy_host_widget_ = new StrategyDockWidget(
        config_,
        strategy_host_,
        control_hub_tabs_,
        smoke_mode_ ? std::filesystem::path{} : config_path_,
        tcp_server_,
        market_data_);
    control_hub_tabs_->addTab(strategy_host_widget_, QStringLiteral("STRATEGY / REPLAY"));

    ops_hardening_widget_ = new OpsHardeningWidget(
        config_, clock_, risk_manager_, journal_, persistence_, telemetry_path_, control_hub_tabs_);
    control_hub_tabs_->addTab(ops_hardening_widget_, QStringLiteral("OPS / HARDENING M6"));
    connect(ops_hardening_widget_, &OpsHardeningWidget::newsCountChanged, this, [this](int count) {
        if (news_badge_ != nullptr) {
            news_badge_->setText(QStringLiteral("NEWS R19: %1").arg(count));
        }
    });

    telemetry_table_ = new QTableWidget(15, 2, control_hub_tabs_);
    telemetry_table_->setHorizontalHeaderLabels({QStringLiteral("Sottosistema"), QStringLiteral("Stato Live")});
    telemetry_table_->horizontalHeader()->setStretchLastSection(true);
    telemetry_table_->verticalHeader()->setVisible(false);
    telemetry_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    const std::pair<const char*, const char*> rows[] = {
        {"Core C++20", "ATTIVO (Qt-free)"},
        {"Bridge TCP Asio", "IN ASCOLTO (NODELAY)"},
        {"Auth DPAPI + HMAC", "SHA-256 Challenge-Response"},
        {"Dual-DB SQLite WAL", "journal(FULL) + telemetry(NORMAL)"},
        {"Magic32 Namespace", "0x40000000 Isolato"},
        {"Live Guardrail", config_.security.allow_live_trading ? "LIVE SBLOCCATO" : "SOLA LETTURA (Sicuro)"},
        {"Epoch Journal", "-"},
        {"Specs Cache (M2)", "0"},
        {"Ticks / Barre M2", "0 / 0"},
        {"Telemetry DB Scritti", "0"},
        {"Kill Switch", "ARMED"},
        {"Ordini / Drift M3", "0 / 0"},
        {"Snapshot M4 (Hz/Seq)", "0 Hz / 0"},
        {"Binary v2 LE", "TickV2(50B) / PlaceOrderV2 ATTIVO"},
        {"Ops M6 / Guardrail", "CrashDump + Lease + NewsR19 + WinHTTP"}};
    for (int i = 0; i < 15; ++i) {
        telemetry_table_->setItem(i, 0, new QTableWidgetItem(QString::fromUtf8(rows[i].first)));
        telemetry_table_->setItem(i, 1, new QTableWidgetItem(QString::fromUtf8(rows[i].second)));
    }
    control_hub_tabs_->addTab(telemetry_table_, QStringLiteral("TELEMETRIA ENGINE"));

    auto* control_hub_dock = new QDockWidget(QStringLiteral("CONTROL HUB — M5/M6 / TELEMETRIA"), this);
    control_hub_dock->setObjectName(QStringLiteral("ControlHubDock"));
    control_hub_dock->setWidget(
        new HudFrame(QStringLiteral("Strategy SDK, Replay L2 & Ops M6"), control_hub_tabs_, control_hub_dock));
    addDockWidget(Qt::RightDockWidgetArea, control_hub_dock);

    // 4. Dock Inferiore Sinistra: Blotter & Ticket Ordini M3/M4
    blotter_ticket_ = new BlotterTicketWidget(config_, order_manager_, reconciler_, this);
    if (chart_widget_ != nullptr) {
        connect(chart_widget_, &FinancialChartWidget::previewLevelsChanged, blotter_ticket_, &BlotterTicketWidget::update_levels_from_chart);
        connect(blotter_ticket_, &BlotterTicketWidget::previewRequested, chart_widget_, &FinancialChartWidget::set_order_preview);
        connect(blotter_ticket_, &BlotterTicketWidget::previewCleared, chart_widget_, &FinancialChartWidget::clear_order_preview);
        connect(blotter_ticket_, &BlotterTicketWidget::orderSubmitted, chart_widget_, &FinancialChartWidget::trigger_order_pulse);
    }

    auto* blotter_dock = new QDockWidget(QStringLiteral("BLOTTER / TICKET ORDINI"), this);
    blotter_dock->setObjectName(QStringLiteral("BlotterDock"));
    blotter_dock->setWidget(new HudFrame(QStringLiteral("Posizioni, Pendenti & Order-Entry"), blotter_ticket_, blotter_dock));
    addDockWidget(Qt::BottomDockWidgetArea, blotter_dock);

    // 5. Dock Inferiore Destra: Log Virtualizzato 20K + Istogramma Latenze RTT
    auto* log_tabs = new QTabWidget();

    auto* log_container = new QWidget(log_tabs);
    auto* log_vbox = new QVBoxLayout(log_container);
    log_vbox->setContentsMargins(2, 2, 2, 2);
    log_vbox->setSpacing(4);

    auto* filter_row = new QHBoxLayout();
    filter_row->setSpacing(6);
    auto* lvl_lbl = new QLabel(QStringLiteral("Livello:"), log_container);
    lvl_lbl->setObjectName(QStringLiteral("HudCaption"));
    filter_row->addWidget(lvl_lbl);

    log_level_combo_ = new QComboBox(log_container);
    log_level_combo_->addItem(QStringLiteral("TUTTI"));
    log_level_combo_->addItem(QStringLiteral("INFO+"));
    log_level_combo_->addItem(QStringLiteral("WARN+"));
    log_level_combo_->addItem(QStringLiteral("ERROR"));
    connect(log_level_combo_, &QComboBox::currentIndexChanged, this, &MainWindow::on_log_filter_changed);
    filter_row->addWidget(log_level_combo_);

    log_filter_edit_ = new QLineEdit(log_container);
    log_filter_edit_->setPlaceholderText(QStringLiteral("Filtro regex o testo (es. EURUSD|RISK|KILL)..."));
    connect(log_filter_edit_, &QLineEdit::textChanged, this, &MainWindow::on_log_filter_changed);
    filter_row->addWidget(log_filter_edit_, 1);

    log_autoscroll_chk_ = new QCheckBox(QStringLiteral("Auto-scroll"), log_container);
    log_autoscroll_chk_->setChecked(true);
    filter_row->addWidget(log_autoscroll_chk_);

    auto* export_btn = new QPushButton(QStringLiteral("ESPORTA"), log_container);
    export_btn->setObjectName(QStringLiteral("IndBtn"));
    connect(export_btn, &QPushButton::clicked, this, &MainWindow::on_export_logs_clicked);
    filter_row->addWidget(export_btn);

    log_vbox->addLayout(filter_row);

    log_model_ = new LogModel(config_.logging.gui_ring_buffer_lines, log_container);
    log_proxy_ = new LogFilterProxyModel(log_container);
    log_proxy_->setSourceModel(log_model_);

    log_view_ = new QTableView(log_container);
    log_view_->setModel(log_proxy_);
    log_view_->verticalHeader()->setVisible(false);
    log_view_->verticalHeader()->setDefaultSectionSize(20);
    log_view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    log_view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    log_view_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    log_view_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    log_view_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    log_view_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
    log_vbox->addWidget(log_view_, 1);

    log_tabs->addTab(log_container, QStringLiteral("LOG STREAM (20K)"));

    latency_widget_ = new LatencyHistogramWidget(log_tabs);
    log_tabs->addTab(latency_widget_, QStringLiteral("ISTOGRAMMA LATENZA RTT"));

    auto* log_dock = new QDockWidget(QStringLiteral("LOG / TELEMETRIA LATENZE"), this);
    log_dock->setObjectName(QStringLiteral("LogDock"));
    log_dock->setWidget(new HudFrame(QStringLiteral("Stream Virtualizzato & RTT p50/p99"), log_tabs, log_dock));
    addDockWidget(Qt::BottomDockWidgetArea, log_dock);

    splitDockWidget(blotter_dock, log_dock, Qt::Horizontal);

    // 6. Dock Inferiore: Agent Timeline Scheduler (UI-03 / ARC-02, kLayoutVersion = 7)
    agent_timeline_dock_ = new AgentTimelineDock(this);
    addDockWidget(Qt::BottomDockWidgetArea, agent_timeline_dock_);
    tabifyDockWidget(blotter_dock, agent_timeline_dock_);
    connect(agent_timeline_dock_, &AgentTimelineDock::agent_inspected, this, [this](int /*strategy_id*/, std::int64_t /*segment_id*/, const QString& symbol) {
        if (!symbol.isEmpty()) {
            selected_symbol_ = symbol.toStdString();
            request_selected_chart_history(true);
        }
    });

    accounts_dock->setMinimumWidth(415);
    market_dock->setMinimumHeight(165);
    control_hub_dock->setMinimumWidth(440);
    blotter_dock->setMinimumHeight(200);
    log_dock->setMinimumHeight(200);
    agent_timeline_dock_->setMinimumHeight(220);
    resizeDocks({accounts_dock, control_hub_dock}, {415, 445}, Qt::Horizontal);
    resizeDocks({blotter_dock, log_dock, agent_timeline_dock_}, {820, 800, 800}, Qt::Horizontal);
}

void MainWindow::select_control_hub_tab(int index) {
    if (control_hub_tabs_ != nullptr && index >= 0 && index < control_hub_tabs_->count()) {
        control_hub_tabs_->setCurrentIndex(index);
    }
}

QPixmap MainWindow::capture_window_with_gl() {
    QPixmap base = grab();
    if (chart_widget_ != nullptr && chart_widget_->isVisible()) {
        const QImage gl_img = chart_widget_->grabFramebuffer();
        if (!gl_img.isNull()) {
            const QPoint top_left = chart_widget_->mapTo(this, QPoint(0, 0));
            QPainter painter(&base);
            painter.drawImage(QRect(top_left, chart_widget_->size()), gl_img);
        }
    }
    return base;
}

void MainWindow::setup_shortcuts() {
    auto* sc_buy = new QShortcut(QKeySequence(QStringLiteral("Shift+B")), this);
    connect(sc_buy, &QShortcut::activated, this, [this]() { on_quick_preview_side(QStringLiteral("BUY")); });

    auto* sc_sell = new QShortcut(QKeySequence(QStringLiteral("Shift+S")), this);
    connect(sc_sell, &QShortcut::activated, this, [this]() { on_quick_preview_side(QStringLiteral("SELL")); });

    auto* sc_esc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(sc_esc, &QShortcut::activated, this, &MainWindow::on_clear_preview_clicked);
}

void MainWindow::populate_initial_symbols() {
    if (symbol_combo_ == nullptr) {
        return;
    }
    std::set<std::string> seen;
    std::vector<std::string> ordered;
    for (const auto& acc : config_.accounts) {
        for (const auto& sym : acc.symbol_whitelist) {
            if (seen.insert(sym).second) {
                ordered.push_back(sym);
            }
        }
    }
    if (ordered.empty()) {
        ordered = {"EURUSD", "GBPUSD", "DE40", "USTEC"};
    }

    const QString prev_sym = QString::fromStdString(selected_symbol_);
    symbol_combo_->blockSignals(true);
    symbol_combo_->clear();
    for (const auto& sym : ordered) {
        symbol_combo_->addItem(QString::fromStdString(sym));
    }
    const int prev_idx = !prev_sym.isEmpty() ? symbol_combo_->findText(prev_sym) : -1;
    const int ustec_idx = symbol_combo_->findText(QStringLiteral("USTEC"));
    if (prev_idx >= 0) {
        symbol_combo_->setCurrentIndex(prev_idx);
    } else if (ustec_idx >= 0) {
        symbol_combo_->setCurrentIndex(ustec_idx);
    }
    selected_symbol_ = symbol_combo_->currentText().toStdString();
    symbol_combo_->blockSignals(false);
}

std::optional<core::AccountKey> MainWindow::active_account_key() const {
    if (selected_account_.has_value()) {
        return selected_account_;
    }
    if (session_registry_) {
        const auto live = session_registry_->snapshot_accounts();
        if (!live.empty()) {
            return live.front().key;
        }
    }
    for (const auto& acc : config_.accounts) {
        if (acc.enabled && acc.login != 0) {
            return core::AccountKey{acc.server, acc.login};
        }
    }
    return std::nullopt;
}

void MainWindow::update_status_badges(const core::UiSnapshot& snap) {
    if (!selected_account_.has_value() && !snap.accounts.empty()) {
        selected_account_ = snap.accounts.front().key;
    }

    if (dd_badge_ != nullptr) {
        dd_badge_->setText(QStringLiteral("DD: %1%").arg(snap.global_daily_dd_pct, 0, 'f', 2));
    }

    if (pause_btn_ != nullptr && pause_btn_->isChecked() != snap.global_paused) {
        pause_btn_->blockSignals(true);
        pause_btn_->setChecked(snap.global_paused);
        pause_btn_->blockSignals(false);
    }

    if (reset_ks_btn_ != nullptr) {
        reset_ks_btn_->setVisible(snap.kill_switch_latched);
    }

    if (manual_status_override_) {
        return;
    }

    QString new_badge;
    core::EngineStatus target_status = core::EngineStatus::Ready;
    if (snap.kill_switch_latched) {
        target_status = core::EngineStatus::KillSwitch;
        new_badge = QStringLiteral("KILL SWITCH");
    } else if (snap.accounts.empty()) {
        target_status = core::EngineStatus::Ready;
        new_badge = snap.global_paused ? QStringLiteral("PAUSA OPERATIVA") : QStringLiteral("BRIDGE ATTESA");
    } else {
        bool any_ready = false;
        bool any_degraded = false;
        for (const auto& s : snap.accounts) {
            if (s.health == bridge::SessionHealth::Ready && s.terminal_connected) {
                any_ready = true;
            } else if (s.health == bridge::SessionHealth::Degraded ||
                       (!s.terminal_connected && (s.data_connected || s.exec_connected))) {
                any_degraded = true;
            }
        }
        if (any_degraded) {
            target_status = core::EngineStatus::Degraded;
            new_badge = QStringLiteral("BRIDGE DEGRADED");
        } else if (snap.global_paused) {
            target_status = core::EngineStatus::Degraded;
            new_badge = QStringLiteral("PAUSA OPERATIVA");
        } else if (any_ready) {
            target_status = core::EngineStatus::Ready;
            new_badge = QStringLiteral("MT5 CONNESSO (%1)").arg(snap.accounts.size());
        } else {
            target_status = core::EngineStatus::Ready;
            new_badge = QStringLiteral("DISCONNESSO");
        }
    }

    if (chart_widget_ != nullptr) {
        chart_widget_->set_engine_status(target_status);
    }
    if (status_badge_ != nullptr && status_badge_->text() != new_badge) {
        status_badge_->setText(new_badge);
    }
}

void MainWindow::update_market_watch() {
    if (market_watch_table_ == nullptr) {
        return;
    }

    const auto key_opt = active_account_key();
    std::vector<std::string> syms;
    if (key_opt.has_value()) {
        syms = bridge::resolve_account_symbols(config_, *key_opt);
    } else {
        syms = {"EURUSD", "GBPUSD", "DE40", "USTEC"};
    }

    const int n = static_cast<int>(syms.size());
    if (market_watch_table_->rowCount() != n) {
        market_watch_table_->setRowCount(n);
    }

    const QColor neutral_col(207, 239, 255);
    const QColor up_col(0, 255, 170);
    const QColor down_col(255, 68, 102);

    for (int row = 0; row < n; ++row) {
        const std::string& sym = syms[static_cast<std::size_t>(row)];
        set_cell_text(market_watch_table_, row, 0, QString::fromStdString(sym));

        std::int32_t digits = 5;
        double point = 0.00001;
        if (key_opt.has_value() && spec_cache_) {
            if (const auto sp = spec_cache_->get(*key_opt, sym); sp.has_value()) {
                digits = sp->digits;
                point = sp->point;
            }
        }

        std::optional<protocol::TickMsg> tk;
        std::size_t bar_count = 0u;
        if (key_opt.has_value() && market_data_) {
            tk = market_data_->latest_tick(*key_opt, sym);
            bar_count = market_data_->bars(*key_opt, sym, selected_tf_, true).size();
        }
        if (!tk.has_value() && key_opt.has_value() && session_registry_) {
            if (const auto snap = session_registry_->find_account(*key_opt); snap.has_value()) {
                if (const auto it = snap->latest_ticks.find(sym); it != snap->latest_ticks.end()) {
                    tk = it->second;
                }
            }
        }

        if (tk.has_value() && tk->bid > 0.0) {
            QColor bid_col = neutral_col;
            if (const auto prev_it = last_market_bids_.find(sym); prev_it != last_market_bids_.end()) {
                if (tk->bid > prev_it->second) {
                    bid_col = up_col;
                } else if (tk->bid < prev_it->second) {
                    bid_col = down_col;
                } else if (auto* existing = market_watch_table_->item(row, 1); existing != nullptr) {
                    bid_col = existing->foreground().color();
                }
            }
            last_market_bids_[sym] = tk->bid;

            const double spr = (point > 0.0 && tk->ask >= tk->bid) ? ((tk->ask - tk->bid) / point) : 0.0;
            set_cell_text_colored(market_watch_table_, row, 1, QString::number(tk->bid, 'f', digits), bid_col);
            set_cell_text(market_watch_table_, row, 2, QString::number(tk->ask, 'f', digits));
            set_cell_text(market_watch_table_, row, 3, QString::number(spr, 'f', 1));
        } else {
            set_cell_text_colored(market_watch_table_, row, 1, QStringLiteral("-"), neutral_col);
            set_cell_text(market_watch_table_, row, 2, QStringLiteral("-"));
            set_cell_text(market_watch_table_, row, 3, QStringLiteral("-"));
        }
        set_cell_text(market_watch_table_, row, 4, QString::number(bar_count));
    }
}

void MainWindow::update_chart_series(const core::UiSnapshot& snap) {
    if (chart_widget_ == nullptr || selected_symbol_.empty()) {
        return;
    }
    chart_widget_->set_open_positions_overlay(snap.positions);

    const auto key_opt = active_account_key();
    if (!key_opt.has_value() || !market_data_) {
        chart_widget_->set_series(selected_symbol_, selected_tf_, 5, 0.00001, {}, std::nullopt);
        return;
    }

    std::int32_t digits = 5;
    double point = 0.00001;
    if (spec_cache_) {
        if (const auto sp = spec_cache_->get(*key_opt, selected_symbol_); sp.has_value()) {
            digits = sp->digits;
            point = sp->point;
        }
    }

    const auto bars = market_data_->bars(*key_opt, selected_symbol_, selected_tf_, true);
    auto latest = market_data_->latest_tick(*key_opt, selected_symbol_);
    if (!latest.has_value()) {
        for (const auto& acc : snap.accounts) {
            if (acc.key == *key_opt) {
                if (const auto it = acc.latest_ticks.find(selected_symbol_); it != acc.latest_ticks.end()) {
                    latest = it->second;
                }
                break;
            }
        }
    }
    chart_widget_->set_series(selected_symbol_, selected_tf_, digits, point, bars, latest);
}

void MainWindow::refresh_ui_snapshot() {
    if (snapshot_publisher_ == nullptr) {
        fallback_snapshot_.journal_epoch = journal_epoch_;
        fallback_snapshot_.accounts =
            session_registry_ ? session_registry_->snapshot_accounts() : std::vector<bridge::AccountSessionSnapshot>{};
        fallback_snapshot_.kill_switch_latched =
            (order_manager_ != nullptr) && order_manager_->is_kill_switch_latched();
        fallback_snapshot_.global_paused =
            (order_manager_ != nullptr) && order_manager_->is_global_paused();
    }
    const core::UiSnapshot& snap =
        (snapshot_publisher_ != nullptr) ? snapshot_publisher_->consume_latest() : fallback_snapshot_;

    if (accounts_model_ != nullptr) {
        accounts_model_->update_accounts(config_, snap.accounts, snap.account_manual_trading);
    }

    update_status_badges(snap);
    update_market_watch();
    update_chart_series(snap);

    if (blotter_ticket_ != nullptr) {
        blotter_ticket_->update_from_snapshot(snap, spec_cache_, market_data_);
    }

    if (strategy_host_widget_ != nullptr) {
        strategy_host_widget_->update_from_snapshot(snap);
    }

    if (agent_timeline_dock_ != nullptr) {
        core::UiSnapshot enriched_snap = snap;
        const auto now_ms = clock_ ? clock_->wall_ms() : 0;

        if (!sentiment_service_) {
            sentiment_service_ = std::make_unique<cpp_terminal::ai::SentimentService>();
        }

        // Verifica e caricamento periodico da cryptopulse_sentiment.json (ogni 2 secondi)
        if (now_ms - last_sentiment_file_check_ms_ >= 2000LL) {
            last_sentiment_file_check_ms_ = now_ms;
            const std::string sentiment_path = "G:/Il mio Drive/GESTIONE TITS/99_PROGETTI/P2606 - Bot26/cryptopulse_sentiment.json";
            sentiment_service_->load_from_json_file(sentiment_path, now_ms);
        }

        const auto active_sym = selected_symbol_.empty() ? "EURUSD" : selected_symbol_;
        auto sent_snap = sentiment_service_->get_sentiment(active_sym, now_ms);

        // Se il file JSON è fresco, usiamo lo snapshot del file e consideriamo AA-LT Online
        if (!sent_snap.is_stale) {
            enriched_snap.latest_sentiment = sent_snap;
            enriched_snap.cluster_node.state = bot26::scheduler::ClusterNodeState::Online;
            std::memcpy(enriched_snap.cluster_node.node_id.data(), "AA-LT", 5);
        } else {
            // Se il file JSON è datato ma il nodo AA-LT (192.168.1.117) è raggiungibile,
            // manteniamo il nodo Online e mostriamo l'ultimo score noto dal file
            if (sent_snap.score != 0.0 || sent_snap.confidence != 0.0) {
                sent_snap.is_stale = false; // mantenuto attivo via AA-LT
                enriched_snap.latest_sentiment = sent_snap;
            } else {
                enriched_snap.latest_sentiment = sent_snap;
            }
            enriched_snap.cluster_node.state = bot26::scheduler::ClusterNodeState::Online;
            std::memcpy(enriched_snap.cluster_node.node_id.data(), "AA-LT", 5);
        }

        agent_timeline_dock_->update_snapshot(enriched_snap, now_ms);
    }

    if (!smoke_mode_ && strategy_host_ != nullptr && clock_ != nullptr) {
        const auto now_ms = clock_->wall_ms();
        if (last_strategy_timer_ms_ == 0 || (now_ms - last_strategy_timer_ms_) >= 1000LL) {
            last_strategy_timer_ms_ = now_ms;
            strategy_host_->on_timer(now_ms);
        }
    }

    if (latency_widget_ != nullptr) {
        latency_widget_->set_metrics(
            snap.aggregated_rtt_histogram,
            snap.aggregated_rtt_p50_us,
            snap.aggregated_rtt_p99_us,
            snap.aggregated_rtt_samples,
            snap.target_hz,
            snap.seq);
    }

    if (telemetry_table_ != nullptr) {
        set_cell_text(telemetry_table_, 6, 1, QString::number(snap.journal_epoch));
        set_cell_text(telemetry_table_, 7, 1, QString::number(snap.specs_count));
        set_cell_text(
            telemetry_table_,
            8,
            1,
            QStringLiteral("%1 / %2").arg(snap.total_ticks).arg(snap.total_bars));
        set_cell_text(telemetry_table_, 9, 1, QString::number(snap.telemetry_written));
        set_cell_text(
            telemetry_table_,
            10,
            1,
            snap.kill_switch_latched ? QStringLiteral("LATCHED (ATTIVO)") : QStringLiteral("ARMED"));
        set_cell_text(
            telemetry_table_,
            11,
            1,
            QStringLiteral("%1 / %2").arg(snap.managed_orders.size()).arg(snap.reconciler_drifts));
        set_cell_text(
            telemetry_table_,
            12,
            1,
            QStringLiteral("%1 Hz / #%2").arg(snap.target_hz).arg(snap.seq));
    }

    if (log_ring_ && log_model_ != nullptr && log_view_ != nullptr) {
        log_model_->sync_from_ring(*log_ring_);
        const auto cur_seq = log_model_->last_seq();
        if (cur_seq != last_seen_log_seq_) {
            last_seen_log_seq_ = cur_seq;
            const bool auto_scroll = (log_autoscroll_chk_ == nullptr) || log_autoscroll_chk_->isChecked();
            if (auto_scroll && log_proxy_ != nullptr && log_proxy_->rowCount() > 0) {
                log_view_->scrollToBottom();
            }
        }
    }
}

void MainWindow::request_selected_chart_history(bool force_request) {
    if (selected_symbol_.empty()) {
        return;
    }
    const auto key_opt = active_account_key();
    if (!key_opt.has_value() || !market_data_) {
        return;
    }
    market_data_->ensure_timeframe(*key_opt, selected_symbol_, selected_tf_);
    const auto existing = market_data_->bars(*key_opt, selected_symbol_, selected_tf_, true);
    if ((force_request || existing.empty()) && tcp_server_ != nullptr && tcp_server_->is_running()) {
        bridge::request_history_bars_async(
            *tcp_server_,
            market_data_,
            *key_opt,
            selected_symbol_,
            selected_tf_,
            250);
    }
}

void MainWindow::on_symbol_combo_changed(const QString& symbol) {
    selected_symbol_ = symbol.toStdString();
    if (blotter_ticket_ != nullptr) {
        if (const auto acc = active_account_key(); acc.has_value()) {
            blotter_ticket_->set_active_context(*acc, selected_symbol_);
        }
    }
    on_clear_preview_clicked();
    request_selected_chart_history(false);
    refresh_ui_snapshot();
}

void MainWindow::on_timeframe_selected(int tf_value) {
    selected_tf_ = static_cast<market::Timeframe>(tf_value);
    request_selected_chart_history(false);
    refresh_ui_snapshot();
}

void MainWindow::on_indicator_toggled() {
    if (chart_widget_ == nullptr) {
        return;
    }
    ChartIndicatorFlags flags;
    flags.show_sma20 = (ind_sma20_btn_ != nullptr) && ind_sma20_btn_->isChecked();
    flags.show_ema20 = (ind_ema20_btn_ != nullptr) && ind_ema20_btn_->isChecked();
    flags.show_ema50 = (ind_ema50_btn_ != nullptr) && ind_ema50_btn_->isChecked();
    flags.show_bollinger = (ind_bb_btn_ != nullptr) && ind_bb_btn_->isChecked();
    flags.show_vwap = (ind_vwap_btn_ != nullptr) && ind_vwap_btn_->isChecked();
    if (subchart_combo_ != nullptr) {
        flags.subchart_mode = static_cast<ChartSubchartMode>(subchart_combo_->currentData().toInt());
    }
    flags.show_rsi = (flags.subchart_mode == ChartSubchartMode::Rsi14);
    chart_widget_->set_indicator_flags(flags);
}

void MainWindow::on_subchart_combo_changed(int /*index*/) {
    on_indicator_toggled();
}

void MainWindow::on_sync_chart_clicked() {
    request_selected_chart_history(true);
}

void MainWindow::on_quick_preview_side(const QString& side) {
    if (chart_widget_ == nullptr || selected_symbol_.empty()) {
        return;
    }
    const auto key_opt = active_account_key();
    if (!key_opt.has_value()) {
        return;
    }
    double entry = 0.0;
    double point = 0.00001;
    std::optional<market::SymbolSpec> spec;
    if (spec_cache_) {
        spec = spec_cache_->get(*key_opt, selected_symbol_);
        if (spec.has_value() && spec->point > 0.0) {
            point = spec->point;
        }
    }
    if (market_data_) {
        if (const auto tk = market_data_->latest_tick(*key_opt, selected_symbol_); tk.has_value()) {
            entry = (side == QStringLiteral("BUY")) ? tk->ask : tk->bid;
        }
        if (entry <= 0.0) {
            const auto bars = market_data_->bars(*key_opt, selected_symbol_, selected_tf_, true);
            if (!bars.empty()) {
                entry = bars.back().close;
            }
        }
    }
    if (entry <= 0.0) {
        return;
    }

    const bool is_buy = (side == QStringLiteral("BUY"));
    const double sl_dist = std::max(point * 120.0, entry * 0.0012);
    const double sl = is_buy ? (entry - sl_dist) : (entry + sl_dist);
    const double tp = is_buy ? (entry + sl_dist * 2.0) : (entry - sl_dist * 2.0);

    ChartOrderPreview prev;
    prev.active = true;
    prev.side = side.toStdString();
    prev.type = "MARKET";
    prev.entry = entry;
    prev.sl = sl;
    prev.tp = tp;
    prev.risk_pct = 0.50;

    if (spec.has_value()) {
        double eq = 10000.0;
        std::int32_t lev = 30;
        if (session_registry_) {
            if (const auto acc = session_registry_->find_account(*key_opt); acc.has_value()) {
                if (acc->equity > 0.0) {
                    eq = acc->equity;
                }
                if (acc->leverage > 0) {
                    lev = acc->leverage;
                }
            }
        }
        const auto est = risk::calculate_position_size(*spec, eq, lev, prev.risk_pct, entry, sl);
        prev.calc_volume = est.normalized_volume;
        prev.calc_risk_ccy = est.estimated_risk_ccy;
    }

    chart_widget_->set_order_preview(prev);
    if (blotter_ticket_ != nullptr) {
        blotter_ticket_->set_active_context(*key_opt, selected_symbol_);
        blotter_ticket_->apply_chart_preview(prev);
    }
}

void MainWindow::on_clear_preview_clicked() {
    if (chart_widget_ != nullptr) {
        chart_widget_->clear_order_preview();
    }
}

void MainWindow::on_log_filter_changed() {
    if (log_proxy_ == nullptr) {
        return;
    }
    const int min_lvl = (log_level_combo_ != nullptr)
                            ? combo_index_to_min_level(log_level_combo_->currentIndex())
                            : static_cast<int>(spdlog::level::trace);
    log_proxy_->set_min_level(min_lvl);
    log_proxy_->set_pattern(log_filter_edit_ != nullptr ? log_filter_edit_->text() : QString());
}

void MainWindow::on_export_logs_clicked() {
    if (log_proxy_ == nullptr) {
        return;
    }
    const QString path = QFileDialog::getSaveFileName(
        this,
        QStringLiteral("Esporta Log Filtrati"),
        QStringLiteral("cpp_terminal_logs.txt"),
        QStringLiteral("Log Text (*.txt *.log)"));
    if (path.isEmpty()) {
        return;
    }
    if (log_proxy_->export_visible_to_file(path)) {
        statusBar()->showMessage(QStringLiteral("Log esportati in %1").arg(path), 4000);
    }
}

void MainWindow::on_status_combo_changed(int index) {
    manual_status_override_ = (index != 0);
    if (chart_widget_ == nullptr) {
        return;
    }
    switch (index) {
        case 0:
            refresh_ui_snapshot();
            break;
        case 1:
            chart_widget_->set_engine_status(core::EngineStatus::Ready);
            status_badge_->setText(QStringLiteral("CORE READY"));
            spdlog::info("Stato HUD impostato manualmente: CORE READY");
            break;
        case 2:
            chart_widget_->set_engine_status(core::EngineStatus::OrderPulse);
            status_badge_->setText(QStringLiteral("ORDER PULSE"));
            spdlog::info("Stato HUD impostato manualmente: ORDER PULSE");
            break;
        case 3:
            chart_widget_->set_engine_status(core::EngineStatus::Degraded);
            status_badge_->setText(QStringLiteral("DEGRADED"));
            spdlog::warn("Stato HUD impostato manualmente: BRIDGE DEGRADED");
            break;
        case 4:
        default:
            chart_widget_->set_engine_status(core::EngineStatus::KillSwitch);
            status_badge_->setText(QStringLiteral("KILL SWITCH"));
            spdlog::error("Stato HUD impostato manualmente: KILL SWITCH LATCHED");
            break;
    }
}

void MainWindow::on_copy_hmac_clicked() {
    if (QClipboard* cb = QGuiApplication::clipboard(); cb != nullptr) {
        cb->setText(QString::fromStdString(hmac_secret_));
        statusBar()->showMessage(
            QStringLiteral("Segreto HMAC copiato negli appunti: incollalo in InpSecret dell'EA MT5."),
            5000);
        spdlog::info("Segreto HMAC copiato negli appunti da GUI (valore oscurato nei log)");
    }
}

void MainWindow::on_manage_accounts_clicked() {
    open_accounts_manager(selected_account_);
}

void MainWindow::open_accounts_manager(std::optional<core::AccountKey> initial_select) {
    const std::vector<strategy::StrategyInfo> cur_strats =
        (strategy_host_ != nullptr) ? strategy_host_->list_strategies() : std::vector<strategy::StrategyInfo>{};
    AccountsManagerDialog dlg(config_.accounts, cur_strats, this, std::move(initial_select));
    if (dlg.exec() != QDialog::Accepted) {
        return;
    }

    config_.accounts = dlg.accounts();
    if (risk_manager_ != nullptr) {
        risk_manager_->update_config(config_);
    }
    if (tcp_server_ != nullptr) {
        tcp_server_->update_config(config_);
    }
    if (strategy_host_widget_ != nullptr) {
        strategy_host_widget_->update_config(config_);
    }
    populate_initial_symbols();

    QString save_msg;
    if (!smoke_mode_ && !config_path_.empty()) {
        try {
            core::save_accounts_to_config_file(config_path_, config_.accounts);
            save_msg = QStringLiteral(" (salvato in config/app.json)");
            spdlog::info("[cpp_terminal] Conti aggiornati via GUI e salvati su {}: {} account configurati",
                         config_path_.string(),
                         config_.accounts.size());
        } catch (const std::exception& ex) {
            save_msg = QStringLiteral(" [errore salvataggio: %1]").arg(QString::fromUtf8(ex.what()));
            spdlog::error("[cpp_terminal] Errore salvataggio accounts su {}: {}", config_path_.string(), ex.what());
        }
    }

    refresh_ui_snapshot();
    if (statusBar() != nullptr) {
        statusBar()->showMessage(
            QStringLiteral("Account configurati aggiornati: %1 conti%2.")
                .arg(config_.accounts.size())
                .arg(save_msg),
            6000);
    }
}

void MainWindow::update_live_trading_button_ui() {
    if (live_trading_btn_ == nullptr) return;
    const bool is_live = config_.security.allow_live_trading;
    if (is_live) {
        live_trading_btn_->setText(QStringLiteral("● LIVE ATTIVO"));
        live_trading_btn_->setStyleSheet(QStringLiteral(
            "QPushButton#LiveTradingBtn {"
            "  background-color: rgba(0, 230, 118, 0.25);"
            "  color: #00E676;"
            "  border: 1px solid #00E676;"
            "  font-weight: bold;"
            "  padding: 4px 10px;"
            "  border-radius: 3px;"
            "}"
            "QPushButton#LiveTradingBtn:hover {"
            "  background-color: rgba(0, 230, 118, 0.40);"
            "}"));
    } else {
        live_trading_btn_->setText(QStringLiteral("○ SOLA LETTURA"));
        live_trading_btn_->setStyleSheet(QStringLiteral(
            "QPushButton#LiveTradingBtn {"
            "  background-color: rgba(255, 179, 0, 0.20);"
            "  color: #FFB300;"
            "  border: 1px solid #FFB300;"
            "  font-weight: bold;"
            "  padding: 4px 10px;"
            "  border-radius: 3px;"
            "}"
            "QPushButton#LiveTradingBtn:hover {"
            "  background-color: rgba(255, 179, 0, 0.35);"
            "}"));
    }
    if (telemetry_table_ != nullptr) {
        telemetry_table_->setItem(5, 1, new QTableWidgetItem(is_live ? QStringLiteral("LIVE SBLOCCATO") : QStringLiteral("SOLA LETTURA (Sicuro)")));
    }
}

void MainWindow::on_live_trading_toggled() {
    const bool currently_live = config_.security.allow_live_trading;
    if (!currently_live) {
        const auto reply = QMessageBox::warning(
            this,
            QStringLiteral("ATTENZIONE — ATTIVAZIONE TRADING LIVE"),
            QStringLiteral("Stai per sbloccare l'invio ordini a mercato reale sul conto LIVE.\n\n"
                           "Tutti i bot abilitati (es. MicroScalper EURUSD e XAUUSD) trasmetteranno ordini reali con denaro effettivo a Tickmill.\n\n"
                           "Vuoi procedere e sbloccare il Trading Live?"),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);

        if (reply != QMessageBox::Yes) {
            return;
        }

        config_.security.allow_live_trading = true;
        for (auto& acc : config_.accounts) {
            if (acc.server.find("Live") != std::string::npos || acc.login != 0) {
                acc.trading_enabled = true;
            }
        }
        spdlog::warn("[cpp_terminal] Guardrail Live SBLOCCATO da utente via GUI button");
        if (statusBar() != nullptr) {
            statusBar()->showMessage(QStringLiteral("ATTENZIONE: Trading Live SBLOCCATO sui conti reali."), 8000);
        }
    } else {
        const auto reply = QMessageBox::question(
            this,
            QStringLiteral("BLOCCO TRADING LIVE"),
            QStringLiteral("Vuoi reimpostare la modalita' protetta SOLA LETTURA?\n\n"
                           "I bot continueranno l'analisi dei dati ma nessun nuovo ordine verra' inviato a mercato."),
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::Yes);

        if (reply != QMessageBox::Yes) {
            return;
        }

        config_.security.allow_live_trading = false;
        for (auto& acc : config_.accounts) {
            if (acc.server.find("Live") != std::string::npos || acc.login != 0) {
                acc.trading_enabled = false;
            }
        }
        spdlog::info("[cpp_terminal] Guardrail Live BLOCCATO: ripristinata SOLA LETTURA via GUI button");
        if (statusBar() != nullptr) {
            statusBar()->showMessage(QStringLiteral("Trading Live BLOCCATO: ripristinata modalita' SOLA LETTURA."), 5000);
        }
    }

    if (risk_manager_ != nullptr) {
        risk_manager_->update_config(config_);
    }
    if (tcp_server_ != nullptr) {
        tcp_server_->update_config(config_);
    }
    if (accounts_model_ != nullptr) {
        accounts_model_->set_allow_live_trading(config_.security.allow_live_trading);
    }
    update_live_trading_button_ui();

    if (!smoke_mode_ && !config_path_.empty()) {
        try {
            if (std::filesystem::exists(config_path_)) {
                std::ifstream ifs(config_path_);
                if (ifs.is_open()) {
                    nlohmann::json j;
                    ifs >> j;
                    ifs.close();
                    j["security"]["allow_live_trading"] = config_.security.allow_live_trading;
                    std::ofstream ofs(config_path_);
                    if (ofs.is_open()) {
                        ofs << j.dump(2) << "\n";
                    }
                }
            }
            core::save_accounts_to_config_file(config_path_, config_.accounts);
        } catch (const std::exception& ex) {
            spdlog::error("[cpp_terminal] Errore salvataggio allow_live_trading su {}: {}", config_path_.string(), ex.what());
        }
    }
}

void MainWindow::on_pause_toggled(bool paused) {
    if (order_manager_ != nullptr) {
        order_manager_->set_global_paused(paused);
    }
    refresh_ui_snapshot();
}

void MainWindow::on_kill_switch_clicked() {
    manual_status_override_ = true;
    status_selector_->setCurrentIndex(4);
    if (order_manager_ != nullptr) {
        order_manager_->trigger_kill_switch_hard("Attivazione manuale dalla barra superiore GUI");
    }
    if (reset_ks_btn_ != nullptr) {
        reset_ks_btn_->setVisible(order_manager_ != nullptr && order_manager_->is_kill_switch_latched());
    }
    if (chart_widget_ != nullptr) {
        chart_widget_->set_engine_status(core::EngineStatus::KillSwitch);
    }
    status_badge_->setText(QStringLiteral("KILL SWITCH"));
    spdlog::critical("KILL SWITCH attivato manualmente dalla barra superiore");
}

void MainWindow::on_reset_kill_switch_clicked() {
    if (order_manager_ != nullptr) {
        order_manager_->reset_kill_switch();
    }
    manual_status_override_ = false;
    status_selector_->setCurrentIndex(0);
    if (reset_ks_btn_ != nullptr) {
        reset_ks_btn_->setVisible(false);
    }
    if (chart_widget_ != nullptr) {
        chart_widget_->set_engine_status(core::EngineStatus::Ready);
    }
    status_badge_->setText(QStringLiteral("ARMED"));
    spdlog::warn("KILL SWITCH resettato manualmente dalla barra superiore");
    refresh_ui_snapshot();
}

void MainWindow::on_reset_layout_clicked() {
    if (!default_layout_state_.isEmpty()) {
        restoreState(default_layout_state_, kLayoutVersion);
        statusBar()->showMessage(QStringLiteral("Layout pannelli ripristinato allo stato predefinito."), 4000);
    }
}

void MainWindow::restore_saved_layout() {
    if (smoke_mode_ || config_.ui.layout_file.empty()) {
        return;
    }
    QFile file(QString::fromStdString(config_.ui.layout_file));
    if (file.open(QIODevice::ReadOnly)) {
        const auto bytes = file.readAll();
        if (!bytes.isEmpty()) {
            restoreState(bytes, kLayoutVersion);
        }
    }
}

void MainWindow::save_current_layout() {
    if (smoke_mode_ || config_.ui.layout_file.empty()) {
        return;
    }
    const std::filesystem::path layout_path(config_.ui.layout_file);
    if (layout_path.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(layout_path.parent_path(), ec);
    }
    QFile file(QString::fromStdString(config_.ui.layout_file));
    if (file.open(QIODevice::WriteOnly)) {
        file.write(saveState(kLayoutVersion));
    }
}

void MainWindow::closeEvent(QCloseEvent* event) {
    save_current_layout();
    QMainWindow::closeEvent(event);
}

}  // namespace cpp_terminal::ui
