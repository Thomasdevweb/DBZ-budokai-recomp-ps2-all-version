// FR : Bandeau de mise à jour du lanceur.
#include "ui/UpdateBar.hpp"

#include "ui/SiteWidgets.hpp"

#include "core/Logger.hpp"

#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProgressBar>
#include <QPushButton>
#include <QThread>
#include <QUrl>

#include <memory>

namespace dbzl::ui {

namespace {
constexpr qint64 kMaxAnswer = 4 * 1024 * 1024;
constexpr qint64 kMaxPackage = qint64(2) * 1024 * 1024 * 1024;

QNetworkRequest request(const QString& url, int timeoutMs) {
    QNetworkRequest r{QUrl(url)};
    r.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Opendbzdc")); // GitHub asks for a name; nothing else is sent
    r.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    r.setTransferTimeout(timeoutMs);
    return r;
}
} // namespace

UpdateBar::UpdateBar(QString version, QString appDir, QString temporaryDir, QString backupsDir, QWidget* parent)
    : QFrame(parent), version_(std::move(version)), appDir_(std::move(appDir)), temporaryDir_(std::move(temporaryDir)), backupsDir_(std::move(backupsDir)) {
    setObjectName(QStringLiteral("updateBar"));
    auto* l = new QHBoxLayout(this);
    l->setContentsMargins(16, 6, 12, 6);
    text_ = new QLabel;
    text_->setWordWrap(true);
    progress_ = new GaugeBar;
    progress_->setMaximumWidth(220);
    update_ = new SlantButton(QStringLiteral("Mettre à jour"));
    page_ = new SlantButton(QStringLiteral("Voir la page"));
    close_ = new SlantButton(QStringLiteral("Plus tard"));
    l->addWidget(text_, 1);
    l->addWidget(progress_);
    l->addWidget(update_);
    l->addWidget(page_);
    l->addWidget(close_);
    hide();
    connect(update_, &QPushButton::clicked, this, &UpdateBar::act);
    connect(page_, &QPushButton::clicked, this, [this] { QDesktopServices::openUrl(QUrl(release_.pageUrl)); });
    connect(close_, &QPushButton::clicked, this, [this] {
        stop();
        hide();
    });
}

UpdateBar::~UpdateBar() {
    stop();
    if (worker_) worker_->wait(); // never leave the program's files half replaced
}

void UpdateBar::stop() {
    if (reply_) {
        disconnect(reply_, nullptr, this, nullptr);
        reply_->abort();
        reply_->deleteLater();
        reply_ = nullptr;
    }
    if (file_) {
        file_->remove(); // an unfinished download of ours
        delete file_;
        file_ = nullptr;
    }
}

void UpdateBar::say(const QString& text, bool update, bool progress) {
    text_->setText(text);
    progress_->setVisible(progress);
    update_->setVisible(update);
    page_->setVisible(!release_.pageUrl.isEmpty() && !progress);
    close_->setText(progress ? QStringLiteral("Annuler") : release_.version.isEmpty() ? QStringLiteral("Fermer") : QStringLiteral("Plus tard"));
    close_->setVisible(true);
    show();
}

void UpdateBar::check(bool told) {
#ifdef Q_OS_ANDROID
    // DEC-203: the app has no network permission; the phone's browser shows the page
    if (told) QDesktopServices::openUrl(QUrl(UpdateManager::pageUrl()));
    return;
#endif
    if (reply_ || worker_) return;
    if (!net_) net_ = new QNetworkAccessManager(this);
    if (told) {
        release_ = {};
        say(QStringLiteral("Recherche d'une nouvelle version…"), false);
    }
    reply_ = net_->get(request(UpdateManager::releasesUrl(), 15000));
    connect(reply_, &QNetworkReply::downloadProgress, reply_, [r = reply_](qint64 got, qint64) {
        if (got > kMaxAnswer) r->abort();
    });
    connect(reply_, &QNetworkReply::finished, this, [this, told] {
        QNetworkReply* r = reply_;
        reply_ = nullptr;
        r->deleteLater();
        const bool ok = r->error() == QNetworkReply::NoError;
        answer(ok ? r->readAll() : QByteArray(), ok ? QString() : r->errorString(), told);
    });
}

void UpdateBar::answer(const QByteArray& json, const QString& networkError, bool told) {
    QString err = networkError;
    const auto r = err.isEmpty() ? UpdateManager::newer(json, version_, &err) : std::nullopt;
    Logger::instance().info(QStringLiteral("update"), r ? QStringLiteral("nouvelle version %1").arg(r->version)
                                                       : err.isEmpty() ? QStringLiteral("à jour (%1)").arg(version_) : err);
    release_ = r.value_or(ReleaseInfo{});
    if (r) {
        say(QStringLiteral("<b>Opendbzdc %1</b> est disponible (vous avez %2).").arg(r->version, version_.toHtmlEscaped()),
            r->installable() && UpdateManager::kind(appDir_) == UpdateManager::Kind::Portable);
        return;
    }
    if (!told) {
        hide(); // no network, nothing new: the player is not disturbed
        return;
    }
    say(err.isEmpty() ? QStringLiteral("Opendbzdc est à jour (%1).").arg(version_) : QStringLiteral("Vérification impossible : %1.").arg(err), false);
}

void UpdateBar::act() {
    const QString why = why_ ? why_() : QString();
    if (!why.isEmpty()) {
        say(why, true);
        return;
    }
    download();
}

void UpdateBar::download() {
    if (reply_ || worker_) return;
    if (!net_) net_ = new QNetworkAccessManager(this);
    QDir().mkpath(temporaryDir_);
    file_ = new QFile(temporaryDir_ + QStringLiteral("/Opendbzdc-update.zip"));
    if (!file_->open(QIODevice::WriteOnly)) {
        const QString m = file_->errorString();
        delete file_;
        file_ = nullptr;
        say(QStringLiteral("Téléchargement impossible : %1.").arg(m), true);
        return;
    }
    progress_->setRange(0, 1000);
    progress_->setValue(0);
    say(QStringLiteral("Téléchargement d'Opendbzdc %1…").arg(release_.version), false, true);
    close_->setFocus(Qt::OtherFocusReason);
    reply_ = net_->get(request(release_.assetUrl, 60000));
    connect(reply_, &QNetworkReply::readyRead, this, [this] {
        // written as it comes: the package is never whole in memory
        if (file_->write(reply_->readAll()) < 0 || file_->size() > kMaxPackage) reply_->abort();
    });
    connect(reply_, &QNetworkReply::downloadProgress, this, [this](qint64 got, qint64 total) {
        if (total <= 0) total = release_.size;
        if (total > 0) progress_->setValue(int(got * 1000 / total));
    });
    connect(reply_, &QNetworkReply::finished, this, [this] {
        QNetworkReply* r = reply_;
        reply_ = nullptr;
        r->deleteLater();
        if (r->error() == QNetworkReply::NoError) file_->write(r->readAll());
        const QString zip = file_->fileName();
        const QString err = r->error() != QNetworkReply::NoError ? r->errorString() : file_->flush() ? QString() : file_->errorString();
        if (!err.isEmpty()) {
            stop();
            say(QStringLiteral("Téléchargement interrompu : %1.").arg(err), true);
            return;
        }
        delete file_; // closed, kept on disk
        file_ = nullptr;
        install(zip);
    });
}

void UpdateBar::install(const QString& zip) {
    say(QStringLiteral("Installation d'Opendbzdc %1… Ne fermez pas le lanceur.").arg(release_.version), false, true);
    progress_->setRange(0, 0);
    close_->hide();
    const QString work = temporaryDir_ + QStringLiteral("/update");
    const QString backup = backupsDir_ + QStringLiteral("/Opendbzdc-") + version_ + QLatin1Char('-') + QString::number(QDateTime::currentSecsSinceEpoch());
    auto error = std::make_shared<QString>();
    worker_ = QThread::create([=, r = release_, app = appDir_, backups = backupsDir_] {
        const QString dir = UpdateManager::unpack(zip, r, work, error.get());
        if (!dir.isEmpty() && UpdateManager::replace(dir, app, backup, error.get())) {
            // one earlier program is kept (several hundred MB each), never more
            for (const QFileInfo& o : QDir(backups).entryInfoList({QStringLiteral("Opendbzdc-v*")}, QDir::Dirs | QDir::NoSymLinks))
                if (o.filePath() != backup) QDir(o.filePath()).removeRecursively();
        }
        QFile::remove(zip);
        QDir(work).removeRecursively();
    });
    connect(worker_, &QThread::finished, this, [this, error, backup] {
        worker_->deleteLater();
        worker_ = nullptr;
        progress_->setRange(0, 1000);
        if (!error->isEmpty()) {
            Logger::instance().warning(QStringLiteral("update"), *error);
            say(QStringLiteral("Mise à jour non faite : %1. La version actuelle est gardée.").arg(*error), true);
            return;
        }
        Logger::instance().info(QStringLiteral("update"), QStringLiteral("%1 installée, ancienne version dans %2").arg(release_.version, backup));
        say(QStringLiteral("Opendbzdc %1 est installé. Redémarrage…").arg(release_.version), false);
        Q_EMIT restartRequested(appDir_ + QStringLiteral("/Opendbzdc.exe"));
    });
    worker_->start();
}

void UpdateBar::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape && close_->isVisible()) {
        close_->click();
        return;
    }
    QFrame::keyPressEvent(e);
}

} // namespace dbzl::ui
