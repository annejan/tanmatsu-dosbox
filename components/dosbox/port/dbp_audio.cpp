// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The core's sound to the codec. DOSBox Pure mixes at 32000 Hz (it accepts
// only rates from a list), but the codec asked for 32000 really runs at
// anything from about 31900 to 34100 Hz, and that changes from boot to boot.
// So each batch is converted to the measured rate by linear interpolation,
// with the position kept across batches so that no batch edge clicks. The
// ring write waits while the ring is full: that wait paces the emulation.

#include <string.h>

#include "dbp_frontend.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "testplay.h"
#include "tpk_audio_ring.h"

static const char TAG[] = "dbp_audio";

// Stereo frames converted before they go to the ring. A batch is about 457
// frames (32000 Hz / 70 fps); a longer one is written in pieces.
#define OUT_FRAMES 1024

static int16_t  out_buf[OUT_FRAMES * 2];
static uint32_t step_q16 = 65536;  // input frames per output frame, 16.16
static uint32_t pos_q16  = 0;      // position between prev (0) and the batch's first frame (1.0)
static int16_t  prev_l   = 0;      // the last input frame of the previous batch
static int16_t  prev_r   = 0;
static uint64_t wait_us  = 0;
static uint32_t in_rate  = 32000;  // the core's rate, for pacing without sound
static bool     sound_ok = true;   // false: no audio task drains the ring
static int64_t  due_us   = 0;      // without sound: when the next batch is due

void dbp_audio_init(uint32_t core_rate, uint32_t codec_rate) {
    if (core_rate == 0 || codec_rate == 0) {
        core_rate  = 32000;
        codec_rate = 32000;
    }
    in_rate  = core_rate;
    step_q16 = (uint32_t)(((uint64_t)core_rate << 16) / codec_rate);
    pos_q16  = 0;
    prev_l   = 0;
    prev_r   = 0;
    ESP_LOGI(TAG, "Converting %u Hz to %u Hz (step %u/65536)", (unsigned)core_rate, (unsigned)codec_rate,
             (unsigned)step_q16);
}

void dbp_audio_set_sound(bool ok) {
    sound_ok = ok;
    due_us   = 0;
}

// Without sound nothing drains the ring, and a write would wait for ever:
// keep time with the clock instead, as the codec would, a batch at a time.
static void pace_without_sound(size_t frames) {
    const int64_t now = esp_timer_get_time();
    if (due_us == 0 || now - due_us > 200000) {
        due_us = now;  // first batch, or far behind: start again from now
    }
    due_us += (int64_t)frames * 1000000 / in_rate;
    const int64_t ahead = due_us - now;
    // At the 100 Hz tick a wait under 10 ms is 0 ticks: wait only whole ticks
    // and let the deadline carry the rest.
    const TickType_t ticks = (TickType_t)(ahead / (1000000 / configTICK_RATE_HZ));
    if (ticks > 0) {
        vTaskDelay(ticks);
        wait_us += (uint64_t)(esp_timer_get_time() - now);
    }
}

uint64_t dbp_audio_wait_us(void) {
    return wait_us;
}

static void flush(uint32_t frames) {
    if (frames == 0) {
        return;
    }
    testplay_sound(out_buf, frames);
    const int64_t t0 = esp_timer_get_time();
    tpk_audio_ring_write(out_buf, frames);
    wait_us += (uint64_t)(esp_timer_get_time() - t0);
}

static void convert(const int16_t* data, uint32_t frames) {
    // Output frame k sits at input position pos (16.16), counted from the
    // previous batch's last frame. It mixes frames i-1 and i with i = pos>>16,
    // so it is valid while i < frames.
    const uint32_t end   = (uint32_t)frames << 16;
    uint32_t       pos   = pos_q16;
    uint32_t       count = 0;
    while (pos < end) {
        const uint32_t i    = pos >> 16;
        const int32_t  frac = (int32_t)((pos & 0xFFFF) >> 1);  // 15 bits
        int32_t        al, ar;
        if (i == 0) {
            al = prev_l;
            ar = prev_r;
        } else {
            al = data[(i - 1) * 2];
            ar = data[(i - 1) * 2 + 1];
        }
        const int32_t bl = data[i * 2];
        const int32_t br = data[i * 2 + 1];
        // A 17-bit difference times a 15-bit fraction fits in 32 bits.
        out_buf[count * 2]     = (int16_t)(al + (((bl - al) * frac) >> 15));
        out_buf[count * 2 + 1] = (int16_t)(ar + (((br - ar) * frac) >> 15));
        if (++count == OUT_FRAMES) {
            flush(count);
            count = 0;
        }
        pos += step_q16;
    }
    flush(count);
    pos_q16 = pos - end;
    prev_l  = data[(frames - 1) * 2];
    prev_r  = data[(frames - 1) * 2 + 1];
}

size_t dbp_audio_batch(const int16_t* data, size_t frames) {
    if (data == NULL) {
        return frames;
    }
    if (!sound_ok) {
        pace_without_sound(frames);
        return frames;
    }
    // In pieces, so that frames << 16 cannot overflow.
    for (size_t done = 0; done < frames;) {
        const uint32_t n = frames - done < 16384 ? (uint32_t)(frames - done) : 16384;
        convert(data + done * 2, n);
        done += n;
    }
    return frames;
}
