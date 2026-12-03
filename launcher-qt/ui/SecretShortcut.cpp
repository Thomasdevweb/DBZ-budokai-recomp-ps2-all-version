// FR : Combinaison secrète vers l'ancien lanceur.
#include "ui/SecretShortcut.hpp"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QKeyEvent>
#include <QKeySequence>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>

namespace dbzl::ui {

SecretShortcut::SecretShortcut(QObject* parent) : QObject(parent) {
    parse(QStringLiteral("Ctrl+Shift+Alt+D+B"), &chord_);
}

bool SecretShortcut::parse(const QString& text, Chord* out) {
    Chord c;
    const QStringList parts = text.split(QLatin1Char('+'), Qt::SkipEmptyParts);
    for (QString p : parts) {
        p = p.trimmed();
        const QString l = p.toLower();
        if (l == QStringLiteral("ctrl") || l == QStringLiteral("control")) c.modifiers |= Qt::ControlModifier;
        else if (l == QStringLiteral("shift")) c.modifiers |= Qt::ShiftModifier;
        else if (l == QStringLiteral("alt")) c.modifiers |= Qt::AltModifier;
        else if (l == QStringLiteral("meta") || l == QStringLiteral("super")) c.modifiers |= Qt::MetaModifier;
        else {
            const QKeySequence ks(p, QKeySequence::PortableText);
            if (ks.count() != 1) return false;
            const int key = ks[0].key();
            if (key == Qt::Key_unknown || key == 0) return false;
            c.keys.insert(key);
        }
    }
    if (c.keys.isEmpty()) return false;
    // at least two pieces, so a single key can never open it by accident
    if (c.keys.size() + (c.modifiers & Qt::ControlModifier ? 1 : 0) + (c.modifiers & Qt::ShiftModifier ? 1 : 0) +
            (c.modifiers & Qt::AltModifier ? 1 : 0) + (c.modifiers & Qt::MetaModifier ? 1 : 0) <
        2)
        return false;
    if (out) *out = c;
    return true;
}

bool SecretShortcut::setChord(const QString& text) {
    Chord c;
    if (!parse(text, &c)) return false;
    chord_ = c;
    down_.clear();
    return true;
}

bool SecretShortcut::textInputFocused() {
    QWidget* f = QApplication::focusWidget();
    if (!f) return false;
    if (qobject_cast<QLineEdit*>(f) || qobject_cast<QTextEdit*>(f) || qobject_cast<QPlainTextEdit*>(f) || qobject_cast<QAbstractSpinBox*>(f))
        return !(qobject_cast<QTextEdit*>(f) && qobject_cast<QTextEdit*>(f)->isReadOnly()) &&
               !(qobject_cast<QPlainTextEdit*>(f) && qobject_cast<QPlainTextEdit*>(f)->isReadOnly());
    if (auto* cb = qobject_cast<QComboBox*>(f)) return cb->isEditable();
    return false;
}

bool SecretShortcut::eventFilter(QObject* watched, QEvent* event) {
    switch (event->type()) {
    case QEvent::KeyPress: {
        auto* k = static_cast<QKeyEvent*>(event);
        // only the copy of the event delivered to the focus widget (the filter sees every hop)
        if (watched != QApplication::focusWidget() && QApplication::focusWidget()) break;
        if (textInputFocused()) {
            down_.clear();
            break;
        }
        if (!k->isAutoRepeat()) down_.insert(k->key());
        const Qt::KeyboardModifiers mods = k->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier | Qt::AltModifier | Qt::MetaModifier);
        if (!fired_ && mods == chord_.modifiers && down_.contains(chord_.keys)) {
            fired_ = true;
            down_.clear();
            Q_EMIT triggered();
            return true;
        }
        break;
    }
    case QEvent::KeyRelease: {
        auto* k = static_cast<QKeyEvent*>(event);
        if (!k->isAutoRepeat()) {
            down_.remove(k->key());
            if (down_.isEmpty()) fired_ = false;
        }
        break;
    }
    case QEvent::ApplicationDeactivate:
    case QEvent::FocusOut:
        if (watched == qApp || event->type() == QEvent::ApplicationDeactivate) {
            down_.clear();
            fired_ = false;
        }
        break;
    default: break;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace dbzl::ui
