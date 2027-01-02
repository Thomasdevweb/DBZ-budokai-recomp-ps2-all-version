// FR : Compte du site (DEC-217) contre un petit serveur local : connexion par code, mods choisis des deux côtés, archive abîmée, trophées, déconnexion.
// No exchange with the real site: everything goes to 127.0.0.1.
#include "core/DataLayout.hpp"
#include "core/JsonFile.hpp"
#include "core/Lang.hpp"
#include "core/SiteAccount.hpp"
#include "formats/ps2_zip.h"
#include "ui/AccountPage.hpp"
#include "ui/AppContext.hpp"
#include "ui/ModsPage.hpp"
#include "ui/SiteClient.hpp"
#include "ui/Theme.hpp"

#include <QApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QPushButton>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QtTest>

using namespace dbzl;

namespace {
const QString kKey = QStringLiteral("odbz_") + QString(64, QLatin1Char('a'));

quint32 crc32(const QByteArray& d) {
    quint32 c = ~0u;
    for (const char ch : d) {
        c ^= quint8(ch);
        for (int i = 0; i < 8; ++i) c = c >> 1 ^ (c & 1 ? 0xedb88320u : 0);
    }
    return ~c;
}
// a .zip with one stored file, mod.json
QByteArray modZip(const QByteArray& json) {
    QByteArray z;
    auto le = [&z](quint32 v, int n) {
        for (int i = 0; i < n; ++i) z.append(char(v >> (8 * i)));
    };
    const QByteArray name = "mod.json";
    auto common = [&] {
        le(20, 2); le(0, 2); le(0, 2); le(0, 2); le(0x5a21, 2);
        le(crc32(json), 4); le(quint32(json.size()), 4); le(quint32(json.size()), 4); le(quint32(name.size()), 2); le(0, 2);
    };
    le(0x04034b50, 4); common(); z += name + json;
    const quint32 at = quint32(z.size());
    le(0x02014b50, 4); le(20, 2); common(); le(0, 2); le(0, 2); le(0, 2); le(0, 4); le(0, 4); z += name;
    const quint32 len = quint32(z.size()) - at;
    le(0x06054b50, 4); le(0, 2); le(0, 2); le(1, 2); le(1, 2); le(len, 4); le(at, 4); le(0, 2);
    return z;
}

// the site's API, as far as the launcher uses it
class FakeSite : public QTcpServer {
public:
    struct Mod { QByteArray zip; QJsonValue active = QJsonValue::Null; QString sha; };
    QMap<QString, Mod> mods;
    int accepted = 0, asked = 0; // POST token answers 202 until accepted
    bool revoked = false;
    QStringList seen; // "PUT /api/v1/mods/a {"active":true}"
    QJsonObject earned;

    FakeSite() {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* s = nextPendingConnection()) {
                auto* in = new QByteArray;
                connect(s, &QObject::destroyed, this, [in] { delete in; });
                connect(s, &QTcpSocket::disconnected, s, &QObject::deleteLater);
                connect(s, &QTcpSocket::readyRead, this, [this, s, in] {
                    *in += s->readAll();
                    const qsizetype end = in->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const QByteArray head = in->left(end);
                    qsizetype want = 0;
                    bool key = false;
                    for (const QByteArray& l : head.split('\n')) {
                        if (l.toLower().startsWith("content-length:")) want = l.mid(15).trimmed().toLongLong();
                        if (l.toLower().startsWith("authorization:")) key = l.trimmed().endsWith("Bearer " + kKey.toLatin1());
                    }
                    if (in->size() < end + 4 + want) return;
                    const QList<QByteArray> first = head.left(head.indexOf('\r')).split(' ');
                    answer(s, first[0], QString::fromLatin1(first[1]), in->mid(end + 4, want), key);
                    in->clear();
                });
            }
        });
    }
    QString url() const { return QStringLiteral("http://127.0.0.1:%1").arg(serverPort()); }
    void addMod(const QString& id, const QByteArray& version, QJsonValue active) {
        const QByteArray j = "{\"format\":1,\"id\":\"" + id.toLatin1() + "\",\"name\":\"Mod " + id.toLatin1() + "\",\"version\":\"" + version + "\"}";
        mods[id] = {modZip(j), active, {}};
        mods[id].sha = QString::fromLatin1(QCryptographicHash::hash(mods[id].zip, QCryptographicHash::Sha256).toHex());
    }

private:
    void answer(QTcpSocket* s, const QByteArray& verb, const QString& path, const QByteArray& body, bool key) {
        seen << QString::fromLatin1(verb) + QLatin1Char(' ') + path + (body.isEmpty() ? QString() : QLatin1Char(' ') + QString::fromUtf8(body));
        auto send = [s](int status, const QByteArray& out, const char* type = "application/json") {
            s->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nConnection: close\r\nContent-Type: " + type + "\r\nContent-Length: " + QByteArray::number(out.size()) + "\r\n\r\n" + out);
            s->disconnectFromHost();
        };
        auto json = [&send](int status, const QJsonObject& o) { send(status, QJsonDocument(o).toJson()); };
        const QJsonObject in = QJsonDocument::fromJson(body).object();
        if (path.startsWith(QLatin1String("/files/mods/"))) {
            for (const Mod& m : mods)
                if (path.contains(m.sha)) return send(200, m.zip, "application/zip");
            return json(404, {});
        }
        if (path == QLatin1String("/api/v1/link"))
            return json(201, {{"device_code", QString(64, QLatin1Char('b'))}, {"user_code", "BCDF-GHJK"}, {"verification_url_complete", url() + "/link/?code=BCDF-GHJK"}, {"expires_in", 900}, {"interval", 1}});
        if (verb == "POST" && path == QLatin1String("/api/v1/token")) {
            ++asked;
            if (accepted < 0) return json(403, {{"error", "refused"}});
            if (!accepted) return json(202, {{"status", "waiting"}});
            return json(200, {{"status", "connected"}, {"token", kKey}, {"user", QJsonObject{{"username", "SonGohan"}, {"role", "player"}}}});
        }
        if (key && revoked) return json(401, {{"error", "login_needed"}});
        if (path == QLatin1String("/api/v1/mods")) {
            QJsonArray a;
            for (auto it = mods.begin(); it != mods.end(); ++it)
                a << QJsonObject{{"id", it.key()}, {"name", "Mod " + it.key()}, {"version", "1"}, {"author", "A <b>"}, {"description", "Une description."}, {"game", ""},
                                 {"size", it->zip.size()}, {"sha256", it->sha}, {"url", url() + "/files/mods/" + it->sha + ".zip"}, {"active", key ? it->active : QJsonValue()}};
            return json(200, {{"mods", a}});
        }
        if (!key) return json(401, {{"error", "login_needed"}});
        if (verb == "PUT" && path.startsWith(QLatin1String("/api/v1/mods/"))) {
            mods[path.section(QLatin1Char('/'), -1)].active = in.value("active");
            return json(200, {});
        }
        if (path == QLatin1String("/api/v1/trophies")) {
            earned = in.value("earned").toObject();
            return json(200, {});
        }
        if (path == QLatin1String("/api/v1/me")) return json(200, {{"username", "SonGohan"}, {"points", 1250}, {"trophies", 12}, {"place", 3}});
        json(verb == "DELETE" ? 200 : 404, {});
    }
};

QPushButton* button(QWidget* page, const QString& key) {
    for (QPushButton* b : page->findChildren<QPushButton*>())
        if (b->property("modKey").toString() == key) return b;
    return nullptr;
}
QPushButton* named(QWidget* page, const QString& text) {
    for (QPushButton* b : page->findChildren<QPushButton*>())
        if (b->text() == text && b->isVisible()) return b;
    return nullptr;
}
// DBZL_UI_SHOTS=<folder>, as in test_ui.cpp
void shoot(QWidget* w, const QString& name) {
    if (const QString d = qEnvironmentVariable("DBZL_UI_SHOTS"); !d.isEmpty()) w->grab().save(d + "/site-" + name + ".png");
}
QByteArray state(const DataLayout& l) {
    QFile f(l.root() + "/mods.ini");
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}
} // namespace

class SiteTests : public QObject {
    Q_OBJECT
public Q_SLOTS:
    void browser(const QUrl& u) { opened_ << u.toString(); } // no real browser
private:
    QStringList opened_;
private Q_SLOTS:
    void initTestCase() {
        setLanguage(QStringLiteral("fr"));
        ui::applyTheme(*qApp, QStringLiteral("dark"), {});
        QDesktopServices::setUrlHandler(QStringLiteral("http"), this, "browser");
    }

    void steps() {
        SiteMod m;
        m.sha256 = QStringLiteral("n");
        using S = SiteModStep;
        auto step = [&m](std::optional<bool> site, std::optional<bool> here, std::optional<bool> known, const QString& sha = {}) {
            m.active = site;
            return SiteAccount::step(m, here, {known, sha});
        };
        const std::nullopt_t no = std::nullopt;
        // never chosen on the site: nothing changes here
        QCOMPARE(step(no, no, no), S::None);
        QCOMPARE(step(no, true, no), S::None);
        // first meeting: the site's choice applies
        QCOMPARE(step(true, no, no), S::Install);
        QCOMPARE(step(true, false, no), S::SwitchOn);
        QCOMPARE(step(false, true, no), S::SwitchOff);
        QCOMPARE(step(false, no, no), S::None);
        QCOMPARE(step(true, true, no), S::None);
        // the side that changed since wins
        QCOMPARE(step(true, false, true), S::Tell);
        QCOMPARE(step(false, true, false), S::Tell);
        QCOMPARE(step(true, no, true), S::Tell); // removed here
        QCOMPARE(step(false, true, true), S::SwitchOff);
        QCOMPARE(step(true, false, false), S::SwitchOn);
        QCOMPARE(step(false, false, true), S::None); // changed the same way on both sides
        // another version: only for an archive that came from the site
        QCOMPARE(step(true, true, true, QStringLiteral("o")), S::Replace);
        QCOMPARE(step(true, true, true, QStringLiteral("n")), S::None);
        QCOMPARE(step(true, true, true), S::None);
        QCOMPARE(step(true, no, no, QStringLiteral("o")), S::Install);
    }

    void answersAreChecked() {
        const QString site = QStringLiteral("https://s.example");
        const QString sha(64, QLatin1Char('0'));
        auto one = [&](const QString& id, const QString& url, const QString& hash) {
            const QJsonObject m{{"id", id}, {"name", "x"}, {"size", 5}, {"sha256", hash}, {"url", url}};
            return SiteAccount::parseMods(QJsonDocument(QJsonObject{{"mods", QJsonArray{m}}}).toJson(), site)->size();
        };
        QCOMPARE(one("a", site + "/f.zip", sha), 1);
        QCOMPARE(one("../a", site + "/f.zip", sha), 0);
        QCOMPARE(one("..", site + "/f.zip", sha), 0);
        QCOMPARE(one("a/b", site + "/f.zip", sha), 0);
        QCOMPARE(one("a", "https://s.example.evil.test/f.zip", sha), 0);
        QCOMPARE(one("a", site + "/f.zip", "zz"), 0);
        QVERIFY(!SiteAccount::parseMods("[]", site));
        QVERIFY(!SiteAccount::parseMods("<html>", site));
        const QByteArray bad = QJsonDocument(QJsonObject{{"device_code", QString(64, QLatin1Char('b'))}, {"user_code", "BCDF-GHJK"}, {"verification_url_complete", "https://other.example/"}}).toJson();
        QVERIFY(!SiteAccount::parseLink(bad, site));
    }

    void keyIsKept() {
        QTemporaryDir t;
        const QString file = t.path() + "/site.json";
        {
            SiteAccount a(file);
            QVERIFY(!a.connected());
            QVERIFY(!a.connect("odbz_short", "x"));
            QVERIFY(a.connect(kKey, "SonGohan"));
            QVERIFY(a.setMod("m", {true, "s"}));
        }
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
#ifdef Q_OS_WIN
        QVERIFY(!f.readAll().contains(QByteArray(20, 'a'))); // protected by Windows
#else
        QCOMPARE(f.permissions() & (QFileDevice::ReadGroup | QFileDevice::ReadOther), QFileDevice::Permissions());
#endif
        f.close();
        SiteAccount b(file);
        QCOMPARE(b.token(), kKey);
        QCOMPARE(b.userName(), QString("SonGohan"));
        QCOMPARE(b.mod("m").active, std::optional<bool>(true));
        QVERIFY(b.disconnect());
        SiteAccount c(file);
        QVERIFY(!c.connected());
        QVERIFY(!c.mod("m").active);
        QCOMPARE(c.mod("m").sha256, QString("s")); // still known as the site's archive
    }

    void connectAndChoose() {
        QTemporaryDir t;
        FakeSite site;
        site.addMod("a", "1", true);
        site.addMod("b", "1", QJsonValue::Null);
        site.addMod("broken", "1", true);
        ui::AppContext ctx{DataLayout(t.path())};
        QVERIFY(ctx.layout.ensure(nullptr));
        ui::SiteClient client(site.url(), ctx.account);
        ui::AccountPage account(client);
        ui::ModsPage page(ctx);
        page.setSite(&client);
        account.resize(800, 560);
        account.show();
        page.resize(1280, 800);
        page.show();

        // without an account: the list, nothing is installed by itself
        page.reload();
        QTRY_VERIFY(button(&page, "b/install"));
        QTRY_VERIFY(!page.busy());
        QCOMPARE(state(ctx.layout), QByteArray());

        shoot(&account, "account-off");
        // the code, the browser, the player's yes
        site.mods["broken"].zip[10] = site.mods["broken"].zip[10] ^ 1; // not what its SHA-256 says
        named(&account, "Se connecter")->click();
        QTRY_VERIFY(opened_.contains(site.url() + "/link/?code=BCDF-GHJK"));
        bool code = false;
        for (QLabel* l : account.findChildren<QLabel*>()) code |= l->isVisible() && l->text() == "BCDF-GHJK";
        QVERIFY(code);
        shoot(&account, "account-code");
        QTRY_VERIFY(site.asked > 0);
        QVERIFY(!ctx.account.connected());
        site.accepted = 1;
        QTRY_VERIFY(ctx.account.connected());
        bool points = false;
        const auto ranked = [&] {
            for (QLabel* l : account.findChildren<QLabel*>()) points |= l->isVisible() && l->text().contains("#3");
            return points;
        };
        QTRY_VERIFY(ranked());
        shoot(&account, "account-on");

        // "a" was chosen on the site: installed and on; "broken" is refused; "b" stays offered
        QTRY_VERIFY(QFile::exists(t.path() + "/mods/a.zip"));
        QTRY_VERIFY(!page.busy());
        QTRY_VERIFY(state(ctx.layout).contains("a=1"));
        QTest::qWait(300);
        QVERIFY(!QFile::exists(t.path() + "/mods/broken.zip"));
        QVERIFY(button(&page, "b/install") && button(&page, "broken/install"));
        QVERIFY(!button(&page, "a/install"));
        shoot(&page, "mods-site");

        // switched off here: the site is told
        button(&page, "a/toggle")->click();
        QTRY_COMPARE(site.mods["a"].active, QJsonValue(false));
        QTRY_VERIFY(!page.busy());
        QVERIFY(state(ctx.layout).contains("a=0"));

        // installed from here: the site is told
        button(&page, "b/install")->click();
        QTRY_COMPARE(site.mods["b"].active, QJsonValue(true));
        QTRY_VERIFY(!page.busy());

        // chosen again on the site, with a new version: replaced, order kept
        const QByteArray before = state(ctx.layout);
        site.addMod("a", "2", true);
        page.reload();
        QTRY_COMPARE(ctx.account.mod("a").sha256, site.mods["a"].sha);
        QTRY_VERIFY(!page.busy() && state(ctx.layout).contains("a=1"));
        QTRY_COMPARE(ctx.account.mod("a").active, std::optional<bool>(true));
        QCOMPARE(state(ctx.layout).indexOf("a=") < state(ctx.layout).indexOf("b="), before.indexOf("a=") < before.indexOf("b="));
        QFile z(t.path() + "/mods/a.zip");
        QVERIFY(z.open(QIODevice::ReadOnly));
        QCOMPARE(z.readAll(), site.mods["a"].zip);
        QVERIFY(QDir(ctx.layout.temporary() + "/site").entryList(QDir::Files).isEmpty());

        // trophies
        client.sendTrophies({{"b1_ep_raditz", QDateTime::fromString("2026-12-01T10:00:00Z", Qt::ISODate)}});
        QTRY_COMPARE(site.earned.value("b1_ep_raditz").toString(), QString("2026-12-01T10:00:00Z"));

        // memory cards never leave the computer
        for (const QString& s : site.seen) QVERIFY2(!s.contains("saves"), qPrintable(s));

        // disconnected on the site: the key is forgotten, the mods stay
        site.revoked = true;
        QSignalSpy out(&client, &ui::SiteClient::signedOutBySite);
        account.refresh();
        QTRY_COMPARE(out.size(), 1);
        QVERIFY(!ctx.account.connected());
        QVERIFY(QFile::exists(t.path() + "/mods/a.zip"));
        QVERIFY(named(&account, "Se connecter"));
    }

    void refusedAndAbsent() {
        QTemporaryDir t;
        FakeSite site;
        site.accepted = -1;
        SiteAccount acc(t.path() + "/site.json");
        ui::SiteClient c(site.url(), acc);
        QSignalSpy end(&c, &ui::SiteClient::signInEnded);
        c.signIn();
        QTRY_COMPARE(end.size(), 1);
        QVERIFY(end[0][0].toString().contains(QStringLiteral("refusée")));
        // cancelled: a late yes is not taken
        site.accepted = 0;
        c.signIn();
        QSignalSpy link(&c, &ui::SiteClient::linkReady);
        QTRY_COMPARE(link.size(), 1);
        c.cancelSignIn();
        site.accepted = 1;
        QTest::qWait(1300);
        QVERIFY(!acc.connected());
        // no site at all
        site.close();
        c.signIn();
        QTRY_COMPARE(end.size(), 3);
        QVERIFY(end[2][0].toString().contains(QStringLiteral("injoignable")));
    }

    // By hand only: DBZL_SITE_URL=https://… asks the real site for its mods and
    // for a code, which is left to expire; no account is needed.
    void realSite() {
        const QString url = qEnvironmentVariable("DBZL_SITE_URL");
        if (url.isEmpty()) QSKIP("DBZL_SITE_URL requis");
        QTemporaryDir t;
        SiteAccount acc(t.path() + "/site.json");
        ui::SiteClient c(url, acc);
        int status = -1;
        QString err;
        bool read = false;
        c.call("GET", "mods", {}, &c, [&](int s, const QByteArray& b, const QString& e) {
            status = s;
            err = e;
            read = SiteAccount::parseMods(b, url).has_value();
        });
        QTRY_VERIFY_WITH_TIMEOUT(status >= 0, 16000);
        QVERIFY2(status == 200 && read, qPrintable(err));
        QSignalSpy link(&c, &ui::SiteClient::linkReady);
        c.signIn();
        QTRY_COMPARE_WITH_TIMEOUT(link.size(), 1, 16000);
        QTest::qWait(4000); // one question to the site: not accepted yet
        QVERIFY(c.signingIn());
        c.cancelSignIn();
    }
};

QTEST_MAIN(SiteTests)
#include "test_site.moc"
