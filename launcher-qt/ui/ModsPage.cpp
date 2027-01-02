// FR : Page « Mods » : liste des mods, interrupteur [ ON ] / [ OFF ], priorité, conflits, import, restauration (DEC-136).
#include "ui/ModsPage.hpp"

#include "core/Lang.hpp"

#include "ui/SiteWidgets.hpp"
#include "ui/PathChooser.hpp"

#include "ui/AppContext.hpp"
#include "ui/SiteClient.hpp"

#include "core/Logger.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace dbzl::ui {

namespace {

bool ask(QWidget* parent, const QString& title, const QString& text, const QString& yes, const QString& no, QCheckBox* check = nullptr) {
    QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, parent);
    QPushButton* y = box.addButton(yes, QMessageBox::AcceptRole);
    QPushButton* n = box.addButton(no, QMessageBox::RejectRole);
    if (check) box.setCheckBox(check);
    box.setDefaultButton(n);
    box.setEscapeButton(n);
    box.exec();
    return box.clickedButton() == y;
}

void tell(QWidget* parent, const QString& title, const QString& text, QMessageBox::Icon icon = QMessageBox::Information) {
    QMessageBox box(icon, title, text, QMessageBox::Ok, parent);
    box.exec();
}

QString kindName(ModConflict::Kind k) {
    switch (k) {
    case ModConflict::Kind::Texture: return TR("Textures");
    case ModConflict::Kind::AfsEntry: return TR("Fichier du disque");
    case ModConflict::Kind::Patch: return TR("Valeurs en mémoire");
    }
    return {};
}

QString compatShort(ModCompat c) {
    switch (c) {
    case ModCompat::Compatible: return TR("cette version");
    case ModCompat::Unspecified: return TR("version non précisée");
    case ModCompat::OtherVersion: return TR("autre version : ignoré");
    case ModCompat::UnknownGame: return TR("version inconnue : ignoré");
    }
    return {};
}

} // namespace

ModsPage::ModsPage(AppContext& ctx, QWidget* parent)
    : QWidget(parent), ctx_(ctx), mods_(ctx.layout.root(), ctx.layout.backups()) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 28, 40, 20);
    root->setSpacing(12);
    auto* title = new PageTitle(TR("Mods"));
    auto* sub = new QLabel(TR("Les mods remplacent des textures, des fichiers ou des valeurs au lancement du jeu, sans jamais modifier l'ISO. "
                                          "Le mod le plus haut dans la liste a la priorité quand deux mods changent la même chose."));
    sub->setObjectName(QStringLiteral("muted"));
    sub->setWordWrap(true);
    root->addWidget(title);
    root->addWidget(sub);

    auto* vrow = new QHBoxLayout;
    auto* vl = new QLabel(TR("Version du jeu :"));
    version_ = new QComboBox;
    version_->setMinimumWidth(320);
    vrow->addWidget(vl);
    vrow->addWidget(version_);
    vrow->addStretch(1);
    root->addLayout(vrow);

    auto* body = new QHBoxLayout;
    body->setSpacing(18);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    rowsHost_ = new QWidget;
    rows_ = new QVBoxLayout(rowsHost_);
    rows_->setContentsMargins(0, 0, 8, 0);
    rows_->setSpacing(8);
    empty_ = new QLabel(TR("Aucun mod. Importez un dossier de mod ou une archive .zip (mod de DBZ Studio, pack de textures)."));
    empty_->setObjectName(QStringLiteral("hint"));
    empty_->setWordWrap(true);
    empty_->setAlignment(Qt::AlignCenter);
    rows_->addWidget(empty_);
    rows_->addStretch(1);
    scroll->setWidget(rowsHost_);
    body->addWidget(scroll, 3);

    auto* sideHost = new QWidget; // scrolls on a phone
    auto* side = new QVBoxLayout(sideHost);
    side->setContentsMargins(0, 0, 8, 0);
    details_ = new QLabel;
    details_->setWordWrap(true);
    details_->setTextFormat(Qt::RichText);
    details_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    details_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details_->setMinimumWidth(280);
    auto* ct = new QLabel(TR("Conflits entre mods actifs"));
    ct->setObjectName(QStringLiteral("sectionTitle"));
    conflicts_ = new QListWidget;
    conflicts_->setWordWrap(true);
    conflicts_->setMinimumHeight(44);
    conflicts_->setSelectionMode(QAbstractItemView::SingleSelection);
    side->addWidget(details_, 2);
    side->addWidget(ct);
    side->addWidget(conflicts_, 3);
    auto* sideScroll = new QScrollArea;
    sideScroll->setWidgetResizable(true);
    sideScroll->setFrameShape(QFrame::NoFrame);
    sideScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    sideScroll->setFocusPolicy(Qt::NoFocus);
    sideScroll->setWidget(sideHost);
    body->addWidget(sideScroll, 2);
    root->addLayout(body, 1);

    auto* jobRow = new QHBoxLayout;
    jobText_ = new QLabel;
    jobText_->setObjectName(QStringLiteral("muted"));
    progress_ = new GaugeBar;
    progress_->setRange(0, 1000);
    progress_->setTextVisible(false);
    progress_->setMaximumHeight(8);
    cancel_ = new SlantButton(TR("Annuler"));
    jobRow->addWidget(jobText_, 1);
    jobRow->addWidget(progress_, 1);
    jobRow->addWidget(cancel_);
    root->addLayout(jobRow);
    progress_->hide();
    cancel_->hide();

    // two rows: they fit the smallest window (800 px)
    auto* buttons = new QHBoxLayout;
    auto* buttons2 = new QHBoxLayout;
    importDir_ = new SlantButton(TR("Importer un dossier…"));
    importDir_->setObjectName(QStringLiteral("secondary"));
    importZip_ = new SlantButton(TR("Importer une archive (.zip)…"));
    importZip_->setObjectName(QStringLiteral("secondary"));
    openDir_ = new SlantButton(TR("Ouvrir le dossier des mods"));
    remove_ = new SlantButton(TR("Retirer le mod (.zip)…"));
    remove_->setObjectName(QStringLiteral("danger"));
    restore_ = new SlantButton(TR("Restaurer l'état d'origine…"));
    restore_->setObjectName(QStringLiteral("danger"));
    back_ = new SlantButton(TR("Retour"));
    buttons->addWidget(importDir_);
    buttons->addWidget(importZip_);
    buttons->addWidget(openDir_);
    buttons->addStretch(1);
    buttons2->addWidget(remove_);
    buttons2->addStretch(1);
    buttons2->addWidget(restore_);
    buttons2->addWidget(back_);
    root->addLayout(buttons);
    root->addLayout(buttons2);

    connect(version_, &QComboBox::currentIndexChanged, this, [this] {
        wantedSerial_ = currentSerial();
        rebuildRows();
    });
    connect(importDir_, &QPushButton::clicked, this, &ModsPage::importFolder);
    connect(importZip_, &QPushButton::clicked, this, &ModsPage::importArchive);
    connect(openDir_, &QPushButton::clicked, this, [this] {
        QDir().mkpath(mods_.modsDir());
        Q_EMIT openFolderRequested(mods_.modsDir());
    });
    connect(remove_, &QPushButton::clicked, this, [this] {
        if (!selected_.isEmpty()) removeMod(selected_);
    });
    connect(restore_, &QPushButton::clicked, this, &ModsPage::restore);
    connect(back_, &QPushButton::clicked, this, &ModsPage::back);
    connect(cancel_, &QPushButton::clicked, this, [this] {
        if (cancelFlag_) *cancelFlag_ = true;
        if (site_) site_->cancelDownload();
        jobText_->setText(TR("Annulation…"));
    });
    // details follow the focus (gamepad, keyboard) as well as the mouse
    connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        if (!now || !isAncestorOf(now)) return;
        const QString id = now->property("modId").toString();
        if (id.isEmpty()) return;
        focusKey_ = now->property("modKey").toString();
        showDetails(id);
    });
    fillVersions();
    showDetails({});
}

ModsPage::~ModsPage() {
    if (job_) {
        if (cancelFlag_) *cancelFlag_ = true;
        job_->wait();
    }
}

void ModsPage::fillVersions() {
    const QSignalBlocker block(version_);
    version_->clear();
    QStringList serials;
    for (const Project& p : ctx_.games.projects())
        if (!p.serial.isEmpty() && !serials.contains(p.serial)) serials.append(p.serial);
    for (const CatalogVersion& v : ctx_.catalog.versions())
        if (v.support == SupportLevel::Playable && !serials.contains(v.serial)) serials.append(v.serial);
    for (const QString& s : serials) {
        const auto v = ctx_.catalog.find(s);
        version_->addItem(v ? QStringLiteral("%1 — %2 (%3)").arg(v->title, translated(v->region), s) : s, s);
    }
    const int i = version_->findData(wantedSerial_);
    version_->setCurrentIndex(i >= 0 ? i : 0);
}

QString ModsPage::currentSerial() const { return version_->currentData().toString(); }

void ModsPage::setCurrentVersion(const QString& serial) {
    wantedSerial_ = serial;
    fillVersions();
    rebuildRows();
}

void ModsPage::reload() {
    siteFailed_.clear();
    if (!busy()) run(TR("Lecture des mods…"), {});
    fetchSite();
}

void ModsPage::focusFirst() {
    for (QPushButton* b : rowsHost_->findChildren<QPushButton*>())
        if (b->property("modKey").toString().endsWith(QLatin1String("/toggle"))) {
            b->setFocus(Qt::OtherFocusReason);
            return;
        }
    importZip_->setFocus(Qt::OtherFocusReason);
}

void ModsPage::run(const QString& what, Action action) {
    if (busy()) {
        jobText_->setText(TR("Une opération est en cours : attendez qu'elle se termine."));
        return;
    }
    cancelFlag_ = std::make_shared<std::atomic_bool>(false);
    jobText_->setText(what);
    progress_->setValue(0);
    progress_->show();
    cancel_->show();
    const ModManager mm = mods_;
    auto cancel = cancelFlag_;
    QPointer<ModsPage> self(this);
    job_ = QThread::create([mm, action, cancel, self] {
        Result r;
        QElapsedTimer clock;
        clock.start();
        qint64 last = -1000;
        const ProgressFn progress = [&](qint64 done, qint64 total) {
            if (clock.elapsed() - last < 100 || total <= 0) return; // at most 10 updates per second
            last = clock.elapsed();
            const int v = static_cast<int>(done * 1000 / total);
            if (self) QMetaObject::invokeMethod(self, [self, v] { if (self) self->progress_->setValue(v); }, Qt::QueuedConnection);
        };
        if (action) action(mm, r, progress, cancel.get());
        r.mods = mm.scan(&r.log);
        r.analysis = mm.analyse(progress, cancel.get());
        if (self) QMetaObject::invokeMethod(self, [self, r] { if (self) self->finished(r); }, Qt::QueuedConnection);
    });
    connect(job_, &QThread::finished, this, [this] {
        job_->deleteLater();
        job_ = nullptr;
        progress_->hide();
        cancel_->hide();
        // after finished(r) (queued before the thread ended): the job is over,
        // so the question about critical conflicts may be asked now
        if (isVisible()) checkCritical(); // the launcher also reads the mods in the background
        if (auto next = std::exchange(after_, {})) next(lastOk_);
        else reconcile();
    });
    job_->start();
}

void ModsPage::finished(const Result& r) {
    list_ = r.mods;
    scanned_ = true;
    lastOk_ = r.error.isEmpty();
    analysis_ = r.analysis;
    jobText_->setText(r.error.isEmpty() ? r.message : r.error);
    conflicts_->clear();
    auto nameOf = [this](const QString& id) {
        for (const ModInfo& m : list_)
            if (m.id == id) return m.name;
        return id;
    };
    for (const ModConflict& c : analysis_.conflicts) {
        QStringList losers;
        for (int i = 1; i < c.mods.size(); ++i) losers.append(nameOf(c.mods[i]));
        auto* it = new QListWidgetItem(TR("%1 %2 : %3\nGagnant (priorité) : %4 ; cède : %5")
                                           .arg(c.critical ? TR("[CRITIQUE]") : TR("[info]"), kindName(c.kind), c.what,
                                                nameOf(c.winner), losers.join(QStringLiteral(", "))));
        if (c.critical) it->setForeground(QColor(0xff, 0x6b, 0x5b));
        conflicts_->addItem(it);
    }
    for (const QString& n : analysis_.notes) conflicts_->addItem(QStringLiteral("[!] ") + n);
    for (const QString& n : r.log) conflicts_->addItem(TR("[ignoré] ") + n);
    if (analysis_.cancelled) conflicts_->addItem(TR("[!] Analyse des conflits annulée : liste incomplète."));
    if (conflicts_->count() == 0) conflicts_->addItem(TR("Aucun conflit entre les mods actifs."));
    rebuildRows();
    if (r.quiet || !isVisible()) return;
    if (!r.error.isEmpty()) tell(this, TR("Mods"), (QStringList{r.error} + r.details).join(QStringLiteral("\n")), QMessageBox::Warning);
    else if (!r.details.isEmpty()) tell(this, TR("Mods"), r.details.join(QStringLiteral("\n")));
}

void ModsPage::rebuildRows() {
    const QString keep = focusKey_;
    const bool hadFocus = QApplication::focusWidget() && rowsHost_->isAncestorOf(QApplication::focusWidget());
    // previous rows removed (the "empty" label and the final stretch stay)
    for (QFrame* f : rowsHost_->findChildren<QFrame*>(QString(), Qt::FindDirectChildrenOnly))
        if (f->property("modRow").toBool()) delete f;
    empty_->setVisible(list_.isEmpty());
    const QString serial = currentSerial();
    QPushButton* refocus = nullptr;
    for (int i = 0; i < list_.size(); ++i) {
        const ModInfo& m = list_[i];
        QString compatText;
        const ModCompat compat = ModManager::compatibility(m, serial, ctx_.catalog, &compatText);
        auto* row = new QFrame;
        row->setObjectName(QStringLiteral("statusPanel"));
        row->setProperty("modRow", true);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(12, 8, 12, 8);
        auto* tog = new SlantButton(m.enabled ? QStringLiteral("[ ON ]") : QStringLiteral("[ OFF ]"));
        tog->setCheckable(true);
        tog->setChecked(m.enabled);
        tog->setObjectName(m.enabled ? QStringLiteral("primary") : QStringLiteral("secondary"));
        tog->setMinimumWidth(96);
        tog->setToolTip(m.enabled ? TR("Actif : cliquez pour désactiver") : TR("Inactif : cliquez pour activer"));
        auto* text = new QVBoxLayout;
        auto* name = new QLabel(QStringLiteral("<b>%1</b> %2").arg(m.name.toHtmlEscaped(), m.version.isEmpty() ? QString() : QStringLiteral("v") + m.version.toHtmlEscaped()));
        const auto v = ctx_.catalog.find(m.game);
        const QString game = m.game.isEmpty() ? TR("toutes versions")
                                              : v ? QStringLiteral("%1, %2 (%3)").arg(v->title, translated(v->region), m.game) : m.game;
        auto* line = new QLabel(QStringLiteral("%1 · %2 · %3%4")
                                    .arg(m.enabled ? TR("Actif") : TR("Inactif"), game, compatShort(compat),
                                         m.author.isEmpty() ? QString() : QStringLiteral(" · ") + m.author));
        line->setObjectName(QStringLiteral("muted"));
        line->setWordWrap(true); // narrow windows (800 px, Steam Deck): no horizontal scrolling
        line->setToolTip(compatText);
        auto* desc = new QLabel(m.description);
        desc->setObjectName(QStringLiteral("muted"));
        desc->setWordWrap(true);
        name->setWordWrap(true);
        text->addWidget(name);
        text->addWidget(line);
        if (!m.description.isEmpty()) text->addWidget(desc);
        auto* up = new SlantButton(QStringLiteral("▲"));
        auto* down = new SlantButton(QStringLiteral("▼"));
        up->setToolTip(TR("Priorité plus haute"));
        down->setToolTip(TR("Priorité plus basse"));
        up->setEnabled(i > 0);
        down->setEnabled(i + 1 < list_.size());
        h->addWidget(tog);
        h->addLayout(text, 1);
        h->addWidget(up);
        h->addWidget(down);
        const QString id = m.id;
        for (auto [b, k] : {std::pair{tog, "toggle"}, std::pair{up, "up"}, std::pair{down, "down"}}) {
            b->setProperty("modId", id);
            b->setProperty("modKey", id + QLatin1Char('/') + QLatin1String(k));
            if (b->property("modKey").toString() == keep && b->isEnabled()) refocus = b;
        }
        if (!refocus && hadFocus && keep.startsWith(id + QLatin1Char('/'))) refocus = tog; // an arrow at the edge became disabled
        const bool on = m.enabled;
        connect(tog, &QPushButton::clicked, this, [this, id, on] { toggle(id, !on); });
        connect(up, &QPushButton::clicked, this, [this, id] { moveMod(id, -1); });
        connect(down, &QPushButton::clicked, this, [this, id] { moveMod(id, 1); });
        rows_->insertWidget(rows_->count() - 1, row);
    }
    addSiteRows(keep, &refocus);
    if (refocus && hadFocus) refocus->setFocus(Qt::OtherFocusReason);
    bool found = false;
    for (const ModInfo& m : list_) found |= m.id == selected_;
    showDetails(found ? selected_ : (list_.isEmpty() ? QString() : list_.first().id));
}

void ModsPage::showDetails(const QString& id) {
    selected_ = id;
    const ModInfo* m = nullptr;
    for (const ModInfo& x : list_)
        if (x.id == id) m = &x;
    remove_->setEnabled(m && m->zipped);
    remove_->setToolTip(m && !m->zipped ? TR("Un mod en dossier n'est jamais supprimé par le lanceur.") : QString());
    if (!m) {
        details_->setText(TR("<span>Dossier des mods : %1<br>État : %2</span>").arg(mods_.modsDir().toHtmlEscaped(), mods_.statePath().toHtmlEscaped()));
        return;
    }
    QString compat;
    ModManager::compatibility(*m, currentSerial(), ctx_.catalog, &compat);
    QStringList what;
    if (m->legacyPack) what << TR("pack de textures");
    else if (!m->textures.isEmpty()) what << TR("textures (%1)").arg(m->textures.toHtmlEscaped());
    if (m->files) what << TR("%1 fichier(s) du disque").arg(m->files);
    if (m->patches) what << TR("%1 valeur(s) en mémoire").arg(m->patches);
    details_->setText(TR("<h3>%1</h3><p>%2</p><p>Identifiant : %3<br>Version : %4<br>Auteur : %5<br>Jeu : %6<br>Priorité : %7 sur %8<br>"
                                     "Contenu : %9<br>Réglable dans le jeu : %10<br>Emplacement : %11</p><p>%12</p>")
                          .arg(m->name.toHtmlEscaped(), m->description.toHtmlEscaped(), m->id.toHtmlEscaped(),
                               m->version.isEmpty() ? QStringLiteral("—") : m->version.toHtmlEscaped(),
                               m->author.isEmpty() ? QStringLiteral("—") : m->author.toHtmlEscaped(),
                               m->game.isEmpty() ? TR("non précisé") : m->game.toHtmlEscaped())
                          .arg(m->priority + 1)
                          .arg(list_.size())
                          .arg(what.isEmpty() ? TR("rien") : what.join(QStringLiteral(", ")),
                               m->gameScope ? TR("oui") : TR("non (lanceur seulement)"), m->root.toHtmlEscaped(),
                               compat.toHtmlEscaped()));
}

void ModsPage::checkCritical() {
    if (asking_ || busy()) return;
    QStringList disable;
    asking_ = true;
    auto nameOf = [this](const QString& id) {
        for (const ModInfo& m : list_)
            if (m.id == id) return m.name;
        return id;
    };
    for (const QString& loser : analysis_.criticalLosers()) {
        QStringList lines, keyParts;
        QString winner;
        for (const ModConflict& c : analysis_.conflicts)
            if (c.critical && c.mods.mid(1).contains(loser)) {
                lines << TR("• %1 : %2 (%3 gagne)").arg(kindName(c.kind), c.what, nameOf(c.winner));
                keyParts << c.what;
                winner = c.winner;
            }
        const QString key = loser + QLatin1Char('|') + keyParts.join(QLatin1Char('|'));
        if (kept_.contains(key)) continue;
        // the safe answer (default button, Escape, B on the gamepad) is to
        // switch the lower-priority mod off: kept only if the player confirms
        const bool keep = ask(this, TR("Conflit critique"),
                             TR("« %1 » change les mêmes données qu'un mod de priorité plus haute, avec un contenu différent :\n\n%2\n\n"
                                            "Le jeu utiliserait la version du mod prioritaire, ce qui peut mélanger deux mods incompatibles. "
                                            "« %1 » va être désactivé, sauf si vous choisissez de garder les deux.")
                                 .arg(nameOf(loser), lines.join(QLatin1Char('\n'))),
                             TR("Garder les deux (%1 gagne)").arg(nameOf(winner)), TR("Désactiver « %1 »").arg(nameOf(loser)));
        if (keep) kept_.insert(key);
        else disable << loser;
    }
    asking_ = false;
    if (disable.isEmpty()) return;
    run(TR("Désactivation des mods en conflit…"), [disable](const ModManager& mm, Result& r, const ProgressFn&, const std::atomic_bool*) {
        for (const QString& id : disable) {
            QString err;
            if (!mm.setEnabled(id, false, &err)) r.error = err;
        }
        r.message = TR("Désactivé(s) pour conflit critique : %1").arg(disable.join(QStringLiteral(", ")));
    });
}

void ModsPage::toggle(const QString& id, bool on) {
    run(on ? TR("Activation…") : TR("Désactivation…"), [id, on](const ModManager& mm, Result& r, const ProgressFn&, const std::atomic_bool*) {
        if (!mm.setEnabled(id, on, &r.error)) return;
        r.message = on ? TR("Mod activé : il s'applique au prochain lancement du jeu.") : TR("Mod désactivé.");
    });
}

void ModsPage::moveMod(const QString& id, int delta) {
    run(TR("Changement de priorité…"), [id, delta](const ModManager& mm, Result& r, const ProgressFn&, const std::atomic_bool*) {
        if (mm.move(id, delta, &r.error)) r.message = TR("Priorité enregistrée.");
    });
}

void ModsPage::importFolder() {
    if (job_) return;
    const QString dir = chooseFolder(this, TR("Choisir le dossier du mod (avec son mod.json)"),
                                                          QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
    if (dir.isEmpty()) return;
    const QString serial = currentSerial();
    const GameCatalog cat = ctx_.catalog;
    run(TR("Import du dossier…"), [dir, serial, cat](const ModManager& mm, Result& r, const ProgressFn& p, const std::atomic_bool* c) {
        const ModImportResult ir = mm.importFolder(dir, p, c);
        if (!ir.ok) {
            r.error = ir.error;
            return;
        }
        r.message = TR("Mod ajouté et activé : %1").arg(ir.name);
        r.details << r.message << ir.warnings;
        for (const ModInfo& m : mm.scan())
            if (m.id == ir.id) {
                QString t;
                ModManager::compatibility(m, serial, cat, &t);
                r.details << t;
            }
        r.details << TR("Il s'applique au prochain lancement du jeu.");
    });
}

void ModsPage::importArchive() {
    if (job_) return;
    // the filter only helps browsing; the content is checked (zip directory, mod.json)
    const QString zip = chooseFile(this, TR("Choisir l'archive du mod"),
                                                     QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
                                                     TR("Archives (*.zip);;Tous les fichiers (*)"));
    if (zip.isEmpty()) return;
    const QString serial = currentSerial();
    const GameCatalog cat = ctx_.catalog;
    run(TR("Import de l'archive…"), [zip, serial, cat](const ModManager& mm, Result& r, const ProgressFn& p, const std::atomic_bool* c) {
        const ModImportResult ir = mm.importArchive(zip, p, c);
        if (!ir.ok) {
            r.error = ir.error;
            return;
        }
        r.message = TR("Mod ajouté et activé : %1").arg(ir.name);
        r.details << r.message
                  << (ir.linked ? TR("Lien vers votre fichier (même disque) : aucune place utilisée en plus.")
                                : TR("Copié dans le dossier des mods."))
                  << ir.warnings;
        for (const ModInfo& m : mm.scan())
            if (m.id == ir.id) {
                QString t;
                ModManager::compatibility(m, serial, cat, &t);
                r.details << t;
            }
        r.details << TR("Il s'applique au prochain lancement du jeu.");
    });
}

void ModsPage::removeMod(const QString& id) {
    if (job_) return;
    QString name = id, root;
    for (const ModInfo& m : list_)
        if (m.id == id) {
            name = m.name;
            root = m.root;
        }
    if (!ask(this, TR("Retirer le mod"),
             TR("Retirer « %1 » du dossier des mods ?\n\n%2\n\nSeule la copie (ou le lien) du lanceur est supprimée : "
                            "votre fichier d'origine, ailleurs, n'est pas touché.")
                 .arg(name, root),
             TR("Retirer"), TR("Annuler")))
        return;
    run(TR("Retrait du mod…"), [id](const ModManager& mm, Result& r, const ProgressFn&, const std::atomic_bool*) {
        if (mm.removeArchive(id, &r.error)) r.message = TR("Mod retiré.");
    });
}

void ModsPage::restore() {
    if (job_) return;
    auto* verify = new QCheckBox(TR("Vérifier aussi que les ISO n'ont jamais été modifiées (SHA-256, une à deux minutes par ISO)"));
    verify->setChecked(true);
    if (!ask(this, TR("Restaurer l'état d'origine"),
             TR("Cette action :\n"
                            "1. copie le fichier d'état actuel (mods.ini) dans %1 ;\n"
                            "2. désactive tous les mods (aucun n'est supprimé : ils restent dans %2) ;\n"
                            "3. relit l'état comme le jeu le lit pour vérifier qu'aucun mod n'est actif ;\n"
                            "4. option : recalcule l'empreinte de chaque ISO de vos jeux et la compare à celle enregistrée à son ajout.\n\n"
                            "Les mods n'écrivent jamais l'ISO : le jeu les applique en mémoire au lancement.")
                 .arg(ctx_.layout.backups(), mods_.modsDir()),
             TR("Restaurer"), TR("Annuler"), verify))
        return;
    const bool check = verify->isChecked();
    const QList<Project> projects = ctx_.games.projects();
    run(TR("Restauration…"), [projects, check](const ModManager& mm, Result& r, const ProgressFn& p, const std::atomic_bool* c) {
        const ModRestoreResult rr = mm.restore(projects, check, p, c);
        r.details = rr.report;
        for (const QString& s : rr.isoChanged) r.details << TR("⚠ ISO différente de son ajout : %1").arg(s);
        for (const QString& s : rr.isoMissing) r.details << TR("ISO introuvable : %1").arg(s);
        if (!rr.ok) r.error = rr.error;
        else r.message = TR("État d'origine restauré : aucun mod actif.");
    });
}

// ------------------------------------------------------------ the site --
void ModsPage::setSite(SiteClient* site) {
    site_ = site;
    connect(site_, &SiteClient::accountChanged, this, [this] {
        siteMods_.clear(); // the choices of the other account
        siteFailed_.clear();
        fetchSite();
    });
}

std::optional<bool> ModsPage::here(const QString& id) const {
    for (const ModInfo& m : list_)
        if (m.id == id) return m.enabled;
    return std::nullopt;
}

void ModsPage::fetchSite() {
    if (!site_ || !site_->available()) return;
    site_->call("GET", QStringLiteral("mods"), {}, this, [this](int, const QByteArray& json, const QString& error) {
        const auto l = error.isEmpty() ? SiteAccount::parseMods(json, site_->site()) : std::nullopt;
        if (!l) {
            const QString e = error.isEmpty() ? TR("réponse du site illisible") : error;
            Logger::instance().warning(QStringLiteral("site"), e);
            if (!busy()) jobText_->setText(TR("Mods du site indisponibles : %1.").arg(e));
            return;
        }
        siteMods_ = *l;
        rebuildRows();
        reconcile();
    });
}

void ModsPage::addSiteRows(const QString& keep, QPushButton** refocus) {
    bool title = false;
    for (const SiteMod& m : siteMods_) {
        const QString had = site_->account().mod(m.id).sha256;
        const bool installed = here(m.id).has_value();
        const bool newer = installed && !had.isEmpty() && had != m.sha256;
        if (installed && !newer) continue;
        if (!title) {
            auto* t = new QLabel(TR("Sur le site"));
            t->setObjectName(QStringLiteral("sectionTitle"));
            t->setProperty("modRow", true);
            rows_->insertWidget(rows_->count() - 1, t);
            title = true;
        }
        auto* row = new QFrame;
        row->setObjectName(QStringLiteral("statusPanel"));
        row->setProperty("state", QStringLiteral("none"));
        row->setProperty("modRow", true);
        auto* h = new QHBoxLayout(row);
        h->setContentsMargins(12, 8, 12, 8);
        auto* b = new SlantButton(newer ? TR("Mettre à jour") : TR("Installer"));
        b->setObjectName(QStringLiteral("secondary"));
        b->setProperty("modKey", m.id + QStringLiteral("/install"));
        auto* text = new QVBoxLayout;
        auto* name = new QLabel(QStringLiteral("<b>%1</b> %2").arg(m.name.toHtmlEscaped(), m.version.isEmpty() ? QString() : QStringLiteral("v") + m.version.toHtmlEscaped()));
        name->setWordWrap(true);
        const auto v = ctx_.catalog.find(m.game);
        const QString game = m.game.isEmpty() ? TR("toutes versions") : v ? QStringLiteral("%1, %2 (%3)").arg(v->title, translated(v->region), m.game) : m.game;
        auto* line = new QLabel(QStringLiteral("%1 · %2%3").arg(game, humanSize(m.size), m.author.isEmpty() ? QString() : QStringLiteral(" · ") + m.author));
        line->setTextFormat(Qt::PlainText); // written by other people
        line->setObjectName(QStringLiteral("muted"));
        line->setWordWrap(true);
        text->addWidget(name);
        text->addWidget(line);
        if (!m.description.isEmpty()) {
            auto* d = new QLabel(m.description);
            d->setTextFormat(Qt::PlainText);
            d->setObjectName(QStringLiteral("muted"));
            d->setWordWrap(true);
            text->addWidget(d);
        }
        h->addWidget(b);
        h->addLayout(text, 1);
        if (b->property("modKey").toString() == keep) *refocus = b;
        connect(b, &QPushButton::clicked, this, [this, m, newer] { installFromSite(m, newer); });
        rows_->insertWidget(rows_->count() - 1, row);
    }
}

void ModsPage::reconcile() {
    if (!site_ || !site_->account().connected() || busy() || asking_ || !scanned_) return;
    for (const SiteMod& m : siteMods_) {
        if (siteFailed_.contains(m.id)) continue;
        const std::optional<bool> on = here(m.id);
        SiteModState known = site_->account().mod(m.id);
        const SiteModStep step = SiteAccount::step(m, on, known);
        if (step == SiteModStep::None) {
            if ((m.active && m.active != known.active) || (!on && !known.sha256.isEmpty())) {
                if (m.active) known.active = m.active;
                if (!on) known.sha256.clear(); // removed since
                site_->account().setMod(m.id, known);
            }
            continue;
        }
        const SiteMod mod = m; // the list may change meanwhile
        if (step == SiteModStep::Tell) return tellSite(mod, on.value_or(false));
        if (step == SiteModStep::Install || step == SiteModStep::Replace) return installFromSite(mod, step == SiteModStep::Replace);
        const bool want = step == SiteModStep::SwitchOn;
        after_ = [this, mod, want](bool ok) {
            if (!ok) return siteFailed(mod, jobText_->text());
            SiteModState s = site_->account().mod(mod.id);
            s.active = want;
            site_->account().setMod(mod.id, s);
            reconcile();
        };
        return run(TR("Choix fait sur le site : %1…").arg(mod.name), [mod, want](const ModManager& mm, Result& r, const ProgressFn&, const std::atomic_bool*) {
            r.quiet = true;
            if (mm.setEnabled(mod.id, want, &r.error)) r.message = want ? TR("Activé depuis le site : %1").arg(mod.name) : TR("Désactivé depuis le site : %1").arg(mod.name);
        });
    }
}

void ModsPage::siteFailed(const SiteMod& m, const QString& error) {
    siteFailed_.insert(m.id);
    Logger::instance().warning(QStringLiteral("site"), QStringLiteral("%1 : %2").arg(m.id, error));
    jobText_->setText(TR("%1 : %2").arg(m.name, error));
    reconcile(); // the others
}

void ModsPage::tellSite(const SiteMod& m, bool on) {
    siteBusy_ = true;
    site_->call("PUT", QStringLiteral("mods/") + m.id, on ? QByteArrayLiteral("{\"active\":true}") : QByteArrayLiteral("{\"active\":false}"), this,
                [this, m, on](int, const QByteArray&, const QString& error) {
                    siteBusy_ = false;
                    if (!error.isEmpty()) return siteFailed(m, TR("choix non enregistré sur le site (%1)").arg(error));
                    for (SiteMod& s : siteMods_)
                        if (s.id == m.id) s.active = on;
                    SiteModState k = site_->account().mod(m.id);
                    k.active = on;
                    site_->account().setMod(m.id, k);
                    reconcile();
                });
}

void ModsPage::installFromSite(const SiteMod& m, bool replace) {
    if (busy()) {
        jobText_->setText(TR("Une opération est en cours : attendez qu'elle se termine."));
        return;
    }
    // named after the mod: the mods folder keeps the archive's name
    const QString dir = ctx_.layout.temporary() + QStringLiteral("/site");
    QDir().mkpath(dir);
    const QString zip = dir + QLatin1Char('/') + m.id + QStringLiteral(".zip");
    siteBusy_ = true;
    jobText_->setText(TR("Téléchargement de « %1 »…").arg(m.name));
    progress_->setValue(0);
    progress_->show();
    cancel_->show();
    site_->download(m, zip, this, [this](qint64 got, qint64 total) { progress_->setValue(int(got * 1000 / std::max<qint64>(1, total))); },
                    [this, m, zip, dir, replace](const QString& error) {
        siteBusy_ = false;
        progress_->hide();
        cancel_->hide();
        if (!error.isEmpty()) return siteFailed(m, error);
        after_ = [this, m, replace](bool ok) {
            if (!ok) return siteFailed(m, jobText_->text());
            SiteModState s = site_->account().mod(m.id);
            s.sha256 = m.sha256;
            // chosen on the site: both sides agree; installed from here: the site is told next
            if (!replace) s.active = site_->account().connected() && m.active != true ? std::optional<bool>(false) : m.active;
            site_->account().setMod(m.id, s);
            rebuildRows();
            reconcile();
        };
        run(TR("Installation de « %1 »…").arg(m.name), [m, zip, dir, replace](const ModManager& mm, Result& r, const ProgressFn& p, const std::atomic_bool* c) {
            r.quiet = true;
            const QString old = dir + QStringLiteral("/previous-") + m.id + QStringLiteral(".zip");
            QString was; // where the former archive is, put back if the new one is refused
            QStringList order;
            bool on = true;
            if (SiteAccount::checkArchive(zip, m, &r.error) && replace) {
                for (const ModInfo& i : mm.scan()) {
                    order << i.id;
                    if (i.id != m.id) continue;
                    was = i.root;
                    on = i.enabled;
                    if (!i.zipped) r.error = TR("ce mod est installé dans un dossier : il n'est pas remplacé");
                }
                QFile::remove(old);
                if (r.error.isEmpty() && !QFile::rename(was, old)) r.error = TR("impossible de remplacer %1 (fichier utilisé ou dossier protégé)").arg(was);
            }
            if (r.error.isEmpty()) {
                const ModImportResult ir = mm.importArchive(zip, p, c);
                if (!ir.ok) r.error = ir.error;
                else if (ir.id != m.id) {
                    r.error = TR("l'archive contient un autre mod (%1)").arg(ir.id);
                    QString e;
                    mm.removeArchive(ir.id, &e);
                }
                if (!r.error.isEmpty() && replace) {
                    QFile::rename(old, was);
                } else if (r.error.isEmpty() && replace) {
                    QFile::remove(old);
                    mm.setEnabled(m.id, on, &r.error);
                    mm.setOrder(order, &r.error);
                }
            }
            QFile::remove(zip);
            if (r.error.isEmpty()) r.message = TR("Installé depuis le site : %1. Il s'applique au prochain lancement du jeu.").arg(m.name);
        });
    });
}

void ModsPage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        Q_EMIT back();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
