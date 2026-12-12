// FR : Lecteur audio du studio (SDL3, flux audio avec rappel) : lecture, pause, reprise, arrêt, position, boucle.
// Studio audio player: plays 16-bit interleaved PCM held in memory through
// an SDL3 audio stream (SDL_OpenAudioDeviceStream with a callback that
// feeds from the current position). Play / pause / resume / stop / seek,
// optional loop between two samples. Used by the ADX page and the SFD page
// (which follows position() to show the matching picture).
#pragma once

#include <QString>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

struct SDL_AudioStream;

class AudioPlayer {
public:
    AudioPlayer();
    ~AudioPlayer();
    AudioPlayer(const AudioPlayer&) = delete;
    AudioPlayer& operator=(const AudioPlayer&) = delete;

    // Replaces the sound (stops the current one). False and a reason if no
    // audio output can be opened (the sound is kept for position display).
    bool load(std::vector<int16_t> pcm, uint32_t rate, uint32_t channels, QString* err);
    void unload();
    bool loaded() const { return frames_ > 0; }

    void play();  // from the current position (resumes after pause)
    void pause();
    void stop();  // pause and go back to the start
    void seek(uint64_t frame);
    bool playing() const { return playing_; }

    // Loop between start and end (sample frames, end excluded); end = 0 off.
    void setLoop(uint64_t start, uint64_t end);

    uint64_t frames() const { return frames_; }
    uint32_t rate() const { return rate_; }
    uint32_t channels() const { return channels_; }
    // Sample frame being heard (fed position minus what SDL still holds).
    uint64_t position() const;
    // True once the end was reached without a loop.
    bool finished() const { return finished_; }

private:
    static void feed(void* user, SDL_AudioStream* stream, int additional, int total);
    void feed(SDL_AudioStream* stream, int additional);

    SDL_AudioStream* stream_ = nullptr;
    std::vector<int16_t> pcm_;
    uint32_t rate_ = 0, channels_ = 0;
    uint64_t frames_ = 0;
    std::atomic<uint64_t> pos_{0};
    std::atomic<uint64_t> loopStart_{0}, loopEnd_{0};
    std::atomic<bool> playing_{false}, finished_{false};
    mutable std::mutex mutex_; // pcm_ against the SDL callback thread
};
