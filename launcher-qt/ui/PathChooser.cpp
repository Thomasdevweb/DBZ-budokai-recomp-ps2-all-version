// FR : Choix d'un fichier ou d'un dossier.
#include "ui/PathChooser.hpp"

#include "core/Lang.hpp"

#include "ui/SiteWidgets.hpp"
#include "ui/AppContext.hpp"
#include "ui/Widgets.hpp"

#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QUrl>
#include <QVBoxLayout>

#ifdef Q_OS_ANDROID
#include "core/AndroidHost.hpp"
#endif

namespace dbzl::ui {

namespace {
class PathList : public QDialog {
public:
    PathList(QWidget* parent, const QString& title, const QString& dir, const QString& filter) : QDialog(parent), folders_(filter.isEmpty()) {
        setWindowTitle(title);
        static const QRegularExpression pattern(QStringLiteral("\\*\\.[A-Za-z0-9]+"));
        for (auto it = pattern.globalMatch(filter.section(QStringLiteral(";;"), 0, 0)); it.hasNext();) patterns_ << it.next().captured(0);
        auto* l = new QVBoxLayout(this);
        l->setContentsMargins(16, 12, 16, 12);
        auto* head = new PageTitle(title);
        where_ = new ElidedLabel(nullptr, Qt::ElideLeft);
        where_->setObjectName(QStringLiteral("muted"));
        list_ = new QListWidget;
        list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        auto* row = new QHBoxLayout;
        all_ = new SlantButton(TR("Tous les fichiers"));
        all_->setCheckable(true);
        all_->setVisible(!folders_ && !patterns_.isEmpty());
        auto* take = new SlantButton(TR("CHOISIR CE DOSSIER"));
        take->setObjectName(QStringLiteral("primary"));
        take->setVisible(folders_);
        auto* cancel = new SlantButton(TR("Annuler"));
        row->addWidget(all_);
        row->addStretch(1);
        row->addWidget(cancel);
        row->addWidget(take);
        l->addWidget(head);
        l->addWidget(where_);
        l->addWidget(list_, 1);
        l->addLayout(row);
        connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* i) { open(i); });
        connect(all_, &QPushButton::toggled, this, [this] { show(dir_); });
        connect(take, &QPushButton::clicked, this, [this] { done(dir_); });
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        list_->installEventFilter(this);
        show(QFileInfo(dir).isDir() ? dir : QDir::homePath());
        list_->setFocus();
    }

private:
    using QDialog::done;
    using QDialog::show;
    void done(const QString& path) {
        setProperty("path", path);
        accept();
    }
    void open(QListWidgetItem* i) {
        const QString p = i->data(Qt::UserRole).toString();
        if (QFileInfo(p).isDir()) show(p);
        else if (!p.isEmpty()) done(p);
    }
    void show(const QString& dir) {
        const QString from = dir_;
        dir_ = QDir::cleanPath(dir);
        where_->setFullText(dir_);
        list_->clear();
        auto add = [this](const QString& text, const QString& path) {
            auto* i = new QListWidgetItem(text, list_);
            i->setData(Qt::UserRole, path);
            i->setSizeHint(QSize(0, 44)); // a finger's width
        };
        const QDir d(dir_);
        const QString up = QFileInfo(dir_).path();
        if (up != dir_ && QDir(up).isReadable()) add(TR("↑   Dossier précédent"), up);
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
        // the personal folder and the SD card are one press away from each other
        const QString home = QDir::cleanPath(QDir::homePath());
        if (dir_ != home) add(TR("▸   Dossier personnel"), home);
        for (const QString& m : {QStringLiteral("/run/media"), QStringLiteral("/media"), QStringLiteral("/mnt")})
            if (dir_ == home && !QDir(m).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty()) add(TR("▸   Carte SD et disques (%1)").arg(m), m);
#endif
        for (const QFileInfo& f : d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
            add(QStringLiteral("▸   ") + f.fileName(), f.filePath());
        if (!folders_)
            for (const QFileInfo& f : d.entryInfoList(all_->isChecked() ? QStringList() : patterns_, QDir::Files, QDir::Name | QDir::IgnoreCase))
                add(QStringLiteral("%1   ·   %2").arg(f.fileName(), humanSize(f.size())), f.filePath());
        int row = 0;
        for (int i = 0; i < list_->count(); ++i)
            if (list_->item(i)->data(Qt::UserRole).toString() == from && from != up) row = i; // back from a folder: still on it
        list_->setCurrentRow(row);
        if (list_->count() == 0) new QListWidgetItem(TR("Dossier vide ou illisible"), list_);
    }
    bool eventFilter(QObject* o, QEvent* e) override {
        if (o == list_ && e->type() == QEvent::KeyPress) {
            const int k = static_cast<QKeyEvent*>(e)->key();
            if ((k == Qt::Key_Return || k == Qt::Key_Enter || k == Qt::Key_Select) && list_->currentItem()) {
                open(list_->currentItem());
                return true;
            }
        }
        return QDialog::eventFilter(o, e);
    }

    bool folders_;
    QStringList patterns_;
    QString dir_;
    ElidedLabel* where_;
    QListWidget* list_;
    QPushButton* all_;
};

bool ownChooser() {
#ifdef Q_OS_WIN
    return qEnvironmentVariableIsSet("DBZL_OWN_CHOOSER"); // tests
#else
    return true;
#endif
}

QString ask(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
#ifdef Q_OS_ANDROID
    const QString start = dir.startsWith(android::storageDir()) && !dir.contains(QStringLiteral("/Android/data/")) && QFileInfo(dir).isDir() ? dir : android::storageDir();
    PathList d(parent, title, start, filter);
    d.setWindowState(Qt::WindowFullScreen);
#else
    PathList d(parent, title, dir, filter);
    const QWidget* w = parent ? parent->window() : nullptr;
    if (w && (w->isFullScreen() || w->isMaximized())) d.setWindowState(w->windowState() & (Qt::WindowFullScreen | Qt::WindowMaximized));
    else d.resize(w ? w->size() * 4 / 5 : QSize(900, 600));
#endif
    return d.exec() == QDialog::Accepted ? d.property("path").toString() : QString();
}
} // namespace

QDialog* makePathList(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
    return new PathList(parent, title, dir, filter);
}

QString chooseFile(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
    return ownChooser() ? ask(parent, title, dir, filter) : QFileDialog::getOpenFileName(parent, title, dir, filter);
}

QString chooseFolder(QWidget* parent, const QString& title, const QString& dir) {
    return ownChooser() ? ask(parent, title, dir, QString()) : QFileDialog::getExistingDirectory(parent, title, dir);
}

void openOutside(const QUrl& url) {
#if defined(Q_OS_LINUX) && !defined(Q_OS_ANDROID)
    if (QProcess::startDetached(QStringLiteral("xdg-open"), {url.toString(QUrl::FullyEncoded)})) return;
#endif
    QDesktopServices::openUrl(url);
}

} // namespace dbzl::ui
