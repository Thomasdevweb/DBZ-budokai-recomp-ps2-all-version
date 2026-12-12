// FR : Lecteur audio du studio par SDL3.
#include "audio_player.h"

#include <SDL3/SDL.h>

#include <algorithm>

static bool audioReady(QString* err) {
    if (SDL_WasInit(SDL_INIT_AUDIO)) return true;
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) {
        if (err) *err = QStringLiteral("SDL audio indisponible : %1").arg(QString::fromUtf8(SDL_GetError()));
        return false;
    }
    return true;
}

AudioPlayer::AudioPlayer() = default;

AudioPlayer::~AudioPlayer() { unload(); }

void AudioPlayer::unload() {
    if (stream_) {
        SDL_DestroyAudioStream(stream_); // stops the callback first
        stream_ = nullptr;
    }
    std::lock_guard<std::mutex> lock(mutex_);
    pcm_.clear();
    frames_ = 0;
    pos_ = 0;
    loopStart_ = 0;
    loopEnd_ = 0;
    playing_ = false;
    finished_ = false;
}

bool AudioPlayer::load(std::vector<int16_t> pcm, uint32_t rate, uint32_t channels, QString* err) {
    unload();
    if (!rate || !channels || pcm.size() < channels) {
        if (err) *err = QStringLiteral("son vide");
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        pcm_ = std::move(pcm);
        rate_ = rate;
        channels_ = channels;
        frames_ = pcm_.size() / channels;
    }
    if (!audioReady(err)) return false;
    SDL_AudioSpec spec{};
    spec.format = SDL_AUDIO_S16;
    spec.channels = static_cast<int>(channels);
    spec.freq = static_cast<int>(rate);
    stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &AudioPlayer::feed, this);
    if (!stream_) {
        if (err) *err = QStringLiteral("sortie audio impossible à ouvrir : %1").arg(QString::fromUtf8(SDL_GetError()));
        return false;
    }
    return true; // opened paused
}

void AudioPlayer::feed(void* user, SDL_AudioStream* stream, int additional, int) {
    static_cast<AudioPlayer*>(user)->feed(stream, additional);
}

void AudioPlayer::feed(SDL_AudioStream* stream, int additional) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (!playing_ || frames_ == 0) return;
    const uint64_t frameBytes = 2ull * channels_;
    uint64_t want = (static_cast<uint64_t>(additional) + frameBytes - 1) / frameBytes;
    while (want > 0) {
        uint64_t pos = pos_.load();
        uint64_t ls = loopStart_.load(), le = loopEnd_.load();
        uint64_t end = (le > ls && le <= frames_ && pos < le) ? le : frames_;
        if (pos >= end) {
            if (end != frames_) {
                pos_ = ls;
                continue;
            }
            finished_ = true;
            playing_ = false;
            return;
        }
        uint64_t n = std::min(want, end - pos);
        SDL_PutAudioStreamData(stream, pcm_.data() + pos * channels_, static_cast<int>(n * frameBytes));
        pos_ = pos + n;
        want -= n;
    }
}

void AudioPlayer::play() {
    if (!stream_ || frames_ == 0) return;
    if (pos_ >= frames_) pos_ = 0;
    finished_ = false;
    playing_ = true;
    SDL_ResumeAudioStreamDevice(stream_);
}

void AudioPlayer::pause() {
    if (!stream_) return;
    SDL_PauseAudioStreamDevice(stream_);
    // keep the position of what was heard, drop what is queued
    uint64_t heard = position();
    SDL_ClearAudioStream(stream_);
    pos_ = heard;
    playing_ = false;
}

void AudioPlayer::stop() {
    pause();
    pos_ = 0;
    finished_ = false;
}

void AudioPlayer::seek(uint64_t frame) {
    if (frames_ == 0) return;
    if (stream_) {
        SDL_LockAudioStream(stream_);
        SDL_ClearAudioStream(stream_);
        pos_ = std::min(frame, frames_ - 1);
        SDL_UnlockAudioStream(stream_);
    } else {
        pos_ = std::min(frame, frames_ - 1);
    }
    finished_ = false;
}

void AudioPlayer::setLoop(uint64_t start, uint64_t end) {
    loopStart_ = start;
    loopEnd_ = end;
}

uint64_t AudioPlayer::position() const {
    uint64_t pos = pos_.load();
    if (!stream_ || !channels_) return pos;
    int queued = SDL_GetAudioStreamQueued(stream_);
    uint64_t q = queued > 0 ? static_cast<uint64_t>(queued) / (2ull * channels_) : 0;
    uint64_t ls = loopStart_.load(), le = loopEnd_.load();
    if (q > pos) { // wrapped around the loop
        if (le > ls) return le - std::min(le - ls, q - pos);
        return 0;
    }
    return pos - q;
}
