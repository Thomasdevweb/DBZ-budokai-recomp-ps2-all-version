// FR : Tests de la page Mods (vraie page, plateforme offscreen) : interrupteurs écrits dans mods.ini, priorité, conflit critique, mise en page.
#include "core/DataLayout.hpp"
#include "ui/AppContext.hpp"
#include "ui/ModsPage.hpp"
#include "ui/Theme.hpp"

#include <QApplication>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest>

using namespace dbzl;

namespace {

void writeFile(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (f.open(QIODevice::WriteOnly)) f.write(data);
}

QStringList stateLines(const QString& path) {
    QFile f(path);
    QStringList out;
    if (!f.open(QIODevice::ReadOnly)) return out;
    for (const QByteArray& l : f.readAll().split('\n'))
        if (!l.isEmpty() && !l.startsWith('#')) out.append(QString::fromUtf8(l));
    return out;
}

QPushButton* button(QWidget* page, const QString& key) {
    for (QPushButton* b : page->findChildren<QPushButton*>())
        if (b->property("modKey").toString() == key) return b;
    return nullptr;
}

// texts that do not fit (same rules as test_ui.cpp)
QStringList clipped(QWidget* root) {
    QStringList out;
    for (QLabel* l : root->findChildren<QLabel*>()) {
        if (!l->isVisible() || l->text().isEmpty() || l->wordWrap()) continue;
        for (const QString& line : l->text().split(QLatin1Char('\n')))
            if (!Qt::mightBeRichText(line) && l->fontMetrics().horizontalAdvance(line) > l->contentsRect().width() + 1) out << line;
    }
    for (QAbstractButton* b : root->findChildren<QAbstractButton*>())
        if (b->isVisible() && !b->text().isEmpty() && b->width() + 2 < b->sizeHint().width()) out << b->text();
    for (QScrollArea* s : root->findChildren<QScrollArea*>())
        if (s->isVisible() && s->horizontalScrollBar()->isVisible()) out << QStringLiteral("défilement horizontal");
    return out;
}

} // namespace

class ModsUiTests : public QObject {
    Q_OBJECT
private Q_SLOTS:
    void togglesOrderAndCriticalConflict() {
        QTemporaryDir t;
        const QString root = t.path();
        writeFile(root + "/mods/a/mod.json", R"({"format":1,"id":"a","name":"Mod A","game":"SLPS-25174","author":"Moi","description":"Textures HD"})");
        writeFile(root + "/mods/b/mod.json",
                  R"({"format":1,"id":"b","name":"Mod B","files":[{"archive":"/USR/DATA_JP.AFS","entry":1,"file":"x.bin"}]})");
        writeFile(root + "/mods/b/x.bin", "BBBB");
        writeFile(root + "/mods/c/mod.json",
                  R"({"format":1,"id":"c","name":"Mod C","game":"SLUS-20591","files":[{"archive":"/USR/DATA_JP.AFS","entry":1,"file":"x.bin"}]})");
        writeFile(root + "/mods/c/x.bin", "CCCC");
        ui::AppContext ctx{DataLayout(root)};
        ui::ModsPage page(ctx);
        page.resize(1280, 800);
        page.show();
        page.setCurrentVersion("SLPS-25174");
        page.reload();
        QTRY_VERIFY(!page.busy());
        QVERIFY(button(&page, "a/toggle") && button(&page, "b/toggle") && button(&page, "c/toggle"));
        QCOMPARE(button(&page, "a/toggle")->text(), QString("[ OFF ]"));
        QVERIFY(!button(&page, "a/up")->isEnabled()); // first: no higher place
        // [ OFF ] -> [ ON ], written for real
        button(&page, "a/toggle")->click();
        QTRY_VERIFY(!page.busy());
        QCOMPARE(stateLines(ctx.layout.root() + "/mods.ini"), QStringList({"a=1", "b=0", "c=0"}));
        QCOMPARE(button(&page, "a/toggle")->text(), QString("[ ON ]"));
        // priority: c up -> before b
        button(&page, "c/up")->click();
        QTRY_VERIFY(!page.busy());
        QCOMPARE(stateLines(ctx.layout.root() + "/mods.ini"), QStringList({"a=1", "c=0", "b=0"}));
        // b and c on: same AFS entry, different contents -> critical; the
        // question answered with its default (Escape): b, lower, switched off
        button(&page, "c/toggle")->click();
        QTRY_VERIFY(!page.busy());
        int asked = 0;
        QTimer closer;
        connect(&closer, &QTimer::timeout, this, [&] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                ++asked;
                QTest::keyClick(box, Qt::Key_Escape);
            }
        });
        closer.start(20);
        button(&page, "b/toggle")->click();
        QTRY_VERIFY(asked >= 1);
        QTRY_COMPARE(stateLines(ctx.layout.root() + "/mods.ini"), QStringList({"a=1", "c=1", "b=0"}));
        QTRY_VERIFY(!page.busy());
        closer.stop();
        // layout at the smallest window size
        for (QSize s : {QSize(800, 480), QSize(1280, 720)}) {
            page.resize(s);
            QApplication::processEvents();
            const QStringList c = clipped(&page);
            QVERIFY2(c.isEmpty(), qPrintable(c.join('\n')));
        }
        if (const QString out = qEnvironmentVariable("DBZL_SHOTS"); !out.isEmpty()) {
            page.resize(1280, 720);
            QApplication::processEvents();
            page.grab().save(out + "/mods-page.png");
        }
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    ui::applyTheme(app, QStringLiteral("dark"));
    ModsUiTests t;
    return QTest::qExec(&t, argc, argv);
}
#include "test_mods_ui.moc"
