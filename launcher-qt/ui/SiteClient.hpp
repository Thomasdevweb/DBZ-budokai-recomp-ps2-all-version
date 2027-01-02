// FR : Échanges avec le site OpenDBZDC (DEC-217) : connexion par code, mods, trophées.
// Only this class talks to the site. The key goes to the site's own address
// and nowhere else; redirections to another address are not followed. Nothing
// is sent before the player connects the launcher, except the list of mods
// asked for when the Mods page is opened. Memory cards are never sent.
#pragma once

#include "core/SiteAccount.hpp"

#include <QObject>

#include <functional>

class QFile;
class QNetworkAccessManager;
class QNetworkReply;
class QTimer;

namespace dbzl::ui {

class SiteClient : public QObject {
    Q_OBJECT
public:
    // site: "https://…" without a final slash; empty: no exchange at all
    SiteClient(QString site, SiteAccount& account, QObject* parent = nullptr);
    ~SiteClient() override;

    bool available() const { return !site_.isEmpty(); }
    QString site() const { return site_; }
    const SiteAccount& account() const { return account_; }
    SiteAccount& account() { return account_; }

    // status 0: no answer (error says why). The callback is not called when
    // the account changed in the meantime, nor after `owner` is gone.
    using Answer = std::function<void(int status, const QByteArray& body, const QString& error)>;
    void call(const QByteArray& verb, const QString& path, const QByteArray& json, QObject* owner, Answer answer);
    // One download at a time; file is removed when it fails. done(error).
    void download(const SiteMod& m, const QString& file, QObject* owner, std::function<void(qint64, qint64)> progress, std::function<void(const QString&)> done);
    void cancelDownload();

    void signIn(); // linkReady, then signInEnded
    void cancelSignIn();
    bool signingIn() const { return signingIn_; }
    void signOut();
    void sendTrophies(const QHash<QString, QDateTime>& earned);

Q_SIGNALS:
    void linkReady(const SiteLink& link);
    void signInEnded(const QString& error); // empty: connected, or cancelled by the player
    void accountChanged();
    void signedOutBySite(); // the key is worth nothing any more

private:
    void poll();
    void endSignIn(const QString& error);

    QString site_;
    SiteAccount& account_;
    QNetworkAccessManager* net_;
    QTimer* timer_;
    SiteLink link_;
    qint64 linkEnd_ = 0;
    int signInRun_ = 0; // answers of a cancelled connection are left out
    bool signingIn_ = false;
    QNetworkReply* download_ = nullptr;
};

} // namespace dbzl::ui
