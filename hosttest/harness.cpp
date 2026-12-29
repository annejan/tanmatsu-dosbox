#include <map>
// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Headless libretro host for DOSBox Pure, linked statically with the core on
// a PC. It runs a game for a number of frames with fixed options and a script
// of key presses, and writes one hash per frame. Two builds of the core (the
// upstream tree and the patched tree with the small TLB) must give the same
// hashes for the same game and script.
//
// usage: harness [options] <content path>
//   -n N            frames to run (default 3000)
//   -k F:KEY[:H]    press KEY at frame F, hold it H frames (default 3);
//                   KEY is a RETROK number or enter, space, esc, y, n, up,
//                   down, left, right, ctrl, alt
//   -s F            write a PPM screenshot of frame F
//   -o DIR          where hashes.txt and the screenshots go (default .)
//   -t DIR          parent folder for the core's system and save folder
//                   (a fresh one is made and removed for each run)
//   -O key=value    core option (adds to or replaces the defaults below)
//   -v              print the core's log
//   -p F:S          stand still for S seconds of the PC's clock before frame
//                   F, as the badge does while its menu shows: the hashes
//                   must be the same as without it
//   -r              keep the DOS frame rate by the PC's clock, as the badge's
//                   sound does (for runs with dosbox_pure_cycles=max)
//   -c N            print the core's cycles per millisecond every N frames
//
// The core's time sources that reach the emulated machine (time(),
// gettimeofday(): CMOS clock, BIOS tick count, file dates) are fixed in
// harness_time.c, so two runs see the same date.

#ifdef HARNESS_RAW8
#include "../components/dosbox/patch/dbp_raw8.h"
#endif

#include <dirent.h>
#include <errno.h>
#include <ftw.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <string>
#include <vector>

#include "libretro.h"

// Counters of the patched TLB (dbp_tlb.h). Weak: the upstream build has none.
extern uint32_t dbp_tlb_claims __attribute__((weak));
// TLB_DUMP=1: which linear pages hold a hashed slot at the end, per 1 MB.
// The layout of dbp_tlb.h's DBP_TLBSlot; the builds with 65536 slots only.
struct HarnessTLBSlot { uint32_t tag; void *read, *write, *rh, *wh; uint32_t phys_page; };
extern HarnessTLBSlot dbp_tlb_slots[65536] __attribute__((weak));
extern uint32_t dbp_tlb_evictions __attribute__((weak));
// From the core (paging.cpp): to show that a game really runs with paging.
bool PAGING_Enabled(void);
// The core's speed, cycles per millisecond (include/cpu.h): for -c.
extern int32_t CPU_CycleMax;

// The badge's patch (esc-to-list): Esc in the start menu leaves to the list of
// games. The harness has no list; nothing to do.
void dbp_request_leave(void) {}

namespace {

struct Option {
    std::string key, value;
};

struct KeyPress {
    unsigned frame, hold, key;
};

std::vector<Option> options = {
    // Fixed cycles: the emulated work per frame does not depend on the host.
    {"dosbox_pure_cycles", "10000"},
    {"dosbox_pure_cpu_core", "normal"},
    {"dosbox_pure_memory_size", "8"},
    {"dosbox_pure_audiorate", "32000"},
    {"dosbox_pure_savestate", "disabled"},
    {"dosbox_pure_perfstats", "none"},
    {"dosbox_pure_midi", "disabled"},
    {"dosbox_pure_voodoo", "off"},
};
struct Pause {
    unsigned frame, seconds;
};

std::vector<KeyPress> presses;
std::vector<unsigned> shots;
std::vector<Pause> pauses;
bool real_time;
unsigned cycles_every;
std::string out_dir = ".";
std::string tmp_parent = "/tmp";
std::string run_dir;
bool verbose;

retro_keyboard_event_t keyboard_cb;
bool held[RETROK_LAST];
unsigned frame;

uint64_t frame_hash;
#ifdef HARNESS_RAW8
unsigned raw8_frames; // frames that came as 8-bit
#endif
unsigned frame_w, frame_h;
bool frame_new;
uint64_t audio_hash = 1469598103934665603ull;
uint64_t audio_frames;
std::vector<uint32_t> last_pixels;
unsigned last_w, last_h;

uint64_t fnv1a(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; i++) {
        h ^= p[i];
        h *= 1099511628211ull;
    }
    return h;
}

void log_printf(enum retro_log_level level, const char *fmt, ...) {
    if (!verbose && level < RETRO_LOG_ERROR) return;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}

bool environment(unsigned cmd, void *data) {
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(const enum retro_pixel_format *)data == RETRO_PIXEL_FORMAT_XRGB8888;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = run_dir.c_str();
        return true;
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *var = (struct retro_variable *)data;
        for (const Option &o : options) {
            if (o.key == var->key) {
                var->value = o.value.c_str();
                return true;
            }
        }
        var->value = NULL;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK:
        keyboard_cb = ((const struct retro_keyboard_callback *)data)->callback;
        return true;
    case RETRO_ENVIRONMENT_GET_LOG_INTERFACE:
        ((struct retro_log_callback *)data)->log = log_printf;
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
    case RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO:
    case RETRO_ENVIRONMENT_SET_MESSAGE:
    case RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME:
        return true;
    default:
        // Everything else has a fallback in the core: say we do not have it.
        return false;
    }
}

void video_refresh(const void *data, unsigned width, unsigned height, size_t pitch) {
    frame_new = true;
    if (!data) return; // a dupe: the last frame again
    uint64_t h = 1469598103934665603ull;
    h = fnv1a(h, &width, sizeof(width));
    h = fnv1a(h, &height, sizeof(height));
    last_pixels.resize((size_t)width * height);
#ifdef HARNESS_RAW8
    // An 8-bit frame: through its table, as the badge's PPA does.
    if (const dbp_raw8_frame_t *f = dbp_raw8_lookup(data)) {
        if (f->width != width || f->height != height) {
            fprintf(stderr, "raw8 frame %ux%u for a %ux%u picture\n", f->width, f->height, width, height);
            exit(1);
        }
        raw8_frames++;
        for (unsigned y = 0; y < height; y++) {
            const uint8_t *row = f->pixels + (size_t)y * f->pitch;
            uint32_t *dst = &last_pixels[(size_t)y * width];
            for (unsigned x = 0; x < width; x++) dst[x] = f->clut[row[x]] & 0xFFFFFFu;
            h = fnv1a(h, dst, width * 4);
        }
        last_w = width;
        last_h = height;
        frame_hash = h;
        frame_w = width;
        frame_h = height;
        return;
    }
#endif
    for (unsigned y = 0; y < height; y++) {
        const uint32_t *row = (const uint32_t *)((const uint8_t *)data + y * pitch);
        uint32_t *dst = &last_pixels[(size_t)y * width];
        // XRGB8888: the X byte is not part of the picture.
        for (unsigned x = 0; x < width; x++) dst[x] = row[x] & 0xFFFFFFu;
        h = fnv1a(h, dst, width * 4);
    }
    last_w = width;
    last_h = height;
    frame_hash = h;
    frame_w = width;
    frame_h = height;
}

void audio_sample(int16_t, int16_t) {}

size_t audio_batch(const int16_t *data, size_t frames) {
    audio_hash = fnv1a(audio_hash, data, frames * 4);
    audio_frames += frames;
    return frames;
}

void input_poll(void) {}


int16_t input_state(unsigned port, unsigned device, unsigned, unsigned id) {
    // The core lets go of every key that is not reported as held.
    if (port == 0 && device == RETRO_DEVICE_KEYBOARD && id < RETROK_LAST) return held[id] ? 1 : 0;
    return 0;
}

unsigned key_by_name(const char *s) {
    static const struct {
        const char *name;
        unsigned key;
    } names[] = {
        {"enter", RETROK_RETURN}, {"space", RETROK_SPACE}, {"esc", RETROK_ESCAPE}, {"y", RETROK_y},
        {"n", RETROK_n},          {"up", RETROK_UP},       {"down", RETROK_DOWN},  {"left", RETROK_LEFT},
        {"right", RETROK_RIGHT},  {"ctrl", RETROK_LCTRL},  {"alt", RETROK_LALT},
    };
    for (const auto &n : names)
        if (!strcmp(s, n.name)) return n.key;
    char *end;
    unsigned long v = strtoul(s, &end, 0);
    if (*end || v == 0 || v >= RETROK_LAST) {
        fprintf(stderr, "bad key '%s'\n", s);
        exit(2);
    }
    return (unsigned)v;
}

void apply_keys(void) {
    for (const KeyPress &p : presses) {
        bool down = (frame == p.frame), up = (frame == p.frame + p.hold);
        if (!down && !up) continue;
        held[p.key] = down;
        if (keyboard_cb) keyboard_cb(down, p.key, 0, 0);
    }
}

void write_ppm(unsigned f) {
    char path[4096];
    snprintf(path, sizeof(path), "%s/frame%05u.ppm", out_dir.c_str(), f);
    FILE *fp = fopen(path, "wb");
    if (!fp) {
        perror(path);
        return;
    }
    fprintf(fp, "P6\n%u %u\n255\n", last_w, last_h);
    std::vector<uint8_t> row((size_t)last_w * 3);
    for (unsigned y = 0; y < last_h; y++) {
        for (unsigned x = 0; x < last_w; x++) {
            uint32_t p = last_pixels[(size_t)y * last_w + x];
            row[x * 3 + 0] = (uint8_t)(p >> 16);
            row[x * 3 + 1] = (uint8_t)(p >> 8);
            row[x * 3 + 2] = (uint8_t)p;
        }
        fwrite(row.data(), 1, row.size(), fp);
    }
    fclose(fp);
}

// retro_run returns while the core's emulation thread already runs the next
// frame, and the core takes key events from its queue every emulated
// millisecond. A key queued now would land at a moment that depends on the
// host's speed. So wait until every other thread of the process sleeps: in
// lock-step the emulation thread only sleeps when it waits for the next
// retro_run at the end of its frame (no MIDI, no voodoo threads here).
void wait_for_emulation_thread(void) {
    const pid_t self = gettid();
    for (int tries = 0; tries < 200000; tries++) {
        bool idle = true;
        DIR *dir = opendir("/proc/self/task");
        if (!dir) return;
        while (struct dirent *e = readdir(dir)) {
            pid_t tid = (pid_t)atoi(e->d_name);
            if (tid <= 0 || tid == self) continue;
            char path[64], stat[512];
            snprintf(path, sizeof(path), "/proc/self/task/%d/stat", (int)tid);
            FILE *fp = fopen(path, "r");
            if (!fp) continue;
            size_t len = fread(stat, 1, sizeof(stat) - 1, fp);
            fclose(fp);
            stat[len] = 0;
            const char *paren = strrchr(stat, ')');
            if (paren && paren[1] == ' ' && paren[2] != 'S') idle = false;
        }
        closedir(dir);
        if (idle) return;
        usleep(20);
    }
    fprintf(stderr, "warning: the emulation thread did not go idle\n");
}

// CPU time of the threads other than this one (the emulation thread), in
// seconds: the cost of emulating, without the time this thread waits.
double emulation_cpu_seconds(void) {
    const pid_t self = gettid();
    double total = 0;
    DIR *dir = opendir("/proc/self/task");
    if (!dir) return 0;
    while (struct dirent *e = readdir(dir)) {
        pid_t tid = (pid_t)atoi(e->d_name);
        if (tid <= 0 || tid == self) continue;
        char path[64], stat[1024];
        snprintf(path, sizeof(path), "/proc/self/task/%d/stat", (int)tid);
        FILE *fp = fopen(path, "r");
        if (!fp) continue;
        size_t len = fread(stat, 1, sizeof(stat) - 1, fp);
        fclose(fp);
        stat[len] = 0;
        const char *p = strrchr(stat, ')');
        unsigned long utime = 0, stime = 0;
        // After the name: state and 10 more fields, then utime and stime.
        if (p && sscanf(p + 2, "%*c %*d %*d %*d %*d %*d %*u %*u %*u %*u %*u %lu %lu", &utime, &stime) == 2)
            total += (double)(utime + stime) / sysconf(_SC_CLK_TCK);
    }
    closedir(dir);
    return total;
}

int remove_entry(const char *path, const struct stat *, int, struct FTW *) { return remove(path); }

double now_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec + ts.tv_nsec / 1e9;
}

void usage(void) {
    fprintf(stderr, "usage: harness [-n frames] [-k frame:key[:hold]]... [-s frame]... [-o dir] [-t dir] "
                    "[-O key=value]... [-p frame:seconds]... [-r] [-c frames] [-v] <content>\n");
    exit(2);
}

} // namespace

int main(int argc, char **argv) {
    unsigned frames = 3000;
    int c;
    while ((c = getopt(argc, argv, "n:k:s:o:t:O:p:rc:v")) != -1) {
        switch (c) {
        case 'n': frames = (unsigned)atoi(optarg); break;
        case 'k': {
            char buf[64];
            snprintf(buf, sizeof(buf), "%s", optarg);
            char *f = strtok(buf, ":"), *k = strtok(NULL, ":"), *h = strtok(NULL, ":");
            if (!f || !k) usage();
            presses.push_back({(unsigned)atoi(f), h ? (unsigned)atoi(h) : 3u, key_by_name(k)});
            break;
        }
        case 's': shots.push_back((unsigned)atoi(optarg)); break;
        case 'o': out_dir = optarg; break;
        case 't': tmp_parent = optarg; break;
        case 'O': {
            const char *eq = strchr(optarg, '=');
            if (!eq) usage();
            std::string key(optarg, eq - optarg), value(eq + 1);
            bool found = false;
            for (Option &o : options)
                if (o.key == key) o.value = value, found = true;
            if (!found) options.push_back({key, value});
            break;
        }
        case 'p': {
            unsigned f = 0, secs = 0;
            if (sscanf(optarg, "%u:%u", &f, &secs) != 2) usage();
            pauses.push_back({f, secs});
            break;
        }
        case 'r': real_time = true; break;
        case 'c': cycles_every = (unsigned)atoi(optarg); break;
        case 'v': verbose = true; break;
        default: usage();
        }
    }
    if (optind != argc - 1) usage();
    const char *content = argv[optind];

    // Same local time on every run and every machine.
    setenv("TZ", "UTC0", 1);
    tzset();

    // A fresh, empty system and save folder: the core writes the game's
    // changed files there (<name>.pure.zip), and a second run must not see
    // the first run's files.
    std::string tmpl = tmp_parent + "/dbp-run.XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back(0);
    if (!mkdtemp(buf.data())) {
        perror("mkdtemp");
        return 1;
    }
    run_dir = buf.data();

    std::string hash_path = out_dir + "/hashes.txt";
    FILE *hashes = fopen(hash_path.c_str(), "w");
    if (!hashes) {
        perror(hash_path.c_str());
        return 1;
    }

    retro_set_environment(environment);
    retro_set_video_refresh(video_refresh);
    retro_set_audio_sample(audio_sample);
    retro_set_audio_sample_batch(audio_batch);
    retro_set_input_poll(input_poll);
    retro_set_input_state(input_state);
#ifdef HARNESS_RAW8
    dbp_raw8_enabled = true;
#endif
    retro_init();

    struct retro_game_info info = {};
    info.path = content;
    if (!retro_load_game(&info)) {
        fprintf(stderr, "retro_load_game failed for %s\n", content);
        return 1;
    }
    struct retro_system_av_info av;
    retro_get_system_av_info(&av);
    fprintf(stderr, "content %s: %ux%u at %.3f fps, audio %.0f Hz\n", content, av.geometry.base_width,
            av.geometry.base_height, av.timing.fps, av.timing.sample_rate);

    unsigned paging_frames = 0;
    double start = now_seconds();
    double next_frame = start, stood_still = 0;
    for (frame = 0; frame < frames; frame++) {
        for (const Pause &p : pauses) {
            if (p.frame == frame) {
                // The frontend does not call retro_run: the emulation thread
                // ends the frame it is in and waits.
                fprintf(stderr, "frame %u: standing still for %u s, cycles %d\n", frame, p.seconds, (int)CPU_CycleMax);
                sleep(p.seconds);
                stood_still += p.seconds;
                next_frame = now_seconds();
            }
        }
        if (real_time) {
            const double now = now_seconds();
            if (next_frame > now) usleep((useconds_t)((next_frame - now) * 1e6));
            next_frame += 1.0 / av.timing.fps;
            if (next_frame < now) next_frame = now; // behind: do not run to catch up
        }
        if (cycles_every && frame % cycles_every == 0)
            fprintf(stderr, "frame %u at %.2f s: cycles %d\n", frame, now_seconds() - start - stood_still,
                    (int)CPU_CycleMax);
        wait_for_emulation_thread();
        // The emulation thread is at the end of its frame: reading the core
        // and queueing keys now is the same on every run.
        if (PAGING_Enabled()) paging_frames++;
        apply_keys();
        frame_new = false;
        retro_run();
        fprintf(hashes, "%u %ux%u %016llx%s\n", frame, frame_w, frame_h, (unsigned long long)frame_hash,
                frame_new ? "" : " none");
        for (unsigned s : shots)
            if (s == frame && !last_pixels.empty()) write_ppm(frame);
    }
    double secs = now_seconds() - start - stood_still;
    fprintf(hashes, "audio %llu frames %016llx\n", (unsigned long long)audio_frames,
            (unsigned long long)audio_hash);
    fclose(hashes);

    double emu = emulation_cpu_seconds();
    fprintf(stderr, "%u frames in %.2f s (%.1f frames/s, %.2f ms/frame)\n", frames, secs, frames / secs,
            secs * 1000.0 / frames);
    fprintf(stderr, "emulation thread: %.2f s of CPU (%.3f ms/frame)\n", emu, emu * 1000.0 / frames);
#ifdef HARNESS_RAW8
    fprintf(stderr, "raw8: %u frames came as 8-bit\n", raw8_frames);
#endif
    fprintf(stderr, "paging on in %u of %u frames\n", paging_frames, frames);
    if (&dbp_tlb_claims && &dbp_tlb_evictions)
        fprintf(stderr, "tlb: %u claims, %u evictions\n", dbp_tlb_claims, dbp_tlb_evictions);
    if (getenv("TLB_DUMP") && &dbp_tlb_slots) {
        std::map<uint32_t, unsigned> mb;
        for (const HarnessTLBSlot &t : dbp_tlb_slots)
            if (t.tag != 0xFFFFFFFFu) mb[t.tag >> 8]++;
        for (const auto &m : mb) fprintf(stderr, "tlb page MB %4u: %u pages\n", m.first, m.second);
    }

    retro_unload_game();
    retro_deinit();
    nftw(run_dir.c_str(), remove_entry, 16, FTW_DEPTH | FTW_PHYS);
    return 0;
}
