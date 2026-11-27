#include "bridge/live_broker_adapter.hpp"
#include "bridge/runtime_m2_wiring.hpp"
#include "bridge/tcp_server.hpp"
#include "core/clock.hpp"
#include "core/config.hpp"
#include "core/crash_handler.hpp"
#include "core/logger.hpp"
#include "core/secret_store.hpp"
#include "core/snapshot_publisher.hpp"
#include "execution/order_manager.hpp"
#include "execution/reconciler.hpp"
#include "market/market_data_store.hpp"
#include "market/symbol_spec_cache.hpp"
#include "risk/risk_manager.hpp"
#include "storage/intent_journal.hpp"
#include "storage/persistence_writer.hpp"
#include "storage/sqlite_smoke.hpp"
#include "strategy/strategies/ema_atr_breakout.hpp"
#include "strategy/strategy_factory.hpp"
#include "strategy/strategy_host.hpp"
#include "ui/main_window.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QFile>
#include <QMessageBox>
#include <QSurfaceFormat>
#include <QTimer>
#include <spdlog/spdlog.h>

#include <filesystem>
#include <iostream>
#include <memory>
#include <string>

namespace {

QString load_qss_resource(const QString& path) {
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(f.readAll());
}

std::filesystem::path resolve_default_config_path(const std::filesystem::path& explicit_path) {
    if (!explicit_path.empty()) {
        return explicit_path;
    }
    const std::filesystem::path cwd_candidate = "config/app.json";
    if (std::filesystem::exists(cwd_candidate)) {
        return cwd_candidate;
    }
    const std::filesystem::path exe_dir(QCoreApplication::applicationDirPath().toStdWString());
    const std::filesystem::path candidates[] = {
        exe_dir / "config" / "app.json",
        exe_dir / ".." / ".." / ".." / "config" / "app.json"};
    for (const auto& candidate : candidates) {
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            const auto canonical = std::filesystem::weakly_canonical(candidate, ec);
            return ec ? candidate : canonical;
        }
    }
    return cwd_candidate;
}

}  // namespace

int main(int argc, char* argv[]) {
    // Configura formato OpenGL con multisampling per anelli HUD nitidi
    QSurfaceFormat fmt;
    fmt.setSamples(4);
    fmt.setSwapInterval(1);
    QSurfaceFormat::setDefaultFormat(fmt);

    QApplication app(argc, argv);

    std::filesystem::path explicit_config_path;
    std::filesystem::path capture_ui_path;
    int hub_tab = -1;
    bool smoke_test = false;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--smoke-test") {
            smoke_test = true;
        } else if (arg == "--capture-ui" && (i + 1) < argc) {
            capture_ui_path = argv[++i];
            smoke_test = true;
        } else if (arg == "--hub-tab" && (i + 1) < argc) {
            hub_tab = std::stoi(argv[++i]);
        } else if (arg == "--config" && (i + 1) < argc) {
            explicit_config_path = argv[++i];
        }
    }
    const std::filesystem::path config_path = resolve_default_config_path(explicit_config_path);

    cpp_terminal::core::AppConfig cfg;
    bool config_loaded = false;
    if (std::filesystem::exists(config_path)) {
        try {
            cfg = cpp_terminal::core::load_config_from_file(config_path);
            config_loaded = true;
        } catch (const std::exception& ex) {
            std::cerr << "[ERRORE] Config non valida: " << ex.what() << "\n";
            return 1;
        }
    }

    cpp_terminal::core::install_crash_dump_handler(cfg.logging.directory, "gui");

    const std::filesystem::path data_dir = std::filesystem::path(cfg.databases.journal_path).parent_path();
    const std::filesystem::path secret_path =
        data_dir / "secrets" / (cfg.security.secret_key_alias + ".dpapi");

    std::string hmac_secret;
    try {
        hmac_secret = cpp_terminal::core::SecretStore::load_or_create_secret(secret_path);
    } catch (const std::exception& ex) {
        std::cerr << "[ERRORE] DPAPI SecretStore fallito: " << ex.what() << "\n";
        return 1;
    }

    if (smoke_test) {
        cfg.server.port = 0u;
    }

    auto log_ring = std::make_shared<cpp_terminal::core::GuiLogRingBuffer>(cfg.logging.gui_ring_buffer_lines);
    cpp_terminal::core::init_logging(cfg.logging, log_ring);

    spdlog::info("CPP-TERMINAL GUI Qt 6.8.3 tema J.A.R.V.I.S. (M2) avviata (config={})",
                 config_loaded ? config_path.string() : "default_interni");

    const std::filesystem::path journal_path =
        smoke_test ? (data_dir / "smoke_gui_journal_m2.db") : std::filesystem::path(cfg.databases.journal_path);
    const std::filesystem::path telemetry_path =
        smoke_test ? (data_dir / "smoke_gui_telemetry_m2.db") : std::filesystem::path(cfg.databases.telemetry_path);

    cpp_terminal::storage::IntentJournal journal;
    cpp_terminal::storage::PersistenceWriter persistence;
    std::uint64_t epoch = 1u;
    try {
        journal.open(journal_path);
        epoch = journal.next_epoch();
        persistence.start(telemetry_path);
    } catch (const std::exception& ex) {
        spdlog::error("Inizializzazione Dual-DB SQLite fallita: {}", ex.what());
        persistence.stop();
        journal.close();
        cpp_terminal::core::shutdown_logging();
        return 2;
    }
    spdlog::info("Dual-DB SQLite WAL attivi: journal(sync={}), telemetry(sync={}), epoch={}",
                 journal.synchronous_mode(),
                 persistence.synchronous_mode(),
                 epoch);

    auto spec_cache = std::make_shared<cpp_terminal::market::SymbolSpecCache>();
    auto market_data = std::make_shared<cpp_terminal::market::MarketDataStore>();
    const cpp_terminal::core::SystemClock sys_clock;
    cpp_terminal::bridge::Mt5TcpServer tcp_server(cfg, hmac_secret, sys_clock, epoch);
    cpp_terminal::risk::RiskManager risk_manager(cfg);
    cpp_terminal::execution::OrderManager order_manager(
        sys_clock, tcp_server, risk_manager, journal, persistence, spec_cache, market_data);
    order_manager.load_state_from_journal();
    cpp_terminal::execution::Reconciler reconciler(tcp_server, order_manager);
    cpp_terminal::bridge::LiveBrokerAdapter broker_adapter(
        order_manager, reconciler, tcp_server.registry(), spec_cache, market_data);
    cpp_terminal::strategy::StrategyHost strategy_host(sys_clock, broker_adapter);
    {
        const std::size_t loaded_bots = cpp_terminal::strategy::StrategyFactory::load_configured_strategies(
            cfg, strategy_host, market_data.get(), smoke_test);
        spdlog::info("StrategyHost GUI inizializzato con {} bot registrati", loaded_bots);
    }

    cpp_terminal::bridge::install_m2_runtime_hooks(cpp_terminal::bridge::RuntimeM2Context{
        cfg, sys_clock, tcp_server, journal, persistence, spec_cache, market_data,
        &order_manager, &reconciler, &strategy_host});
    if (!tcp_server.start()) {
        spdlog::error("Avvio Mt5TcpServer fallito su {}:{}", cfg.server.bind_address, cfg.server.port);
        if (!smoke_test) {
            QMessageBox::warning(
                nullptr,
                QStringLiteral("CPP-TERMINAL // Porta occupata"),
                QStringLiteral("Impossibile avviare il bridge TCP su %1:%2.\n"
                               "Un'altra istanza di CPP-TERMINAL e' gia' in esecuzione o la porta e' occupata.")
                    .arg(QString::fromStdString(cfg.server.bind_address))
                    .arg(cfg.server.port));
        }
        persistence.stop();
        journal.close();
        cpp_terminal::core::shutdown_logging();
        return 2;
    }

    cpp_terminal::core::SnapshotPublisher snapshot_publisher(
        sys_clock,
        tcp_server.registry(),
        spec_cache,
        market_data,
        persistence,
        order_manager,
        reconciler,
        epoch,
        &strategy_host);
    if (!smoke_test) {
        reconciler.start_periodic(std::chrono::milliseconds(5000));
        snapshot_publisher.start(cfg.ui.snapshot_hz);
    } else {
        snapshot_publisher.publish_once();
    }

    const QString qss = load_qss_resource(QStringLiteral(":/jarvis_theme.qss"));
    if (!qss.isEmpty()) {
        app.setStyleSheet(qss);
    }

    cpp_terminal::ui::MainWindow window(
        cfg,
        log_ring,
        tcp_server.registry(),
        hmac_secret,
        tcp_server.bound_port(),
        smoke_test,
        spec_cache,
        market_data,
        &persistence,
        epoch,
        &tcp_server,
        &order_manager,
        &reconciler,
        &snapshot_publisher,
        &strategy_host,
        &sys_clock,
        &risk_manager,
        &journal,
        telemetry_path,
        nullptr,
        config_path);
    if (hub_tab >= 0) {
        window.select_control_hub_tab(hub_tab);
    }
    window.show();

    if (!capture_ui_path.empty()) {
        QTimer::singleShot(700, &window, [&window, &app, capture_ui_path]() {
            if (capture_ui_path.has_parent_path()) {
                std::error_code ec;
                std::filesystem::create_directories(capture_ui_path.parent_path(), ec);
            }
            (void)window.capture_window_with_gl().save(QString::fromStdString(capture_ui_path.string()));
            app.quit();
        });
    } else if (smoke_test) {
        QTimer::singleShot(450, &app, &QApplication::quit);
    }

    const int rc = app.exec();
    snapshot_publisher.stop();
    reconciler.stop_periodic();
    tcp_server.stop();
    persistence.stop();
    journal.close();
    if (smoke_test) {
        std::error_code ec;
        for (const auto& p : {journal_path, telemetry_path}) {
            std::filesystem::remove(p, ec);
            std::filesystem::remove(std::filesystem::path(p.string() + "-wal"), ec);
            std::filesystem::remove(std::filesystem::path(p.string() + "-shm"), ec);
        }
    }
    cpp_terminal::core::shutdown_logging();
    return rc;
}
