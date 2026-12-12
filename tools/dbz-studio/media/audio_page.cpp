// FR : Page « Audio ADX » de DBZ Studio : sons des archives ADX de l'ISO et fichiers ADX / WAV / FLAC, écoute, informations, conversions par lots.
// "Audio ADX" page: the sounds of the opened ISO's ADX archives and files
// added by the user (ADX / WAV / FLAC; MP3 once a decoder is vendored).
// Listen (play / pause / stop / seek / loop), read the header, convert in
// batch on worker threads (progress, cancel) to WAV / FLAC / ADX / MP3
// (external encoder), preview a conversion before exporting it. The ISO is
// only read.
#include "audio_convert.h"
#include "audio_player.h"
#include "iso_access.h"
#include "media_util.h"

#include "../game_data.h"
#include "../pages/page_registry.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <atomic>
#include <memory>
#include <mutex>

namespace {

struct AudioItem {
    QString name;
    QString file;         // a host file, or empty for an ISO entry
    QString archive;      // "/USR/ADX_JP.AFS"
    int entry = -1;
    uint64_t isoOffset = 0;
    uint32_t size = 0;
    // header summary (filled in the background)
    bool known = false;
    QString format, rate, channels, duration, loop, problem;
};

class AudioPage final : public QWidget {
public:
    explicit AudioPage(StudioContext& ctx);
    ~AudioPage() override;

protected:
    void showEvent(QShowEvent* e) override;

private:
    StudioContext& ctx_;
    IsoAccess iso_;
    std::vector<AudioItem> items_;
    std::shared_ptr<std::atomic<bool>> scanCancel_;
    AudioPlayer player_;
    DecodedAudio current_;
    int currentRow_ = -1;
    bool previewing_ = false;

    QComboBox* archive_ = nullptr;
    QPushButton* loadArchive_ = nullptr;
    QTableWidget* table_ = nullptr;
    QLabel* info_ = nullptr;
    QPushButton *play_ = nullptr, *stop_ = nullptr;
    QSlider* seek_ = nullptr;
    QLabel* time_ = nullptr;
    QCheckBox* loop_ = nullptr;
    QComboBox* target_ = nullptr;
    QComboBox* adxVersion_ = nullptr;
    QSpinBox* cutoff_ = nullptr;
    QLabel* note_ = nullptr;
    QLineEdit* folder_ = nullptr;
    QPushButton *preview_ = nullptr, *export_ = nullptr;
    QLabel* playerState_ = nullptr;
    QTimer timer_;
    bool sliderHeld_ = false;

    void refreshIso();
    void loadArchive();
    void addFiles();
    void appendRow(const AudioItem& it);
    void updateRow(int row);
    void scanHeaders(int from);
    QByteArray readItem(const AudioItem& it) const;
    void select(int row);
    void showDecoded(const QString& title, DecodedAudio a, const QString& extra);
    void tick();
    void updateTargetState();
    AudioTarget target() const { return static_cast<AudioTarget>(target_->currentIndex()); }
    EncodeOptions options() const;
    void previewConversion();
    void exportSelection();
    std::vector<int> selectedRows() const;
};

AudioPage::AudioPage(StudioContext& ctx) : ctx_(ctx) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(28, 22, 28, 18);
    auto* title = new QLabel(QStringLiteral("Audio ADX"));
    title->setObjectName(QStringLiteral("title"));
    lay->addWidget(title);
    auto* sub = new QLabel(QStringLiteral("Sons du jeu (archives ADX de l'ISO, lue sans jamais être modifiée) et fichiers ADX, WAV ou FLAC : "
                                          "écoute, informations, conversion par lots."));
    sub->setObjectName(QStringLiteral("muted"));
    sub->setWordWrap(true);
    lay->addWidget(sub);

    auto* src = new QHBoxLayout;
    archive_ = new QComboBox;
    archive_->setMinimumWidth(260);
    loadArchive_ = new QPushButton(QStringLiteral("Lister les sons"));
    auto* addFiles = new QPushButton(QStringLiteral("Ajouter des fichiers…"));
    auto* clear = new QPushButton(QStringLiteral("Vider la liste"));
    src->addWidget(new QLabel(QStringLiteral("Archive de l'ISO :")));
    src->addWidget(archive_);
    src->addWidget(loadArchive_);
    src->addSpacing(20);
    src->addWidget(addFiles);
    src->addWidget(clear);
    src->addStretch(1);
    lay->addLayout(src);

    auto* split = new QSplitter;
    table_ = new QTableWidget(0, 7);
    table_->setHorizontalHeaderLabels({QStringLiteral("Nom"), QStringLiteral("Format"), QStringLiteral("Durée"), QStringLiteral("Fréquence"),
                                       QStringLiteral("Voies"), QStringLiteral("Boucle"), QStringLiteral("Remarque")});
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->verticalHeader()->hide();
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setAlternatingRowColors(true);
    split->addWidget(table_);

    auto* right = new QWidget;
    auto* rl = new QVBoxLayout(right);
    rl->setContentsMargins(12, 0, 0, 0);
    auto* infoBox = new QGroupBox(QStringLiteral("Informations"));
    auto* il = new QVBoxLayout(infoBox);
    info_ = new QLabel(QStringLiteral("Choisissez un son dans la liste."));
    info_->setWordWrap(true);
    info_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    il->addWidget(info_);
    rl->addWidget(infoBox);

    auto* playBox = new QGroupBox(QStringLiteral("Écoute"));
    auto* pl = new QVBoxLayout(playBox);
    auto* row = new QHBoxLayout;
    play_ = new QPushButton(QStringLiteral("Lire"));
    play_->setObjectName(QStringLiteral("primary"));
    stop_ = new QPushButton(QStringLiteral("Arrêt"));
    loop_ = new QCheckBox(QStringLiteral("Répéter la boucle"));
    time_ = new QLabel(QStringLiteral("0:00 / 0:00"));
    row->addWidget(play_);
    row->addWidget(stop_);
    row->addWidget(loop_);
    row->addStretch(1);
    row->addWidget(time_);
    pl->addLayout(row);
    seek_ = new QSlider(Qt::Horizontal);
    seek_->setRange(0, 1000);
    pl->addWidget(seek_);
    playerState_ = new QLabel;
    playerState_->setObjectName(QStringLiteral("muted"));
    playerState_->setWordWrap(true);
    pl->addWidget(playerState_);
    rl->addWidget(playBox);

    auto* expBox = new QGroupBox(QStringLiteral("Conversion"));
    auto* el = new QVBoxLayout(expBox);
    auto* r1 = new QHBoxLayout;
    target_ = new QComboBox;
    target_->addItems({QStringLiteral("WAV"), QStringLiteral("FLAC"), QStringLiteral("ADX"), QStringLiteral("MP3")});
    adxVersion_ = new QComboBox;
    adxVersion_->addItems({QStringLiteral("ADX version 3 (Budokai 1, 2)"), QStringLiteral("ADX version 4 (Budokai 3)")});
    cutoff_ = new QSpinBox;
    cutoff_->setRange(20, 20000);
    cutoff_->setValue(500);
    cutoff_->setSuffix(QStringLiteral(" Hz"));
    cutoff_->setToolTip(QStringLiteral("Fréquence du filtre de prédiction ADX (500 Hz dans tous les sons des Budokai)"));
    r1->addWidget(new QLabel(QStringLiteral("Vers :")));
    r1->addWidget(target_);
    r1->addWidget(adxVersion_);
    r1->addWidget(cutoff_);
    r1->addStretch(1);
    el->addLayout(r1);
    note_ = new QLabel;
    note_->setWordWrap(true);
    note_->setObjectName(QStringLiteral("muted"));
    el->addWidget(note_);
    auto* r2 = new QHBoxLayout;
    folder_ = new QLineEdit(QDir(studioExportDir()).filePath(QStringLiteral("audio")));
    auto* browse = new QPushButton(QStringLiteral("…"));
    r2->addWidget(new QLabel(QStringLiteral("Dossier :")));
    r2->addWidget(folder_, 1);
    r2->addWidget(browse);
    el->addLayout(r2);
    auto* r3 = new QHBoxLayout;
    preview_ = new QPushButton(QStringLiteral("Écouter le résultat"));
    export_ = new QPushButton(QStringLiteral("Exporter la sélection"));
    export_->setObjectName(QStringLiteral("primary"));
    r3->addWidget(preview_);
    r3->addStretch(1);
    r3->addWidget(export_);
    el->addLayout(r3);
    rl->addWidget(expBox);
    rl->addStretch(1);
    split->addWidget(right);
    split->setStretchFactor(0, 3);
    split->setStretchFactor(1, 2);
    lay->addWidget(split, 1);

    connect(loadArchive_, &QPushButton::clicked, this, [this] { loadArchive(); });
    connect(addFiles, &QPushButton::clicked, this, [this] { this->addFiles(); });
    connect(clear, &QPushButton::clicked, this, [this] {
        if (scanCancel_) *scanCancel_ = true;
        player_.unload();
        items_.clear();
        table_->setRowCount(0);
        currentRow_ = -1;
        info_->setText(QStringLiteral("Choisissez un son dans la liste."));
    });
    connect(table_, &QTableWidget::currentCellChanged, this, [this](int r, int, int, int) { select(r); });
    connect(play_, &QPushButton::clicked, this, [this] {
        if (player_.playing()) player_.pause();
        else player_.play();
        tick();
    });
    connect(stop_, &QPushButton::clicked, this, [this] {
        player_.stop();
        tick();
    });
    connect(loop_, &QCheckBox::toggled, this, [this](bool on) {
        if (on && current_.loop) player_.setLoop(current_.loopStart, current_.loopEnd);
        else player_.setLoop(0, 0);
    });
    connect(seek_, &QSlider::sliderPressed, this, [this] { sliderHeld_ = true; });
    connect(seek_, &QSlider::sliderReleased, this, [this] {
        sliderHeld_ = false;
        player_.seek(static_cast<uint64_t>(static_cast<double>(seek_->value()) / 1000.0 * static_cast<double>(player_.frames())));
    });
    connect(target_, &QComboBox::currentIndexChanged, this, [this] { updateTargetState(); });
    connect(browse, &QPushButton::clicked, this, [this] {
        QString d = QFileDialog::getExistingDirectory(this, QStringLiteral("Dossier de sortie"), folder_->text());
        if (!d.isEmpty()) folder_->setText(d);
    });
    connect(preview_, &QPushButton::clicked, this, [this] { previewConversion(); });
    connect(export_, &QPushButton::clicked, this, [this] { exportSelection(); });
    connect(table_, &QTableWidget::itemSelectionChanged, this, [this] { updateTargetState(); });
    connect(&timer_, &QTimer::timeout, this, [this] { tick(); });
    timer_.start(60);
    updateTargetState();
    tick();
}

AudioPage::~AudioPage() {
    if (scanCancel_) *scanCancel_ = true;
    QThreadPool::globalInstance()->waitForDone();
}

void AudioPage::showEvent(QShowEvent* e) {
    QWidget::showEvent(e);
    refreshIso();
}

void AudioPage::refreshIso() {
    GameData* g = ctx_.game;
    const QString path = g && g->isOpen() ? g->isoPath() : QString();
    if (path == iso_.path() && archive_->count() > 0) return;
    archive_->clear();
    iso_.close();
    if (path.isEmpty()) {
        archive_->addItem(QStringLiteral("(aucune ISO ouverte : page Projet)"));
        archive_->setEnabled(false);
        loadArchive_->setEnabled(false);
        return;
    }
    QString err;
    if (!iso_.open(path, &err)) {
        archive_->addItem(QStringLiteral("(ISO illisible : %1)").arg(err));
        archive_->setEnabled(false);
        loadArchive_->setEnabled(false);
        return;
    }
    for (const auto& a : g->archives()) {
        int adx = 0;
        for (const auto& e : a.entries) adx += e.sig.startsWith(QLatin1String("8000")) ? 1 : 0;
        if (adx > 0) archive_->addItem(QStringLiteral("%1 (%2 sons)").arg(a.path).arg(adx), a.path);
    }
    const bool any = archive_->count() > 0;
    if (!any) archive_->addItem(QStringLiteral("(aucune archive ADX dans cette ISO)"));
    archive_->setEnabled(any);
    loadArchive_->setEnabled(any);
}

void AudioPage::appendRow(const AudioItem& it) {
    int r = table_->rowCount();
    table_->insertRow(r);
    for (int c = 0; c < 7; ++c) table_->setItem(r, c, new QTableWidgetItem);
    table_->item(r, 0)->setText(it.name);
    table_->item(r, 0)->setToolTip(it.file.isEmpty() ? QStringLiteral("%1, entrée %2").arg(it.archive).arg(it.entry) : it.file);
    updateRow(r);
}

void AudioPage::updateRow(int r) {
    if (r < 0 || r >= table_->rowCount() || r >= static_cast<int>(items_.size())) return;
    const AudioItem& it = items_[static_cast<size_t>(r)];
    const QString v[6] = {it.format, it.duration, it.rate, it.channels, it.loop, it.problem};
    for (int c = 0; c < 6; ++c) table_->item(r, c + 1)->setText(it.known ? v[c] : (c == 0 ? QStringLiteral("…") : QString()));
}

QByteArray AudioPage::readItem(const AudioItem& it) const {
    if (!it.file.isEmpty()) {
        QFile f(it.file);
        if (!f.open(QIODevice::ReadOnly) || f.size() > (1ll << 30)) return {};
        return f.readAll();
    }
    return iso_.read(it.isoOffset, it.size);
}

void AudioPage::loadArchive() {
    GameData* g = ctx_.game;
    if (!g || !g->isOpen() || !iso_.isOpen()) return;
    const QString path = archive_->currentData().toString();
    int ai = g->archiveIndex(path);
    if (ai < 0) return;
    const AfsInfo& a = g->archives()[static_cast<size_t>(ai)];
    const int first = static_cast<int>(items_.size());
    const QString base = QFileInfo(path).completeBaseName();
    table_->setUpdatesEnabled(false);
    for (int k = 0; k < static_cast<int>(a.entries.size()); ++k) {
        const AfsEntryInfo& e = a.entries[static_cast<size_t>(k)];
        if (!e.sig.startsWith(QLatin1String("8000"))) continue;
        AudioItem it;
        it.name = QStringLiteral("%1_%2").arg(base).arg(k, 4, 10, QChar('0'));
        it.archive = path;
        it.entry = k;
        it.isoOffset = static_cast<uint64_t>(a.lba) * 2048 + e.offset;
        it.size = e.size;
        items_.push_back(it);
        appendRow(it);
    }
    table_->setUpdatesEnabled(true);
    ctx_.status(QStringLiteral("%1 : %2 sons ADX listés").arg(path).arg(static_cast<int>(items_.size()) - first));
    scanHeaders(first);
}

void AudioPage::addFiles() {
    const QStringList files = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Ajouter des sons"), QString(),
        QStringLiteral("Sons (*.adx *.wav *.flac *.mp3);;Tous les fichiers (*)"));
    const int first = static_cast<int>(items_.size());
    for (const QString& f : files) {
        AudioItem it;
        it.name = QFileInfo(f).completeBaseName();
        it.file = f;
        it.size = static_cast<uint32_t>(std::min<qint64>(QFileInfo(f).size(), 0xFFFFFFFF));
        items_.push_back(it);
        appendRow(it);
    }
    scanHeaders(first);
}

// Header summaries on a worker thread (whole files for WAV / FLAC, the
// first 4 KiB for ADX), rows updated as they come.
void AudioPage::scanHeaders(int from) {
    if (scanCancel_) *scanCancel_ = true;
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    scanCancel_ = cancel;
    struct Job {
        int row;
        AudioItem item;
    };
    auto jobs = std::make_shared<std::vector<Job>>();
    for (int r = from; r < static_cast<int>(items_.size()); ++r) jobs->push_back({r, items_[static_cast<size_t>(r)]});
    QPointer<AudioPage> self(this);
    (void)QtConcurrent::run([self, jobs, cancel, this] {
        for (auto& j : *jobs) {
            if (cancel->load()) return;
            AudioItem& it = j.item;
            QByteArray head;
            if (it.file.isEmpty()) head = iso_.read(it.isoOffset, std::min<uint32_t>(it.size, 4096));
            else {
                QFile f(it.file);
                if (f.open(QIODevice::ReadOnly)) head = f.size() <= (256ll << 20) ? f.readAll() : f.read(4096);
            }
            AudioFormat fmt = detectAudio(head);
            it.format = audioFormatName(fmt);
            it.known = true;
            auto fill = [&it](uint32_t rate, uint32_t ch, uint64_t frames, bool loop) {
                it.rate = QStringLiteral("%1 Hz").arg(rate);
                it.channels = QString::number(ch);
                it.duration = mediaTime(rate ? static_cast<double>(frames) / rate : 0);
                it.loop = loop ? QStringLiteral("oui") : QStringLiteral("non");
            };
            if (fmt == AudioFormat::Adx) {
                AdxHeader h;
                int r = adx_parse(reinterpret_cast<const uint8_t*>(head.constData()), static_cast<size_t>(head.size()), &h);
                if (r == ADX_OK) fill(h.rate, h.channels, h.total_samples, h.loop != 0);
                else it.problem = QString::fromUtf8(adx_error_text(r));
            } else if (fmt == AudioFormat::Wav || fmt == AudioFormat::Flac) {
                DecodedAudio a;
                QString err;
                if (decodeAudio(head, &a, &err)) fill(a.rate, a.channels, a.frames(), a.loop);
                else it.problem = err;
            } else if (fmt == AudioFormat::Mp3) {
                it.problem = QStringLiteral("MP3 : décodeur pas encore intégré");
            } else {
                it.problem = QStringLiteral("format non reconnu");
            }
            AudioItem copy = it;
            int row = j.row;
            QMetaObject::invokeMethod(
                qApp,
                [self, row, copy, cancel] {
                    if (!self || cancel->load() || row >= static_cast<int>(self->items_.size())) return;
                    self->items_[static_cast<size_t>(row)] = copy;
                    self->updateRow(row);
                },
                Qt::QueuedConnection);
        }
    });
}

void AudioPage::select(int row) {
    if (row < 0 || row >= static_cast<int>(items_.size()) || row == currentRow_) return;
    currentRow_ = row;
    previewing_ = false;
    player_.unload();
    const AudioItem it = items_[static_cast<size_t>(row)];
    info_->setText(QStringLiteral("Lecture de %1…").arg(it.name));
    QPointer<AudioPage> self(this);
    auto* watch = new QFutureWatcher<std::pair<DecodedAudio, QString>>(this);
    connect(watch, &QFutureWatcher<std::pair<DecodedAudio, QString>>::finished, this, [self, watch, row, it] {
        auto res = watch->result();
        watch->deleteLater();
        if (!self || self->currentRow_ != row) return;
        if (res.first.pcm.empty()) {
            self->info_->setText(QStringLiteral("%1\n\n%2").arg(it.name, res.second));
            return;
        }
        self->showDecoded(it.name, std::move(res.first), res.second);
    });
    watch->setFuture(QtConcurrent::run([this, it] {
        DecodedAudio a;
        QString err;
        QByteArray b = readItem(it);
        if (b.isEmpty()) return std::make_pair(a, QStringLiteral("lecture impossible"));
        if (!decodeAudio(b, &a, &err)) a.pcm.clear();
        return std::make_pair(std::move(a), err);
    }));
}

void AudioPage::showDecoded(const QString& title, DecodedAudio a, const QString& extra) {
    QString text = QStringLiteral("<b>%1</b><br>%2").arg(title.toHtmlEscaped(), a.describe().toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>")));
    if (!extra.isEmpty()) text += QStringLiteral("<br><span style='color:#ffb547'>%1</span>").arg(extra.toHtmlEscaped());
    info_->setText(text);
    current_ = a;
    QString err;
    if (!player_.load(std::move(a.pcm), a.rate, a.channels, &err)) playerState_->setText(QStringLiteral("Écoute impossible : %1").arg(err));
    else playerState_->setText(QString());
    if (loop_->isChecked() && current_.loop) player_.setLoop(current_.loopStart, current_.loopEnd);
    loop_->setEnabled(current_.loop);
    tick();
}

void AudioPage::tick() {
    const uint64_t frames = player_.frames();
    const uint64_t pos = player_.position();
    const double rate = player_.rate() ? player_.rate() : 1;
    time_->setText(QStringLiteral("%1 / %2").arg(mediaTime(static_cast<double>(pos) / rate), mediaTime(static_cast<double>(frames) / rate)));
    if (!sliderHeld_) seek_->setValue(frames ? static_cast<int>(1000.0 * static_cast<double>(pos) / static_cast<double>(frames)) : 0);
    play_->setText(player_.playing() ? QStringLiteral("Pause") : QStringLiteral("Lire"));
    play_->setEnabled(frames > 0);
    stop_->setEnabled(frames > 0);
    seek_->setEnabled(frames > 0);
}

EncodeOptions AudioPage::options() const {
    EncodeOptions o;
    o.adxVersion = adxVersion_->currentIndex() == 1 ? 4 : 3;
    o.adxCutoff = static_cast<uint16_t>(cutoff_->value());
    return o;
}

std::vector<int> AudioPage::selectedRows() const {
    std::vector<int> rows;
    for (const auto& r : table_->selectionModel()->selectedRows()) rows.push_back(r.row());
    std::sort(rows.begin(), rows.end());
    return rows;
}

void AudioPage::updateTargetState() {
    const AudioTarget t = target();
    adxVersion_->setVisible(t == AudioTarget::Adx);
    cutoff_->setVisible(t == AudioTarget::Adx);
    AudioFormat from = AudioFormat::Unknown;
    if (currentRow_ >= 0 && currentRow_ < static_cast<int>(items_.size())) {
        const QString f = items_[static_cast<size_t>(currentRow_)].format;
        from = f == QLatin1String("ADX") ? AudioFormat::Adx : f == QLatin1String("WAV") ? AudioFormat::Wav : AudioFormat::Flac;
    }
    QString note = conversionNote(from, t);
    bool canExport = !selectedRows().empty(), canPreview = currentRow_ >= 0;
    if (t == AudioTarget::Mp3) {
        if (mp3EncoderPath().isEmpty()) {
            note = QStringLiteral("Export MP3 indisponible : aucun encodeur (ffmpeg ou lame) trouvé dans le PATH. Le studio n'en fournit pas "
                                  "(licence LGPL de LAME) ; installez-en un puis relancez le studio.");
            canExport = false;
        }
        canPreview = false; // no MP3 decoder to play the result back
        preview_->setToolTip(QStringLiteral("Aperçu MP3 impossible : aucun décodeur MP3 intégré (demande media-1)."));
    } else {
        preview_->setToolTip(QStringLiteral("Convertit le son choisi en mémoire puis l'écoute, sans rien écrire."));
    }
    note_->setText(note);
    export_->setEnabled(canExport);
    preview_->setEnabled(canPreview);
}

void AudioPage::previewConversion() {
    if (currentRow_ < 0 || currentRow_ >= static_cast<int>(items_.size())) return;
    const AudioItem it = items_[static_cast<size_t>(currentRow_)];
    const AudioTarget t = target();
    const EncodeOptions o = options();
    const int row = currentRow_;
    player_.unload();
    info_->setText(QStringLiteral("Conversion de %1 en %2…").arg(it.name, targetName(t)));
    QPointer<AudioPage> self(this);
    struct Res {
        DecodedAudio a;
        QString msg;
        bool ok = false;
    };
    auto* watch = new QFutureWatcher<Res>(this);
    connect(watch, &QFutureWatcher<Res>::finished, this, [self, watch, row, it, t] {
        Res res = watch->result();
        watch->deleteLater();
        if (!self || self->currentRow_ != row) return;
        if (!res.ok) {
            self->info_->setText(QStringLiteral("%1\n\nConversion impossible : %2").arg(it.name, res.msg));
            return;
        }
        self->previewing_ = true;
        self->showDecoded(QStringLiteral("Aperçu : %1 → %2").arg(it.name, targetName(t)), std::move(res.a), res.msg);
    });
    watch->setFuture(QtConcurrent::run([this, it, t, o] {
        Res r;
        QByteArray src = readItem(it);
        DecodedAudio a;
        QString err;
        if (src.isEmpty() || !decodeAudio(src, &a, &err)) {
            r.msg = err.isEmpty() ? QStringLiteral("lecture impossible") : err;
            return r;
        }
        QByteArray enc;
        if (!encodeAudio(src, a, t, o, &enc, &err)) {
            r.msg = err;
            return r;
        }
        if (!decodeAudio(enc, &r.a, &err)) {
            r.msg = err;
            return r;
        }
        const size_t n = std::min(a.pcm.size(), r.a.pcm.size());
        // the ADX encoder may add silent samples before a loop start
        size_t shift = 0;
        if (t == AudioTarget::Adx && a.format != AudioFormat::Adx && r.a.haveAdx && r.a.adx.loop)
            shift = static_cast<size_t>(r.a.adx.loop_padding) * r.a.channels;
        double sig = 0, e = 0;
        for (size_t i = 0; i + shift < r.a.pcm.size() && i < n; ++i) {
            double d = static_cast<double>(a.pcm[i]) - r.a.pcm[i + shift];
            sig += static_cast<double>(a.pcm[i]) * a.pcm[i];
            e += d * d;
        }
        r.msg = e == 0 ? QStringLiteral("Résultat identique à la source, échantillon par échantillon (%1 octets).").arg(enc.size())
                       : QStringLiteral("Écart avec la source : rapport signal / bruit %1 dB (%2 octets).")
                             .arg(10.0 * std::log10(sig / e), 0, 'f', 1)
                             .arg(enc.size());
        r.ok = true;
        return r;
    }));
}

static QString freeName(const QDir& dir, const QString& stem, const QString& ext) {
    QString name = QStringLiteral("%1.%2").arg(stem, ext);
    for (int i = 2; dir.exists(name); ++i) name = QStringLiteral("%1-%2.%3").arg(stem).arg(i).arg(ext);
    return dir.filePath(name);
}

void AudioPage::exportSelection() {
    const std::vector<int> rows = selectedRows();
    if (rows.empty()) return;
    QDir dir(folder_->text());
    if (!dir.mkpath(QStringLiteral("."))) {
        QMessageBox::warning(this, QStringLiteral("Export"), QStringLiteral("Dossier impossible à créer : %1").arg(dir.path()));
        return;
    }
    const AudioTarget t = target();
    const EncodeOptions o = options();
    std::vector<AudioItem> jobs;
    for (int r : rows) jobs.push_back(items_[static_cast<size_t>(r)]);
    auto errors = std::make_shared<QStringList>();
    auto written = std::make_shared<std::atomic<int>>(0);
    auto nameLock = std::make_shared<std::mutex>();
    QProgressDialog dlg(QStringLiteral("Conversion en %1…").arg(targetName(t)), QStringLiteral("Annuler"), 0, static_cast<int>(jobs.size()), this);
    dlg.setWindowModality(Qt::WindowModal);
    dlg.setMinimumDuration(0);
    QFutureWatcher<void> watch;
    connect(&watch, &QFutureWatcher<void>::progressValueChanged, &dlg, &QProgressDialog::setValue);
    connect(&dlg, &QProgressDialog::canceled, &watch, &QFutureWatcher<void>::cancel);
    QEventLoop loop;
    connect(&watch, &QFutureWatcher<void>::finished, &loop, &QEventLoop::quit);
    watch.setFuture(QtConcurrent::map(jobs, [this, t, o, dir, errors, written, nameLock](const AudioItem& it) {
        QByteArray src = readItem(it);
        DecodedAudio a;
        QString err;
        QByteArray enc;
        bool ok = !src.isEmpty() && decodeAudio(src, &a, &err) && encodeAudio(src, a, t, o, &enc, &err);
        if (ok) {
            std::lock_guard<std::mutex> lock(*nameLock); // unique names between threads
            QFile f(freeName(dir, it.name, targetExtension(t)));
            ok = f.open(QIODevice::NewOnly) && f.write(enc) == enc.size();
            if (!ok) err = QStringLiteral("écriture impossible : %1").arg(f.fileName());
        }
        if (ok) ++*written;
        else {
            std::lock_guard<std::mutex> lock(*nameLock);
            errors->append(QStringLiteral("%1 : %2").arg(it.name, err.isEmpty() ? QStringLiteral("lecture impossible") : err));
        }
    }));
    loop.exec();
    const bool cancelled = watch.isCanceled();
    QString msg = QStringLiteral("%1 fichier(s) %2 écrit(s) dans %3").arg(written->load()).arg(targetName(t), dir.path());
    if (cancelled) msg += QStringLiteral(" (annulé)");
    ctx_.status(msg);
    if (!errors->isEmpty())
        QMessageBox::warning(this, QStringLiteral("Export"), msg + QStringLiteral("\n\nErreurs :\n") + errors->mid(0, 20).join(QLatin1Char('\n')));
}

} // namespace

DBZ_STUDIO_PAGE(100, "Audio ADX", [](StudioContext& ctx) -> QWidget* { return new AudioPage(ctx); });
