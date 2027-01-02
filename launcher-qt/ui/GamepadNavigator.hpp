// FR : Navigation à la manette (Steam Deck) : croix / stick = focus directionnel, A = valider, B = retour.
// Uses SDL3's gamepad API only to read buttons (no window, no rendering).
// Paused while the game runs: the game owns the gamepad then. Without SDL3 at
// build time the class exists but does nothing (keyboard and mouse still work).
#pragma once

#include <QElapsedTimer>
#include <QObject>

#include <functional>

class QTimer;
class QWidget;

namespace dbzl::ui {

class GamepadNavigator : public QObject {
    Q_OBJECT
public:
    // mappingFiles: gamecontrollerdb.txt files (same mappings as the game, DEC-069)
    explicit GamepadNavigator(const QStringList& mappingFiles, QObject* parent = nullptr);
    ~GamepadNavigator() override;
    bool available() const { return available_; }
    QString status() const;
    void setPaused(bool paused);

    // Android (DEC-203): buttons and directions read by the activity
    // (button 0 A, 1 B or the phone's back key, 2 LB, 3 RB; -1: dx, dy is the held direction)
    void androidInput(int button, int dx, int dy);

    // Moves the focus to the nearest focusable widget in that direction (dx, dy in -1..1).
    static bool moveFocus(int dx, int dy);

Q_SIGNALS:
    void previousRequested(); // LB
    void nextRequested();     // RB

private:
    void poll();
    void later(const std::function<void()>& what);
    void hold(int dx, int dy);
    void direction(int dx, int dy);
    void press(int button);

    QTimer* timer_ = nullptr;
    bool available_ = false;
    bool paused_ = false;
    int heldDx_ = 0, heldDy_ = 0;
    QElapsedTimer heldSince_;
    qint64 lastRepeat_ = 0;
    int pads_ = 0;
};

} // namespace dbzl::ui
