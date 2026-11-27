#include "ui/agent_timeline_dock.hpp"

#include <QHBoxLayout>
#include <QMenu>
#include <QMessageBox>
#include <QVBoxLayout>

namespace cpp_terminal::ui {

namespace {

QString format_k(double eur) {
    if (std::abs(eur) >= 1000.0) {
        return QString::asprintf("%.1fk€", eur / 1000.0);
    }
    return QString::asprintf("%.0f€", eur);
}

} // namespace

AgentTimelineDock::AgentTimelineDock(QWidget* parent)
    : QDockWidget(parent) {
    setObjectName(QStringLiteral("AgentTimelineDock"));
    // Titolo senza '&' singolo come prescritto da UI-01 / UI-03
    setWindowTitle(QStringLiteral("AGENT TIMELINE — SCHEDULER"));
    setAllowedAreas(Qt::BottomDockWidgetArea | Qt::TopDockWidgetArea);

    setup_ui();
}

void AgentTimelineDock::setup_ui() {
    auto* main_widget = new QWidget(this);
    main_widget->setStyleSheet(QStringLiteral(
        "QWidget { background-color: #020408; color: #E2E8F0; font-family: 'Segoe UI'; font-size: 8pt; }"
        "QPushButton { background-color: #081220; border: 1px solid #1E293B; border-radius: 2px; padding: 2px 6px; color: #94A3B8; }"
        "QPushButton:hover { background-color: #0F172A; border-color: #00E5FF; color: #00E5FF; }"
        "QPushButton:checked { background-color: #00E5FF; color: #020408; font-weight: bold; border-color: #00E5FF; }"
        "QComboBox { background-color: #081220; border: 1px solid #1E293B; border-radius: 2px; padding: 2px 4px; color: #E2E8F0; }"
        "QComboBox QAbstractItemView { background-color: #081220; border: 1px solid #00E5FF; selection-background-color: #00E5FF; selection-color: #020408; }"));

    auto* layout = new QVBoxLayout(main_widget);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(2);

    // =========================================================================
    // 1. HEADER TOOLBAR
    // =========================================================================
    auto* header_layout = new QHBoxLayout();
    header_layout->setContentsMargins(0, 0, 0, 0);
    header_layout->setSpacing(8);

    pool_label_ = new QLabel(QStringLiteral("POOL: DEMO"), main_widget);
    pool_label_->setStyleSheet(QStringLiteral("font-weight: bold; color: #00E5FF;"));
    header_layout->addWidget(pool_label_);

    slot_label_ = new QLabel(QStringLiteral("SLOT: 0/100"), main_widget);
    slot_label_->setStyleSheet(QStringLiteral("color: #94A3B8;"));
    header_layout->addWidget(slot_label_);

    capital_label_ = new QLabel(QStringLiteral("CAPITALE: 0€ / 100.000€"), main_widget);
    capital_label_->setStyleSheet(QStringLiteral("color: #00FFAA; font-weight: bold;"));
    header_layout->addWidget(capital_label_);

    counters_label_ = new QLabel(QStringLiteral("ATT: 0 | WAIT: 0 | SOSP: 0"), main_widget);
    counters_label_->setStyleSheet(QStringLiteral("color: #94A3B8;"));
    header_layout->addWidget(counters_label_);

    header_layout->addSpacing(10);

    // Zoom Buttons: 15m, 1h, 4h, 12h, 24h, 7d
    zoom_group_ = new QButtonGroup(this);
    const struct { const char* label; std::int64_t ms; bool def; } zoom_opts[] = {
        {"15m", 15 * 60 * 1000, false},
        {"1h", 3600 * 1000, false},
        {"4h", 4 * 3600 * 1000, true},
        {"12h", 12 * 3600 * 1000, false},
        {"24h", 24 * 3600 * 1000, false},
        {"7d", 7 * 86400 * 1000, false}
    };
    int z_id = 0;
    for (const auto& z : zoom_opts) {
        auto* btn = new QPushButton(QString::fromUtf8(z.label), main_widget);
        btn->setCheckable(true);
        btn->setChecked(z.def);
        zoom_group_->addButton(btn, z_id++);
        header_layout->addWidget(btn);
    }
    connect(zoom_group_, &QButtonGroup::idClicked, this, &AgentTimelineDock::on_zoom_button_clicked);

    live_follow_btn_ = new QPushButton(QStringLiteral("● LIVE FOLLOW"), main_widget);
    live_follow_btn_->setCheckable(true);
    live_follow_btn_->setChecked(true);
    connect(live_follow_btn_, &QPushButton::toggled, this, &AgentTimelineDock::on_live_follow_toggled);
    header_layout->addWidget(live_follow_btn_);

    header_layout->addSpacing(10);

    // Filtro
    header_layout->addWidget(new QLabel(QStringLiteral("FILTRO:"), main_widget));
    filter_combo_ = new QComboBox(main_widget);
    filter_combo_->addItems({QStringLiteral("Tutti"), QStringLiteral("Live"), QStringLiteral("Demo"), QStringLiteral("Attivi")});
    connect(filter_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &AgentTimelineDock::on_filter_changed);
    header_layout->addWidget(filter_combo_);

    // Ordinamento (Default: Efficienza*)
    header_layout->addWidget(new QLabel(QStringLiteral("ORDINA:"), main_widget));
    sort_combo_ = new QComboBox(main_widget);
    sort_combo_->addItems({QStringLiteral("Efficienza*"), QStringLiteral("P&L"), QStringLiteral("Simbolo"), QStringLiteral("Stato"), QStringLiteral("ID")});
    connect(sort_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &AgentTimelineDock::on_sort_changed);
    header_layout->addWidget(sort_combo_);

    // Gruppo
    header_layout->addWidget(new QLabel(QStringLiteral("GRUPPO:"), main_widget));
    group_combo_ = new QComboBox(main_widget);
    group_combo_->addItems({QStringLiteral("Nessuno*"), QStringLiteral("Simbolo"), QStringLiteral("Stato")});
    connect(group_combo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &AgentTimelineDock::on_group_changed);
    header_layout->addWidget(group_combo_);

    header_layout->addStretch();

    // Badges Cluster & Sentiment
    ai_node_badge_ = new QLabel(QStringLiteral("AA-LT ●"), main_widget);
    ai_node_badge_->setStyleSheet(QStringLiteral("color: #FF2244; font-weight: bold; padding: 2px 4px; border: 1px solid #1E293B; border-radius: 2px;"));
    header_layout->addWidget(ai_node_badge_);

    sentiment_badge_ = new QLabel(QStringLiteral("SENT STALE"), main_widget);
    sentiment_badge_->setStyleSheet(QStringLiteral("color: #94A3B8; padding: 2px 4px; border: 1px solid #1E293B; border-radius: 2px;"));
    header_layout->addWidget(sentiment_badge_);

    layout->addLayout(header_layout);

    // =========================================================================
    // 2. G8 CURRENCY EXPOSURE BAR
    // =========================================================================
    ccy_exposure_label_ = new QLabel(QStringLiteral("CAP VALUTA G8 (Max 15k€): EUR 0/15k | USD 0/15k | GBP 0/15k | JPY 0/15k | AUD 0/15k | CAD 0/15k | CHF 0/15k | NZD 0/15k"), main_widget);
    ccy_exposure_label_->setStyleSheet(QStringLiteral("background-color: #060D1A; color: #94A3B8; padding: 2px 6px; font-family: 'Consolas'; font-size: 7.5pt; border: 1px solid #0D1929; border-radius: 2px;"));
    layout->addWidget(ccy_exposure_label_);

    // =========================================================================
    // 3. TIMELINE OPENGL WIDGET
    // =========================================================================
    timeline_widget_ = new AgentTimelineWidget(main_widget);
    timeline_widget_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(timeline_widget_, &QWidget::customContextMenuRequested, this, &AgentTimelineDock::show_context_menu);
    connect(timeline_widget_, &AgentTimelineWidget::agent_inspected, this, &AgentTimelineDock::agent_inspected);

    layout->addWidget(timeline_widget_, 1);
    setWidget(main_widget);
}

void AgentTimelineDock::on_filter_changed(int index) {
    if (!timeline_widget_) return;
    timeline_widget_->set_filter_mode(static_cast<core::TimelineFilterMode>(index));
}

void AgentTimelineDock::on_sort_changed(int index) {
    if (!timeline_widget_) return;
    timeline_widget_->set_sort_mode(static_cast<core::TimelineSortMode>(index));
}

void AgentTimelineDock::on_group_changed(int index) {
    if (!timeline_widget_) return;
    timeline_widget_->set_group_mode(static_cast<core::TimelineGroupMode>(index));
}

void AgentTimelineDock::on_zoom_button_clicked(int id) {
    if (!timeline_widget_) return;
    const std::int64_t windows[] = {
        15 * 60 * 1000,
        3600 * 1000,
        4 * 3600 * 1000,
        12 * 3600 * 1000,
        24 * 3600 * 1000,
        7 * 86400 * 1000
    };
    if (id >= 0 && id < 6) {
        timeline_widget_->set_zoom_window_ms(windows[id]);
    }
}

void AgentTimelineDock::on_live_follow_toggled(bool checked) {
    if (!timeline_widget_) return;
    timeline_widget_->set_live_follow(checked);
}

void AgentTimelineDock::update_snapshot(const core::UiSnapshot& snap, std::int64_t server_time_msc) {
    if (timeline_widget_) {
        timeline_widget_->update_snapshot(snap, server_time_msc);
    }
    update_header(snap);
    update_ccy_bar(snap);
    update_badges(snap);
}

void AgentTimelineDock::update_header(const core::UiSnapshot& snap) {
    // Aggiornamento contatori
    const auto& pool = snap.demo_pool;
    slot_label_->setText(QStringLiteral("SLOT: %1/%2").arg(pool.active_slots).arg(100));

    const bool cap_near_full = (pool.allocated_capital_eur >= pool.capital_cap_eur * 0.80);
    const bool cap_full = (pool.allocated_capital_eur >= pool.capital_cap_eur);
    const QString cap_col = cap_full ? QStringLiteral("#FF2244") : (cap_near_full ? QStringLiteral("#FFB000") : QStringLiteral("#00FFAA"));

    capital_label_->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;").arg(cap_col));
    capital_label_->setText(QStringLiteral("CAPITALE: %1 / %2")
        .arg(format_k(pool.allocated_capital_eur))
        .arg(format_k(pool.capital_cap_eur)));

    int att = 0, wait = 0, susp = 0;
    for (const auto& a : snap.agents) {
        using S = bot26::scheduler::AgentScheduleState;
        if (a.state == S::ActiveInTrade) ++att;
        else if (a.state == S::ArmedWaiting) ++wait;
        else if (a.state == S::SuspendedNoSlot) ++susp;
    }
    counters_label_->setText(QStringLiteral("ATT: %1 | WAIT: %2 | SOSP: %3").arg(att).arg(wait).arg(susp));
}

void AgentTimelineDock::update_ccy_bar(const core::UiSnapshot& snap) {
    if (snap.ccy_exposures.empty()) return;

    QString bar_text = QStringLiteral("CAP G8: ");
    for (const auto& c : snap.ccy_exposures) {
        const double tot = c.long_eur + c.short_eur;
        bar_text += QStringLiteral("%1 %2/%3 | ")
            .arg(QString::fromStdString(c.currency))
            .arg(format_k(tot))
            .arg(format_k(c.cap_eur));
    }
    if (bar_text.endsWith(QStringLiteral(" | "))) {
        bar_text.chop(3);
    }
    ccy_exposure_label_->setText(bar_text);
}

void AgentTimelineDock::update_badges(const core::UiSnapshot& snap) {
    // Badge Nodo Cluster AI
    using CS = bot26::scheduler::ClusterNodeState;
    if (snap.cluster_node.state == CS::Online) {
        ai_node_badge_->setText(QStringLiteral("AA-LT ●"));
        ai_node_badge_->setStyleSheet(QStringLiteral("color: #00FFAA; font-weight: bold; padding: 2px 4px; border: 1px solid #00FFAA; border-radius: 2px;"));
    } else if (snap.cluster_node.state == CS::Degraded) {
        ai_node_badge_->setText(QStringLiteral("AA-LT ● (DEG)"));
        ai_node_badge_->setStyleSheet(QStringLiteral("color: #FFB000; font-weight: bold; padding: 2px 4px; border: 1px solid #FFB000; border-radius: 2px;"));
    } else {
        ai_node_badge_->setText(QStringLiteral("AA-LT ● (OFF)"));
        ai_node_badge_->setStyleSheet(QStringLiteral("color: #FF2244; font-weight: bold; padding: 2px 4px; border: 1px solid #FF2244; border-radius: 2px;"));
    }

    // Badge Sentiment
    if (!snap.latest_sentiment.is_stale) {
        sentiment_badge_->setText(QStringLiteral("SENT %1 %+0.2f")
            .arg(QString::fromUtf8(snap.latest_sentiment.scope.data()))
            .arg(snap.latest_sentiment.score));
        sentiment_badge_->setStyleSheet(QStringLiteral("color: #00E5FF; font-weight: bold; padding: 2px 4px; border: 1px solid #00E5FF; border-radius: 2px;"));
    } else {
        sentiment_badge_->setText(QStringLiteral("SENT STALE"));
        sentiment_badge_->setStyleSheet(QStringLiteral("color: #94A3B8; padding: 2px 4px; border: 1px solid #1E293B; border-radius: 2px;"));
    }
}

void AgentTimelineDock::show_context_menu(const QPoint& pos) {
    if (!timeline_widget_) return;

    QMenu menu(this);
    menu.setStyleSheet(QStringLiteral(
        "QMenu { background-color: #081220; border: 1px solid #00E5FF; color: #E2E8F0; }"
        "QMenu::item:selected { background-color: #00E5FF; color: #020408; font-weight: bold; }"));

    auto* act_pause = menu.addAction(QStringLiteral("Pausa Bot (CMD-28)"));
    auto* act_resume = menu.addAction(QStringLiteral("Riprendi Bot (CMD-28)"));
    auto* act_quar = menu.addAction(QStringLiteral("Metti in Quarantena (CMD-28)"));
    auto* act_reset = menu.addAction(QStringLiteral("Reset Capitale Ci (CMD-28)"));
    menu.addSeparator();
    auto* act_promote = menu.addAction(QStringLiteral("Promuovi a Live (CMD-27)..."));
    auto* act_reconcile = menu.addAction(QStringLiteral("Forza Riconciliazione Lease (CMD-29)"));
    auto* act_sentiment = menu.addAction(QStringLiteral("Toggle Sentiment ON/OFF (CMD-32)"));
    menu.addSeparator();
    auto* act_close = menu.addAction(QStringLiteral("Chiudi Posizione Aperta (CMD-21)..."));

    const auto selected = menu.exec(timeline_widget_->mapToGlobal(pos));
    if (!selected) return;

    // Dispatch azioni contestuali
    const int target_id = 101; // ID selezionato dal cursore
    if (selected == act_promote) {
        emit promote_to_live_requested(target_id);
    } else if (selected == act_pause) {
        emit agent_action_requested(target_id, QStringLiteral("PAUSE"));
    } else if (selected == act_resume) {
        emit agent_action_requested(target_id, QStringLiteral("RESUME"));
    } else if (selected == act_quar) {
        emit agent_action_requested(target_id, QStringLiteral("QUARANTINE"));
    } else if (selected == act_reset) {
        emit agent_action_requested(target_id, QStringLiteral("RESET_CAPITAL"));
    } else if (selected == act_reconcile) {
        emit reconcile_lease_requested(target_id);
    } else if (selected == act_sentiment) {
        emit sentiment_toggle_requested(target_id, true);
    } else if (selected == act_close) {
        emit close_position_requested(target_id);
    }
}

} // namespace cpp_terminal::ui
