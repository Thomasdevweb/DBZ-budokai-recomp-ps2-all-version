// FR : Conversions audio du studio (ADX, WAV, FLAC, MP3 par programme externe).
#include "audio_convert.h"

extern "C" {
#include "flac_codec.h"
#include "mp3_decode.h"
#include "wav_io.h"
}

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QTemporaryDir>

#include <cstdlib>
#include <cstring>

static size_t id3Size(const QByteArray& b) {
    if (b.size() < 10 || !b.startsWith("ID3")) return 0;
    const auto* d = reinterpret_cast<const uint8_t*>(b.constData());
    return 10 + (static_cast<size_t>(d[6] & 0x7F) << 21 | static_cast<size_t>(d[7] & 0x7F) << 14 |
                 static_cast<size_t>(d[8] & 0x7F) << 7 | (d[9] & 0x7F));
}

AudioFormat detectAudio(const QByteArray& b) {
    const auto* d = reinterpret_cast<const uint8_t*>(b.constData());
    if (b.size() >= 4 && d[0] == 0x80 && d[1] == 0x00) {
        AdxHeader h;
        int r = adx_parse(d, static_cast<size_t>(b.size()), &h);
        if (r == ADX_OK || r == ADX_ERR_AHX || r == ADX_ERR_ENCRYPTED || r == ADX_ERR_ENCODING) return AudioFormat::Adx;
    }
    if (b.size() >= 12 && b.startsWith("RIFF") && b.mid(8, 4) == "WAVE") return AudioFormat::Wav;
    size_t skip = id3Size(b);
    if (static_cast<qsizetype>(skip) + 4 <= b.size() && b.mid(static_cast<qsizetype>(skip), 4) == "fLaC") return AudioFormat::Flac;
    if (static_cast<qsizetype>(skip) + 2 <= b.size()) {
        const uint8_t* f = d + skip;
        // MPEG audio frame sync, layer III
        if (f[0] == 0xFF && (f[1] & 0xE0) == 0xE0 && ((f[1] >> 1) & 3) == 1) return AudioFormat::Mp3;
        if (skip) return AudioFormat::Mp3; // ID3 tag: MP3 in practice
    }
    return AudioFormat::Unknown;
}

QString audioFormatName(AudioFormat f) {
    switch (f) {
    case AudioFormat::Adx: return QStringLiteral("ADX");
    case AudioFormat::Wav: return QStringLiteral("WAV");
    case AudioFormat::Flac: return QStringLiteral("FLAC");
    case AudioFormat::Mp3: return QStringLiteral("MP3");
    default: return QStringLiteral("inconnu");
    }
}

static QString timeText(double s) {
    int t = static_cast<int>(s + 0.5);
    return QStringLiteral("%1:%2").arg(t / 60).arg(t % 60, 2, 10, QChar('0'));
}

QString DecodedAudio::describe() const {
    QStringList l;
    l << QStringLiteral("Format : %1").arg(audioFormatName(format));
    l << QStringLiteral("Fréquence : %1 Hz, %2 voie(s)").arg(rate).arg(channels);
    l << QStringLiteral("Échantillons : %1 par voie, durée %2 (%3 s)")
             .arg(frames())
             .arg(timeText(seconds()))
             .arg(seconds(), 0, 'f', 2);
    if (loop)
        l << QStringLiteral("Boucle : échantillons %1 à %2 (%3 s à %4 s)")
                 .arg(loopStart)
                 .arg(loopEnd)
                 .arg(static_cast<double>(loopStart) / rate, 0, 'f', 2)
                 .arg(static_cast<double>(loopEnd) / rate, 0, 'f', 2);
    else
        l << QStringLiteral("Boucle : aucune");
    if (haveAdx) {
        l << QStringLiteral("Encodage ADX : type %1 (%2), version %3, blocs de %4 octets, filtre %5 Hz")
                 .arg(adx.encoding)
                 .arg(adx.encoding == 4 ? QStringLiteral("exponentiel") : QStringLiteral("standard"))
                 .arg(adx.version)
                 .arg(adx.block_size)
                 .arg(adx.highpass);
        if (adx.loop) l << QStringLiteral("Remplissage avant la boucle : %1 échantillons silencieux").arg(adx.loop_padding);
        l << QStringLiteral("ADX = ADPCM 4 bits : compression avec perte (environ 3,6 : 1).");
    } else if (format == AudioFormat::Wav || format == AudioFormat::Flac) {
        if (sourceFloat) l << QStringLiteral("Source en virgule flottante %1 bits, ramenée à 16 bits (arrondi).").arg(sourceBits);
        else if (sourceBits > 16) l << QStringLiteral("Source en %1 bits, ramenée à 16 bits (arrondi).").arg(sourceBits);
        else if (sourceBits < 16) l << QStringLiteral("Source en %1 bits, étendue à 16 bits (sans perte).").arg(sourceBits);
        else l << QStringLiteral("PCM 16 bits sans perte.");
        if (format == AudioFormat::Flac)
            l << (flacMd5 == 1   ? QStringLiteral("Empreinte MD5 du FLAC vérifiée.")
                  : flacMd5 == 0 ? QStringLiteral("FLAC sans empreinte MD5.")
                                 : QStringLiteral("⚠ Empreinte MD5 du FLAC différente : fichier abîmé ?"));
    }
    return l.join(QLatin1Char('\n'));
}

static void fromPcm(MediaPcm& p, DecodedAudio* out) {
    out->rate = p.rate;
    out->channels = p.channels;
    out->pcm.assign(p.pcm, p.pcm + static_cast<size_t>(p.frames) * p.channels);
    out->loop = p.loop != 0;
    out->loopStart = p.loop_start;
    out->loopEnd = p.loop_end;
    out->sourceBits = p.source_bits;
    out->sourceFloat = p.source_float != 0;
    media_pcm_free(&p);
}

bool decodeAudio(const QByteArray& bytes, DecodedAudio* out, QString* err) {
    *out = DecodedAudio{};
    const auto* d = reinterpret_cast<const uint8_t*>(bytes.constData());
    const size_t n = static_cast<size_t>(bytes.size());
    out->format = detectAudio(bytes);
    char msg[160] = {0};
    switch (out->format) {
    case AudioFormat::Adx: {
        int r = adx_parse(d, n, &out->adx);
        if (r != ADX_OK) {
            *err = QString::fromUtf8(adx_error_text(r));
            return false;
        }
        const AdxHeader& h = out->adx;
        if (static_cast<uint64_t>(h.total_samples) * h.channels > MEDIA_PCM_MAX_VALUES) {
            *err = QStringLiteral("ADX trop grand");
            return false;
        }
        out->haveAdx = true;
        out->rate = h.rate;
        out->channels = h.channels;
        out->pcm.resize(static_cast<size_t>(h.total_samples) * h.channels);
        uint32_t got = adx_decode(&h, d, n, out->pcm.data());
        if (got < h.total_samples) out->pcm.resize(static_cast<size_t>(got) * h.channels);
        out->loop = h.loop && h.loop_end > h.loop_start && h.loop_end <= got;
        out->loopStart = h.loop_start;
        out->loopEnd = h.loop_end;
        out->sourceBits = 0;
        if (got < h.total_samples)
            *err = QStringLiteral("ADX tronqué : %1 échantillons lus sur %2").arg(got).arg(h.total_samples);
        return got > 0;
    }
    case AudioFormat::Wav: {
        MediaPcm p{};
        if (wav_read(d, n, &p, msg, sizeof msg)) {
            *err = QString::fromUtf8(msg);
            return false;
        }
        fromPcm(p, out);
        return true;
    }
    case AudioFormat::Flac: {
        MediaPcm p{};
        if (flac_decode(d, n, &p, &out->flacMd5, msg, sizeof msg)) {
            *err = QString::fromUtf8(msg);
            return false;
        }
        fromPcm(p, out);
        return true;
    }
    case AudioFormat::Mp3: {
        MediaPcm p{};
        if (mp3_decode(d, n, &p, msg, sizeof msg)) {
            *err = QString::fromUtf8(msg);
            return false;
        }
        fromPcm(p, out);
        return true;
    }
    default: *err = QStringLiteral("format audio non reconnu (ni ADX, ni WAV, ni FLAC, ni MP3)"); return false;
    }
}

QString targetExtension(AudioTarget t) {
    switch (t) {
    case AudioTarget::Wav: return QStringLiteral("wav");
    case AudioTarget::Flac: return QStringLiteral("flac");
    case AudioTarget::Adx: return QStringLiteral("adx");
    default: return QStringLiteral("mp3");
    }
}

QString targetName(AudioTarget t) { return targetExtension(t).toUpper(); }

QString conversionNote(AudioFormat from, AudioTarget to) {
    if (from == AudioFormat::Adx && to == AudioTarget::Adx)
        return QStringLiteral("Copie exacte du fichier ADX d'origine (aucune perte).");
    if (to == AudioTarget::Adx)
        return QStringLiteral("Avec perte : l'ADX est un ADPCM 4 bits (environ 3,6 : 1). Fréquence, voies, durée et boucle conservées.");
    if (to == AudioTarget::Mp3)
        return QStringLiteral("Avec perte : MP3 (programme externe). Fréquence, voies et durée conservées ; la boucle n'est pas écrite.");
    QString base = to == AudioTarget::Flac ? QStringLiteral("FLAC 16 bits sans perte (boucle dans LOOPSTART / LOOPLENGTH).")
                                           : QStringLiteral("WAV 16 bits sans perte (boucle dans le bloc « smpl »).");
    if (from == AudioFormat::Adx)
        base += QStringLiteral(" Le son ADX d'origine est lui-même compressé avec perte : la conversion n'ajoute aucune perte mais ne "
                               "retrouve pas la qualité d'avant l'ADX.");
    return base;
}

QString mp3EncoderPath() {
    QString p = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (p.isEmpty()) p = QStandardPaths::findExecutable(QStringLiteral("lame"));
    return p;
}

static MediaPcm asPcm(const DecodedAudio& a) {
    MediaPcm p{};
    p.rate = a.rate;
    p.channels = a.channels;
    p.frames = static_cast<uint32_t>(a.frames());
    p.pcm = const_cast<int16_t*>(a.pcm.data());
    p.loop = a.loop ? 1 : 0;
    p.loop_start = a.loopStart;
    p.loop_end = a.loopEnd;
    return p;
}

bool encodeAudio(const QByteArray& sourceBytes, const DecodedAudio& a, AudioTarget t, const EncodeOptions& o, QByteArray* out,
                 QString* err) {
    out->clear();
    if (a.pcm.empty()) {
        *err = QStringLiteral("son vide");
        return false;
    }
    MediaPcm p = asPcm(a);
    switch (t) {
    case AudioTarget::Wav: {
        size_t size = 0;
        uint8_t* w = wav_write(&p, &size);
        if (!w) {
            *err = QStringLiteral("WAV trop grand ou mémoire insuffisante");
            return false;
        }
        *out = QByteArray(reinterpret_cast<const char*>(w), static_cast<qsizetype>(size));
        std::free(w);
        return true;
    }
    case AudioTarget::Flac: {
        uint8_t* w = nullptr;
        size_t size = 0;
        if (flac_encode(&p, &w, &size)) {
            *err = QStringLiteral("encodage FLAC impossible (paramètres ou mémoire)");
            return false;
        }
        *out = QByteArray(reinterpret_cast<const char*>(w), static_cast<qsizetype>(size));
        std::free(w);
        return true;
    }
    case AudioTarget::Adx: {
        if (a.format == AudioFormat::Adx) {
            *out = sourceBytes;
            return true;
        }
        if (a.channels > ADX_MAX_CHANNELS) {
            *err = QStringLiteral("ADX : 8 voies au plus");
            return false;
        }
        AdxEncodeParams ep{};
        ep.rate = a.rate;
        ep.channels = static_cast<uint8_t>(a.channels);
        ep.version = o.adxVersion;
        ep.cutoff = o.adxCutoff;
        ep.loop = a.loop ? 1 : 0;
        ep.loop_start = a.loopStart;
        ep.loop_end = a.loopEnd;
        uint8_t* w = nullptr;
        size_t size = 0;
        int r = adx_encode(a.pcm.data(), static_cast<uint32_t>(a.frames()), &ep, &w, &size);
        if (r != ADX_OK) {
            *err = QString::fromUtf8(adx_error_text(r));
            return false;
        }
        *out = QByteArray(reinterpret_cast<const char*>(w), static_cast<qsizetype>(size));
        std::free(w);
        return true;
    }
    case AudioTarget::Mp3: {
        const QString exe = mp3EncoderPath();
        if (exe.isEmpty()) {
            *err = QStringLiteral("aucun encodeur MP3 (ffmpeg ou lame) trouvé dans le PATH");
            return false;
        }
        QTemporaryDir tmp;
        if (!tmp.isValid()) {
            *err = QStringLiteral("dossier temporaire impossible");
            return false;
        }
        QByteArray wav;
        DecodedAudio noLoop = a;
        noLoop.loop = false;
        if (!encodeAudio({}, noLoop, AudioTarget::Wav, o, &wav, err)) return false;
        const QString in = tmp.filePath(QStringLiteral("in.wav")), outPath = tmp.filePath(QStringLiteral("out.mp3"));
        QFile f(in);
        if (!f.open(QIODevice::WriteOnly) || f.write(wav) != wav.size()) {
            *err = QStringLiteral("écriture du fichier temporaire impossible");
            return false;
        }
        f.close();
        QStringList args;
        if (QFileInfo(exe).baseName().startsWith(QLatin1String("ffmpeg"), Qt::CaseInsensitive))
            args << QStringLiteral("-nostdin") << QStringLiteral("-y") << QStringLiteral("-loglevel") << QStringLiteral("error")
                 << QStringLiteral("-i") << in << QStringLiteral("-codec:a") << QStringLiteral("libmp3lame") << QStringLiteral("-q:a")
                 << QStringLiteral("2") << outPath;
        else
            args << QStringLiteral("--quiet") << QStringLiteral("-V2") << in << outPath;
        QProcess proc;
        proc.start(exe, args); // separate arguments, no shell
        if (!proc.waitForFinished(10 * 60 * 1000) || proc.exitStatus() != QProcess::NormalExit || proc.exitCode() != 0) {
            *err = QStringLiteral("l'encodeur MP3 a échoué : %1").arg(QString::fromLocal8Bit(proc.readAllStandardError()).trimmed());
            return false;
        }
        QFile r(outPath);
        if (!r.open(QIODevice::ReadOnly)) {
            *err = QStringLiteral("l'encodeur MP3 n'a rien écrit");
            return false;
        }
        *out = r.readAll();
        return !out->isEmpty();
    }
    }
    return false;
}
