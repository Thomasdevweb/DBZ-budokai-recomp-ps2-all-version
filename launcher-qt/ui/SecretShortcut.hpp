// FR : Easter egg : une combinaison de touches maintenues ensemble (configurable) ouvre l'ancien lanceur.
// The chord is "Ctrl+Shift+Alt+D+B" style: modifiers plus one or more keys
// held at the same time. It is ignored while a text field has the focus, so
// typing never triggers it.
#pragma once

#include <QObject>
#include <QSet>

namespace dbzl::ui {

class SecretShortcut : public QObject {
    Q_OBJECT
public:
    explicit SecretShortcut(QObject* parent = nullptr);
    // False if the text is not a valid chord (the previous one is kept).
    bool setChord(const QString& text);

    struct Chord {
        Qt::KeyboardModifiers modifiers;
        QSet<int> keys;
    };
    static bool parse(const QString& text, Chord* out);

Q_SIGNALS:
    void triggered();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    static bool textInputFocused();
    Chord chord_;
    QSet<int> down_;
    bool fired_ = false;
};

} // namespace dbzl::ui
