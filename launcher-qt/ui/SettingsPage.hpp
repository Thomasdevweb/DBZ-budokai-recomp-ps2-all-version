// FR : Paramètres : Général, Jeux, Performances, Interface, Avancé. Chaque réglage a un effet réel ou est signalé comme indisponible.
#pragma once

#include <QJsonValue>
#include <QList>
#include <QPair>

#include <functional>
#include <QWidget>

class QListWidget;
class QStackedWidget;
class QVBoxLayout;
class QLabel;

namespace dbzl {
class SettingsManager;
}

namespace dbzl::ui {

class SettingsPage : public QWidget {
    Q_OBJECT
public:
    explicit SettingsPage(SettingsManager& settings, QWidget* parent = nullptr);
    void reload(); // values from the manager (after a reset)
    void setDiagnostics(const QString& text);
    void focusCategories();

Q_SIGNALS:
    // emitted after the value is stored in the manager; MainWindow saves and applies it
    void changed(const QString& key);
    void resetRequested();
    void clearCacheRequested();
    void openDataFolderRequested();
    void openLogsRequested();
    void back();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    QVBoxLayout* page(const QString& title, const QString& subtitle);
    void addCheck(QVBoxLayout* l, const QString& key, const QString& label, const QString& help);
    void addCombo(QVBoxLayout* l, const QString& key, const QString& label, const QList<QPair<QString, QJsonValue>>& items, const QString& help);
    void addSpin(QVBoxLayout* l, const QString& key, const QString& label, int min, int max, int step, const QString& special, const QString& suffix,
                 const QString& help);
    void addHelp(QVBoxLayout* l, const QString& help);
    void set(const QString& key, const QJsonValue& v);

    SettingsManager& s_;
    QListWidget* categories_;
    QStackedWidget* stack_;
    QList<std::function<void()>> loaders_;
    QLabel* diagnostics_ = nullptr;
};

} // namespace dbzl::ui
