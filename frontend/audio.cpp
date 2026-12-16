/*
    This file is part of the Iris PlayStation 2 emulator project.
    Hosted at https://github.com/allkern/iris

    MIT License

    Copyright (c) 2026 Allkern/Lycoder (Lisandro Alarcón)

    Permission is hereby granted, free of charge, to any person obtaining a copy
    of this software and associated documentation files (the "Software"), to deal
    in the Software without restriction, including without limitation the rights
    to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
    copies of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in all
    copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
    OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
    SOFTWARE.
*/

#pragma clang fp contract(off)

#include <algorithm>
#include <chrono>
#include <thread>
#include <cmath>

#include "iris.hpp"
#include "iop/iop_def.hpp"
#include "ps2.hpp"

namespace iris::audio {

static constexpr int OUTPUT_RATE = 48000;

static inline int16_t clamp_s16(float v) {
    if (v > 32767.0f) return 32767;
    if (v < -32768.0f) return -32768;

    return (int16_t)v;
}

static constexpr uint32_t ADMA_SAFETY_FRAMES = 1024;
static constexpr uint32_t ADMA_START_FRAMES = 2048;
static constexpr uint32_t ADMA_MAX_FRAMES = 8192;
static constexpr uint32_t ADMA_WINDOW_FRAMES = OUTPUT_RATE / 4;
static constexpr uint32_t ADMA_IDLE_FRAMES = OUTPUT_RATE / 20;
static constexpr uint32_t ADMA_RESET_FRAMES = OUTPUT_RATE;
static constexpr double ADMA_ERROR_FRAMES = 2048.0;
static constexpr double ADMA_MAX_DRIFT = 0.005;
static constexpr double ADMA_LOW_FALL = 0.5;
static constexpr double ADMA_LOW_RISE = 0.1;

static uint32_t prepare_adma_stream(spu2::Core* core, AdmaStream* s, uint32_t frames, uint32_t* read) {
    uint32_t write = core->adma_write.load(std::memory_order_acquire);

    *read = core->adma_read.load(std::memory_order_relaxed);

    uint32_t avail = write - *read;
    uint32_t delta = write - s->last_write;

    s->last_write = write;
    s->idle_frames = delta != 0 ? 0 : s->idle_frames + frames;

    // reset the stream
    if (s->idle_frames >= ADMA_RESET_FRAMES) {
        s->burst = 0;
    }

    // delta valid
    if (delta <= core->adma_buffer_max_size) {
        s->burst = std::max(s->burst, delta);
    }

    const uint32_t cap = core->adma_buffer_max_size;
    uint32_t start = std::clamp(s->burst + frames + ADMA_SAFETY_FRAMES, ADMA_START_FRAMES, cap / 2);
    uint32_t limit = std::clamp(start + s->burst, ADMA_MAX_FRAMES, cap);

    // The stream is either desynced or over the sample count limit
    if (avail > cap) {
        *read = write;
        avail = 0;
    } else if (avail > limit) {
        *read = write - start;
        avail = start;
    }

    if (s->playing) {
        s->window_min = s->window_frames == 0 ? avail : std::min(s->window_min, avail);
        s->window_frames += frames;

        // we're done
        if (s->window_frames >= ADMA_WINDOW_FRAMES) {
            const bool is_lower = s->window_min < s->low;

            s->low += (s->window_min - s->low) * (is_lower ? ADMA_LOW_FALL : ADMA_LOW_RISE);
            s->window_frames = 0;
        }

        return avail;
    }

    const bool prebuffered = avail >= start;
    const bool stream_tail = avail && s->idle_frames >= ADMA_IDLE_FRAMES;

    if (prebuffered || stream_tail) {
        s->playing = true;
        s->position = 0.0;
        s->low = frames + ADMA_SAFETY_FRAMES;
        s->window_frames = 0;
    }

    return avail;
}

static double adma_rate_ratio(AdmaStream* s, uint32_t frames) {
    double error = (s->low - frames - ADMA_SAFETY_FRAMES) / ADMA_ERROR_FRAMES;

    return 1.0 + std::clamp(error * ADMA_MAX_DRIFT, -ADMA_MAX_DRIFT, ADMA_MAX_DRIFT);
}

void update_adma(void* userdata, SDL_AudioStream* stream, int additional_amount, int total_amount) {
    Instance* iris = (Instance*)userdata;

    if (iris->debug.pause)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    if (iris->debug.pause || !additional_amount)
        return;

    spu2::Spu2* spu2 = iris->ps2->spu2;

    uint32_t frames = (uint32_t)additional_amount / sizeof(spu2::Sample);

    iris->audio.audio_buf.resize(frames);

    uint32_t read[2], avail[2];
    double position[2], step[2];
    bool started[2], playing[2];
    float gain_l[2], gain_r[2];

    double base_step = (double)spu2->sample_rate / OUTPUT_RATE;

    for (int c = 0; c < 2; c++) {
        AdmaStream* s = &iris->audio.adma[c];

        avail[c] = prepare_adma_stream(&spu2->c[c], s, frames, &read[c]);
        started[c] = s->playing;
        playing[c] = s->playing;
        position[c] = s->position;
        step[c] = base_step * adma_rate_ratio(s, frames);

        spu2::adma_gain(spu2, c, &gain_l[c], &gain_r[c]);
    }

    uint32_t mask = spu2->c[0].adma_buffer_max_size - 1;

    const bool silent = iris->audio.mute || iris->audio.mute_adma;

    for (uint32_t i = 0; i < frames; i++) {
        int32_t l = 0, r = 0;

        for (int c = 0; c < 2; c++) {
            if (!playing[c]) {
                continue;
            }

            uint32_t index = (uint32_t)position[c];

            // underruu
            if (index >= avail[c]) {
                playing[c] = false;

                continue;
            }

            float weight = (float)(position[c] - index);

            spu2::Sample a = spu2->c[c].adma_buffer[(read[c] + index) & mask];
            spu2::Sample b = a;

            if (index + 1 < avail[c]) {
                b = spu2->c[c].adma_buffer[(read[c] + index + 1) & mask];
            }

            l += (int32_t)((a.s16[0] + (b.s16[0] - a.s16[0]) * weight) * gain_l[c]);
            r += (int32_t)((a.s16[1] + (b.s16[1] - a.s16[1]) * weight) * gain_r[c]);

            position[c] += step[c];
        }

        iris->audio.audio_buf[i].s16[0] = silent ? 0 : clamp_s16(l * iris->audio.volume);
        iris->audio.audio_buf[i].s16[1] = silent ? 0 : clamp_s16(r * iris->audio.volume);
    }

    for (int c = 0; c < 2; c++) {
        AdmaStream* s = &iris->audio.adma[c];

        uint32_t consumed = std::min((uint32_t)position[c], avail[c]);

        if (!started[c]) {
            consumed = 0;
        } else if (!playing[c]) {
            consumed = avail[c];
        }

        s->playing = playing[c];
        s->position = playing[c] ? position[c] - consumed : 0.0;

        spu2->c[c].adma_read.store(read[c] + consumed, std::memory_order_release);
    }

    SDL_PutAudioStreamData(stream, (void*)iris->audio.audio_buf.data(), frames * sizeof(spu2::Sample));
}

static std::vector <spu2::Sample> samples;

static spu2::Sample next_voice_sample(Instance* iris, spu2::Spu2* spu2) {
    spu2::Sample s;

#if SPU2_SYNC
    if (!spu2::pop_sample(spu2, &s))
        s.u32 = 0;
#else
    s = spu2::get_sample(spu2, !(iris->audio.mute || iris->audio.mute_adma));
#endif

    return s;
}

void update_spu2(void* userdata, SDL_AudioStream* stream, int additional_amount, int total_amount) {
    Instance* iris = (Instance*)userdata;

    additional_amount /= sizeof(spu2::Sample);

    if (iris->debug.pause)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));

    if (iris->debug.pause || !additional_amount)
        return;

    // printf("audio: iop cycles elapsed since last sync: %llu\n", iris->ps2->iop->total_cycles - prev_iop_cycles);

    spu2::Spu2* spu2 = iris->ps2->spu2;

    // FILE* file = fopen("audio.raw", "ab");

    samples.resize(additional_amount);

    double step = (double)spu2->sample_rate / OUTPUT_RATE;
    double position = iris->audio.voice_position;

    for (int i = 0; i < additional_amount; i++) {
        while (position >= 1.0) {
            iris->audio.voice_prev = iris->audio.voice_next;
            iris->audio.voice_next = next_voice_sample(iris, spu2);

            position -= 1.0;
        }

        spu2::Sample a = iris->audio.voice_prev;
        spu2::Sample b = iris->audio.voice_next;

        float weight = (float)position;
        float l = a.s16[0] + (b.s16[0] - a.s16[0]) * weight;
        float r = a.s16[1] + (b.s16[1] - a.s16[1]) * weight;

        samples[i].s16[0] = iris->audio.mute ? 0 : clamp_s16(l * iris->audio.volume);
        samples[i].s16[1] = iris->audio.mute ? 0 : clamp_s16(r * iris->audio.volume);

        position += step;
    }

    iris->audio.voice_position = position;

    SDL_PutAudioStreamData(stream, (void*)samples.data(), samples.size() * sizeof(spu2::Sample));
}

bool init(Instance* iris) {
    SDL_AudioSpec spec;

    spec.channels = 2;
    spec.format = SDL_AUDIO_S16;
    spec.freq = OUTPUT_RATE;

    iris->audio.audio_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);

    iris->audio.streams[0] = SDL_OpenAudioDeviceStream(iris->audio.audio_device, &spec, update_spu2, iris);
    iris->audio.streams[1] = SDL_OpenAudioDeviceStream(iris->audio.audio_device, &spec, update_adma, iris);

    if (!iris->audio.streams[0] || !iris->audio.streams[1]) {
        iris_error(&iris->log.audio, "Failed to open audio device");

        return false;
    }

    // SDL_BindAudioStreams(iris->audio.audio_device, iris->audio.streams, 2);

    SDL_ResumeAudioStreamDevice(iris->audio.streams[0]);
    SDL_ResumeAudioStreamDevice(iris->audio.streams[1]);

    return true;
}

void close(Instance* iris) {
    for (int i = 0; i < 2; i++) {
        if (!iris->audio.streams[i])
            continue;

        SDL_PauseAudioStreamDevice(iris->audio.streams[i]);
        SDL_DestroyAudioStream(iris->audio.streams[i]);

        iris->audio.streams[i] = nullptr;
    }
}

bool mute(Instance* iris) {
    iris->audio.prev_mute = iris->audio.mute;

    iris->audio.mute = true;

    SDL_PauseAudioStreamDevice(iris->audio.streams[0]);
    SDL_PauseAudioStreamDevice(iris->audio.streams[1]);

    return iris->audio.prev_mute;
}

void unmute(Instance* iris) {
    iris->audio.mute = iris->audio.prev_mute;

    if (!iris->audio.mute) {
        SDL_ResumeAudioStreamDevice(iris->audio.streams[0]);
        SDL_ResumeAudioStreamDevice(iris->audio.streams[1]);
    }
}

}