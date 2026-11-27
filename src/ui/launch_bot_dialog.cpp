#include "ui/launch_bot_dialog.hpp"

#include "strategy/params_loader.hpp"
#include "strategy/strategy_factory.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <set>

namespace cpp_terminal::ui {

LaunchBotDialog::LaunchBotDialog(
    const core::AppConfig& cfg,
    const strategy::StrategyHost* strategy_host,
    const std::vector<bridge::AccountSessionSnapshot>& live_accounts,
    QWidget* parent,
    std::optional<strategy::StrategyInfo> edit_existing)
    : QDialog(parent),
      config_(cfg),
      strategy_host_(strategy_host),
      live_accounts_(live_accounts),
      edit_existing_(std::move(edit_existing)),
      edit_mode_(edit_existing_.has_value()) {
    if (edit_mode_) {
        setWindowTitle(
            QStringLiteral("Modifica Bot #%1 — StrategyFactory C++20").arg(edit_existing_->strategy_id));
    } else {
        setWindowTitle(QStringLiteral("Lancia Nuovo Bot — StrategyFactory C++20"));
    }
    setModal(true);
    resize(520, 560);
    setup_ui();
}

void LaunchBotDialog::setup_ui() {
    auto* root = new QVBoxLayout(this);
    root->setSpacing(8);

    auto* title = new QLabel(
        edit_mode_
            ? QStringLiteral("MODIFICA BOT #%1 (CPP-TERMINAL)").arg(edit_existing_->strategy_id)
            : QStringLiteral("CONFIGURAZIONE NUOVO BOT (CPP-TERMINAL)"),
        this);
    title->setObjectName(QStringLiteral("SectionTitle"));
    root->addWidget(title);

    auto* form = new QFormLayout();
    form->setSpacing(6);

    type_combo_ = new QComboBox(this);
    type_combo_->setObjectName(QStringLiteral("CompactCombo"));
    for (const auto& desc : strategy::StrategyFactory::catalog()) {
        type_combo_->addItem(
            QString::fromStdString(desc.display_name),
            QString::fromStdString(desc.type_key));
    }
    form->addRow(QStringLiteral("Tipo Bot:"), type_combo_);

    desc_label_ = new QLabel(this);
    desc_label_->setWordWrap(true);
    desc_label_->setStyleSheet(QStringLiteral("color: #7CE7FF; font-size: 8.5pt;"));
    form->addRow(QString(), desc_label_);

    preset_combo_ = new QComboBox(this);
    preset_combo_->setObjectName(QStringLiteral("CompactCombo"));
    form->addRow(QStringLiteral("Preset Ufficiale:"), preset_combo_);

    account_combo_ = new QComboBox(this);
    account_combo_->setObjectName(QStringLiteral("CompactCombo"));
    populate_accounts();
    form->addRow(QStringLiteral("Account Target:"), account_combo_);

    symbol_combo_ = new QComboBox(this);
    symbol_combo_->setObjectName(QStringLiteral("CompactCombo"));
    symbol_combo_->setEditable(true);
    form->addRow(QStringLiteral("Simbolo:"), symbol_combo_);

    tf_combo_ = new QComboBox(this);
    tf_combo_->setObjectName(QStringLiteral("CompactCombo"));
    const market::Timeframe tfs[] = {
        market::Timeframe::M1,
        market::Timeframe::M5,
        market::Timeframe::M15,
        market::Timeframe::M30,
        market::Timeframe::H1,
        market::Timeframe::H4,
        market::Timeframe::D1};
    for (const auto tf : tfs) {
        const auto sv = market::timeframe_to_string(tf);
        tf_combo_->addItem(QString::fromUtf8(sv.data(), static_cast<int>(sv.size())), static_cast<int>(tf));
    }
    form->addRow(QStringLiteral("Timeframe:"), tf_combo_);

    id_spin_ = new QSpinBox(this);
    id_spin_->setRange(core::kMinStrategyId, core::kMaxStrategyId);
    if (edit_mode_) {
        id_spin_->setValue(static_cast<int>(edit_existing_->strategy_id));
        id_spin_->setEnabled(false);
    } else {
        const auto next_id = (strategy_host_ != nullptr)
                                 ? strategy_host_->next_available_strategy_id().value_or(1u)
                                 : static_cast<core::StrategyId>(1u);
        id_spin_->setValue(static_cast<int>(next_id));
    }
    form->addRow(QStringLiteral("Strategy ID (Magic):"), id_spin_);

    label_edit_ = new QLineEdit(this);
    label_edit_->setPlaceholderText(QStringLiteral("Etichetta opzionale (es. NightOwl EURUSD Demo)"));
    form->addRow(QStringLiteral("Etichetta:"), label_edit_);

    root->addLayout(form);

    auto* p_hdr = new QHBoxLayout();
    auto* p_lbl = new QLabel(QStringLiteral("Parametri JSON:"), this);
    p_lbl->setObjectName(QStringLiteral("HudCaption"));
    auto* load_file_btn = new QPushButton(QStringLiteral("CARICA DA FILE (.set/.json)"), this);
    load_file_btn->setObjectName(QStringLiteral("CompactBtn"));
    load_file_btn->setToolTip(QStringLiteral("Importa parametri da preset MT5 .set o file .json"));
    p_hdr->addWidget(p_lbl);
    p_hdr->addStretch(1);
    p_hdr->addWidget(load_file_btn);
    root->addLayout(p_hdr);

    params_edit_ = new QPlainTextEdit(this);
    QFont mono(QStringLiteral("Consolas"));
    mono.setPointSize(8);
    params_edit_->setFont(mono);
    params_edit_->setMinimumHeight(140);
    root->addWidget(params_edit_, 1);

    enable_chk_ = new QCheckBox(
        edit_mode_
            ? QStringLiteral("Bot abilitato (ATTIVA)")
            : QStringLiteral("Abilita esecuzione immediata dopo il lancio (Safe Default: OFF)"),
        this);
    enable_chk_->setChecked(false);
    root->addWidget(enable_chk_);

    warning_label_ = new QLabel(this);
    warning_label_->setWordWrap(true);
    warning_label_->setStyleSheet(QStringLiteral("color: #FFB300; font-size: 8.5pt;"));
    root->addWidget(warning_label_);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel | QDialogButtonBox::Ok, this);
    if (auto* ok_btn = buttons->button(QDialogButtonBox::Ok)) {
        ok_btn->setText(edit_mode_ ? QStringLiteral("APPLICA MODIFICHE") : QStringLiteral("LANCIA BOT"));
        ok_btn->setObjectName(QStringLiteral("ActionAccentBtn"));
    }
    if (auto* cancel_btn = buttons->button(QDialogButtonBox::Cancel)) {
        cancel_btn->setText(QStringLiteral("Annulla"));
    }
    root->addWidget(buttons);

    connect(type_combo_, &QComboBox::currentIndexChanged, this, &LaunchBotDialog::on_type_changed);
    connect(preset_combo_, &QComboBox::currentIndexChanged, this, &LaunchBotDialog::on_preset_changed);
    connect(account_combo_, &QComboBox::currentIndexChanged, this, &LaunchBotDialog::on_account_changed);
    connect(id_spin_, &QSpinBox::valueChanged, this, &LaunchBotDialog::on_id_changed);
    connect(load_file_btn, &QPushButton::clicked, this, &LaunchBotDialog::on_load_params_file_clicked);
    connect(buttons, &QDialogButtonBox::accepted, this, &LaunchBotDialog::on_accept_clicked);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);

    if (edit_mode_) {
        apply_existing_bot_fields();
    } else {
        populate_symbols_for_selected_account();
        on_type_changed(type_combo_->currentIndex());
        update_id_warning();
    }
}

void LaunchBotDialog::apply_existing_bot_fields() {
    if (!edit_existing_.has_value()) {
        return;
    }
    const auto& info = *edit_existing_;

    // 1. Seleziona tipo bot e popola preset senza sovrascrivere simbolo/TF/JSON esistenti
    const int type_idx = type_combo_->findData(QString::fromStdString(info.type_key));
    if (type_idx >= 0) {
        type_combo_->blockSignals(true);
        type_combo_->setCurrentIndex(type_idx);
        type_combo_->blockSignals(false);
    }
    if (const auto desc_opt = strategy::StrategyFactory::find_descriptor(info.type_key)) {
        desc_label_->setText(QString::fromStdString(desc_opt->description));
        preset_combo_->blockSignals(true);
        preset_combo_->clear();
        for (const auto& p : desc_opt->presets) {
            preset_combo_->addItem(QString::fromStdString(p.display_name), QString::fromStdString(p.preset_id));
        }
        preset_combo_->blockSignals(false);
    }

    // 2. Seleziona account (aggiungendo voce se non gia' presente)
    const QString target_srv = QString::fromStdString(info.account.server);
    const QString target_login = QString::number(info.account.login);
    int acc_idx = -1;
    for (int i = 0; i < account_combo_->count(); ++i) {
        const QStringList pair = account_combo_->itemData(i).toStringList();
        if (pair.size() >= 2 && pair[0] == target_srv && pair[1] == target_login) {
            acc_idx = i;
            break;
        }
    }
    if (acc_idx < 0 && (!info.account.server.empty() || info.account.login != 0)) {
        const QString custom_txt = QStringLiteral("%1:%2").arg(target_srv).arg(info.account.login);
        account_combo_->insertItem(
            0,
            custom_txt,
            QVariant::fromValue(QStringList{target_srv, target_login}));
        acc_idx = 0;
    }
    if (acc_idx >= 0) {
        account_combo_->blockSignals(true);
        account_combo_->setCurrentIndex(acc_idx);
        account_combo_->blockSignals(false);
    }

    // 3. Popola e seleziona simbolo
    populate_symbols_for_selected_account();
    const QString sym_q = QString::fromStdString(info.symbol);
    const int sym_idx = symbol_combo_->findText(sym_q);
    if (sym_idx >= 0) {
        symbol_combo_->setCurrentIndex(sym_idx);
    } else {
        symbol_combo_->setCurrentText(sym_q);
    }

    // 4. Timeframe, etichetta, JSON e stato
    const int tf_idx = tf_combo_->findData(static_cast<int>(info.timeframe));
    if (tf_idx >= 0) {
        tf_combo_->setCurrentIndex(tf_idx);
    }
    label_edit_->setText(QString::fromStdString(info.label));
    label_edit_->setProperty("auto_label", false);
    params_edit_->setPlainText(QString::fromStdString(info.params_json.dump(2)));
    enable_chk_->setChecked(info.enabled);
    update_id_warning();
}

void LaunchBotDialog::populate_accounts() {
    account_combo_->clear();
    std::set<std::pair<std::string, std::int64_t>> seen;

    for (const auto& acc : config_.accounts) {
        seen.emplace(acc.server, acc.login);
        const QString lbl = acc.label.empty()
                                ? QString::fromStdString(acc.server)
                                : QString::fromStdString(acc.label);
        const QString text = QStringLiteral("%1 (%2:%3)")
                                 .arg(lbl)
                                 .arg(QString::fromStdString(acc.server))
                                 .arg(acc.login);
        account_combo_->addItem(
            text,
            QVariant::fromValue(QStringList{QString::fromStdString(acc.server), QString::number(acc.login)}));
    }

    for (const auto& live : live_accounts_) {
        if (seen.contains({live.key.server, live.key.login})) {
            continue;
        }
        seen.emplace(live.key.server, live.key.login);
        const QString text = QStringLiteral("LIVE %1:%2")
                                 .arg(QString::fromStdString(live.key.server))
                                 .arg(live.key.login);
        account_combo_->addItem(
            text,
            QVariant::fromValue(QStringList{QString::fromStdString(live.key.server), QString::number(live.key.login)}));
    }

    account_combo_->addItem(
        QStringLiteral("Qualsiasi Account (Wildcard)"),
        QVariant::fromValue(QStringList{QString(), QStringLiteral("0")}));
}

void LaunchBotDialog::populate_symbols_for_selected_account() {
    const QString prev_sym = symbol_combo_->currentText();
    symbol_combo_->clear();

    const QStringList acc_data = account_combo_->currentData().toStringList();
    const std::string srv = (acc_data.size() >= 1) ? acc_data[0].toStdString() : std::string{};
    const std::int64_t login = (acc_data.size() >= 2) ? acc_data[1].toLongLong() : 0;

    std::set<std::string> syms;
    for (const auto& acc : config_.accounts) {
        if (srv.empty() || (acc.server == srv && (acc.login == login || acc.login == 0))) {
            for (const auto& s : acc.symbol_whitelist) {
                syms.insert(s);
            }
        }
    }
    if (syms.empty()) {
        syms = {"EURUSD", "GBPUSD", "XAUUSD", "DE40", "USTEC"};
    } else {
        syms.insert("XAUUSD");
    }

    for (const auto& s : syms) {
        symbol_combo_->addItem(QString::fromStdString(s));
    }
    if (!prev_sym.isEmpty()) {
        const int idx = symbol_combo_->findText(prev_sym);
        if (idx >= 0) {
            symbol_combo_->setCurrentIndex(idx);
        } else {
            symbol_combo_->setCurrentText(prev_sym);
        }
    }
}

void LaunchBotDialog::on_type_changed(int /*index*/) {
    const std::string type_key = type_combo_->currentData().toString().toStdString();
    const auto desc_opt = strategy::StrategyFactory::find_descriptor(type_key);
    if (!desc_opt.has_value()) {
        return;
    }

    desc_label_->setText(QString::fromStdString(desc_opt->description));
    preset_combo_->blockSignals(true);
    preset_combo_->clear();
    for (const auto& p : desc_opt->presets) {
        preset_combo_->addItem(QString::fromStdString(p.display_name), QString::fromStdString(p.preset_id));
    }
    preset_combo_->blockSignals(false);

    if (!desc_opt->presets.empty()) {
        on_preset_changed(0);
    }
}

void LaunchBotDialog::on_preset_changed(int index) {
    if (index < 0) {
        return;
    }
    const std::string type_key = type_combo_->currentData().toString().toStdString();
    const auto desc_opt = strategy::StrategyFactory::find_descriptor(type_key);
    if (!desc_opt.has_value() || static_cast<std::size_t>(index) >= desc_opt->presets.size()) {
        return;
    }
    const auto& preset = desc_opt->presets[static_cast<std::size_t>(index)];

    const QString sym_q = QString::fromStdString(preset.symbol);
    const int sym_idx = symbol_combo_->findText(sym_q);
    if (sym_idx >= 0) {
        symbol_combo_->setCurrentIndex(sym_idx);
    } else {
        symbol_combo_->setCurrentText(sym_q);
    }

    const int tf_idx = tf_combo_->findData(static_cast<int>(preset.timeframe));
    if (tf_idx >= 0) {
        tf_combo_->setCurrentIndex(tf_idx);
    }

    params_edit_->setPlainText(QString::fromStdString(preset.params.dump(2)));
    if (label_edit_->text().trimmed().isEmpty() || label_edit_->property("auto_label").toBool()) {
        label_edit_->setText(
            QStringLiteral("%1 (%2)").arg(QString::fromStdString(desc_opt->display_name)).arg(sym_q));
        label_edit_->setProperty("auto_label", true);
    }
}

void LaunchBotDialog::on_account_changed(int /*index*/) {
    populate_symbols_for_selected_account();
    update_id_warning();
}

void LaunchBotDialog::on_id_changed(int /*value*/) {
    update_id_warning();
}

void LaunchBotDialog::update_id_warning() {
    const auto sid = static_cast<core::StrategyId>(id_spin_->value());
    QStringList warns;

    const bool same_editing_id = edit_mode_ && edit_existing_.has_value() && (sid == edit_existing_->strategy_id);
    if (!same_editing_id && strategy_host_ != nullptr && strategy_host_->find_strategy(sid).has_value()) {
        warns.push_back(QStringLiteral("Strategy ID #%1 gia' in uso in StrategyHost.").arg(sid));
    }

    const QStringList acc_data = account_combo_->currentData().toStringList();
    const std::string srv = (acc_data.size() >= 1) ? acc_data[0].toStdString() : std::string{};
    const std::int64_t login = (acc_data.size() >= 2) ? acc_data[1].toLongLong() : 0;

    if (!srv.empty()) {
        for (const auto& acc : config_.accounts) {
            if (acc.server == srv && (acc.login == login || acc.login == 0)) {
                if (!acc.managed_strategy_ids.empty() &&
                    std::find(acc.managed_strategy_ids.begin(), acc.managed_strategy_ids.end(), sid) ==
                        acc.managed_strategy_ids.end()) {
                    warns.push_back(QStringLiteral(
                        "Attenzione: ID #%1 non e' incluso in managed_strategy_ids dell'account (verra' bloccato da R01 in Live).")
                                        .arg(sid));
                }
                break;
            }
        }
    }

    warning_label_->setStyleSheet(QStringLiteral("color: #FFB300; font-size: 8.5pt;"));
    warning_label_->setText(warns.join(QStringLiteral("\n")));
    warning_label_->setVisible(!warns.isEmpty());
}

void LaunchBotDialog::on_load_params_file_clicked() {
    const std::string type_key = type_combo_->currentData().toString().toStdString();
    const QString path = QFileDialog::getOpenFileName(
        this,
        QStringLiteral("Carica Parametri Bot (.set MT5 o .json)"),
        QString(),
        QStringLiteral("Parametri Bot (*.set *.json);;Preset MT5 (*.set);;File JSON (*.json)"));
    if (path.isEmpty()) {
        return;
    }

    nlohmann::json base = nlohmann::json::object();
    try {
        const auto cur_txt = params_edit_->toPlainText().trimmed();
        if (!cur_txt.isEmpty()) {
            base = nlohmann::json::parse(cur_txt.toStdString());
        }
    } catch (...) {
        if (auto proto = strategy::StrategyFactory::create(type_key, 1u)) {
            base = proto->default_params();
        }
    }

    const std::filesystem::path fs_path(path.toStdWString());
    const auto res = strategy::load_strategy_params_from_file(fs_path, type_key, base);
    if (!res.ok) {
        warning_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        warning_label_->setText(QString::fromStdString(res.error));
        warning_label_->setVisible(true);
        return;
    }

    params_edit_->setPlainText(QString::fromStdString(res.params.dump(2)));
    warning_label_->setStyleSheet(QStringLiteral("color: #00E676; font-size: 8.5pt;"));
    warning_label_->setText(
        QStringLiteral("Caricati %1 parametri (%2) da %3.")
            .arg(res.mapped_keys_count)
            .arg(QString::fromStdString(res.source_format))
            .arg(QString::fromStdString(fs_path.filename().string())));
    warning_label_->setVisible(true);
}

void LaunchBotDialog::on_accept_clicked() {
    const auto sid = static_cast<core::StrategyId>(id_spin_->value());
    const bool same_editing_id = edit_mode_ && edit_existing_.has_value() && (sid == edit_existing_->strategy_id);
    if (!same_editing_id && strategy_host_ != nullptr && strategy_host_->find_strategy(sid).has_value()) {
        warning_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        warning_label_->setText(QStringLiteral("Strategy ID #%1 gia' occupato: scegli un ID libero.").arg(sid));
        warning_label_->setVisible(true);
        return;
    }

    const std::string type_key = type_combo_->currentData().toString().toStdString();
    auto strat = strategy::StrategyFactory::create(type_key, sid);
    if (!strat) {
        warning_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        warning_label_->setText(QStringLiteral("Tipo bot non supportato."));
        warning_label_->setVisible(true);
        return;
    }

    nlohmann::json parsed;
    try {
        parsed = nlohmann::json::parse(params_edit_->toPlainText().toStdString());
    } catch (const std::exception& ex) {
        warning_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        warning_label_->setText(QStringLiteral("JSON non valido: %1").arg(QString::fromUtf8(ex.what())));
        warning_label_->setVisible(true);
        return;
    }

    std::string val_err;
    if (!strat->validate_params(parsed, val_err)) {
        warning_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        warning_label_->setText(QStringLiteral("Parametri non validi: %1").arg(QString::fromStdString(val_err)));
        warning_label_->setVisible(true);
        return;
    }

    const QString sym_clean = symbol_combo_->currentText().trimmed().toUpper();
    if (sym_clean.isEmpty()) {
        warning_label_->setStyleSheet(QStringLiteral("color: #FF5252; font-size: 8.5pt;"));
        warning_label_->setText(QStringLiteral("Specificare un simbolo valido."));
        warning_label_->setVisible(true);
        return;
    }

    const QStringList acc_data = account_combo_->currentData().toStringList();
    core::AccountKey acc;
    if (acc_data.size() >= 2) {
        acc.server = acc_data[0].toStdString();
        acc.login = acc_data[1].toLongLong();
    }

    result_.strategy_id = sid;
    result_.type_key = type_key;
    result_.label = label_edit_->text().trimmed().toStdString();
    result_.account = acc;
    result_.symbol = sym_clean.toStdString();
    result_.timeframe = static_cast<market::Timeframe>(tf_combo_->currentData().toInt());
    result_.params = std::move(parsed);
    result_.enable_immediately = enable_chk_->isChecked();
    accept();
}

LaunchBotRequest LaunchBotDialog::request() const {
    return result_;
}

}  // namespace cpp_terminal::ui
