// FR : Page « Compte ».
#include "ui/AccountPage.hpp"

#include "core/Lang.hpp"
#include "ui/SiteClient.hpp"
#include "ui/SiteWidgets.hpp"

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace dbzl::ui {

namespace {
QLabel* paragraph(const QString& text, const char* role = nullptr) {
    auto* l = new QLabel(text);
    l->setWordWrap(true);
    if (role) l->setObjectName(QString::fromLatin1(role));
    return l;
}

QVBoxLayout* part(QStackedWidget* stack) {
    auto* w = new QWidget;
    auto* l = new QVBoxLayout(w);
    l->setContentsMargins(0, 0, 0, 0);
    l->setSpacing(12);
    stack->addWidget(w);
    return l;
}
} // namespace

AccountPage::AccountPage(SiteClient& site, QWidget* parent) : QWidget(parent), site_(site) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(40, 28, 40, 20);
    root->setSpacing(12);
    root->addWidget(new PageTitle(TR("Compte")));
    parts_ = new QStackedWidget;
    root->addWidget(parts_, 1);

    // 0: not connected
    auto* l = part(parts_);
    l->addWidget(paragraph(TR("Connectez le lanceur à votre compte du site OpenDBZDC : les mods activés sur le site s'installent ici, "
                              "et vos trophées comptent dans le classement public.")));
    l->addWidget(paragraph(TR("Vos sauvegardes restent sur cet appareil. Le lanceur ne voit jamais votre mot de passe."), "hint"));
    auto* row = new QHBoxLayout;
    signIn_ = new SlantButton(TR("Se connecter"));
    signIn_->setObjectName(QStringLiteral("primary"));
    auto* create = new SlantButton(TR("Créer un compte"));
    row->addWidget(signIn_);
    row->addWidget(create);
    row->addStretch(1);
    l->addLayout(row);
    l->addStretch(1);

    // 1: waiting for the player's yes on the site
    l = part(parts_);
    l->addWidget(paragraph(TR("Une page du site s'est ouverte dans votre navigateur. Connectez-vous, vérifiez que le code est bien celui-ci, puis acceptez.")));
    code_ = new QLabel;
    code_->setObjectName(QStringLiteral("siteCode"));
    code_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    l->addWidget(code_);
    wait_ = paragraph({}, "hint");
    l->addWidget(wait_);
    row = new QHBoxLayout;
    open_ = new SlantButton(TR("Ouvrir la page"));
    auto* cancel = new SlantButton(TR("Annuler"));
    row->addWidget(open_);
    row->addWidget(cancel);
    row->addStretch(1);
    l->addLayout(row);
    l->addStretch(1);

    // 2: connected
    l = part(parts_);
    name_ = new QLabel;
    name_->setObjectName(QStringLiteral("sectionTitle"));
    points_ = paragraph({});
    l->addWidget(name_);
    l->addWidget(points_);
    l->addWidget(paragraph(TR("Les mods activés sur le site s'installent ici, et ceux que vous changez ici changent aussi sur le site. "
                              "Vos trophées sont envoyés au démarrage du lanceur."), "hint"));
    l->addWidget(paragraph(TR("Vos sauvegardes restent sur cet appareil. Le lanceur ne voit jamais votre mot de passe."), "hint"));
    row = new QHBoxLayout;
    mods_ = new SlantButton(TR("Voir les mods"));
    mods_->setObjectName(QStringLiteral("primary"));
    auto* mine = new SlantButton(TR("Mon compte sur le site"));
    auto* out = new SlantButton(TR("Se déconnecter"));
    out->setObjectName(QStringLiteral("danger"));
    row->addWidget(mods_);
    row->addWidget(mine);
    row->addWidget(out);
    row->addStretch(1);
    l->addLayout(row);
    l->addStretch(1);

    message_ = paragraph({});
    root->addWidget(message_);
    auto* bottom = new QHBoxLayout;
    auto* back = new SlantButton(TR("Retour"));
    bottom->addStretch(1);
    bottom->addWidget(back);
    root->addLayout(bottom);

    const auto browse = [this](const QString& path) { QDesktopServices::openUrl(QUrl(site_.site() + path + QStringLiteral("?lang=") + language())); };
    connect(signIn_, &QPushButton::clicked, this, [this] {
        message_->setText(TR("Demande d'un code au site…"));
        signIn_->setEnabled(false);
        site_.signIn();
    });
    connect(create, &QPushButton::clicked, this, [browse] { browse(QStringLiteral("/signup/")); });
    connect(open_, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl(link_.url)); });
    connect(cancel, &QPushButton::clicked, &site_, &SiteClient::cancelSignIn);
    connect(mods_, &QPushButton::clicked, this, &AccountPage::modsRequested);
    connect(mine, &QPushButton::clicked, this, [browse] { browse(QStringLiteral("/account/")); });
    connect(out, &QPushButton::clicked, &site_, &SiteClient::signOut);
    connect(back, &QPushButton::clicked, this, &AccountPage::back);

    connect(&site_, &SiteClient::linkReady, this, [this](const SiteLink& k) {
        link_ = k;
        code_->setText(k.code);
        wait_->setText(TR("En attente de votre accord… Sur un autre appareil : %1").arg(site_.site() + QStringLiteral("/link/")));
        message_->clear();
        apply();
        focusFirst();
        QDesktopServices::openUrl(QUrl(k.url));
    });
    connect(&site_, &SiteClient::signInEnded, this, [this](const QString& error) {
        link_ = {};
        message_->setText(error.isEmpty() ? QString() : TR("Connexion impossible : %1.").arg(error));
        refresh();
        if (isVisible()) focusFirst();
    });
    connect(&site_, &SiteClient::accountChanged, this, [this] {
        message_->clear();
        refresh();
        if (isVisible()) focusFirst();
    });
    connect(&site_, &SiteClient::signedOutBySite, this, [this] { message_->setText(TR("Ce lanceur a été déconnecté du site. Connectez-vous à nouveau.")); });
    apply();
}

void AccountPage::apply() {
    const bool on = site_.account().connected();
    signIn_->setEnabled(!site_.signingIn());
    name_->setText(TR("Connecté : %1").arg(site_.account().userName()));
    parts_->setCurrentIndex(on ? 2 : link_.code.isEmpty() ? 0 : 1);
}

void AccountPage::refresh() {
    apply();
    points_->clear();
    if (!site_.account().connected()) return;
    site_.call("GET", QStringLiteral("me"), {}, this, [this](int, const QByteArray& json, const QString& error) {
        if (!error.isEmpty()) {
            points_->setText(TR("Points indisponibles : %1.").arg(error));
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(json).object();
        const QLocale loc = languageLocale();
        QString t = TR("%1 points · %2 trophées").arg(loc.toString(o.value(QStringLiteral("points")).toInt()), loc.toString(o.value(QStringLiteral("trophies")).toInt()));
        if (const int place = o.value(QStringLiteral("place")).toInt(); place > 0) t += TR(" · %1 au classement").arg(QStringLiteral("#%1").arg(place));
        points_->setText(t);
    });
}

void AccountPage::focusFirst() {
    QPushButton* const b[] = {signIn_, open_, mods_};
    b[parts_->currentIndex()]->setFocus(Qt::OtherFocusReason);
}

void AccountPage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        Q_EMIT back();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
