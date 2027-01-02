// FR : Page « Compte » : connexion du lanceur au site par un code, compte connecté, déconnexion (DEC-217).
#pragma once

#include "core/SiteAccount.hpp"

#include <QWidget>

class QLabel;
class QPushButton;
class QStackedWidget;

namespace dbzl::ui {

class SiteClient;

class AccountPage : public QWidget {
    Q_OBJECT
public:
    explicit AccountPage(SiteClient& site, QWidget* parent = nullptr);
    void refresh(); // asks the site for the points when connected
    void focusFirst();

Q_SIGNALS:
    void back();
    void modsRequested();

protected:
    void keyPressEvent(QKeyEvent* e) override;

private:
    void apply(); // the part that applies now
    SiteClient& site_;
    SiteLink link_;
    QStackedWidget* parts_;
    QLabel* code_;
    QLabel* wait_;
    QLabel* name_;
    QLabel* points_;
    QLabel* message_;
    QPushButton* signIn_;
    QPushButton* open_;
    QPushButton* mods_;
};

} // namespace dbzl::ui
