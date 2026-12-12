// FR : Conversions audio du studio : reconnaissance par le contenu (jamais par l'extension), décodage ADX / WAV / FLAC, écriture WAV / FLAC / ADX / MP3 (programme externe).
// Audio conversions of the studio. Formats are recognised from their bytes
// (never from the file extension). Decoders and encoders are the project's
// own (adx_codec, wav_io, flac_codec); MP3 encoding runs an external
// ffmpeg or lame found on PATH (QProcess, separate arguments, no shell);
// MP3 decoding needs a vendored decoder (minimp3, request media-1) and is
// refused until then.
#pragma once

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <vector>

extern "C" {
#include "adx_codec.h"
#include "media_pcm.h"
}

enum class AudioFormat { Unknown, Adx, Wav, Flac, Mp3 };

AudioFormat detectAudio(const QByteArray& bytes);
QString audioFormatName(AudioFormat f);

// A decoded sound with what is known of its source.
struct DecodedAudio {
    AudioFormat format = AudioFormat::Unknown;
    uint32_t rate = 0, channels = 0;
    std::vector<int16_t> pcm; // interleaved
    bool loop = false;
    uint32_t loopStart = 0, loopEnd = 0;
    bool haveAdx = false;
    AdxHeader adx{};          // when format == Adx
    uint32_t sourceBits = 16; // 0 = lossy source
    bool sourceFloat = false;
    int flacMd5 = 0;          // FLAC: 1 checked, 0 absent, -1 different
    uint64_t frames() const { return channels ? pcm.size() / channels : 0; }
    double seconds() const { return rate ? static_cast<double>(frames()) / rate : 0; }
    QString describe() const; // French, several lines
};

bool decodeAudio(const QByteArray& bytes, DecodedAudio* out, QString* err);

enum class AudioTarget { Wav, Flac, Adx, Mp3 };
QString targetExtension(AudioTarget t);
QString targetName(AudioTarget t);
// What the conversion loses, in French (shown before export).
QString conversionNote(AudioFormat from, AudioTarget to);

struct EncodeOptions {
    uint8_t adxVersion = 3;
    uint16_t adxCutoff = 500;
};

// Encodes. For Adx from an ADX source, the original bytes are written
// unchanged (no generation loss). Mp3: external program (may take a while;
// run on a worker thread).
bool encodeAudio(const QByteArray& sourceBytes, const DecodedAudio& a, AudioTarget t, const EncodeOptions& o, QByteArray* out,
                 QString* err);

// External MP3 encoder: "ffmpeg" or "lame" path, empty if none on PATH.
QString mp3EncoderPath();
