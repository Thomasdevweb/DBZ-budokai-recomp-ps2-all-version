// FR : Choix d'un fichier ou d'un dossier.
#include "ui/PathChooser.hpp"

#include "ui/SiteWidgets.hpp"
#include "ui/AppContext.hpp"
#include "ui/Widgets.hpp"

#include <QDialog>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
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
        all_ = new SlantButton(QStringLiteral("Tous les fichiers"));
        all_->setCheckable(true);
        all_->setVisible(!folders_ && !patterns_.isEmpty());
        auto* take = new SlantButton(QStringLiteral("CHOISIR CE DOSSIER"));
        take->setObjectName(QStringLiteral("primary"));
        take->setVisible(folders_);
        auto* cancel = new SlantButton(QStringLiteral("Annuler"));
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
        if (up != dir_ && QDir(up).isReadable()) add(QStringLiteral("↑   Dossier précédent"), up);
        for (const QFileInfo& f : d.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase))
            add(QStringLiteral("▸   ") + f.fileName(), f.filePath());
        if (!folders_)
            for (const QFileInfo& f : d.entryInfoList(all_->isChecked() ? QStringList() : patterns_, QDir::Files, QDir::Name | QDir::IgnoreCase))
                add(QStringLiteral("%1   ·   %2").arg(f.fileName(), humanSize(f.size())), f.filePath());
        int row = 0;
        for (int i = 0; i < list_->count(); ++i)
            if (list_->item(i)->data(Qt::UserRole).toString() == from && from != up) row = i; // back from a folder: still on it
        list_->setCurrentRow(row);
        if (list_->count() == 0) new QListWidgetItem(QStringLiteral("Dossier vide ou illisible"), list_);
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

#ifdef Q_OS_ANDROID
QString ask(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
    const QString start = dir.startsWith(android::storageDir()) && !dir.contains(QStringLiteral("/Android/data/")) && QFileInfo(dir).isDir() ? dir : android::storageDir();
    PathList d(parent, title, start, filter);
    d.setWindowState(Qt::WindowFullScreen);
    return d.exec() == QDialog::Accepted ? d.property("path").toString() : QString();
}
#endif
} // namespace

QDialog* makePathList(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
    return new PathList(parent, title, dir, filter);
}

QString chooseFile(QWidget* parent, const QString& title, const QString& dir, const QString& filter) {
#ifdef Q_OS_ANDROID
    return ask(parent, title, dir, filter);
#else
    return QFileDialog::getOpenFileName(parent, title, dir, filter);
#endif
}

QString chooseFolder(QWidget* parent, const QString& title, const QString& dir) {
#ifdef Q_OS_ANDROID
    return ask(parent, title, dir, QString());
#else
    return QFileDialog::getExistingDirectory(parent, title, dir);
#endif
}

} // namespace dbzl::ui
