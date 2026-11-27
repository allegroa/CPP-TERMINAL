#include "ui/ops_hardening_widget.hpp"

#include "bridge/replay_adapter.hpp"
#include "core/crash_handler.hpp"
#include "ops/alert_service.hpp"
#include "ops/standby_lease.hpp"
#include "protocol/binary_v2.hpp"
#include "protocol/codec.hpp"
#include "storage/sqlite_db.hpp"
#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategy_host.hpp"

#include <QCheckBox>
#include <QDateTime>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>
#include <chrono>
#include <fstream>
#include <memory>
#include <sstream>
#include <system_error>
#include <vector>

namespace cpp_terminal::ui {

OpsHardeningWidget::OpsHardeningWidget(
    const core::AppConfig& cfg,
    const core::IClock* clock,
    risk::RiskManager* risk_manager,
    storage::IntentJournal* journal,
    storage::PersistenceWriter* persistence,
    std::filesystem::path telemetry_path,
    QWidget* parent)
    : QWidget(parent),
      config_(cfg),
      clock_(clock),
      risk_manager_(risk_manager),
      journal_(journal),
      persistence_(persistence),
      telemetry_path_(std::move(telemetry_path)),
      calendar_(std::make_shared<risk::NewsCalendar>()) {
    setup_ui();
    refresh_alert_counts();
}

const core::IClock& OpsHardeningWidget::effective_clock() const noexcept {
    return (clock_ != nullptr) ? *clock_ : fallback_clock_;
}

std::filesystem::path OpsHardeningWidget::resolve_data_dir() const {
    if (!config_.databases.journal_path.empty()) {
        return std::filesystem::path(config_.databases.journal_path).parent_path();
    }
    return std::filesystem::path("data");
}

std::filesystem::path OpsHardeningWidget::resolve_telemetry_path() const {
    if (!telemetry_path_.empty()) {
        return telemetry_path_;
    }
    if (!config_.databases.telemetry_path.empty()) {
        return std::filesystem::path(config_.databases.telemetry_path);
    }
    return resolve_data_dir() / "telemetry.db";
}

void OpsHardeningWidget::setup_ui() {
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

    // Card 1: Persistenza WAL, Standby Lease Epoch & Crash Minidump
    auto* card1 = new QFrame(content);
    card1->setObjectName(QStringLiteral("OpsCard"));
    auto* c1_lay = new QVBoxLayout(card1);
    c1_lay->setContentsMargins(8, 6, 8, 6);
    c1_lay->setSpacing(5);

    auto* c1_hdr = new QLabel(QStringLiteral("BACKUP WAL, STANDBY LEASE & CRASH DUMP"), card1);
    c1_hdr->setObjectName(QStringLiteral("SectionTitle"));
    c1_lay->addWidget(c1_hdr);

    auto* c1_btns = new QHBoxLayout();
    c1_btns->setSpacing(4);
    auto* bkp_btn = new QPushButton(QStringLiteral("BACKUP WAL"), card1);
    bkp_btn->setObjectName(QStringLiteral("ActionAccentBtn"));
    auto* dmp_btn = new QPushButton(QStringLiteral("MINIDUMP .DMP"), card1);
    dmp_btn->setObjectName(QStringLiteral("CompactBtn"));
    auto* lease_btn = new QPushButton(QStringLiteral("LEASE EPOCH"), card1);
    lease_btn->setObjectName(QStringLiteral("CompactBtn"));
    c1_btns->addWidget(bkp_btn, 1);
    c1_btns->addWidget(dmp_btn, 1);
    c1_btns->addWidget(lease_btn, 1);
    c1_lay->addLayout(c1_btns);

    backup_status_lbl_ = new QLabel(QStringLiteral("Pronto per backup SQLite Online API, lease e minidump."), card1);
    backup_status_lbl_->setWordWrap(true);
    backup_status_lbl_->setStyleSheet(QStringLiteral("color: #7CE7FF; font-size: 8.5pt;"));
    c1_lay->addWidget(backup_status_lbl_);
    root->addWidget(card1);

    // Card 2: Benchmark Core C++20 (Binary v2 LE + Replay L2)
    auto* card2 = new QFrame(content);
    card2->setObjectName(QStringLiteral("OpsCard"));
    auto* c2_lay = new QVBoxLayout(card2);
    c2_lay->setContentsMargins(8, 6, 8, 6);
    c2_lay->setSpacing(5);

    auto* c2_top = new QHBoxLayout();
    auto* c2_hdr = new QLabel(QStringLiteral("BENCHMARK M6 (BIN V2 + L2)"), card2);
    c2_hdr->setObjectName(QStringLiteral("SectionTitle"));
    auto* bench_btn = new QPushButton(QStringLiteral("ESEGUI BENCH"), card2);
    bench_btn->setObjectName(QStringLiteral("ActionAccentBtn"));
    c2_top->addWidget(c2_hdr, 1);
    c2_top->addWidget(bench_btn);
    c2_lay->addLayout(c2_top);

    auto* bench_grid = new QGridLayout();
    bench_grid->setSpacing(4);
    const std::array<QString, 4> b_titles = {
        QStringLiteral("BIN V2 FPS"),
        QStringLiteral("BIN P50/P99"),
        QStringLiteral("REPLAY TPS"),
        QStringLiteral("HASH L2"),
    };
    for (int i = 0; i < 4; ++i) {
        auto* k = new QFrame(card2);
        k->setObjectName(QStringLiteral("KpiCard"));
        auto* kv = new QVBoxLayout(k);
        kv->setContentsMargins(6, 4, 6, 4);
        kv->setSpacing(1);
        auto* t = new QLabel(b_titles[static_cast<std::size_t>(i)], k);
        t->setObjectName(QStringLiteral("KpiTitle"));
        auto* v = new QLabel(QStringLiteral("—"), k);
        v->setObjectName(QStringLiteral("KpiValue"));
        kv->addWidget(t);
        kv->addWidget(v);
        bench_kpi_values_[static_cast<std::size_t>(i)] = v;
        bench_grid->addWidget(k, 0, i);
    }
    c2_lay->addLayout(bench_grid);
    root->addWidget(card2);

    // Card 3: Calendario News Blackout R19_NEWS_BLACKOUT
    auto* card3 = new QFrame(content);
    card3->setObjectName(QStringLiteral("OpsCard"));
    auto* c3_lay = new QVBoxLayout(card3);
    c3_lay->setContentsMargins(8, 6, 8, 6);
    c3_lay->setSpacing(5);

    auto* c3_hdr = new QLabel(QStringLiteral("CALENDARIO NEWS BLACKOUT (R19)"), card3);
    c3_hdr->setObjectName(QStringLiteral("SectionTitle"));
    c3_lay->addWidget(c3_hdr);

    news_table_ = new QTableWidget(0, 4, card3);
    news_table_->setHorizontalHeaderLabels({
        QStringLiteral("Orario UTC"),
        QStringLiteral("Ccy"),
        QStringLiteral("Imp"),
        QStringLiteral("Titolo"),
    });
    news_table_->verticalHeader()->setVisible(false);
    news_table_->verticalHeader()->setDefaultSectionSize(20);
    news_table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    news_table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    news_table_->setMaximumHeight(100);
    {
        auto* nh = news_table_->horizontalHeader();
        nh->setSectionResizeMode(QHeaderView::ResizeToContents);
        nh->setSectionResizeMode(3, QHeaderView::Stretch);
    }
    c3_lay->addWidget(news_table_);

    auto* c3_btns = new QHBoxLayout();
    c3_btns->setSpacing(4);
    auto* load_news_btn = new QPushButton(QStringLiteral("CARICA CSV/JSON"), card3);
    load_news_btn->setObjectName(QStringLiteral("CompactBtn"));
    auto* add_news_btn = new QPushButton(QStringLiteral("+ NEWS (+5m USD)"), card3);
    add_news_btn->setObjectName(QStringLiteral("CompactBtn"));
    auto* clear_news_btn = new QPushButton(QStringLiteral("SVUOTA"), card3);
    clear_news_btn->setObjectName(QStringLiteral("CompactBtn"));
    c3_btns->addWidget(load_news_btn, 1);
    c3_btns->addWidget(add_news_btn, 1);
    c3_btns->addWidget(clear_news_btn);
    c3_lay->addLayout(c3_btns);
    root->addWidget(card3);

    // Card 4: AlertService WinHTTP & Outbox SQLite
    auto* card4 = new QFrame(content);
    card4->setObjectName(QStringLiteral("OpsCard"));
    auto* c4_lay = new QVBoxLayout(card4);
    c4_lay->setContentsMargins(8, 6, 8, 6);
    c4_lay->setSpacing(5);

    auto* c4_hdr = new QLabel(QStringLiteral("ALERTSERVICE WINHTTP & OUTBOX SQLITE"), card4);
    c4_hdr->setObjectName(QStringLiteral("SectionTitle"));
    c4_lay->addWidget(c4_hdr);

    auto* c4_row1 = new QHBoxLayout();
    webhook_edit_ = new QLineEdit(card4);
    webhook_edit_->setPlaceholderText(QStringLiteral("Webhook HTTPS..."));
    alert_enabled_chk_ = new QCheckBox(QStringLiteral("WinHTTP"), card4);
    c4_row1->addWidget(webhook_edit_, 1);
    c4_row1->addWidget(alert_enabled_chk_);
    c4_lay->addLayout(c4_row1);

    auto* c4_row2 = new QHBoxLayout();
    c4_row2->setSpacing(4);
    auto* enq_btn = new QPushButton(QStringLiteral("ACCODA TEST"), card4);
    enq_btn->setObjectName(QStringLiteral("CompactBtn"));
    auto* proc_btn = new QPushButton(QStringLiteral("PROCESSA OUTBOX"), card4);
    proc_btn->setObjectName(QStringLiteral("ActionAccentBtn"));
    c4_row2->addWidget(enq_btn, 1);
    c4_row2->addWidget(proc_btn, 1);
    c4_lay->addLayout(c4_row2);

    alert_counts_lbl_ = new QLabel(QStringLiteral("PENDING: 0 | RETRY: 0 | SENT: 0 | FAILED: 0"), card4);
    alert_counts_lbl_->setStyleSheet(QStringLiteral("color: #7CE7FF; font-size: 8.5pt;"));
    c4_lay->addWidget(alert_counts_lbl_);
    root->addWidget(card4);

    root->addStretch(1);
    scroll->setWidget(content);
    outer->addWidget(scroll);

    connect(bkp_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_backup_db_clicked);
    connect(dmp_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_minidump_test_clicked);
    connect(lease_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_lease_verify_clicked);
    connect(bench_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_run_benchmark_clicked);
    connect(load_news_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_load_news_clicked);
    connect(add_news_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_add_test_news_clicked);
    connect(clear_news_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_clear_news_clicked);
    connect(enq_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_enqueue_alert_clicked);
    connect(proc_btn, &QPushButton::clicked, this, &OpsHardeningWidget::on_process_outbox_clicked);
}

void OpsHardeningWidget::on_backup_db_clicked() {
    try {
        const auto ts = effective_clock().wall_ms();
        const auto bkp_dir = resolve_data_dir() / "backups" / ("bkp_" + std::to_string(ts));
        std::filesystem::create_directories(bkp_dir);

        const auto j_dst = bkp_dir / "journal_backup.db";
        const auto t_dst = bkp_dir / "telemetry_backup.db";

        if (journal_ != nullptr && journal_->is_open()) {
            journal_->backup_to(j_dst);
        } else if (std::filesystem::exists(config_.databases.journal_path)) {
            storage::SqliteDb db;
            db.open(config_.databases.journal_path, true);
            db.backup_to(j_dst);
        }

        if (persistence_ != nullptr && persistence_->is_running()) {
            persistence_->flush();
            persistence_->backup_to(t_dst);
        } else {
            const auto t_src = resolve_telemetry_path();
            if (std::filesystem::exists(t_src)) {
                storage::SqliteDb db;
                db.open(t_src, false);
                db.backup_to(t_dst);
            }
        }

        auto check_ok = [](const std::filesystem::path& p) -> bool {
            if (!std::filesystem::exists(p)) {
                return false;
            }
            storage::SqliteDb v;
            v.open(p, false);
            auto st = v.prepare("PRAGMA integrity_check;");
            return st.step_row() && (st.col_text(0) == "ok");
        };

        const bool j_ok = check_ok(j_dst);
        const bool t_ok = check_ok(t_dst);
        const double j_kb = j_ok ? static_cast<double>(std::filesystem::file_size(j_dst)) / 1024.0 : 0.0;
        const double t_kb = t_ok ? static_cast<double>(std::filesystem::file_size(t_dst)) / 1024.0 : 0.0;

        backup_status_lbl_->setStyleSheet(QString::fromLatin1(
            (j_ok && t_ok) ? "color: #00E676; font-size: 8.5pt;" : "color: #FFB000; font-size: 8.5pt;"));
        backup_status_lbl_->setText(
            QStringLiteral("Backup WAL [%1]: journal=%2 KB (%3) | telemetry=%4 KB (%5)")
                .arg(QString::fromStdString(bkp_dir.filename().string()))
                .arg(j_kb, 0, 'f', 1)
                .arg(j_ok ? QStringLiteral("OK") : QStringLiteral("ASSENTE"))
                .arg(t_kb, 0, 'f', 1)
                .arg(t_ok ? QStringLiteral("OK") : QStringLiteral("ASSENTE")));
    } catch (const std::exception& ex) {
        backup_status_lbl_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        backup_status_lbl_->setText(QStringLiteral("Errore Backup WAL: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void OpsHardeningWidget::on_minidump_test_clicked() {
    const std::filesystem::path log_dir = config_.logging.directory.empty()
                                              ? std::filesystem::path("logs")
                                              : std::filesystem::path(config_.logging.directory);
    const auto dmp_path = log_dir / "diag_gui_manual.dmp";
    std::string err;
    if (core::write_minidump_now(dmp_path, err)) {
        const double kb = static_cast<double>(std::filesystem::file_size(dmp_path)) / 1024.0;
        backup_status_lbl_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
        backup_status_lbl_->setText(
            QStringLiteral("Minidump scritto (%1 KB): %2")
                .arg(kb, 0, 'f', 1)
                .arg(QString::fromStdString(dmp_path.string())));
    } else {
        backup_status_lbl_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        backup_status_lbl_->setText(QStringLiteral("Minidump fallito: %1").arg(QString::fromStdString(err)));
    }
}

void OpsHardeningWidget::on_lease_verify_clicked() {
    try {
        ops::StandbyLease lease(effective_clock());
        lease.open(resolve_data_dir() / "standby_lease.db");
        const auto tok = lease.try_acquire("gui_primary", 10000);
        if (tok.has_value()) {
            backup_status_lbl_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
            backup_status_lbl_->setText(
                QStringLiteral("StandbyLease attivo: owner=%1 | epoch=%2 | TTL=10s OK")
                    .arg(QString::fromStdString(tok->owner_id))
                    .arg(tok->epoch));
        } else {
            backup_status_lbl_->setStyleSheet(QStringLiteral("color: #FFB000; font-size: 8.5pt;"));
            backup_status_lbl_->setText(QStringLiteral("StandbyLease occupato da altro nodo attivo."));
        }
        lease.close();
    } catch (const std::exception& ex) {
        backup_status_lbl_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        backup_status_lbl_->setText(QStringLiteral("Errore Lease SQLite: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void OpsHardeningWidget::on_run_benchmark_clicked() {
    constexpr std::size_t kFrames = 10000u;
    std::vector<double> lat_us;
    lat_us.reserve(kFrames);

    protocol::TickMsg tk;
    tk.sym_id = 1u;
    tk.symbol = "EURUSD";
    tk.time_msc = 1764000000000LL;
    tk.bid = 1.10005;
    tk.ask = 1.10017;
    tk.last = 1.10005;
    tk.vol = 12;
    tk.flags = 6u;

    protocol::FrameStreamParser parser;
    protocol::DecodedMessage decoded;
    protocol::TickMsg out_tk;

    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t i = 0u; i < kFrames; ++i) {
        tk.stream_seq = static_cast<std::uint32_t>(i + 1u);
        tk.time_msc += 100LL;
        const auto s0 = std::chrono::steady_clock::now();
        const auto frame = protocol::build_binary_tick_frame(protocol::Channel::Data, 1u, tk);
        parser.feed(frame);
        std::string err;
        (void)parser.next_message(decoded, err);
        (void)protocol::decode_tick_v2(decoded.payload, out_tk);
        const auto s1 = std::chrono::steady_clock::now();
        lat_us.push_back(std::chrono::duration<double, std::micro>(s1 - s0).count());
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double bin_sec = std::max(1e-9, std::chrono::duration<double>(t1 - t0).count());
    std::sort(lat_us.begin(), lat_us.end());
    const double p50 = lat_us[lat_us.size() / 2u];
    const double p99 = lat_us[(lat_us.size() * 99u) / 100u];
    const double bin_fps = static_cast<double>(kFrames) / bin_sec;

    bridge::ReplayConfig rc;
    rc.fidelity = bridge::ReplayFidelity::L2_BrokerConstraints;
    rc.seed = 42u;
    market::SymbolSpec sp;
    sp.symbol = "EURUSD";
    sp.digits = 5;
    sp.point = 0.00001;
    sp.tick_size = 0.00001;
    sp.tick_value = 1.0;
    sp.contract_size = 100000.0;
    sp.volume_min = 0.01;
    sp.volume_max = 100.0;
    sp.volume_step = 0.01;
    sp.stops_level = 5;
    sp.trade_mode = 4;

    const auto ticks = bridge::ReplayAdapter::generate_synthetic_trend_ticks(
        "EURUSD", 1764000000000LL, 500, 1.10000, 0.00001);
    bridge::ReplayAdapter replay(rc, config_);
    replay.register_symbol_spec(sp);
    strategy::StrategyHost host(replay.clock(), replay);
    replay.set_order_update_callback(
        [&host](const core::AccountKey& acc, const strategy::StrategyOrderUpdate& upd) {
            host.on_order_update(acc, upd);
        });
    std::string err;
    auto strat = std::make_unique<strategy::EmaAtrStrategy>(1u);
    const auto def_p = strat->default_params();
    (void)host.register_strategy(
        std::move(strat), rc.account, "EURUSD", market::Timeframe::M1, def_p, true, err);

    const auto r0 = std::chrono::steady_clock::now();
    const auto rep = replay.run_ticks("EURUSD", market::Timeframe::M1, ticks, host);
    const auto r1 = std::chrono::steady_clock::now();
    const double rep_sec = std::max(1e-9, std::chrono::duration<double>(r1 - r0).count());
    const double rep_tps = static_cast<double>(rep.ticks_processed) / rep_sec;

    bench_kpi_values_[0]->setText(QStringLiteral("%1k").arg(bin_fps / 1000.0, 0, 'f', 0));
    bench_kpi_values_[1]->setText(QStringLiteral("%1 / %2 us").arg(p50, 0, 'f', 2).arg(p99, 0, 'f', 2));
    bench_kpi_values_[2]->setText(QStringLiteral("%1k").arg(rep_tps / 1000.0, 0, 'f', 0));
    bench_kpi_values_[3]->setText(
        QStringLiteral("0x%1").arg(QString::number(rep.deterministic_hash, 16).toUpper().right(8)));
}

void OpsHardeningWidget::refresh_news_table() {
    const auto evs = calendar_->events();
    news_table_->setRowCount(static_cast<int>(evs.size()));
    for (int r = 0; r < static_cast<int>(evs.size()); ++r) {
        const auto& e = evs[static_cast<std::size_t>(r)];
        const QString ts_str = QDateTime::fromMSecsSinceEpoch(e.time_msc, QTimeZone::utc()).toString(QStringLiteral("MM-dd HH:mm"));
        news_table_->setItem(r, 0, new QTableWidgetItem(ts_str));
        news_table_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(e.currency)));
        auto* imp_it = new QTableWidgetItem(QString::fromStdString(e.impact));
        if (e.impact == "HIGH") {
            imp_it->setForeground(QColor("#FF5252"));
        } else if (e.impact == "MEDIUM") {
            imp_it->setForeground(QColor("#FFB000"));
        }
        news_table_->setItem(r, 2, imp_it);
        news_table_->setItem(r, 3, new QTableWidgetItem(QString::fromStdString(e.title)));
    }
    if (risk_manager_ != nullptr) {
        risk_manager_->set_news_calendar(calendar_, 15, 15);
    }
    emit newsCountChanged(static_cast<int>(evs.size()));
}

void OpsHardeningWidget::on_load_news_clicked() {
    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Carica Calendario News (CSV / JSON)"),
        QString(),
        QStringLiteral("Calendario (*.csv *.json)"));
    if (path.isEmpty()) {
        return;
    }
    try {
        const std::filesystem::path fp(path.toStdString());
        if (fp.extension() == ".json") {
            std::ifstream ifs(fp);
            const std::string json_txt((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
            calendar_->load_from_json_string(json_txt);
        } else {
            calendar_->load_from_csv(fp);
        }
        refresh_news_table();
    } catch (const std::exception& ex) {
        backup_status_lbl_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        backup_status_lbl_->setText(QStringLiteral("Errore lettura News: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void OpsHardeningWidget::on_add_test_news_clicked() {
    risk::NewsEvent ev;
    ev.time_msc = effective_clock().wall_ms() + 5LL * 60000LL;
    ev.currency = "USD";
    ev.impact = "HIGH";
    ev.title = "GUI Test News Blackout (+5m)";
    calendar_->add_event(std::move(ev));
    refresh_news_table();
}

void OpsHardeningWidget::on_clear_news_clicked() {
    calendar_->clear();
    refresh_news_table();
}

void OpsHardeningWidget::refresh_alert_counts() {
    try {
        ops::AlertConfig acfg;
        acfg.enabled = alert_enabled_chk_->isChecked();
        acfg.webhook_url = webhook_edit_->text().trimmed().toStdString();
        ops::AlertService svc(acfg, effective_clock());
        svc.open_outbox(resolve_telemetry_path());
        alert_counts_lbl_->setText(
            QStringLiteral("PENDING: %1 | RETRY: %2 | SENT: %3 | FAILED: %4")
                .arg(svc.count_by_status("PENDING"))
                .arg(svc.count_by_status("RETRY"))
                .arg(svc.count_by_status("SENT"))
                .arg(svc.count_by_status("FAILED")));
    } catch (...) {
    }
}

void OpsHardeningWidget::on_enqueue_alert_clicked() {
    try {
        ops::AlertConfig acfg;
        acfg.enabled = alert_enabled_chk_->isChecked();
        acfg.webhook_url = webhook_edit_->text().trimmed().toStdString();
        acfg.dedup_window_ms = 0;  // Consenti test multipli manuali dalla GUI
        ops::AlertService svc(acfg, effective_clock());
        svc.open_outbox(resolve_telemetry_path());
        (void)svc.enqueue_alert(
            "GUI_MANUAL_" + std::to_string(effective_clock().wall_ms()),
            "INFO",
            "CPP-TERMINAL M6",
            "Alert diagnostico manuale da Ops & Hardening GUI");
        refresh_alert_counts();
    } catch (const std::exception& ex) {
        alert_counts_lbl_->setText(QStringLiteral("Errore outbox: %1").arg(QString::fromUtf8(ex.what())));
    }
}

void OpsHardeningWidget::on_process_outbox_clicked() {
    try {
        ops::AlertConfig acfg;
        acfg.enabled = alert_enabled_chk_->isChecked();
        acfg.webhook_url = webhook_edit_->text().trimmed().toStdString();
        ops::AlertService svc(acfg, effective_clock());
        svc.open_outbox(resolve_telemetry_path());
        const std::size_t sent = svc.process_pending_once();
        refresh_alert_counts();
        if (sent > 0u) {
            backup_status_lbl_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
            backup_status_lbl_->setText(QStringLiteral("AlertService: %1 alert inviati via WinHTTP.").arg(sent));
        }
    } catch (const std::exception& ex) {
        alert_counts_lbl_->setText(QStringLiteral("Errore invio: %1").arg(QString::fromUtf8(ex.what())));
    }
}

}  // namespace cpp_terminal::ui
