// FR : Navigation à la manette.
#include "ui/GamepadNavigator.hpp"

#include "core/Lang.hpp"

#include <QAbstractButton>
#include <QAbstractItemView>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QFileInfo>
#include <QKeyEvent>
#include <QScrollArea>
#include <QTimer>
#include <QWidget>

#include <cmath>

#ifdef DBZL_HAVE_SDL3
#include <SDL3/SDL.h>
#endif

namespace dbzl::ui {

namespace {
enum Button { A, B, LB, RB };

void sendKey(QWidget* w, int key) {
    if (!w) return;
    QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier);
    QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier);
    QApplication::sendEvent(w, &press);
    QApplication::sendEvent(w, &release);
}

QWidget* target() {
    if (QWidget* popup = QApplication::activePopupWidget()) return popup->focusWidget() ? popup->focusWidget() : popup;
    if (QWidget* f = QApplication::focusWidget()) return f;
    return QApplication::activeWindow();
}

bool focusable(QWidget* w) {
    return w->isVisible() && w->isEnabled() && (w->focusPolicy() & Qt::TabFocus) && w->window() == QApplication::activeWindow() &&
           !w->visibleRegion().isEmpty();
}
} // namespace

GamepadNavigator::GamepadNavigator(const QStringList& mappingFiles, QObject* parent) : QObject(parent) {
#ifdef DBZL_HAVE_SDL3
    // no SDL window: accept gamepad events while the Qt window has the focus (checked in poll())
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) return;
    for (const QString& f : mappingFiles)
        if (QFileInfo::exists(f)) SDL_AddGamepadMappingsFromFile(f.toUtf8().constData());
    available_ = true;
    timer_ = new QTimer(this);
    timer_->setInterval(16);
    connect(timer_, &QTimer::timeout, this, &GamepadNavigator::poll);
    timer_->start();
#else
    Q_UNUSED(mappingFiles);
#ifdef Q_OS_ANDROID
    available_ = true;
    timer_ = new QTimer(this); // repeats a held direction
    timer_->setInterval(30);
    connect(timer_, &QTimer::timeout, this, [this] { hold(heldDx_, heldDy_); });
#endif
#endif
}

GamepadNavigator::~GamepadNavigator() {
#ifdef DBZL_HAVE_SDL3
    if (available_) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
#endif
}

QString GamepadNavigator::status() const {
#ifdef Q_OS_ANDROID
    return TR("manette : gérée par Android");
#elif defined(DBZL_HAVE_SDL3)
    if (!available_) return TR("manette : SDL indisponible");
    return TR("manettes connectées : %1").arg(pads_);
#else
    return TR("manette : non compilée (SDL3 absent)");
#endif
}

void GamepadNavigator::setPaused(bool paused) {
    paused_ = paused;
    heldDx_ = heldDy_ = 0;
}

// A button may open a window that waits for its answer. Done inside poll(), the
// timer would stay busy until then, and the gamepad dead in that window (DEC-219).
void GamepadNavigator::later(const std::function<void()>& what) { QMetaObject::invokeMethod(this, what, Qt::QueuedConnection); }

void GamepadNavigator::poll() {
#ifdef DBZL_HAVE_SDL3
    SDL_Event e;
    const bool active = !paused_ && QApplication::activeWindow() != nullptr;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_EVENT_GAMEPAD_ADDED:
            if (SDL_OpenGamepad(e.gdevice.which)) ++pads_;
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (SDL_Gamepad* g = SDL_GetGamepadFromID(e.gdevice.which)) {
                SDL_CloseGamepad(g);
                pads_ = std::max(0, pads_ - 1);
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            if (!active) break;
            switch (e.gbutton.button) {
            case SDL_GAMEPAD_BUTTON_SOUTH: later([this] { press(A); }); break;
            case SDL_GAMEPAD_BUTTON_EAST: later([this] { press(B); }); break;
            case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: later([this] { press(LB); }); break;
            case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: later([this] { press(RB); }); break;
            default: break;
            }
            break;
        default: break;
        }
    }
    if (!active) return;
    // direction: d-pad or left stick of any gamepad, with key-like repeat
    int dx = 0, dy = 0;
    int count = 0;
    SDL_JoystickID* ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i) {
        SDL_Gamepad* g = SDL_GetGamepadFromID(ids[i]);
        if (!g) continue;
        if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_LEFT)) dx = -1;
        if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_RIGHT)) dx = 1;
        if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_UP)) dy = -1;
        if (SDL_GetGamepadButton(g, SDL_GAMEPAD_BUTTON_DPAD_DOWN)) dy = 1;
        const float ax = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTX) / 32767.0f;
        const float ay = SDL_GetGamepadAxis(g, SDL_GAMEPAD_AXIS_LEFTY) / 32767.0f;
        if (dx == 0 && dy == 0 && std::hypot(ax, ay) > 0.6f) {
            if (std::fabs(ax) > std::fabs(ay)) dx = ax > 0 ? 1 : -1;
            else dy = ay > 0 ? 1 : -1;
        }
    }
    SDL_free(ids);
    if (dx != 0 && dy != 0) dy = 0;
    hold(dx, dy);
#endif
}

void GamepadNavigator::androidInput(int button, int dx, int dy) {
    if (paused_ || !QApplication::activeWindow()) return;
    if (button >= 0) {
        press(button);
        return;
    }
    hold(dx, dx != 0 ? 0 : dy);
    if (!timer_) return;
    if (dx || dy) timer_->start();
    else timer_->stop();
}

void GamepadNavigator::hold(int dx, int dy) {
    if (dx != heldDx_ || dy != heldDy_) {
        heldDx_ = dx;
        heldDy_ = dy;
        heldSince_.start();
        lastRepeat_ = 0;
        if (dx || dy) later([this, dx, dy] { direction(dx, dy); });
    } else if ((dx || dy) && heldSince_.elapsed() > 420 && heldSince_.elapsed() - lastRepeat_ > 110) {
        lastRepeat_ = heldSince_.elapsed();
        later([this, dx, dy] { direction(dx, dy); });
    }
}

void GamepadNavigator::press(int button) {
    QWidget* w = target();
    switch (button) {
    case A:
        if (auto* b = qobject_cast<QAbstractButton*>(w); b && b->isEnabled()) b->animateClick();
        else if (auto* cb = qobject_cast<QComboBox*>(w)) cb->showPopup();
        else sendKey(w, Qt::Key_Return);
        break;
    case B: sendKey(w, Qt::Key_Escape); break;
    case LB: Q_EMIT previousRequested(); break;
    case RB: Q_EMIT nextRequested(); break;
    default: break;
    }
}

void GamepadNavigator::direction(int dx, int dy) {
    QWidget* w = target();
    if (QApplication::activePopupWidget()) { // open combo box list: arrows move the selection
        sendKey(w, dy < 0 ? Qt::Key_Up : dy > 0 ? Qt::Key_Down : dx < 0 ? Qt::Key_Left : Qt::Key_Right);
        return;
    }
    if (auto* view = qobject_cast<QAbstractItemView*>(w); view && dy != 0) {
        const QModelIndex before = view->currentIndex();
        sendKey(view, dy < 0 ? Qt::Key_Up : Qt::Key_Down);
        if (view->currentIndex() != before) return; // moved inside the list; at its edge, leave it
    }
    if (auto* spin = qobject_cast<QAbstractSpinBox*>(w); spin && dx != 0) {
        sendKey(spin, dx < 0 ? Qt::Key_Down : Qt::Key_Up);
        return;
    }
    if (auto* cb = qobject_cast<QComboBox*>(w); cb && dx != 0) {
        cb->setCurrentIndex(std::clamp(cb->currentIndex() + dx, 0, cb->count() - 1));
        return;
    }
    if (!moveFocus(dx, dy) && w && dx != 0) sendKey(w, dx < 0 ? Qt::Key_Left : Qt::Key_Right); // e.g. previous / next game on the home page
}

bool GamepadNavigator::moveFocus(int dx, int dy) {
    QWidget* win = QApplication::activeWindow();
    if (!win) return false;
    QWidget* cur = QApplication::focusWidget();
    if (!cur || cur->window() != win) {
        for (QWidget* w : win->findChildren<QWidget*>())
            if (focusable(w)) {
                w->setFocus(Qt::TabFocusReason);
                return true;
            }
        return false;
    }
    const QRect cr(cur->mapToGlobal(QPoint(0, 0)), cur->size());
    const QPointF c = cr.center();
    QWidget* best = nullptr;
    double bestScore = 1e18;
    const QList<QWidget*> all = win->findChildren<QWidget*>();
    for (QWidget* w : all) {
        if (w == cur || !focusable(w) || cur->isAncestorOf(w)) continue;
        if (w->focusProxy()) continue;
        const QRect r(w->mapToGlobal(QPoint(0, 0)), w->size());
        // distance along the direction from the current widget's edge, and sideways offset
        double along, side;
        if (dx > 0) { along = r.left() - cr.right(); side = std::fabs(r.center().y() - c.y()); }
        else if (dx < 0) { along = cr.left() - r.right(); side = std::fabs(r.center().y() - c.y()); }
        else if (dy > 0) { along = r.top() - cr.bottom(); side = std::fabs(r.center().x() - c.x()); }
        else { along = cr.top() - r.bottom(); side = std::fabs(r.center().x() - c.x()); }
        if (along < -4) continue; // not in that direction
        // overlapping on the cross axis is strongly preferred (same row / column)
        const bool overlap = dx != 0 ? (r.bottom() >= cr.top() && r.top() <= cr.bottom()) : (r.right() >= cr.left() && r.left() <= cr.right());
        const double score = std::max(0.0, along) + side * (overlap ? 0.5 : 2.5);
        if (score < bestScore) {
            bestScore = score;
            best = w;
        }
    }
    if (!best) return false;
    best->setFocus(dx || dy ? (dy < 0 || dx < 0 ? Qt::BacktabFocusReason : Qt::TabFocusReason) : Qt::OtherFocusReason);
    // keep it visible inside scroll areas
    for (QWidget* p = best->parentWidget(); p; p = p->parentWidget())
        if (auto* sa = qobject_cast<QScrollArea*>(p)) {
            sa->ensureWidgetVisible(best, 24, 24);
            break;
        }
    return true;
}

} // namespace dbzl::ui
