// FR : Page de vérification de l'ISO.
#include "ui/IsoPage.hpp"

#include "ui/AppContext.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QStyle>
#include <QVBoxLayout>

namespace dbzl::ui {

namespace {
enum Field { Size, Format, Platform, Game, Region, Serial, Status };
}

IsoPage::IsoPage(QWidget* parent) : QWidget(parent) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    auto* scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll);
    auto* content = new QWidget;
    scroll->setWidget(content);
    auto* root = new QVBoxLayout(content);
    root->setContentsMargins(40, 28, 40, 28);
    root->setSpacing(14);

    title_ = new QLabel(QStringLiteral("Vérification de l'ISO"));
    title_->setObjectName(QStringLiteral("pageTitle"));
    root->addWidget(title_);

    // ---- checking -------------------------------------------------------
    checking_ = new QFrame;
    checking_->setObjectName(QStringLiteral("card"));
    auto* cl = new QVBoxLayout(checking_);
    cl->setContentsMargins(20, 18, 20, 18);
    checkingFile_ = new ElidedLabel;
    hashBar_ = new QProgressBar;
    hashBar_->setRange(0, 1000);
    hashInfo_ = new QLabel;
    hashInfo_->setObjectName(QStringLiteral("muted"));
    hashInfo_->setWordWrap(true);
    cancel_ = new QPushButton(QStringLiteral("Annuler"));
    cl->addWidget(checkingFile_);
    cl->addWidget(hashBar_);
    cl->addWidget(hashInfo_);
    cl->addWidget(cancel_, 0, Qt::AlignRight);
    root->addWidget(checking_);

    // ---- result ---------------------------------------------------------
    result_ = new QWidget;
    auto* rl = new QVBoxLayout(result_);
    rl->setContentsMargins(0, 0, 0, 0);
    rl->setSpacing(14);
    auto* info = new QFrame;
    info->setObjectName(QStringLiteral("card"));
    auto* grid = new QGridLayout(info);
    grid->setContentsMargins(20, 16, 20, 16);
    grid->setHorizontalSpacing(18);
    grid->setVerticalSpacing(8);
    grid->setColumnStretch(1, 1);
    int row = 0;
    auto addRow = [&](const QString& label, QWidget* w) {
        auto* l = new QLabel(label);
        l->setObjectName(QStringLiteral("muted"));
        grid->addWidget(l, row, 0, Qt::AlignTop);
        grid->addWidget(w, row++, 1);
    };
    fileName_ = new ElidedLabel;
    addRow(QStringLiteral("Fichier"), fileName_);
    const QString labels[7] = {QStringLiteral("Taille"), QStringLiteral("Format"), QStringLiteral("Plateforme détectée"),
                               QStringLiteral("Jeu"), QStringLiteral("Région"), QStringLiteral("Serial"), QStringLiteral("Validation")};
    for (int i = 0; i < 7; ++i) {
        fields_[i] = new QLabel;
        fields_[i]->setWordWrap(true);
        fields_[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
        addRow(labels[i], fields_[i]);
    }
    sha_ = new ElidedLabel(nullptr, Qt::ElideRight);
    sha_->setObjectName(QStringLiteral("mono"));
    addRow(QStringLiteral("SHA-256"), sha_);
    rl->addWidget(info);

    auto* checksCard = new QFrame;
    checksCard->setObjectName(QStringLiteral("card"));
    checks_ = new QVBoxLayout(checksCard);
    checks_->setContentsMargins(20, 14, 20, 14);
    checks_->setSpacing(4);
    rl->addWidget(checksCard);

    verdict_ = new QFrame;
    auto* vl = new QVBoxLayout(verdict_);
    vl->setContentsMargins(18, 14, 18, 14);
    verdictText_ = new QLabel;
    verdictText_->setWordWrap(true);
    verdictText_->setTextFormat(Qt::RichText);
    vl->addWidget(verdictText_);
    rl->addWidget(verdict_);

    decompile_ = new QPushButton(QStringLiteral("DÉCOMPILER"));
    decompile_->setObjectName(QStringLiteral("primary"));
    openExisting_ = new QPushButton(QStringLiteral("OUVRIR CE JEU"));
    openExisting_->setObjectName(QStringLiteral("primary"));
    rl->addWidget(decompile_);
    rl->addWidget(openExisting_);
    root->addWidget(result_);

    auto* nav = new QHBoxLayout;
    another_ = new QPushButton(QStringLiteral("Choisir une autre ISO"));
    back_ = new QPushButton(QStringLiteral("Retour"));
    nav->addWidget(another_);
    nav->addStretch(1);
    nav->addWidget(back_);
    root->addLayout(nav);
    root->addStretch(1);

    connect(cancel_, &QPushButton::clicked, this, &IsoPage::cancelRequested);
    connect(decompile_, &QPushButton::clicked, this, &IsoPage::decompileRequested);
    connect(openExisting_, &QPushButton::clicked, this, [this] { Q_EMIT openExistingRequested(existingId_); });
    connect(another_, &QPushButton::clicked, this, &IsoPage::chooseAnotherRequested);
    connect(back_, &QPushButton::clicked, this, &IsoPage::back);
}

void IsoPage::startChecking(const QString& path) {
    checking_->show();
    result_->hide();
    another_->setEnabled(false);
    checkingFile_->setFullText(QStringLiteral("Lecture de %1").arg(QFileInfo(path).fileName()));
    hashBar_->setValue(0);
    hashInfo_->setText(QStringLiteral("Calcul de l'empreinte SHA-256 : le fichier est lu en entier une seule fois "
                                      "(le résultat est ensuite mémorisé tant que le fichier ne change pas)."));
    cancel_->setEnabled(true);
    cancel_->setFocus();
}

void IsoPage::setHashProgress(qint64 done, qint64 total, double bps) {
    hashBar_->setValue(total > 0 ? int(1000.0 * double(done) / double(total)) : 0);
    hashBar_->setFormat(QStringLiteral("%1 / %2").arg(humanSize(done), humanSize(total)));
    if (bps > 0) {
        const double left = double(total - done) / bps;
        hashInfo_->setText(QStringLiteral("Empreinte SHA-256 : %1/s, environ %2 s restantes").arg(humanSize(qint64(bps))).arg(int(left + 0.5)));
    }
}

void IsoPage::setReport(const DiscReport& r, const QString& existingProjectId, bool showTechnical, const QString& toolsError) {
    checking_->hide();
    result_->show();
    fadeIn(result_);
    another_->setEnabled(true);
    existingId_ = existingProjectId;
    fileName_->setFullText(showTechnical ? r.path : r.fileName);
    fileName_->setToolTip(r.path);
    fields_[Size]->setText(r.size > 0 ? QStringLiteral("%1 (%2 octets)").arg(humanSize(r.size)).arg(r.size) : QStringLiteral("—"));
    fields_[Format]->setText(containerName(r.container));
    fields_[Platform]->setText(r.platformName.isEmpty() ? QStringLiteral("non déterminée") : r.platformName);
    fields_[Game]->setText(r.title.isEmpty() ? QStringLiteral("—") : r.title + (r.localTitle.isEmpty() ? QString() : QStringLiteral(" (") + r.localTitle + QLatin1Char(')')));
    fields_[Region]->setText(r.region.isEmpty() ? QStringLiteral("inconnue") : r.region + (r.videoMode.isEmpty() ? QString() : QStringLiteral(" · ") + r.videoMode));
    fields_[Serial]->setText(r.serial.isEmpty() ? QStringLiteral("non disponible") : r.serial);
    const QString status = r.canDecompile() && r.support == SupportLevel::Experimental
                               ? (QStringLiteral("<b style='color:") + hex("warning") + QStringLiteral("'>Valide, expérimental</b>"))
                           : r.verdict == Verdict::Ready         ? (QStringLiteral("<b style='color:") + hex("success") + QStringLiteral("'>Valide et pris en charge</b>"))
                           : r.verdict == Verdict::Unsupported ? (QStringLiteral("<b style='color:") + hex("warning") + QStringLiteral("'>Valide, non pris en charge</b>"))
                           : r.verdict == Verdict::Cancelled   ? QStringLiteral("<b>Annulée</b>")
                                                               : (QStringLiteral("<b style='color:") + hex("danger") + QStringLiteral("'>Invalide</b>"));
    fields_[Status]->setTextFormat(Qt::RichText);
    fields_[Status]->setText(status + (r.sha256Known ? QStringLiteral(" — copie de référence connue") : QString()));
    sha_->setFullText(r.sha256.isEmpty() ? QStringLiteral("—") : r.sha256);

    while (QLayoutItem* it = checks_->takeAt(0)) {
        delete it->widget();
        delete it;
    }
    for (const ValidationCheck& c : r.checks) {
        const char* icon = c.state == CheckState::Passed ? "✓" : c.state == CheckState::Warning ? "!" : c.state == CheckState::Failed ? "✗" : "–";
        const QString color = hex(c.state == CheckState::Passed ? "success" : c.state == CheckState::Warning ? "warning" : c.state == CheckState::Failed ? "danger" : "muted");
        auto* l = new QLabel(QStringLiteral("<span style='color:%1;font-weight:900'>%2</span>&nbsp;&nbsp;<b>%3</b>%4")
                                 .arg(color, QString::fromUtf8(icon), c.label.toHtmlEscaped(),
                                      (showTechnical || c.state != CheckState::Passed) && !c.detail.isEmpty()
                                          ? (QStringLiteral(" — <span style='color:") + hex("muted") + QStringLiteral("'>%1</span>")).arg(c.detail.toHtmlEscaped())
                                          : QString()));
        l->setWordWrap(true);
        l->setTextFormat(Qt::RichText);
        checks_->addWidget(l);
    }

    QString msg = r.verdictMessage.toHtmlEscaped();
    if (!existingProjectId.isEmpty()) msg += QStringLiteral("<br>Ce disque est déjà dans votre bibliothèque : ses données et vos modifications sont conservées.");
    if (r.canDecompile() && !toolsError.isEmpty()) msg += (QStringLiteral("<br><span style='color:") + hex("danger") + QStringLiteral("'>%1</span>")).arg(toolsError.toHtmlEscaped());
    verdictText_->setText(msg);
    verdict_->setObjectName(r.verdict == Verdict::Ready && r.support != SupportLevel::Experimental ? QStringLiteral("verdictOk")
                            : r.verdict == Verdict::Unsupported || r.verdict == Verdict::Ready ? QStringLiteral("verdictWarn")
                                                                : QStringLiteral("verdictBad"));
    verdict_->style()->unpolish(verdict_);
    verdict_->style()->polish(verdict_);

    const bool canNew = r.canDecompile() && existingProjectId.isEmpty();
    decompile_->setVisible(canNew);
    decompile_->setEnabled(toolsError.isEmpty());
    openExisting_->setVisible(r.canDecompile() && !existingProjectId.isEmpty());
    if (decompile_->isVisible() && decompile_->isEnabled()) decompile_->setFocus();
    else if (openExisting_->isVisible()) openExisting_->setFocus();
    else another_->setFocus();
}

void IsoPage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        if (checking_->isVisible()) Q_EMIT cancelRequested();
        else Q_EMIT back();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
