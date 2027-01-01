// FR : Page de progression : 7 étapes, barres globale et d'étape, détail, temps, vitesse, annulation.
#include "ui/ProgressPage.hpp"

#include "ui/SiteWidgets.hpp"
#include "ui/AppContext.hpp"
#include "ui/Theme.hpp"
#include "ui/Widgets.hpp"

#include <QFrame>
#include <QGridLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QVBoxLayout>

namespace dbzl::ui {

namespace {
QString duration(qint64 ms) {
    const qint64 s = ms / 1000;
    return s >= 60 ? QStringLiteral("%1 min %2 s").arg(s / 60).arg(s % 60, 2, 10, QLatin1Char('0')) : QStringLiteral("%1 s").arg(s);
}
} // namespace

ProgressPage::ProgressPage(QWidget* parent) : QWidget(parent) {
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

    title_ = new PageTitle;
    subtitle_ = new QLabel;
    subtitle_->setObjectName(QStringLiteral("muted"));
    subtitle_->setWordWrap(true);
    root->addWidget(title_);
    root->addWidget(subtitle_);

    auto* stepsCard = new QFrame;
    stepsCard->setObjectName(QStringLiteral("card"));
    auto* sg = new QGridLayout(stepsCard);
    sg->setContentsMargins(20, 14, 20, 14);
    sg->setVerticalSpacing(6);
    sg->setColumnStretch(1, 1);
    const QStringList titles = DecompilePipeline::stepTitles();
    for (int i = 0; i < 7; ++i) {
        stepIcons_[i] = new QLabel;
        stepIcons_[i]->setFixedWidth(26);
        stepIcons_[i]->setTextFormat(Qt::RichText);
        stepNames_[i] = new QLabel(QStringLiteral("%1/7  %2").arg(i + 1).arg(titles.value(i)));
        stepNames_[i]->setWordWrap(true);
        sg->addWidget(stepIcons_[i], i, 0);
        sg->addWidget(stepNames_[i], i, 1);
    }

    auto* cur = new QFrame;
    cur->setObjectName(QStringLiteral("card"));
    auto* cl = new QVBoxLayout(cur);
    cl->setContentsMargins(20, 16, 20, 16);
    cl->setSpacing(8);
    auto* gl = new QLabel(QStringLiteral("Progression totale"));
    gl->setObjectName(QStringLiteral("muted"));
    global_ = new GaugeBar;
    global_->setRange(0, 1000);
    stepTitle_ = new QLabel;
    stepTitle_->setWordWrap(true);
    step_ = new GaugeBar;
    step_->setObjectName(QStringLiteral("thin"));
    step_->setRange(0, 1000);
    step_->setTextVisible(false);
    detail_ = new ElidedLabel;
    detail_->setObjectName(QStringLiteral("muted"));
    stats_ = new QLabel;
    stats_->setWordWrap(true);
    cl->addWidget(gl);
    cl->addWidget(global_);
    cl->addSpacing(4);
    cl->addWidget(stepTitle_);
    cl->addWidget(step_);
    cl->addWidget(detail_);
    cl->addWidget(stats_);
    root->addWidget(cur); // first: visible without scrolling on a phone
    root->addWidget(stepsCard);

    result_ = new QLabel;
    result_->setWordWrap(true);
    result_->setTextFormat(Qt::RichText);
    result_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(result_);
    warnings_ = new QPlainTextEdit;
    warnings_->setReadOnly(true);
    warnings_->setMaximumHeight(140);
    warnings_->setFocusPolicy(Qt::ClickFocus);
    root->addWidget(warnings_);

    auto* buttons = new QHBoxLayout;
    cancel_ = new SlantButton(QStringLiteral("Annuler"));
    cancel_->setObjectName(QStringLiteral("danger"));
    cont_ = new SlantButton(QStringLiteral("CONTINUER"));
    cont_->setObjectName(QStringLiteral("primary"));
    retry_ = new SlantButton(QStringLiteral("Réessayer"));
    log_ = new SlantButton(QStringLiteral("Ouvrir le journal"));
    back_ = new SlantButton(QStringLiteral("Retour"));
    buttons->addWidget(log_);
    buttons->addStretch(1);
    buttons->addWidget(cancel_);
    buttons->addWidget(retry_);
    buttons->addWidget(back_);
    buttons->addWidget(cont_);
    root->addLayout(buttons);
    root->addStretch(1);

    connect(cancel_, &QPushButton::clicked, this, &ProgressPage::cancelRequested);
    connect(cont_, &QPushButton::clicked, this, &ProgressPage::continueRequested);
    connect(retry_, &QPushButton::clicked, this, &ProgressPage::retryRequested);
    connect(log_, &QPushButton::clicked, this, &ProgressPage::openLogRequested);
    connect(back_, &QPushButton::clicked, this, &ProgressPage::back);
}

void ProgressPage::start(const QString& gameTitle, bool rebuild) {
    rebuild_ = rebuild;
    running_ = true;
    current_ = 0;
    title_->setText(rebuild ? QStringLiteral("Préparation du jeu") : QStringLiteral("Décompilation"));
    subtitle_->setText(rebuild ? QStringLiteral("%1 — seules les unités modifiées sont recompilées.").arg(gameTitle)
                               : QStringLiteral("%1 — l'ISO n'est jamais modifiée ; en cas d'interruption, le travail déjà fait est repris.").arg(gameTitle));
    for (int i = 0; i < 7; ++i) {
        const bool used = !rebuild || i == 0 || i >= 5;
        stepIcons_[i]->setText(used ? (QStringLiteral("<span style='color:") + hex("muted") + QStringLiteral("'>○</span>")) : (QStringLiteral("<span style='color:") + hex("muted") + QStringLiteral("'>–</span>")));
        stepNames_[i]->setEnabled(used);
    }
    global_->setValue(0);
    step_->setValue(0);
    stepTitle_->setText(QStringLiteral("Démarrage…"));
    detail_->setFullText({});
    stats_->clear();
    result_->hide();
    warnings_->clear();
    warnings_->hide();
    cancel_->show();
    cancel_->setEnabled(true);
    cont_->hide();
    retry_->hide();
    back_->hide();
    cancel_->setFocus();
}

void ProgressPage::setProgress(const PipelineProgress& p) {
    if (!running_) return;
    const int idx = std::clamp(p.step - 1, 0, 6);
    for (int i = 0; i < idx; ++i)
        if (stepNames_[i]->isEnabled()) stepIcons_[i]->setText((QStringLiteral("<span style='color:") + hex("success") + QStringLiteral(";font-weight:900'>✓</span>")));
    stepIcons_[idx]->setText(p.skipped ? (QStringLiteral("<span style='color:") + hex("success") + QStringLiteral(";font-weight:900'>✓</span>"))
                                       : (QStringLiteral("<span style='color:") + hex("accent") + QStringLiteral(";font-weight:900'>●</span>")));
    current_ = idx;
    global_->setValue(int(p.globalFraction * 1000.0));
    global_->setFormat(QStringLiteral("%1 %").arg(QLocale(QLocale::French).toString(p.globalFraction * 100.0, 'f', 1)));
    step_->setValue(int(p.stepFraction * 1000.0));
    stepTitle_->setText(QStringLiteral("<b>Étape %1/%2 — %3</b>%4")
                            .arg(p.step)
                            .arg(p.stepCount)
                            .arg(p.stepTitle.toHtmlEscaped(), p.skipped ? QStringLiteral(" (déjà faite)") : QString()));
    detail_->setFullText(p.detail);
    QStringList s;
    s << QStringLiteral("Temps écoulé : %1").arg(duration(p.elapsedMs));
    if (p.itemsTotal > 0) s << QStringLiteral("%1 / %2 %3").arg(p.itemsDone).arg(p.itemsTotal).arg(p.step == 6 ? QStringLiteral("unités") : QStringLiteral("fichiers"));
    if (p.bytesTotal > 0) s << QStringLiteral("%1 / %2").arg(humanSize(p.bytesDone), humanSize(p.bytesTotal));
    if (p.bytesPerSecond > 0) s << QStringLiteral("%1/s").arg(humanSize(qint64(p.bytesPerSecond)));
    if (p.warnings > 0) s << (QStringLiteral("<span style='color:") + hex("warning") + QStringLiteral("'>%1 avertissement(s)</span>")).arg(p.warnings);
    stats_->setText(s.join(QStringLiteral("  ·  ")));
}

void ProgressPage::setCancelling() {
    cancel_->setEnabled(false);
    stepTitle_->setText(QStringLiteral("<b>Annulation…</b> (les processus en cours sont arrêtés, le travail terminé est conservé)"));
}

void ProgressPage::setFinished(const PipelineResult& r, const QString& logPath) {
    running_ = false;
    cancel_->hide();
    const bool ok = r.status == PipelineResult::Status::Succeeded;
    if (ok) {
        for (int i = 0; i < 7; ++i)
            if (stepNames_[i]->isEnabled()) stepIcons_[i]->setText((QStringLiteral("<span style='color:") + hex("success") + QStringLiteral(";font-weight:900'>✓</span>")));
        global_->setValue(1000);
        step_->setValue(1000);
    } else {
        stepIcons_[current_]->setText(r.status == PipelineResult::Status::Cancelled ? (QStringLiteral("<span style='color:") + hex("warning") + QStringLiteral(";font-weight:900'>■</span>"))
                                                                                     : (QStringLiteral("<span style='color:") + hex("danger") + QStringLiteral(";font-weight:900'>✗</span>")));
    }
    QString html;
    const QString msg = r.message.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
    switch (r.status) {
    case PipelineResult::Status::Succeeded:
        html = (QStringLiteral("<b style='color:") + hex("success") + QStringLiteral("'>Terminé.</b> %1")).arg(msg);
        if (r.unitsCompiled + r.unitsReused > 0)
            html += QStringLiteral("<br>%1 unité(s) compilée(s), %2 réutilisée(s).").arg(r.unitsCompiled).arg(r.unitsReused);
        break;
    case PipelineResult::Status::Cancelled:
        html = (QStringLiteral("<b style='color:") + hex("warning") + QStringLiteral("'>Annulé.</b> %1<br>Le travail terminé est conservé : la prochaine décompilation reprendra là où elle s'est arrêtée.")).arg(msg);
        break;
    case PipelineResult::Status::Failed:
        html = (QStringLiteral("<b style='color:") + hex("danger") + QStringLiteral("'>Échec.</b> %1<br><span style='color:") + hex("muted") + QStringLiteral("'>Journal : %2</span>")).arg(msg, logPath.toHtmlEscaped());
        break;
    }
    if (!r.modifiedSources.isEmpty())
        html += QStringLiteral("<br>✎ Sources modifiées conservées : %1").arg(r.modifiedSources.join(QStringLiteral(", ")).toHtmlEscaped());
    // a path has no space to be cut at: it made the page wider than a phone
    result_->setText(html.replace(QRegularExpression(QStringLiteral("(?<!<)/")), QStringLiteral("/\u200B")));
    result_->show();
    fadeIn(result_);
    if (!r.warnings.isEmpty()) {
        warnings_->setPlainText(r.warnings.join(QLatin1Char('\n')));
        warnings_->show();
    }
    // a successful rebuild launches the game directly: no button needed
    cont_->setVisible(ok && !rebuild_);
    cont_->setText(QStringLiteral("CONTINUER"));
    retry_->setVisible(!ok);
    back_->setVisible(!ok || rebuild_);
    if (cont_->isVisible()) cont_->setFocus();
    else if (retry_->isVisible()) retry_->setFocus();
    else back_->setFocus();
}

void ProgressPage::keyPressEvent(QKeyEvent* e) {
    if (e->key() == Qt::Key_Escape) {
        if (running_) Q_EMIT cancelRequested();
        else Q_EMIT back();
        return;
    }
    QWidget::keyPressEvent(e);
}

} // namespace dbzl::ui
