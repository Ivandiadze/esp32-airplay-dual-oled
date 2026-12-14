// Pure helpers shared by the device and the host regression tests.
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define AIRPLAY_SYNC_SLOW 32
#define AIRPLAY_SYNC_FAST 2
#define AIRPLAY_SYNC_CHECK 8

struct sync_window {
    int samples[AIRPLAY_SYNC_SLOW];
    int64_t sum;
    unsigned count, next, width;
};

static inline void sync_reset(struct sync_window *w, unsigned width) {
    w->count = w->next = 0;
    w->width = width;
    w->sum = 0;
}

static inline int sync_sample(struct sync_window *w, int delta) {
    if (w->count == w->width) w->sum -= w->samples[w->next];
    else w->count++;
    w->samples[w->next] = delta;
    w->sum += delta;
    w->next = (w->next + 1) % w->width;
    return (int)(w->sum / (int)w->count);
}

// Keep the filled prefix when growing a full ring. No future eviction
// occurs until all slots have been filled in the new window.
static inline int sync_correction(struct sync_window *w, int delta) {
    int error = sync_sample(w, delta);
    bool adjust = (w->count == w->width && (error < -10 || error > 10)) ||
                  (w->count >= AIRPLAY_SYNC_CHECK && (error < -100 || error > 100));
    if (adjust) sync_reset(w, w->width);
    if (w->width == 1) {
        w->width = AIRPLAY_SYNC_FAST;
        w->next = w->count;
    } else if (w->width == AIRPLAY_SYNC_FAST && w->count == AIRPLAY_SYNC_FAST &&
               error > -10 && error < 10) {
        if (w->next) {
            int tmp = w->samples[0];
            w->samples[0] = w->samples[1];
            w->samples[1] = tmp;
        }
        w->width = AIRPLAY_SYNC_SLOW;
        w->next = w->count;
    }
    return adjust ? error : 0;
}

static inline unsigned buffered_span(uint16_t read, uint16_t write, unsigned capacity) {
    unsigned n = (uint16_t)(write + 1 - read);
    return n > capacity ? capacity : n;
}

static inline uint32_t audio_deadline(uint32_t local, uint32_t base, uint32_t frame) {
    // Relative positions may precede the sync anchor or cross the RTP rollover.
    return local + (int32_t)(((int64_t)(int32_t)(frame - base) * 1000) / 44100);
}

static inline bool session_expired(uint32_t now, uint32_t last_udp,
                                   uint32_t last_control, bool paused) {
    // Sender keepalives may continue during a pause. A dead sender
    // must not own the audio output indefinitely. Use wrapping ms ticks.
    if (!paused) return (uint32_t)(now - last_udp) >= 30000u;
    return (uint32_t)(now - last_control) >= 15u * 60000u;
}
