// FR : Page Paramètres.
#include "ui/SettingsPage.hpp"

#include "ui/SiteWidgets.hpp"
#include "ui/PathChooser.hpp"

#include "core/DecompilePipeline.hpp"
#include "core/Device.hpp"
#include "core/SettingsManager.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QScreen>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QThread>
#include <QVBoxLayout>

#include <functional>

#ifdef DBZL_HAVE_SDL3
#include "platform/ps2_hwprofile.h"
#endif
#ifdef Q_OS_ANDROID
#include <unistd.h>
#endif

namespace dbzl::ui {

namespace {
// what the launcher and the game adapt to (DEC-205)
QString deviceSummary() {
    QStringList parts;
    QString cpu;
    quint64 ram = 0;
#ifdef DBZL_HAVE_SDL3
    Ps2HwScan s{};
    ps2_hw_scan_system(&s, 0); // the game's own scan (DEC-135)
    cpu = QString::fromUtf8(s.cpu_model).simplified();
    ram = s.ram_total_mib;
    if (s.steam_deck) parts << QStringLiteral("Steam Deck");
#elif defined(Q_OS_ANDROID)
    parts << qEnvironmentVariable("PS2_ANDROID_DEVICE");
    ram = quint64(sysconf(_SC_PHYS_PAGES)) * quint64(sysconf(_SC_PAGE_SIZE)) / (1024 * 1024);
#endif
    const QString cores = QStringLiteral("%1 cœurs logiques").arg(QThread::idealThreadCount());
    parts << (cpu.isEmpty() ? cores : QStringLiteral("%1 (%2)").arg(cpu, cores));
    if (ram) parts << QStringLiteral("%1 Go de mémoire").arg(QLocale(QLocale::French).toString(double(ram) / 1024.0, 'f', 1));
    if (const QSize px = device::screen(); !px.isEmpty()) {
        const QScreen* sc = QGuiApplication::primaryScreen();
        parts << QStringLiteral("écran %1 × %2 à %3 Hz").arg(px.width()).arg(px.height()).arg(sc ? qRound(sc->refreshRate()) : 0);
    }
    return parts.join(QStringLiteral(" · "));
}
} // namespace

SettingsPage::SettingsPage(SettingsManager& settings, QWidget* parent) : QWidget(parent), s_(settings) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 28, 40, 20);
    root->setSpacing(12);
    auto* title = new PageTitle(QStringLiteral("Paramètres"));
    root->addWidget(title);

    auto* body = new QHBoxLayout;
    body->setSpacing(20);
    categories_ = new QListWidget;
    categories_->setObjectName(QStringLiteral("categories"));
    categories_->setFixedWidth(210);
    stack_ = new QStackedWidget;
    body->addWidget(categories_);
    body->addWidget(stack_, 1);
    root->addLayout(body, 1);

    auto* bottom = new QHBoxLayout;
    auto* note = new QLabel(QStringLiteral("Les changements sont enregistrés immédiatement."));
    note->setObjectName(QStringLiteral("muted"));
    auto* back = new SlantButton(QStringLiteral("Retour"));
    bottom->addWidget(note, 1);
    bottom->addWidget(back);
    root->addLayout(bottom);
    connect(back, &QPushButton::clicked, this, &SettingsPage::back);
    connect(categories_, &QListWidget::currentRowChanged, stack_, &QStackedWidget::setCurrentIndex);

    // ---- Général --------------------------------------------------------
    QVBoxLayout* l = page(QStringLiteral("Général"), QStringLiteral("Langue, thème, démarrage et notifications."));
    addCombo(l, QStringLiteral("general/language"), QStringLiteral("Langue"), {{QStringLiteral("Français"), QStringLiteral("fr")}},
             QStringLiteral("Seul le français est disponible pour l'instant."));
    addCombo(l, QStringLiteral("general/theme"), QStringLiteral("Thème"),
             {{QStringLiteral("Sombre"), QStringLiteral("dark")}, {QStringLiteral("Clair"), QStringLiteral("light")}}, {});
#ifndef Q_OS_ANDROID
    addCheck(l, QStringLiteral("general/startWithSystem"), QStringLiteral("Démarrer avec le système"),
             QStringLiteral("Linux : fichier ~/.config/autostart/dbz-launcher.desktop. Windows : clé « Run » de l'utilisateur. Aucun droit administrateur."));
#endif
    addCheck(l, QStringLiteral("general/notifications"), QStringLiteral("Notifications"),
             QStringLiteral("Signale la fin d'une décompilation quand la fenêtre n'est pas au premier plan."));
#ifndef Q_OS_ANDROID // no network permission there: the button opens the page
    addCheck(l, QStringLiteral("general/checkUpdates"), QStringLiteral("Rechercher les mises à jour"),
             QStringLiteral("Compare votre version aux releases GitHub du projet à l'ouverture du lanceur. Rien n'est téléchargé sans votre accord."));
#endif
    {
        auto* b = new SlantButton(QStringLiteral("Vérifier maintenant"));
        l->addWidget(b, 0, Qt::AlignLeft);
        connect(b, &QPushButton::clicked, this, &SettingsPage::checkUpdatesRequested);
    }
    l->addStretch(1);

    // ---- Jeux -----------------------------------------------------------
    l = page(QStringLiteral("Jeux"), QStringLiteral("Version jouée, emplacement des ISO et vérifications."));
    {
        // DEC-128: switch between the installed versions (JAP, EUR, USA)
        // FR : choix de la version lancée par JOUER
        versionsTitle_ = new QLabel(QStringLiteral("Version du jeu"));
        versions_ = new QComboBox;
        versions_->setObjectName(QStringLiteral("versionCombo"));
        versions_->setEnabled(false);
        // long labels ("États-Unis — SLUS-20591 (DBZ1/USA) — à décompiler") must not widen the page
        versions_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        versions_->setMinimumContentsLength(18);
        versionsTitle_->setWordWrap(true);
        auto* row = new QHBoxLayout;
        row->addWidget(versionsTitle_, 1);
        row->addWidget(versions_);
        l->addLayout(row);
        addHelp(l, QStringLiteral("Chaque version décompilée est installée dans son propre dossier (DBZ1/JAP, DBZ1/EUR, DBZ1/USA), "
                                  "avec ses sauvegardes (save/DBZ1/…) et ses réglages d'affichage (config/DBZ1/…). "
                                  "JOUER lance la version choisie ici."));
        connect(versions_, &QComboBox::activated, this, [this](int i) {
            const QString id = versions_->itemData(i).toString();
            if (!id.isEmpty()) Q_EMIT versionChosen(id);
        });
        l->addSpacing(6);
    }
    {
        auto* lab = new QLabel(QStringLiteral("Dossier des ISO (proposé à l'ouverture du sélecteur)"));
        auto* row = new QHBoxLayout;
        auto* edit = new QLineEdit;
        edit->setPlaceholderText(QStringLiteral("Aucun (dernier dossier utilisé)"));
        auto* browse = new SlantButton(QStringLiteral("Parcourir…"));
        auto* clear = new SlantButton(QStringLiteral("Effacer"));
        row->addWidget(edit, 1);
        row->addWidget(browse);
        row->addWidget(clear);
        l->addWidget(lab);
        l->addLayout(row);
        const QString key = QStringLiteral("games/isoFolder");
        loaders_ << [this, edit, key] { edit->setText(s_.stringValue(key)); };
        connect(edit, &QLineEdit::editingFinished, this, [this, edit, key] { set(key, edit->text().trimmed()); });
        connect(browse, &QPushButton::clicked, this, [this, edit, key] {
            const QString d = chooseFolder(this, QStringLiteral("Dossier des ISO"), edit->text());
            if (d.isEmpty()) return;
            edit->setText(d);
            set(key, d);
        });
        connect(clear, &QPushButton::clicked, this, [this, edit, key] {
            edit->clear();
            set(key, QString());
        });
    }
    addCheck(l, QStringLiteral("games/verifyBeforePlay"), QStringLiteral("Vérifier l'ISO avant de jouer"),
             QStringLiteral("Recalcule l'empreinte SHA-256 de l'ISO avant JOUER (instantané si le fichier n'a pas changé et que le cache est actif)."));
#ifndef Q_OS_ANDROID // always closed there
    addCheck(l, QStringLiteral("games/closeLauncherOnPlay"), QStringLiteral("Fermer le lanceur quand le jeu démarre"),
             QStringLiteral("Le jeu tourne seul : le lanceur se ferme dès que la fenêtre du jeu est ouverte et libère sa mémoire. "
                            "En cas d'échec du démarrage, l'erreur est affichée avant."));
    addCheck(l, QStringLiteral("games/reverifyExtracted"), QStringLiteral("Revérifier les fichiers extraits lors d'une reprise"),
             QStringLiteral("Plus sûr après un plantage, mais relit tous les fichiers déjà extraits."));
#endif
    addHelp(l, QStringLiteral("Les ISO ne sont jamais copiées ni modifiées : chaque projet garde son chemin et son empreinte SHA-256."));
    l->addStretch(1);

    // ---- Performances ---------------------------------------------------
    l = page(QStringLiteral("Performances"), QStringLiteral("Ressources utilisées par la décompilation et la compilation."));
    addHelp(l, QStringLiteral("Votre appareil : %1").arg(deviceSummary()));
    {
        quality_ = new QLabel;
        quality_->setWordWrap(true);
        measure_ = new SlantButton(QStringLiteral("Recalculer"));
        l->addWidget(quality_);
        l->addWidget(measure_, 0, Qt::AlignLeft);
        addHelp(l, QStringLiteral("Le lanceur mesure la carte graphique à son ouverture et donne au jeu la meilleure image qu'elle tient, jusqu'à la 8K. "
                                  "Une valeur choisie dans le jeu (Options, Vidéo, échelle) reste prioritaire ; AUTO reprend ce calcul."));
        connect(measure_, &QPushButton::clicked, this, &SettingsPage::measureRequested);
        setQuality({}, false);
    }
    const SettingsManager automatic((QString())); // every value automatic: what this machine would get now
    addSpin(l, QStringLiteral("performance/threads"), QStringLiteral("Processus de compilation en parallèle"), 0, 64, 1,
            QStringLiteral("Automatique (%1)").arg(pipelineOptionsFrom(automatic).threads), {},
            QStringLiteral("Automatique = autant que le processeur et la mémoire libre de cet appareil le permettent."));
    addSpin(l, QStringLiteral("performance/memoryLimitMiB"), QStringLiteral("Limite de mémoire"), 0, 262144, 512, QStringLiteral("Aucune"),
            QStringLiteral(" Mio"), QStringLiteral("Limite le nombre de compilations simultanées (une par 600 Mio environ) et la taille des tampons de lecture."));
    addCheck(l, QStringLiteral("performance/lowPriority"), QStringLiteral("Priorité basse"),
             QStringLiteral("Les compilations tournent en arrière-plan sans ralentir le reste du système."));
    addCheck(l, QStringLiteral("performance/cacheEnabled"), QStringLiteral("Cache des empreintes et de la compilation"),
             QStringLiteral("Évite de relire une ISO inchangée et de recompiler les unités inchangées."));
    {
        auto* b = new SlantButton(QStringLiteral("Vider le cache…"));
        l->addWidget(b, 0, Qt::AlignLeft);
        connect(b, &QPushButton::clicked, this, &SettingsPage::clearCacheRequested);
    }
    l->addStretch(1);

    // ---- Interface ------------------------------------------------------
    l = page(QStringLiteral("Interface"), QStringLiteral("Apparence de la fenêtre."));
    addCheck(l, QStringLiteral("interface/animations"), QStringLiteral("Animations"), {});
    addCombo(l, QStringLiteral("interface/scalePercent"), QStringLiteral("Taille de l'interface"),
             {{QStringLiteral("75 %"), 75}, {QStringLiteral("100 % (adaptée à l'écran)"), 100}, {QStringLiteral("125 %"), 125}, {QStringLiteral("150 %"), 150},
              {QStringLiteral("175 %"), 175}, {QStringLiteral("200 %"), 200}},
             QStringLiteral("Appliquée au prochain démarrage du lanceur."));
    addCheck(l, QStringLiteral("interface/showTechnicalInfo"), QStringLiteral("Afficher les informations techniques"),
             QStringLiteral("Chemins complets, empreintes entières, détail de chaque vérification."));
    l->addStretch(1);

    // ---- Avancé ---------------------------------------------------------
    l = page(QStringLiteral("Avancé"), QStringLiteral("Journaux, diagnostic et options pour les développeurs."));
    addCombo(l, QStringLiteral("advanced/logLevel"), QStringLiteral("Niveau du journal"),
             {{QStringLiteral("Débogage"), QStringLiteral("debug")}, {QStringLiteral("Informations"), QStringLiteral("info")},
              {QStringLiteral("Avertissements"), QStringLiteral("warning")}, {QStringLiteral("Erreurs"), QStringLiteral("error")}},
             {});
    addCombo(l, QStringLiteral("advanced/gameDiagnostics"), QStringLiteral("Diagnostic du jeu"),
             {{QStringLiteral("Désactivé"), QStringLiteral("off")}, {QStringLiteral("Léger"), QStringLiteral("light")},
              {QStringLiteral("Complet"), QStringLiteral("full")}},
             QStringLiteral("Journaux du jeu (images, son, mémoire, plantage) dans le dossier logs/diagnostic du jeu. "
                            "Léger : bilan toutes les 10 s, sans coût mesurable. Complet : ajoute le travail du GPU."));
    addCheck(l, QStringLiteral("advanced/developerMode"), QStringLiteral("Mode développeur"),
             QStringLiteral("Ajoute « Reconstruire seulement » au menu du jeu (recompile les sources C modifiées sans lancer le jeu)."));
    {
        auto* lab = new QLabel(QStringLiteral("Raccourci secret"));
        auto* edit = new QLineEdit;
        edit->setMaxLength(64);
        const QString key = QStringLiteral("advanced/legacyLauncherShortcut");
        loaders_ << [this, edit, key] { edit->setText(s_.stringValue(key)); };
        connect(edit, &QLineEdit::editingFinished, this, [this, edit, key] {
            const QString t = edit->text().trimmed();
            if (!t.isEmpty()) set(key, t);
            else edit->setText(s_.stringValue(key));
        });
        l->addWidget(lab);
        l->addWidget(edit);
        addHelp(l, QStringLiteral("Touches maintenues ensemble, séparées par « + » (ex. Ctrl+Shift+Alt+D+B). Ignoré pendant la saisie de texte."));
    }
    {
        auto* row = new QHBoxLayout;
        auto* dataBtn = new SlantButton(QStringLiteral("Ouvrir le dossier des données"));
        auto* logs = new SlantButton(QStringLiteral("Ouvrir les journaux"));
        auto* reset = new SlantButton(QStringLiteral("Réinitialiser les paramètres…"));
        reset->setObjectName(QStringLiteral("danger"));
        row->addWidget(dataBtn);
        row->addWidget(logs);
        row->addStretch(1);
        l->addLayout(row);
        l->addWidget(reset, 0, Qt::AlignLeft);
        connect(dataBtn, &QPushButton::clicked, this, &SettingsPage::openDataFolderRequested);
        connect(logs, &QPushButton::clicked, this, &SettingsPage::openLogsRequested);
        connect(reset, &QPushButton::clicked, this, &SettingsPage::resetRequested);
    }
    auto* dTitle = new QLabel(QStringLiteral("<b>Diagnostic</b>"));
    diagnostics_ = new QLabel;
    diagnostics_->setObjectName(QStringLiteral("mono"));
    diagnostics_->setWordWrap(true);
    diagnostics_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->addSpacing(8);
    l->addWidget(dTitle);
    l->addWidget(diagnostics_);
    l->addStretch(1);

    categories_->setCurrentRow(0);
    reload();
}

void SettingsPage::setQuality(const QString& text, bool measuring) {
    quality_->setText(QStringLiteral("<b>Qualité d'image choisie :</b> %1")
                          .arg(measuring ? QStringLiteral("mesure en cours…") : text.isEmpty() ? QStringLiteral("pas encore calculée") : text.toHtmlEscaped()));
    measure_->setEnabled(!measuring);
}

void SettingsPage::setVersions(const QString& gameTitle, const QList<QPair<QString, QString>>& versions, const QString& currentId) {
    const QSignalBlocker b(versions_);
    versions_->clear();
    for (const auto& v : versions) versions_->addItem(v.second, v.first);
    versionsTitle_->setText(gameTitle.isEmpty() ? QStringLiteral("Version du jeu") : QStringLiteral("Version de %1").arg(gameTitle));
    if (versions.isEmpty()) versions_->addItem(QStringLiteral("Aucune version ajoutée"));
    const int i = versions_->findData(currentId);
    versions_->setCurrentIndex(std::max(0, i));
    versions_->setEnabled(versions.size() > 1);
}

QVBoxLayout* SettingsPage::page(const QString& title, const QString& subtitle) {
    categories_->addItem(title);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* w = new QWidget;
    scroll->setWidget(w);
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(4, 0, 12, 0);
    l->setSpacing(8);
    auto* t = new QLabel(QStringLiteral("<span style='font-size:15pt;font-weight:800'>%1</span>").arg(title));
    auto* s = new QLabel(subtitle);
    s->setObjectName(QStringLiteral("muted"));
    s->setWordWrap(true);
    l->addWidget(t);
    l->addWidget(s);
    l->addSpacing(6);
    stack_->addWidget(scroll);
    return l;
}

void SettingsPage::addHelp(QVBoxLayout* l, const QString& help) {
    if (help.isEmpty()) return;
    auto* h = new QLabel(help);
    h->setObjectName(QStringLiteral("muted"));
    h->setWordWrap(true);
    h->setContentsMargins(30, 0, 0, 6);
    l->addWidget(h);
}

void SettingsPage::addCheck(QVBoxLayout* l, const QString& key, const QString& label, const QString& help) {
    auto* c = new QCheckBox(label);
    l->addWidget(c);
    addHelp(l, help);
    loaders_ << [this, c, key] {
        const QSignalBlocker b(c);
        c->setChecked(s_.boolValue(key));
    };
    connect(c, &QCheckBox::toggled, this, [this, key](bool on) { set(key, on); });
}

void SettingsPage::addCombo(QVBoxLayout* l, const QString& key, const QString& label, const QList<QPair<QString, QJsonValue>>& items,
                            const QString& help) {
    auto* row = new QHBoxLayout;
    auto* lab = new QLabel(label);
    auto* c = new QComboBox;
    for (const auto& it : items) c->addItem(it.first, it.second.toVariant());
    c->setEnabled(items.size() > 1);
    row->addWidget(lab, 1);
    row->addWidget(c);
    l->addLayout(row);
    addHelp(l, help);
    loaders_ << [this, c, key] {
        const QSignalBlocker b(c);
        const int i = c->findData(s_.value(key).toVariant());
        c->setCurrentIndex(std::max(0, i));
    };
    connect(c, &QComboBox::currentIndexChanged, this, [this, c, key] { set(key, QJsonValue::fromVariant(c->currentData())); });
}

void SettingsPage::addSpin(QVBoxLayout* l, const QString& key, const QString& label, int min, int max, int step, const QString& special,
                           const QString& suffix, const QString& help) {
    auto* row = new QHBoxLayout;
    auto* lab = new QLabel(label);
    auto* sp = new QSpinBox;
    sp->setRange(min, max);
    sp->setSingleStep(step);
    sp->setSpecialValueText(special);
    sp->setSuffix(suffix);
    sp->setMinimumWidth(170);
    row->addWidget(lab, 1);
    row->addWidget(sp);
    l->addLayout(row);
    addHelp(l, help);
    loaders_ << [this, sp, key] {
        const QSignalBlocker b(sp);
        sp->setValue(s_.intValue(key));
    };
    connect(sp, &QSpinBox::valueChanged, this, [this, key](int v) { set(key, v); });
}

void SettingsPage::set(const QString& key, const QJsonValue& v) {
    if (s_.value(key) == v) return;
    if (s_.setValue(key, v)) Q_EMIT changed(key);
}

void SettingsPage::reload() {
    for (const auto& f : loaders_) f();
}

void SettingsPage::setDiagnostics(const QString& text) {
    if (diagnostics_) diagnostics_->setText(text);
}

void SettingsPage::focusCategories() { categories_->setFocus(Qt::OtherFocusReason); }

void SettingsPage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        Q_EMIT back();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
