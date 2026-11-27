#include "ui/blotter_ticket_widget.hpp"

#include "core/types.hpp"
#include "risk/position_sizer.hpp"

#include <QAbstractItemView>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMetaObject>
#include <QPushButton>
#include <QSpinBox>
#include <QStyle>
#include <QTabWidget>
#include <QTableView>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>
#include <set>
#include <utility>

namespace cpp_terminal::ui {

namespace {

QString make_account_key_str(const core::AccountKey& key) {
    return QStringLiteral("%1:%2").arg(QString::fromStdString(key.server)).arg(key.login);
}

std::optional<core::AccountKey> parse_account_key_str(const QString& s) {
    const int sep = s.lastIndexOf(':');
    if (sep <= 0 || sep + 1 >= s.size()) {
        return std::nullopt;
    }
    bool ok = false;
    const auto login = s.mid(sep + 1).toLongLong(&ok);
    if (!ok) {
        return std::nullopt;
    }
    return core::AccountKey{s.left(sep).toStdString(), static_cast<std::int64_t>(login)};
}

}  // namespace

BlotterTicketWidget::BlotterTicketWidget(
    const core::AppConfig& cfg,
    execution::OrderManager* order_manager,
    execution::Reconciler* reconciler,
    QWidget* parent)
    : QWidget(parent),
      config_(cfg),
      order_manager_(order_manager),
      reconciler_(reconciler) {
    setup_ui();
}

void BlotterTicketWidget::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(2, 2, 2, 2);
    root->setSpacing(4);

    tabs_ = new QTabWidget(this);

    // =========================================================================
    // TAB 1: BLOTTER (POSIZIONI, PENDENTI, ORDINI IN-FLIGHT)
    // =========================================================================
    auto* blotter_tab = new QWidget(tabs_);
    auto* blotter_lay = new QVBoxLayout(blotter_tab);
    blotter_lay->setContentsMargins(4, 4, 4, 4);
    blotter_lay->setSpacing(4);

    auto* filter_bar = new QHBoxLayout();
    only_managed_chk_ = new QCheckBox(QStringLiteral("Solo CT (0x4000)"), blotter_tab);
    account_filter_combo_ = new QComboBox(blotter_tab);
    account_filter_combo_->addItem(QStringLiteral("Tutti gli account"), QStringLiteral(""));
    blotter_search_edit_ = new QLineEdit(blotter_tab);
    blotter_search_edit_->setPlaceholderText(QStringLiteral("Filtra simbolo / ticket / commento..."));
    reconcile_btn_ = new QPushButton(QStringLiteral("RICONCILIA"), blotter_tab);

    filter_bar->addWidget(only_managed_chk_);
    filter_bar->addWidget(account_filter_combo_);
    filter_bar->addWidget(blotter_search_edit_, 1);
    filter_bar->addWidget(reconcile_btn_);
    blotter_lay->addLayout(filter_bar);

    blotter_model_ = new BlotterModel(blotter_tab);
    blotter_proxy_ = new BlotterFilterProxyModel(blotter_tab);
    blotter_proxy_->setSourceModel(blotter_model_);

    blotter_view_ = new QTableView(blotter_tab);
    blotter_view_->setModel(blotter_proxy_);
    blotter_view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    blotter_view_->setSelectionMode(QAbstractItemView::SingleSelection);
    blotter_view_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    blotter_view_->verticalHeader()->setVisible(false);
    blotter_view_->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    blotter_view_->horizontalHeader()->setStretchLastSection(true);
    blotter_lay->addWidget(blotter_view_, 1);

    auto* action_bar = new QHBoxLayout();
    selected_row_lbl_ = new QLabel(QStringLiteral("Nessuna riga selezionata"), blotter_tab);
    selected_row_lbl_->setObjectName(QStringLiteral("HudCaption"));

    mod_sl_spin_ = new QDoubleSpinBox(blotter_tab);
    mod_sl_spin_->setDecimals(5);
    mod_sl_spin_->setRange(0.0, 1000000.0);
    mod_sl_spin_->setSingleStep(0.0005);

    mod_tp_spin_ = new QDoubleSpinBox(blotter_tab);
    mod_tp_spin_->setDecimals(5);
    mod_tp_spin_->setRange(0.0, 1000000.0);
    mod_tp_spin_->setSingleStep(0.0005);

    modify_btn_ = new QPushButton(QStringLiteral("MODIFICA SL/TP"), blotter_tab);
    close_half_btn_ = new QPushButton(QStringLiteral("CHIUDI 50%"), blotter_tab);
    close_full_btn_ = new QPushButton(QStringLiteral("CHIUDI 100%"), blotter_tab);
    cancel_btn_ = new QPushButton(QStringLiteral("CANCELLA PEND."), blotter_tab);

    action_bar->addWidget(selected_row_lbl_, 1);
    action_bar->addWidget(new QLabel(QStringLiteral("SL:"), blotter_tab));
    action_bar->addWidget(mod_sl_spin_);
    action_bar->addWidget(new QLabel(QStringLiteral("TP:"), blotter_tab));
    action_bar->addWidget(mod_tp_spin_);
    action_bar->addWidget(modify_btn_);
    action_bar->addWidget(close_half_btn_);
    action_bar->addWidget(close_full_btn_);
    action_bar->addWidget(cancel_btn_);
    blotter_lay->addLayout(action_bar);

    tabs_->addTab(blotter_tab, QStringLiteral("BLOTTER LIVE"));

    // =========================================================================
    // TAB 2: TICKET MANUALE + AUTO-SIZING + ORDERCHECK BROKER
    // =========================================================================
    auto* ticket_tab = new QWidget(tabs_);
    auto* ticket_lay = new QVBoxLayout(ticket_tab);
    ticket_lay->setContentsMargins(6, 6, 6, 6);
    ticket_lay->setSpacing(6);

    auto* grid = new QGridLayout();
    ticket_acc_combo_ = new QComboBox(ticket_tab);
    for (const auto& acc : config_.accounts) {
        if (!acc.enabled) {
            continue;
        }
        const core::AccountKey k{acc.server, acc.login};
        const QString lbl = QStringLiteral("%1 (%2:%3)")
                                .arg(QString::fromStdString(acc.label.empty() ? acc.server : acc.label),
                                     QString::fromStdString(acc.server))
                                .arg(acc.login);
        ticket_acc_combo_->addItem(lbl, make_account_key_str(k));
    }

    ticket_sym_combo_ = new QComboBox(ticket_tab);
    ticket_sym_combo_->setEditable(true);
    for (const auto& acc : config_.accounts) {
        for (const auto& sym : acc.symbol_whitelist) {
            const QString qsym = QString::fromStdString(sym);
            if (ticket_sym_combo_->findText(qsym) < 0) {
                ticket_sym_combo_->addItem(qsym);
            }
        }
    }

    ticket_side_combo_ = new QComboBox(ticket_tab);
    ticket_side_combo_->addItems({QStringLiteral("BUY"), QStringLiteral("SELL")});

    ticket_type_combo_ = new QComboBox(ticket_tab);
    ticket_type_combo_->addItems({QStringLiteral("MARKET"), QStringLiteral("LIMIT"), QStringLiteral("STOP")});

    ticket_sid_spin_ = new QSpinBox(ticket_tab);
    ticket_sid_spin_->setRange(1, 1023);
    ticket_sid_spin_->setValue(1);

    ticket_risk_spin_ = new QDoubleSpinBox(ticket_tab);
    ticket_risk_spin_->setDecimals(2);
    ticket_risk_spin_->setRange(0.05, 10.0);
    ticket_risk_spin_->setSingleStep(0.10);
    ticket_risk_spin_->setValue(0.50);
    ticket_risk_spin_->setSuffix(QStringLiteral(" %"));

    auto_size_chk_ = new QCheckBox(QStringLiteral("Auto-Sizing"), ticket_tab);
    auto_size_chk_->setChecked(true);

    ticket_vol_spin_ = new QDoubleSpinBox(ticket_tab);
    ticket_vol_spin_->setDecimals(2);
    ticket_vol_spin_->setRange(0.01, 100.0);
    ticket_vol_spin_->setSingleStep(0.01);
    ticket_vol_spin_->setValue(0.01);
    ticket_vol_spin_->setEnabled(false);

    ticket_entry_spin_ = new QDoubleSpinBox(ticket_tab);
    ticket_entry_spin_->setDecimals(5);
    ticket_entry_spin_->setRange(0.0, 1000000.0);
    ticket_entry_spin_->setSingleStep(0.0005);
    ticket_entry_spin_->setEnabled(false);

    ticket_sl_spin_ = new QDoubleSpinBox(ticket_tab);
    ticket_sl_spin_->setDecimals(5);
    ticket_sl_spin_->setRange(0.0, 1000000.0);
    ticket_sl_spin_->setSingleStep(0.0005);

    ticket_tp_spin_ = new QDoubleSpinBox(ticket_tab);
    ticket_tp_spin_->setDecimals(5);
    ticket_tp_spin_->setRange(0.0, 1000000.0);
    ticket_tp_spin_->setSingleStep(0.0005);

    grid->addWidget(new QLabel(QStringLiteral("Account:"), ticket_tab), 0, 0);
    grid->addWidget(ticket_acc_combo_, 0, 1);
    grid->addWidget(new QLabel(QStringLiteral("Simbolo:"), ticket_tab), 0, 2);
    grid->addWidget(ticket_sym_combo_, 0, 3);
    grid->addWidget(new QLabel(QStringLiteral("Lato:"), ticket_tab), 0, 4);
    grid->addWidget(ticket_side_combo_, 0, 5);

    grid->addWidget(new QLabel(QStringLiteral("Tipo:"), ticket_tab), 1, 0);
    grid->addWidget(ticket_type_combo_, 1, 1);
    grid->addWidget(new QLabel(QStringLiteral("Strategy ID:"), ticket_tab), 1, 2);
    grid->addWidget(ticket_sid_spin_, 1, 3);
    grid->addWidget(new QLabel(QStringLiteral("Rischio %:"), ticket_tab), 1, 4);
    grid->addWidget(ticket_risk_spin_, 1, 5);

    grid->addWidget(auto_size_chk_, 2, 0);
    grid->addWidget(ticket_vol_spin_, 2, 1);
    grid->addWidget(new QLabel(QStringLiteral("Entry:"), ticket_tab), 2, 2);
    grid->addWidget(ticket_entry_spin_, 2, 3);
    grid->addWidget(new QLabel(QStringLiteral("SL (obbl.):"), ticket_tab), 2, 4);
    grid->addWidget(ticket_sl_spin_, 2, 5);

    grid->addWidget(new QLabel(QStringLiteral("TP (opz.):"), ticket_tab), 3, 4);
    grid->addWidget(ticket_tp_spin_, 3, 5);

    sizing_summary_lbl_ = new QLabel(QStringLiteral("Stima rischio: imposta SL valido"), ticket_tab);
    sizing_summary_lbl_->setObjectName(QStringLiteral("HudCaption"));
    grid->addWidget(sizing_summary_lbl_, 3, 0, 1, 4);

    ticket_lay->addLayout(grid);

    auto* btn_bar = new QHBoxLayout();
    precheck_status_lbl_ = new QLabel(QStringLiteral("Pre-Check MT5: non eseguito"), ticket_tab);
    precheck_status_lbl_->setObjectName(QStringLiteral("HudCaption"));

    preview_btn_ = new QPushButton(QStringLiteral("PREVIEW GRAFICO"), ticket_tab);
    precheck_btn_ = new QPushButton(QStringLiteral("PRE-CHECK MT5"), ticket_tab);
    armed_btn_ = new QPushButton(QStringLiteral("ARMED: OFF"), ticket_tab);
    armed_btn_->setObjectName(QStringLiteral("ArmedBtn"));
    armed_btn_->setCheckable(true);

    submit_btn_ = new QPushButton(QStringLiteral("INVIA ORDINE"), ticket_tab);
    submit_btn_->setObjectName(QStringLiteral("BuyBtn"));
    submit_btn_->setEnabled(false);

    btn_bar->addWidget(precheck_status_lbl_, 1);
    btn_bar->addWidget(preview_btn_);
    btn_bar->addWidget(precheck_btn_);
    btn_bar->addWidget(armed_btn_);
    btn_bar->addWidget(submit_btn_);
    ticket_lay->addLayout(btn_bar);

    tabs_->addTab(ticket_tab, QStringLiteral("TICKET ORDINE"));
    root->addWidget(tabs_);

    // Connessioni Blotter
    connect(only_managed_chk_, &QCheckBox::toggled, blotter_proxy_, &BlotterFilterProxyModel::set_only_managed);
    connect(account_filter_combo_, &QComboBox::currentIndexChanged, this, [this](int) {
        blotter_proxy_->set_account_filter(account_filter_combo_->currentData().toString());
    });
    connect(blotter_search_edit_, &QLineEdit::textChanged, blotter_proxy_, &BlotterFilterProxyModel::set_text_filter);
    connect(reconcile_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_reconcile_now_clicked);
    connect(
        blotter_view_->selectionModel(),
        &QItemSelectionModel::selectionChanged,
        this,
        &BlotterTicketWidget::on_blotter_selection_changed);
    connect(modify_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_modify_selected_clicked);
    connect(close_half_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_close_half_clicked);
    connect(close_full_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_close_full_clicked);
    connect(cancel_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_cancel_pending_clicked);

    // Connessioni Ticket
    connect(ticket_acc_combo_, &QComboBox::currentIndexChanged, this, [this](int) { on_ticket_inputs_changed(); });
    connect(ticket_sym_combo_, &QComboBox::currentTextChanged, this, [this](const QString&) { on_ticket_inputs_changed(); });
    connect(ticket_side_combo_, &QComboBox::currentIndexChanged, this, [this](int) { on_ticket_inputs_changed(); });
    connect(ticket_type_combo_, &QComboBox::currentIndexChanged, this, [this](int) {
        ticket_entry_spin_->setEnabled(ticket_type_combo_->currentText() != QStringLiteral("MARKET"));
        on_ticket_inputs_changed();
    });
    connect(ticket_risk_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) { on_ticket_inputs_changed(); });
    connect(ticket_vol_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) { on_ticket_inputs_changed(); });
    connect(ticket_entry_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) { on_ticket_inputs_changed(); });
    connect(ticket_sl_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) { on_ticket_inputs_changed(); });
    connect(ticket_tp_spin_, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double) { on_ticket_inputs_changed(); });
    connect(auto_size_chk_, &QCheckBox::toggled, this, &BlotterTicketWidget::on_auto_size_toggled);
    connect(preview_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_preview_chart_clicked);
    connect(precheck_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_precheck_clicked);
    connect(armed_btn_, &QPushButton::toggled, this, &BlotterTicketWidget::on_armed_toggled);
    connect(submit_btn_, &QPushButton::clicked, this, &BlotterTicketWidget::on_submit_order_clicked);

    update_blotter_action_buttons();
}

void BlotterTicketWidget::update_from_snapshot(
    const core::UiSnapshot& snap,
    const std::shared_ptr<market::SymbolSpecCache>& spec_cache,
    const std::shared_ptr<market::MarketDataStore>& market_data) {
    latest_snap_ = snap;
    spec_cache_ = spec_cache;
    market_data_ = market_data;

    blotter_model_->update_from_snapshot(snap, spec_cache_);
    refresh_ticket_accounts_and_symbols(snap);
    update_blotter_action_buttons();
    recalculate_sizing_and_preview(false);
}

void BlotterTicketWidget::refresh_ticket_accounts_and_symbols(const core::UiSnapshot& snap) {
    const QString prev_filter = account_filter_combo_->currentData().toString();
    const QString prev_ticket_acc = ticket_acc_combo_->currentData().toString();

    for (const auto& acc : snap.accounts) {
        const QString kstr = make_account_key_str(acc.key);
        const QString lbl = QStringLiteral("%1 (%2)")
                                .arg(QString::fromStdString(acc.label))
                                .arg(kstr);
        if (account_filter_combo_->findData(kstr) < 0) {
            account_filter_combo_->addItem(lbl, kstr);
        }
        if (ticket_acc_combo_->findData(kstr) < 0) {
            ticket_acc_combo_->addItem(lbl, kstr);
        }
    }
    if (const int idx = account_filter_combo_->findData(prev_filter); idx >= 0) {
        account_filter_combo_->setCurrentIndex(idx);
    }
    if (const int idx = ticket_acc_combo_->findData(prev_ticket_acc); idx >= 0) {
        ticket_acc_combo_->setCurrentIndex(idx);
    }

    if (spec_cache_) {
        if (const auto acc_opt = current_ticket_account(); acc_opt.has_value()) {
            for (const auto& sp : spec_cache_->list_for_account(*acc_opt)) {
                const QString qsym = QString::fromStdString(sp.symbol);
                if (ticket_sym_combo_->findText(qsym) < 0) {
                    ticket_sym_combo_->addItem(qsym);
                }
            }
        }
    }
}

void BlotterTicketWidget::set_active_context(const core::AccountKey& account, const std::string& symbol) {
    syncing_inputs_ = true;
    const QString acc_str = make_account_key_str(account);
    if (const int aidx = ticket_acc_combo_->findData(acc_str); aidx >= 0) {
        ticket_acc_combo_->setCurrentIndex(aidx);
    }
    const QString qsym = QString::fromStdString(symbol);
    if (!symbol.empty()) {
        if (ticket_sym_combo_->findText(qsym) < 0) {
            ticket_sym_combo_->addItem(qsym);
        }
        ticket_sym_combo_->setCurrentText(qsym);
    }
    syncing_inputs_ = false;
    recalculate_sizing_and_preview(false);
}

void BlotterTicketWidget::apply_chart_preview(const ChartOrderPreview& preview) {
    syncing_inputs_ = true;
    preview_sync_active_ = preview.active;
    if (preview.active) {
        ticket_side_combo_->setCurrentText(QString::fromStdString(preview.side));
        ticket_type_combo_->setCurrentText(QString::fromStdString(preview.type));
        ticket_entry_spin_->setEnabled(preview.type != "MARKET");
        if (preview.entry > 0.0) {
            ticket_entry_spin_->setValue(preview.entry);
        }
        if (preview.sl > 0.0) {
            ticket_sl_spin_->setValue(preview.sl);
        }
        if (preview.tp > 0.0) {
            ticket_tp_spin_->setValue(preview.tp);
        }
        if (preview.risk_pct > 0.0) {
            ticket_risk_spin_->setValue(preview.risk_pct);
        }
    }
    syncing_inputs_ = false;
    recalculate_sizing_and_preview(preview.active);
}

void BlotterTicketWidget::update_levels_from_chart(double entry, double sl, double tp) {
    syncing_inputs_ = true;
    preview_sync_active_ = true;
    if (entry > 0.0) {
        ticket_entry_spin_->setValue(entry);
    }
    if (sl > 0.0) {
        ticket_sl_spin_->setValue(sl);
    }
    if (tp > 0.0) {
        ticket_tp_spin_->setValue(tp);
    }
    syncing_inputs_ = false;
    last_precheck_.reset();
    precheck_status_lbl_->setText(QStringLiteral("Pre-Check MT5: livelli modificati da grafico"));
    recalculate_sizing_and_preview(true);
}

std::optional<BlotterRow> BlotterTicketWidget::selected_blotter_row() const {
    const auto idx = blotter_view_->currentIndex();
    if (!idx.isValid()) {
        return std::nullopt;
    }
    const auto src = blotter_proxy_->mapToSource(idx);
    return blotter_model_->row_at(src.row());
}

void BlotterTicketWidget::on_blotter_selection_changed() {
    const auto row = selected_blotter_row();
    if (row.has_value()) {
        mod_sl_spin_->setDecimals(row->digits);
        mod_tp_spin_->setDecimals(row->digits);
        mod_sl_spin_->setValue(row->sl);
        mod_tp_spin_->setValue(row->tp);
    }
    update_blotter_action_buttons();
}

void BlotterTicketWidget::update_blotter_action_buttons() {
    const auto row = selected_blotter_row();
    if (!row.has_value()) {
        selected_row_lbl_->setText(QStringLiteral("Nessuna riga selezionata"));
        modify_btn_->setEnabled(false);
        close_half_btn_->setEnabled(false);
        close_full_btn_->setEnabled(false);
        cancel_btn_->setEnabled(false);
        return;
    }

    const QString tag = row->managed ? QStringLiteral("[CT 0x4000]") : QStringLiteral("[ESTERNO PROTETTO]");
    selected_row_lbl_->setText(
        QStringLiteral("%1 %2 #%3 (%4)").arg(tag, QString::fromStdString(row->symbol)).arg(row->id).arg(QString::fromStdString(row->side)));

    const bool is_pos = (row->kind == BlotterItemKind::Position) && row->managed;
    const bool is_pend = (row->kind == BlotterItemKind::Pending) && row->managed;
    modify_btn_->setEnabled(is_pos && !latest_snap_.kill_switch_latched);
    close_half_btn_->setEnabled(is_pos);
    close_full_btn_->setEnabled(is_pos);
    cancel_btn_->setEnabled(is_pend);
}

void BlotterTicketWidget::on_modify_selected_clicked() {
    const auto row = selected_blotter_row();
    if (order_manager_ == nullptr || !row.has_value() || row->kind != BlotterItemKind::Position) {
        return;
    }
    if (!row->managed) {
        QMessageBox::warning(this, QStringLiteral("Isolamento 0x40000000"), QStringLiteral("Operazione bloccata: posizione appartenente a EA esterno."));
        return;
    }
    const double new_sl = mod_sl_spin_->value();
    const double new_tp = mod_tp_spin_->value();
    if (new_sl <= 0.0) {
        QMessageBox::warning(this, QStringLiteral("SL Obbligatorio"), QStringLiteral("Lo Stop Loss deve essere > 0."));
        return;
    }
    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Conferma Modifica SL/TP"),
        QStringLiteral("Modificare posizione #%1 (%2)\nNuovo SL: %3\nNuovo TP: %4?")
            .arg(row->id)
            .arg(QString::fromStdString(row->symbol))
            .arg(new_sl, 0, 'f', row->digits)
            .arg(new_tp, 0, 'f', row->digits));
    if (ans != QMessageBox::Yes) {
        return;
    }
    order_manager_->modify_position(
        row->account,
        row->id,
        row->symbol,
        row->magic,
        new_sl,
        new_tp,
        [this](const protocol::CmdReplyMsg& rep) {
            QMetaObject::invokeMethod(
                this,
                [this, ok = rep.ok, rc = rep.retcode, err = rep.err_msg]() {
                    selected_row_lbl_->setText(
                        ok ? QStringLiteral("Modifica SL/TP accettata (rc=%1)").arg(rc)
                           : QStringLiteral("Modifica fallita (%1): %2").arg(rc).arg(QString::fromStdString(err)));
                    if (reconciler_ != nullptr) {
                        reconciler_->reconcile_all_connected();
                    }
                },
                Qt::QueuedConnection);
        });
}

void BlotterTicketWidget::on_close_half_clicked() {
    const auto row = selected_blotter_row();
    if (order_manager_ == nullptr || !row.has_value() || row->kind != BlotterItemKind::Position || !row->managed) {
        return;
    }
    double vol = std::max(0.01, std::floor((row->volume * 0.5) * 100.0) / 100.0);
    if (spec_cache_) {
        if (const auto sp = spec_cache_->get(row->account, row->symbol); sp.has_value()) {
            vol = sp->normalize_volume(row->volume * 0.5);
        }
    }
    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Conferma Chiusura Parziale"),
        QStringLiteral("Chiudere %1 lotti di %2 (#%3)?")
            .arg(vol, 0, 'f', 2)
            .arg(QString::fromStdString(row->symbol))
            .arg(row->id));
    if (ans != QMessageBox::Yes) {
        return;
    }
    order_manager_->close_position(row->account, row->id, row->symbol, row->magic, vol, [this](const protocol::CmdReplyMsg&) {
        if (reconciler_ != nullptr) {
            reconciler_->reconcile_all_connected();
        }
    });
}

void BlotterTicketWidget::on_close_full_clicked() {
    const auto row = selected_blotter_row();
    if (order_manager_ == nullptr || !row.has_value() || row->kind != BlotterItemKind::Position || !row->managed) {
        return;
    }
    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Conferma Chiusura Integrale"),
        QStringLiteral("Chiudere al 100% (%1 lotti) %2 (#%3)?")
            .arg(row->volume, 0, 'f', 2)
            .arg(QString::fromStdString(row->symbol))
            .arg(row->id));
    if (ans != QMessageBox::Yes) {
        return;
    }
    order_manager_->close_position(row->account, row->id, row->symbol, row->magic, row->volume, [this](const protocol::CmdReplyMsg&) {
        if (reconciler_ != nullptr) {
            reconciler_->reconcile_all_connected();
        }
    });
}

void BlotterTicketWidget::on_cancel_pending_clicked() {
    const auto row = selected_blotter_row();
    if (order_manager_ == nullptr || !row.has_value() || row->kind != BlotterItemKind::Pending || !row->managed) {
        return;
    }
    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Conferma Cancellazione Pendente"),
        QStringLiteral("Cancellare ordine pendente #%1 (%2)?")
            .arg(row->id)
            .arg(QString::fromStdString(row->symbol)));
    if (ans != QMessageBox::Yes) {
        return;
    }
    order_manager_->cancel_order(row->account, row->id, row->magic, [this](const protocol::CmdReplyMsg&) {
        if (reconciler_ != nullptr) {
            reconciler_->reconcile_all_connected();
        }
    });
}

void BlotterTicketWidget::on_reconcile_now_clicked() {
    if (reconciler_ != nullptr) {
        reconciler_->reconcile_all_connected();
    }
}

std::optional<core::AccountKey> BlotterTicketWidget::current_ticket_account() const {
    return parse_account_key_str(ticket_acc_combo_->currentData().toString());
}

std::string BlotterTicketWidget::current_ticket_symbol() const {
    return ticket_sym_combo_->currentText().trimmed().toStdString();
}

void BlotterTicketWidget::on_ticket_inputs_changed() {
    if (syncing_inputs_) {
        return;
    }
    last_precheck_.reset();
    recalculate_sizing_and_preview(preview_sync_active_);
}

void BlotterTicketWidget::on_auto_size_toggled(bool checked) {
    ticket_vol_spin_->setEnabled(!checked);
    recalculate_sizing_and_preview(preview_sync_active_);
}

void BlotterTicketWidget::recalculate_sizing_and_preview(bool emit_preview_if_needed) {
    const auto acc_opt = current_ticket_account();
    const std::string sym = current_ticket_symbol();
    const std::string side = ticket_side_combo_->currentText().toStdString();
    const std::string type = ticket_type_combo_->currentText().toStdString();

    std::optional<market::SymbolSpec> spec;
    if (spec_cache_ && acc_opt.has_value() && !sym.empty()) {
        spec = spec_cache_->get(*acc_opt, sym);
    }

    std::optional<protocol::TickMsg> tick;
    if (market_data_ && acc_opt.has_value() && !sym.empty()) {
        tick = market_data_->latest_tick(*acc_opt, sym);
    }

    const int digits = spec.has_value() ? std::clamp(spec->digits, 0, 6) : 5;
    if (ticket_entry_spin_->decimals() != digits) {
        syncing_inputs_ = true;
        const double step = spec.has_value() ? std::max(spec->point * 10.0, 1e-6) : 0.0005;
        ticket_entry_spin_->setDecimals(digits);
        ticket_sl_spin_->setDecimals(digits);
        ticket_tp_spin_->setDecimals(digits);
        ticket_entry_spin_->setSingleStep(step);
        ticket_sl_spin_->setSingleStep(step);
        ticket_tp_spin_->setSingleStep(step);
        syncing_inputs_ = false;
    }

    if (type == "MARKET" && tick.has_value()) {
        const double mkt_px = (side == "BUY") ? tick->ask : tick->bid;
        if (mkt_px > 0.0) {
            syncing_inputs_ = true;
            ticket_entry_spin_->setValue(mkt_px);
            syncing_inputs_ = false;
        }
    }

    double equity = 10000.0;
    std::int32_t leverage = 30;
    for (const auto& a : latest_snap_.accounts) {
        if (acc_opt.has_value() && a.key == *acc_opt) {
            if (a.equity > 0.0) {
                equity = a.equity;
            }
            if (a.leverage > 0) {
                leverage = a.leverage;
            }
            break;
        }
    }

    const double entry = ticket_entry_spin_->value();
    const double sl = ticket_sl_spin_->value();
    const double tp = ticket_tp_spin_->value();
    const double risk_pct = ticket_risk_spin_->value();

    double calc_vol = ticket_vol_spin_->value();
    double calc_risk_ccy = 0.0;

    if (spec.has_value() && entry > 0.0 && sl > 0.0) {
        const auto est = risk::calculate_position_size(*spec, equity, leverage, risk_pct, entry, sl);
        if (est.valid) {
            if (auto_size_chk_->isChecked()) {
                syncing_inputs_ = true;
                ticket_vol_spin_->setValue(est.normalized_volume);
                syncing_inputs_ = false;
                calc_vol = est.normalized_volume;
                calc_risk_ccy = est.estimated_risk_ccy;
            } else {
                const double loss_lot = (std::abs(entry - sl) / std::max(1e-12, spec->tick_size)) * spec->tick_value;
                calc_risk_ccy = loss_lot * calc_vol;
            }
            const double margin_est = (calc_vol * std::max(1.0, spec->contract_size) * entry) /
                                      static_cast<double>(std::max<std::int32_t>(1, leverage));
            sizing_summary_lbl_->setText(
                QStringLiteral("SL: %1 pts | Lotti: %2 | Rischio: %3 (%4%) | Margine st.: %5")
                    .arg(est.sl_distance_pts, 0, 'f', 1)
                    .arg(calc_vol, 0, 'f', 2)
                    .arg(calc_risk_ccy, 0, 'f', 2)
                    .arg((equity > 0.0 ? (calc_risk_ccy / equity) * 100.0 : 0.0), 0, 'f', 2)
                    .arg(margin_est, 0, 'f', 2));
        } else {
            sizing_summary_lbl_->setText(QStringLiteral("Stima rischio: verifica Entry e SL"));
        }
    } else {
        sizing_summary_lbl_->setText(QStringLiteral("Stima rischio: imposta SL valido o attendi SymbolSpec"));
    }

    const QString next_btn_id = (side == "BUY") ? QStringLiteral("BuyBtn") : QStringLiteral("SellBtn");
    if (submit_btn_->objectName() != next_btn_id) {
        submit_btn_->setObjectName(next_btn_id);
        submit_btn_->style()->unpolish(submit_btn_);
        submit_btn_->style()->polish(submit_btn_);
    }
    submit_btn_->setEnabled(armed_btn_->isChecked() && sl > 0.0 && calc_vol > 0.0 && acc_opt.has_value() && !sym.empty());

    if (emit_preview_if_needed && entry > 0.0 && sl > 0.0) {
        ChartOrderPreview prev;
        prev.active = true;
        prev.side = side;
        prev.type = type;
        prev.entry = entry;
        prev.sl = sl;
        prev.tp = tp;
        prev.risk_pct = risk_pct;
        prev.calc_volume = calc_vol;
        prev.calc_risk_ccy = calc_risk_ccy;
        emit previewRequested(prev);
    }
}

void BlotterTicketWidget::on_preview_chart_clicked() {
    preview_sync_active_ = true;
    const std::string sym = current_ticket_symbol();
    const auto acc_opt = current_ticket_account();
    double entry = ticket_entry_spin_->value();
    double sl = ticket_sl_spin_->value();
    double tp = ticket_tp_spin_->value();
    double step = 0.0010;
    if (spec_cache_ && acc_opt.has_value()) {
        if (const auto sp = spec_cache_->get(*acc_opt, sym); sp.has_value() && sp->point > 0.0) {
            step = sp->point * 100.0;
        }
    }
    if (entry <= 0.0 && market_data_ && acc_opt.has_value()) {
        if (const auto tk = market_data_->latest_tick(*acc_opt, sym); tk.has_value()) {
            entry = (ticket_side_combo_->currentText() == QStringLiteral("BUY")) ? tk->ask : tk->bid;
        }
    }
    if (entry > 0.0 && (sl <= 0.0 || tp <= 0.0)) {
        const bool is_buy = (ticket_side_combo_->currentText() == QStringLiteral("BUY"));
        syncing_inputs_ = true;
        if (sl <= 0.0) {
            sl = is_buy ? (entry - step) : (entry + step);
            ticket_sl_spin_->setValue(sl);
        }
        if (tp <= 0.0) {
            tp = is_buy ? (entry + step * 2.0) : (entry - step * 2.0);
            ticket_tp_spin_->setValue(tp);
        }
        syncing_inputs_ = false;
    }
    recalculate_sizing_and_preview(true);
}

void BlotterTicketWidget::on_precheck_clicked() {
    if (order_manager_ == nullptr) {
        return;
    }
    const auto acc_opt = current_ticket_account();
    if (!acc_opt.has_value()) {
        return;
    }
    risk::OrderIntent intent;
    intent.account = *acc_opt;
    intent.strategy_id = static_cast<core::StrategyId>(ticket_sid_spin_->value());
    intent.symbol = current_ticket_symbol();
    intent.side = ticket_side_combo_->currentText().toStdString();
    intent.type = ticket_type_combo_->currentText().toStdString();
    intent.volume = ticket_vol_spin_->value();
    intent.price = (intent.type == "MARKET") ? 0.0 : ticket_entry_spin_->value();
    intent.sl = ticket_sl_spin_->value();
    intent.tp = ticket_tp_spin_->value();

    precheck_status_lbl_->setText(QStringLiteral("Pre-Check MT5: verifica in corso..."));
    order_manager_->request_order_precheck(intent, [this](const risk::BrokerPrecheckData& chk) {
        QMetaObject::invokeMethod(
            this,
            [this, chk]() {
                last_precheck_ = chk;
                if (chk.order_check_ok) {
                    const QString m = chk.exact_margin_req.has_value()
                                          ? QString::number(*chk.exact_margin_req, 'f', 2)
                                          : QStringLiteral("-");
                    precheck_status_lbl_->setText(
                        QStringLiteral("Pre-Check OK (rc=%1 | Margine MT5: %2)")
                            .arg(chk.order_check_retcode)
                            .arg(m));
                } else {
                    precheck_status_lbl_->setText(
                        QStringLiteral("Pre-Check KO (%1): %2")
                            .arg(chk.order_check_retcode)
                            .arg(QString::fromStdString(chk.order_check_err)));
                }
            },
            Qt::QueuedConnection);
    });
}

void BlotterTicketWidget::on_armed_toggled(bool checked) {
    armed_btn_->setText(checked ? QStringLiteral("ARMED: ON") : QStringLiteral("ARMED: OFF"));
    recalculate_sizing_and_preview(false);
}

void BlotterTicketWidget::on_submit_order_clicked() {
    if (order_manager_ == nullptr) {
        return;
    }
    const auto acc_opt = current_ticket_account();
    const std::string sym = current_ticket_symbol();
    if (!acc_opt.has_value() || sym.empty()) {
        return;
    }

    risk::OrderIntent intent;
    intent.account = *acc_opt;
    intent.strategy_id = static_cast<core::StrategyId>(ticket_sid_spin_->value());
    intent.symbol = sym;
    intent.side = ticket_side_combo_->currentText().toStdString();
    intent.type = ticket_type_combo_->currentText().toStdString();
    intent.volume = ticket_vol_spin_->value();
    intent.price = (intent.type == "MARKET") ? 0.0 : ticket_entry_spin_->value();
    intent.sl = ticket_sl_spin_->value();
    intent.tp = ticket_tp_spin_->value();

    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Conferma Invio Ordine M3"),
        QStringLiteral("Inviare ordine %1 %2 %3 (%4 lotti)\nAccount: %5\nSL: %6  |  TP: %7?")
            .arg(QString::fromStdString(intent.side),
                 QString::fromStdString(intent.type),
                 QString::fromStdString(intent.symbol))
            .arg(intent.volume, 0, 'f', 2)
            .arg(make_account_key_str(intent.account))
            .arg(intent.sl, 0, 'f', ticket_sl_spin_->decimals())
            .arg(intent.tp, 0, 'f', ticket_tp_spin_->decimals()));
    if (ans != QMessageBox::Yes) {
        return;
    }

    const risk::BrokerPrecheckData chk = last_precheck_.value_or(risk::BrokerPrecheckData{});
    const auto res = order_manager_->submit_order(intent, chk, true);
    armed_btn_->setChecked(false);

    if (!res.accepted) {
        QMessageBox::warning(
            this,
            QStringLiteral("Ordine Rifiutato da RiskManager"),
            QStringLiteral("[%1] %2")
                .arg(QString::fromStdString(res.risk_decision.rule_id),
                     QString::fromStdString(res.risk_decision.reason)));
        return;
    }

    last_precheck_.reset();
    preview_sync_active_ = false;
    precheck_status_lbl_->setText(
        QStringLiteral("Ordine inviato COID=%1").arg(res.client_order_id));
    emit previewCleared();
    emit orderSubmitted();
    spdlog::info("Ordine manuale inviato da GUI: COID={} {} {} vol={:.2f}",
                 res.client_order_id,
                 intent.side,
                 intent.symbol,
                 intent.volume);
}

}  // namespace cpp_terminal::ui
