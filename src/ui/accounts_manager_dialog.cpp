#include "ui/accounts_manager_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSpinBox>
#include <QTableWidget>
#include <QTableWidgetItem>
#include <QVBoxLayout>

#include <algorithm>
#include <set>
#include <string>
#include <utility>

namespace cpp_terminal::ui {

namespace {

QString format_strategy_ids_list(const std::vector<std::uint16_t>& ids) {
    QStringList parts;
    for (const auto id : ids) {
        parts.push_back(QString::number(id));
    }
    return parts.join(QStringLiteral(", "));
}

bool parse_strategy_ids_input(
    const QString& raw,
    std::vector<std::uint16_t>& out,
    QString& err_out) {
    out.clear();
    std::set<std::uint16_t> uniq;
    const QStringList tokens = raw.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    for (const QString& tok : tokens) {
        if (tok.contains(QLatin1Char('-'))) {
            const QStringList bounds = tok.split(QLatin1Char('-'), Qt::KeepEmptyParts);
            if (bounds.size() != 2) {
                err_out = QStringLiteral("Intervallo ID strategia non valido: '%1'").arg(tok);
                return false;
            }
            bool ok_a = false;
            bool ok_b = false;
            const int a = bounds[0].toInt(&ok_a);
            const int b = bounds[1].toInt(&ok_b);
            if (!ok_a || !ok_b || a > b ||
                a < static_cast<int>(core::kMinStrategyId) ||
                b > static_cast<int>(core::kMaxStrategyId)) {
                err_out = QStringLiteral("Intervallo ID '%1' fuori range 1..1023").arg(tok);
                return false;
            }
            for (int v = a; v <= b; ++v) {
                uniq.insert(static_cast<std::uint16_t>(v));
            }
        } else {
            bool ok = false;
            const int v = tok.toInt(&ok);
            if (!ok ||
                v < static_cast<int>(core::kMinStrategyId) ||
                v > static_cast<int>(core::kMaxStrategyId)) {
                err_out = QStringLiteral("ID strategia '%1' non valido (ammessi 1..1023)").arg(tok);
                return false;
            }
            uniq.insert(static_cast<std::uint16_t>(v));
        }
    }
    out.assign(uniq.begin(), uniq.end());
    return true;
}

std::vector<std::string> parse_symbols_csv(const QString& raw) {
    std::vector<std::string> out;
    std::set<std::string> seen;
    const QStringList tokens = raw.split(QRegularExpression(QStringLiteral("[,;\\s]+")), Qt::SkipEmptyParts);
    for (const QString& tok : tokens) {
        const std::string s = tok.trimmed().toStdString();
        if (!s.empty() && seen.insert(s).second) {
            out.push_back(s);
        }
    }
    return out;
}

}  // namespace

AccountsManagerDialog::AccountsManagerDialog(
    std::vector<core::AccountConfig> accounts,
    const std::vector<strategy::StrategyInfo>& active_strategies,
    QWidget* parent,
    std::optional<core::AccountKey> initial_select)
    : QDialog(parent),
      accounts_(std::move(accounts)),
      active_strategies_(active_strategies),
      initial_select_(std::move(initial_select)) {
    setWindowTitle(QStringLiteral("Gestione Account MT5 (Multi-Login)"));
    setModal(true);
    resize(780, 590);
    setup_ui();

    int init_row = accounts_.empty() ? -1 : 0;
    if (initial_select_.has_value()) {
        for (int i = 0; i < static_cast<int>(accounts_.size()); ++i) {
            const auto& acc = accounts_[static_cast<std::size_t>(i)];
            if (acc.server == initial_select_->server &&
                (acc.login == initial_select_->login || acc.login == 0)) {
                init_row = i;
                break;
            }
        }
    }
    render_table(init_row);
    if (init_row >= 0) {
        load_form_from_index(init_row);
    } else {
        reset_form_for_new();
    }
}

void AccountsManagerDialog::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setSpacing(8);

    auto* hdr = new QLabel(QStringLiteral("GESTIONE CONTI MT5 IN CONFIG/APP.JSON"), this);
    hdr->setObjectName(QStringLiteral("SectionTitle"));
    root->addWidget(hdr);

    // Tabella account configurati
    table_ = new QTableWidget(0, 6, this);
    table_->setHorizontalHeaderLabels({
        QStringLiteral("Etichetta"),
        QStringLiteral("Server MT5"),
        QStringLiteral("Login"),
        QStringLiteral("Stato"),
        QStringLiteral("Trading"),
        QStringLiteral("Simboli / Fail-Safe"),
    });
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setAlternatingRowColors(true);
    table_->verticalHeader()->setVisible(false);
    table_->verticalHeader()->setDefaultSectionSize(22);
    {
        auto* hh = table_->horizontalHeader();
        hh->setSectionResizeMode(QHeaderView::ResizeToContents);
        hh->setSectionResizeMode(0, QHeaderView::Stretch);
        hh->setSectionResizeMode(5, QHeaderView::Stretch);
    }
    table_->setMinimumHeight(140);
    table_->setMaximumHeight(190);
    root->addWidget(table_);

    auto* row_actions = new QHBoxLayout();
    row_actions->setSpacing(6);
    new_btn_ = new QPushButton(QStringLiteral("+ NUOVO CONTO"), this);
    new_btn_->setObjectName(QStringLiteral("ActionAccentBtn"));
    new_btn_->setToolTip(QStringLiteral("Prepara i campi per inserire un nuovo account MT5"));
    delete_btn_ = new QPushButton(QStringLiteral("ELIMINA CONTO"), this);
    delete_btn_->setObjectName(QStringLiteral("SellBtn"));
    delete_btn_->setToolTip(QStringLiteral("Rimuove l'account selezionato dalla lista"));
    row_actions->addWidget(new_btn_);
    row_actions->addWidget(delete_btn_);
    row_actions->addStretch(1);
    root->addLayout(row_actions);

    // Form modifica / aggiunta conto
    auto* form_card = new QFrame(this);
    form_card->setObjectName(QStringLiteral("KpiCard"));
    auto* card_layout = new QVBoxLayout(form_card);
    card_layout->setContentsMargins(10, 8, 10, 8);
    card_layout->setSpacing(6);

    auto* form = new QFormLayout();
    form->setSpacing(6);

    label_edit_ = new QLineEdit(form_card);
    label_edit_->setPlaceholderText(QStringLiteral("Es. Tickmill Live 2 / Prop Challenge"));
    form->addRow(QStringLiteral("Etichetta:"), label_edit_);

    server_edit_ = new QLineEdit(form_card);
    server_edit_->setPlaceholderText(QStringLiteral("Nome esatto ACCOUNT_SERVER (es. TickmillEU-Live)"));
    form->addRow(QStringLiteral("Server MT5:"), server_edit_);

    login_edit_ = new QLineEdit(form_card);
    login_edit_->setPlaceholderText(QStringLiteral("Numero conto MT5 (0 = qualsiasi login sul server)"));
    login_edit_->setValidator(
        new QRegularExpressionValidator(QRegularExpression(QStringLiteral("^[0-9]{0,15}$")), login_edit_));
    form->addRow(QStringLiteral("Login MT5:"), login_edit_);

    symbols_edit_ = new QLineEdit(form_card);
    symbols_edit_->setPlaceholderText(QStringLiteral("EURUSD, GBPUSD, DE40, USTEC, XAUUSD"));
    form->addRow(QStringLiteral("Simboli Whitelist:"), symbols_edit_);

    strategy_ids_edit_ = new QLineEdit(form_card);
    strategy_ids_edit_->setPlaceholderText(QStringLiteral("Es. 1-10 oppure 1, 2, 3, 4, 5 (vuoto = tutti)"));
    form->addRow(QStringLiteral("Strategy IDs Autorizzati:"), strategy_ids_edit_);

    auto* fs_row = new QHBoxLayout();
    fs_row->setSpacing(8);
    failsafe_combo_ = new QComboBox(form_card);
    failsafe_combo_->setObjectName(QStringLiteral("CompactCombo"));
    failsafe_combo_->addItem(QStringLiteral("CLOSE_OWN"), QStringLiteral("CLOSE_OWN"));
    failsafe_combo_->addItem(QStringLiteral("FREEZE"), QStringLiteral("FREEZE"));
    failsafe_combo_->addItem(QStringLiteral("NONE"), QStringLiteral("NONE"));
    ping_timeout_spin_ = new QSpinBox(form_card);
    ping_timeout_spin_->setRange(1000, 60000);
    ping_timeout_spin_->setSingleStep(500);
    ping_timeout_spin_->setValue(5000);
    ping_timeout_spin_->setSuffix(QStringLiteral(" ms"));
    fs_row->addWidget(failsafe_combo_, 1);
    fs_row->addWidget(new QLabel(QStringLiteral("Ping Timeout:"), form_card));
    fs_row->addWidget(ping_timeout_spin_);
    form->addRow(QStringLiteral("Fail-Safe Bridge:"), fs_row);

    card_layout->addLayout(form);

    auto* chk_row = new QHBoxLayout();
    chk_row->setSpacing(14);
    enabled_chk_ = new QCheckBox(QStringLiteral("Account abilitato (connessione MT5 consentita)"), form_card);
    trading_chk_ = new QCheckBox(QStringLiteral("Trading abilitato (ordini consentiti su questo conto)"), form_card);
    chk_row->addWidget(enabled_chk_);
    chk_row->addWidget(trading_chk_);
    chk_row->addStretch(1);
    card_layout->addLayout(chk_row);

    auto* save_row = new QHBoxLayout();
    save_entry_btn_ = new QPushButton(QStringLiteral("AGGIORNA / AGGIUNGI IN LISTA"), form_card);
    save_entry_btn_->setObjectName(QStringLiteral("BuyBtn"));
    save_row->addWidget(save_entry_btn_);
    save_row->addStretch(1);
    card_layout->addLayout(save_row);

    root->addWidget(form_card);

    feedback_label_ = new QLabel(this);
    feedback_label_->setWordWrap(true);
    feedback_label_->setStyleSheet(QStringLiteral("color: #7CE7FF; font-size: 8.5pt;"));
    feedback_label_->setText(QStringLiteral(
        "Dopo il salvataggio: usa 'COPIA HMAC' dalla barra alta e collega BridgeGatewayEA (DATA + EXEC) su 127.0.0.1:26500 nella seconda istanza MT5."));
    root->addWidget(feedback_label_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Ok, this);
    if (auto* ok_btn = buttons->button(QDialogButtonBox::Ok)) {
        ok_btn->setText(QStringLiteral("APPLICA E SALVA"));
        ok_btn->setObjectName(QStringLiteral("ActionAccentBtn"));
    }
    if (auto* cancel_btn = buttons->button(QDialogButtonBox::Cancel)) {
        cancel_btn->setText(QStringLiteral("Annulla"));
    }
    root->addWidget(buttons);

    connect(table_, &QTableWidget::itemSelectionChanged, this, &AccountsManagerDialog::on_table_selection_changed);
    connect(new_btn_, &QPushButton::clicked, this, &AccountsManagerDialog::on_new_account_clicked);
    connect(delete_btn_, &QPushButton::clicked, this, &AccountsManagerDialog::on_delete_account_clicked);
    connect(save_entry_btn_, &QPushButton::clicked, this, &AccountsManagerDialog::on_save_entry_clicked);
    connect(buttons, &QDialogButtonBox::accepted, this, &AccountsManagerDialog::on_accept_clicked);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    connect(label_edit_, &QLineEdit::textChanged, this, &AccountsManagerDialog::mark_form_dirty);
    connect(server_edit_, &QLineEdit::textChanged, this, &AccountsManagerDialog::mark_form_dirty);
    connect(login_edit_, &QLineEdit::textChanged, this, &AccountsManagerDialog::mark_form_dirty);
    connect(symbols_edit_, &QLineEdit::textChanged, this, &AccountsManagerDialog::mark_form_dirty);
    connect(strategy_ids_edit_, &QLineEdit::textChanged, this, &AccountsManagerDialog::mark_form_dirty);
    connect(failsafe_combo_, &QComboBox::currentIndexChanged, this, &AccountsManagerDialog::mark_form_dirty);
    connect(ping_timeout_spin_, &QSpinBox::valueChanged, this, &AccountsManagerDialog::mark_form_dirty);
    connect(enabled_chk_, &QCheckBox::toggled, this, &AccountsManagerDialog::mark_form_dirty);
    connect(trading_chk_, &QCheckBox::toggled, this, &AccountsManagerDialog::mark_form_dirty);
}

void AccountsManagerDialog::mark_form_dirty() {
    if (!populating_form_) {
        dirty_form_ = true;
    }
}

void AccountsManagerDialog::render_table(int select_row) {
    table_->blockSignals(true);
    table_->setRowCount(static_cast<int>(accounts_.size()));
    for (int r = 0; r < static_cast<int>(accounts_.size()); ++r) {
        const auto& acc = accounts_[static_cast<std::size_t>(r)];
        const QString lbl = acc.label.empty() ? QString::fromStdString(acc.server) : QString::fromStdString(acc.label);
        const QString login_txt =
            (acc.login == 0) ? QStringLiteral("0 (Wildcard)") : QString::number(acc.login);
        const QString sym_txt = acc.symbol_whitelist.empty()
                                    ? QStringLiteral("-")
                                    : QStringLiteral("%1 sim (%2)")
                                          .arg(acc.symbol_whitelist.size())
                                          .arg(QString::fromStdString(acc.failsafe.action));

        table_->setItem(r, 0, new QTableWidgetItem(lbl));
        table_->setItem(r, 1, new QTableWidgetItem(QString::fromStdString(acc.server)));
        table_->setItem(r, 2, new QTableWidgetItem(login_txt));

        auto* en_it = new QTableWidgetItem(acc.enabled ? QStringLiteral("ABILITATO") : QStringLiteral("DISABIL."));
        en_it->setForeground(QColor(acc.enabled ? "#00E676" : "#FF5252"));
        table_->setItem(r, 3, en_it);

        auto* tr_it = new QTableWidgetItem(acc.trading_enabled ? QStringLiteral("ATTIVO") : QStringLiteral("SOLA LETT."));
        tr_it->setForeground(QColor(acc.trading_enabled ? "#00E676" : "#FFB300"));
        table_->setItem(r, 4, tr_it);

        table_->setItem(r, 5, new QTableWidgetItem(sym_txt));
    }
    if (select_row >= 0 && select_row < table_->rowCount()) {
        table_->selectRow(select_row);
    } else if (table_->rowCount() > 0 && select_row == -1) {
        table_->clearSelection();
    }
    table_->blockSignals(false);
    delete_btn_->setEnabled(!accounts_.empty());
}

void AccountsManagerDialog::load_form_from_index(int index) {
    if (index < 0 || index >= static_cast<int>(accounts_.size())) {
        return;
    }
    populating_form_ = true;
    editing_index_ = index;
    const auto& acc = accounts_[static_cast<std::size_t>(index)];
    label_edit_->setText(QString::fromStdString(acc.label));
    server_edit_->setText(QString::fromStdString(acc.server));
    login_edit_->setText(QString::number(acc.login));

    QStringList syms;
    for (const auto& s : acc.symbol_whitelist) {
        syms.push_back(QString::fromStdString(s));
    }
    symbols_edit_->setText(syms.join(QStringLiteral(", ")));
    strategy_ids_edit_->setText(format_strategy_ids_list(acc.managed_strategy_ids));

    const int fs_idx = failsafe_combo_->findData(QString::fromStdString(acc.failsafe.action));
    failsafe_combo_->setCurrentIndex(fs_idx >= 0 ? fs_idx : 0);
    ping_timeout_spin_->setValue(std::clamp(acc.failsafe.ping_timeout_ms, 1000, 60000));
    enabled_chk_->setChecked(acc.enabled);
    trading_chk_->setChecked(acc.trading_enabled);
    save_entry_btn_->setText(QStringLiteral("AGGIORNA CONTO IN LISTA"));
    populating_form_ = false;
    dirty_form_ = false;
}

void AccountsManagerDialog::reset_form_for_new() {
    populating_form_ = true;
    editing_index_ = -1;
    table_->blockSignals(true);
    table_->clearSelection();
    table_->blockSignals(false);

    label_edit_->clear();
    server_edit_->clear();
    login_edit_->setText(QStringLiteral("0"));
    symbols_edit_->setText(QStringLiteral("EURUSD, GBPUSD, DE40, USTEC, XAUUSD"));
    strategy_ids_edit_->setText(QStringLiteral("1-10"));
    failsafe_combo_->setCurrentIndex(0);
    ping_timeout_spin_->setValue(5000);
    enabled_chk_->setChecked(true);
    trading_chk_->setChecked(false);
    save_entry_btn_->setText(QStringLiteral("AGGIUNGI CONTO IN LISTA"));
    populating_form_ = false;
    dirty_form_ = false;
}

void AccountsManagerDialog::on_table_selection_changed() {
    const int row = table_->currentRow();
    if (row >= 0 && row < static_cast<int>(accounts_.size())) {
        load_form_from_index(row);
    }
}

void AccountsManagerDialog::on_new_account_clicked() {
    reset_form_for_new();
    server_edit_->setFocus();
    feedback_label_->setStyleSheet(QStringLiteral("color: #7CE7FF; font-size: 8.5pt;"));
    feedback_label_->setText(
        QStringLiteral("Compila Etichetta, Server MT5 e Login del nuovo account, poi premi AGGIUNGI CONTO IN LISTA."));
}

void AccountsManagerDialog::on_delete_account_clicked() {
    const int row = table_->currentRow();
    if (row < 0 || row >= static_cast<int>(accounts_.size())) {
        feedback_label_->setStyleSheet(QStringLiteral("color: #FFB300; font-size: 8.5pt;"));
        feedback_label_->setText(QStringLiteral("Seleziona prima un account dalla tabella."));
        return;
    }

    const auto target = accounts_[static_cast<std::size_t>(row)];
    int linked_bots = 0;
    for (const auto& s : active_strategies_) {
        if (s.account.server == target.server &&
            (target.login == 0 || s.account.login == target.login)) {
            ++linked_bots;
        }
    }

    QString msg = QStringLiteral("Eliminare l'account '%1' (%2:%3) dalla configurazione?")
                      .arg(QString::fromStdString(target.label.empty() ? target.server : target.label))
                      .arg(QString::fromStdString(target.server))
                      .arg(target.login);
    if (linked_bots > 0) {
        msg += QStringLiteral(
                   "\n\nAttenzione: %1 bot configurati puntano a questo conto (senza questa voce i nuovi ordini verranno bloccati da R01 in Live).")
                   .arg(linked_bots);
    }

    const auto ans = QMessageBox::question(
        this,
        QStringLiteral("Elimina Account MT5"),
        msg,
        QMessageBox::Yes | QMessageBox::No,
        QMessageBox::No);
    if (ans != QMessageBox::Yes) {
        return;
    }

    accounts_.erase(accounts_.begin() + row);
    const int next_row = accounts_.empty() ? -1 : std::min(row, static_cast<int>(accounts_.size()) - 1);
    render_table(next_row);
    if (next_row >= 0) {
        load_form_from_index(next_row);
    } else {
        reset_form_for_new();
    }

    feedback_label_->setStyleSheet(QStringLiteral("color: #FFB300; font-size: 8.5pt;"));
    feedback_label_->setText(
        QStringLiteral("Account rimosso dalla lista. Premi APPLICA E SALVA per confermare su config/app.json."));
}

bool AccountsManagerDialog::apply_form_to_accounts(QString* ok_msg_out) {
    core::AccountConfig cand;
    cand.label = label_edit_->text().trimmed().toStdString();
    cand.server = server_edit_->text().trimmed().toStdString();

    const QString login_raw = login_edit_->text().trimmed();
    bool login_ok = false;
    cand.login = login_raw.isEmpty() ? 0 : login_raw.toLongLong(&login_ok);
    if (!login_raw.isEmpty() && (!login_ok || cand.login < 0)) {
        feedback_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        feedback_label_->setText(QStringLiteral("Login MT5 non valido (inserisci un intero >= 0)."));
        return false;
    }

    QString ids_err;
    if (!parse_strategy_ids_input(strategy_ids_edit_->text(), cand.managed_strategy_ids, ids_err)) {
        feedback_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        feedback_label_->setText(ids_err);
        return false;
    }

    cand.symbol_whitelist = parse_symbols_csv(symbols_edit_->text());
    cand.failsafe.action = failsafe_combo_->currentData().toString().toStdString();
    cand.failsafe.ping_timeout_ms = ping_timeout_spin_->value();
    cand.enabled = enabled_chk_->isChecked();
    cand.trading_enabled = trading_chk_->isChecked();

    std::string val_err;
    if (!core::validate_account_config(cand, val_err)) {
        feedback_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        feedback_label_->setText(QString::fromStdString(val_err));
        return false;
    }

    for (int i = 0; i < static_cast<int>(accounts_.size()); ++i) {
        if (i == editing_index_) {
            continue;
        }
        const auto& other = accounts_[static_cast<std::size_t>(i)];
        if (other.server == cand.server && other.login == cand.login) {
            feedback_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
            feedback_label_->setText(
                QStringLiteral("Esiste gia' un account configurato per %1:%2.")
                    .arg(QString::fromStdString(cand.server))
                    .arg(cand.login));
            return false;
        }
    }

    int target_row = editing_index_;
    QString action_txt;
    if (editing_index_ >= 0 && editing_index_ < static_cast<int>(accounts_.size())) {
        accounts_[static_cast<std::size_t>(editing_index_)] = cand;
        action_txt = QStringLiteral("Account %1:%2 aggiornato in lista.")
                         .arg(QString::fromStdString(cand.server))
                         .arg(cand.login);
    } else {
        accounts_.push_back(cand);
        target_row = static_cast<int>(accounts_.size()) - 1;
        action_txt = QStringLiteral("Account %1:%2 aggiunto in lista.")
                         .arg(QString::fromStdString(cand.server))
                         .arg(cand.login);
    }

    render_table(target_row);
    load_form_from_index(target_row);
    if (ok_msg_out != nullptr) {
        *ok_msg_out = action_txt;
    }
    return true;
}

void AccountsManagerDialog::on_save_entry_clicked() {
    QString ok_msg;
    if (!apply_form_to_accounts(&ok_msg)) {
        return;
    }
    feedback_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
    feedback_label_->setText(
        ok_msg + QStringLiteral(" Premi APPLICA E SALVA per rendere effettive le modifiche."));
}

void AccountsManagerDialog::on_accept_clicked() {
    if (dirty_form_) {
        if (!apply_form_to_accounts()) {
            return;
        }
    }
    accept();
}

}  // namespace cpp_terminal::ui
