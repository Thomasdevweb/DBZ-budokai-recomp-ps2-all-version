// FR : Échanges avec le site OpenDBZDC (DEC-217).
#include "ui/SiteClient.hpp"

#include "core/Lang.hpp"
#include "core/Logger.hpp"

#include <QDateTime>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QTimer>
#include <QUrl>

#include <memory>

namespace dbzl::ui {

namespace {
constexpr qint64 kMaxAnswer = 4 * 1024 * 1024;

QNetworkRequest request(const QString& url, int timeoutMs) {
    QNetworkRequest r{QUrl(url)};
    r.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Opendbzdc"));
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    r.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    r.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    r.setTransferTimeout(timeoutMs);
    return r;
}

QString reason(int status) {
    switch (status) {
    case 429: return TR("trop de demandes, réessayez dans 15 minutes");
    case 503: return TR("le site est indisponible pour le moment");
    default: return TR("réponse inattendue du site (%1)").arg(status);
    }
}
} // namespace

SiteClient::SiteClient(QString site, SiteAccount& account, QObject* parent)
    : QObject(parent), site_(std::move(site)), account_(account), net_(new QNetworkAccessManager(this)), timer_(new QTimer(this)) {
    timer_->setSingleShot(true);
    connect(timer_, &QTimer::timeout, this, &SiteClient::poll);
}

SiteClient::~SiteClient() {
    if (!download_) return;
    disconnect(download_, nullptr, this, nullptr); // the page that waits for it may be gone
    download_->abort();
}

void SiteClient::call(const QByteArray& verb, const QString& path, const QByteArray& json, QObject* owner, Answer answer) {
    if (!available()) return;
    QNetworkRequest q = request(site_ + QStringLiteral("/api/v1/") + path, 15000);
    const QString key = account_.token();
    if (!key.isEmpty()) q.setRawHeader("Authorization", "Bearer " + key.toLatin1());
    if (!json.isEmpty()) q.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    QNetworkReply* r = net_->sendCustomRequest(q, verb, json);
    connect(r, &QNetworkReply::downloadProgress, r, [r](qint64 got, qint64) {
        if (got > kMaxAnswer) r->abort();
    });
    connect(r, &QNetworkReply::finished, this, [this, r, key, answer = std::move(answer), alive = QPointer<QObject>(owner)] {
        r->deleteLater();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (key != account_.token()) return;
        if (status == 401 && !key.isEmpty()) {
            Logger::instance().info(QStringLiteral("site"), QStringLiteral("clé refusée par le site : lanceur déconnecté"));
            account_.disconnect();
            Q_EMIT accountChanged();
            Q_EMIT signedOutBySite();
            return;
        }
        if (!alive) return;
        const QByteArray body = r->readAll();
        const QString err = status >= 200 && status < 300 ? QString() : status ? reason(status) : TR("site injoignable (%1)").arg(r->errorString());
        answer(status, body, err);
    });
}

void SiteClient::download(const SiteMod& m, const QString& file, QObject* owner, std::function<void(qint64, qint64)> progress, std::function<void(const QString&)> done) {
    if (download_) return done(TR("un téléchargement est déjà en cours"));
    auto f = std::make_shared<QFile>(file);
    if (!f->open(QIODevice::WriteOnly)) return done(f->errorString());
    // the archives are public: the key is not sent with them
    download_ = net_->get(request(m.url, 60000));
    QNetworkReply* r = download_;
    connect(r, &QNetworkReply::readyRead, this, [r, f, size = m.size] {
        if (f->write(r->readAll()) < 0 || f->size() > size) r->abort();
    });
    connect(r, &QNetworkReply::downloadProgress, owner, [progress, size = m.size](qint64 got, qint64) { progress(got, size); });
    connect(r, &QNetworkReply::finished, this, [this, r, f, done, alive = QPointer<QObject>(owner)] {
        download_ = nullptr;
        r->deleteLater();
        QString err;
        if (r->error() != QNetworkReply::NoError) err = TR("téléchargement interrompu (%1)").arg(r->errorString());
        else if (f->write(r->readAll()) < 0 || !f->flush()) err = f->errorString();
        f->close();
        if (!err.isEmpty()) f->remove();
        if (alive) done(err);
    });
}

void SiteClient::cancelDownload() {
    if (download_) download_->abort(); // finished() follows
}

// ---- connection ----------------------------------------------------------
void SiteClient::signIn() {
    if (signingIn_ || !available() || account_.connected()) return;
    signingIn_ = true;
    const int run = ++signInRun_;
    const QByteArray body = QJsonDocument(QJsonObject{{QStringLiteral("name"), SiteAccount::deviceName()}}).toJson(QJsonDocument::Compact);
    call("POST", QStringLiteral("link"), body, this, [this, run](int, const QByteArray& json, const QString& error) {
        if (run != signInRun_ || !signingIn_) return;
        const auto l = error.isEmpty() ? SiteAccount::parseLink(json, site_) : std::nullopt;
        if (!l) return endSignIn(error.isEmpty() ? TR("réponse du site illisible") : error);
        link_ = *l;
        linkEnd_ = QDateTime::currentMSecsSinceEpoch() + link_.seconds * 1000ll;
        Q_EMIT linkReady(link_);
        timer_->start(link_.interval * 1000);
    });
}

void SiteClient::poll() {
    if (!signingIn_) return;
    if (QDateTime::currentMSecsSinceEpoch() > linkEnd_) return endSignIn(TR("le code a expiré, demandez-en un nouveau"));
    const int run = signInRun_;
    const QByteArray body = QJsonDocument(QJsonObject{{QStringLiteral("device_code"), link_.device}}).toJson(QJsonDocument::Compact);
    call("POST", QStringLiteral("token"), body, this, [this, run](int status, const QByteArray& json, const QString& error) {
        if (run != signInRun_ || !signingIn_) return;
        if (status == 403) return endSignIn(TR("la connexion a été refusée sur le site"));
        if (status == 410) return endSignIn(TR("le code a expiré, demandez-en un nouveau"));
        if (status != 200) { // not accepted yet, or a passing network failure: until the code ends
            timer_->start(link_.interval * (error.isEmpty() ? 1000 : 2000));
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(json).object();
        QString err;
        account_.connect(o.value(QStringLiteral("token")).toString(), o.value(QStringLiteral("user")).toObject().value(QStringLiteral("username")).toString(), &err);
        Logger::instance().info(QStringLiteral("site"), err.isEmpty() ? QStringLiteral("lanceur connecté au compte du site") : err);
        endSignIn(err);
        if (account_.connected()) Q_EMIT accountChanged();
    });
}

void SiteClient::cancelSignIn() {
    if (signingIn_) endSignIn({});
}

void SiteClient::endSignIn(const QString& error) {
    signingIn_ = false;
    ++signInRun_;
    timer_->stop();
    link_ = {};
    Q_EMIT signInEnded(error);
}

void SiteClient::signOut() {
    if (!account_.connected()) return;
    call("DELETE", QStringLiteral("token"), {}, nullptr, {}); // sent with the key, which is then forgotten whatever the answer
    QString err;
    if (!account_.disconnect(&err)) Logger::instance().warning(QStringLiteral("site"), err);
    Q_EMIT accountChanged();
}

void SiteClient::sendTrophies(const QHash<QString, QDateTime>& earned) {
    if (!account_.connected() || earned.isEmpty()) return;
    call("POST", QStringLiteral("trophies"), SiteAccount::trophiesBody(earned), this, [n = earned.size()](int, const QByteArray&, const QString& error) {
        Logger::instance().info(QStringLiteral("site"), error.isEmpty() ? QStringLiteral("%1 trophées envoyés").arg(n) : QStringLiteral("trophées non envoyés : %1").arg(error));
    });
}

} // namespace dbzl::ui
