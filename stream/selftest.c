#include "selftest.h"

#include "stream_avcap.h"
#include "stream_gw.h"
#include "stream_log.h"
#include "version.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define SELFTEST_ROOT "/data/discord-ng/selftest"
#define VOICE_WAIT_S  300
#define GAME_WAIT_S   180
#define LIVE_WAIT_S   60
#define SNAP_WAIT_S   15

typedef struct {
    uint32_t w, h, fps, bps;
} run_cfg_t;

static pthread_mutex_t g_mtx = PTHREAD_MUTEX_INITIALIZER;
static int g_running;
static char g_dir[256];
static char g_phase[32] = "idle";
static char g_report[4096];

static const char *state_name(stream_state_t s) {
    switch (s) {
        case STREAM_STATE_IDLE:       return "idle";
        case STREAM_STATE_CONNECTING: return "connecting";
        case STREAM_STATE_LIVE:       return "live";
        case STREAM_STATE_STOPPING:   return "stopping";
        case STREAM_STATE_ERROR:      return "error";
        default:                      return "unknown";
    }
}

static void json_escape(const char *in, char *out, size_t cap) {
    size_t o = 0;
    if (!cap) return;
    for (const char *p = in; *p && o + 2 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { out[o++] = '\\'; out[o++] = (char)c; }
        else if (c < 0x20)          { out[o++] = ' '; }
        else                         out[o++] = (char)c;
    }
    out[o] = '\0';
}

static void set_phase(const char *p) {
    pthread_mutex_lock(&g_mtx);
    snprintf(g_phase, sizeof(g_phase), "%s", p);
    pthread_mutex_unlock(&g_mtx);
}

static void sample(FILE *sf, time_t t0, const char *phase, const stream_status_t *st) {
    char err[160];
    json_escape(st->last_error, err, sizeof(err));
    fprintf(sf,
            "{\"t\":%ld,\"phase\":\"%s\",\"state\":\"%s\",\"in_voice\":%d,"
            "\"frames\":%llu,\"keyframes\":%llu,\"audio\":%llu,\"pcm_peak\":%.4f,"
            "\"error\":\"%s\"}\n",
            (long)(time(NULL) - t0), phase, state_name(st->state), st->in_voice,
            (unsigned long long)st->video_frames, (unsigned long long)st->video_keyframes,
            (unsigned long long)st->audio_packets, st->pcm_peak, err);
    fflush(sf);
}

static int wait_file(const char *path, int seconds) {
    for (int i = 0; i < seconds * 5; i++) {
        struct stat st;
        if (stat(path, &st) == 0 && st.st_size > 1000) return (int)st.st_size;
        usleep(200 * 1000);
    }
    return 0;
}

static void copy_log_tail(const char *dir) {
    FILE *in = fopen(DNG_LOG_PATH, "rb");
    if (!in) return;
    fseek(in, 0, SEEK_END);
    long sz = ftell(in);
    long start = sz > (1024 * 1024) ? sz - (1024 * 1024) : 0;
    fseek(in, start, SEEK_SET);
    char path[320];
    snprintf(path, sizeof(path), "%s/log.txt", dir);
    FILE *out = fopen(path, "wb");
    if (out) {
        char buf[16384];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), in)) > 0) fwrite(buf, 1, n, out);
        fclose(out);
    }
    fclose(in);
}

static void write_report(const char *dir, int started_by_us, const stream_status_t *st,
                         uint64_t max_peak_x10000, int f1, int f2,
                         int c_voice, int c_game, int c_frames, int c_kf, int c_snap,
                         int c_audio, int c_pcm, int c_err, const char *error) {
    int passed = c_voice && c_game && c_frames && c_kf && c_snap && c_audio && c_pcm && c_err;
    char esc[200];
    json_escape(error, esc, sizeof(esc));

    char json[2048];
    snprintf(json, sizeof(json),
        "{\"passed\":%d,\"phase\":\"done\",\"dir\":\"%s\",\"build\":\"%s\","
        "\"started_by_us\":%d,\"frames\":%llu,\"keyframes\":%llu,"
        "\"audio_packets\":%llu,\"pcm_peak\":%.4f,"
        "\"frame_1_bytes\":%d,\"frame_2_bytes\":%d,\"state\":\"%s\",\"error\":\"%s\","
        "\"checks\":{\"in_voice\":%d,\"game\":%d,\"frames\":%d,\"keyframes\":%d,"
        "\"frames_captured\":%d,\"audio_packets\":%d,\"audio_not_silent\":%d,"
        "\"no_error\":%d}}",
        passed, dir, DNG_BUILD_ID, started_by_us,
        (unsigned long long)st->video_frames, (unsigned long long)st->video_keyframes,
        (unsigned long long)st->audio_packets, (double)max_peak_x10000 / 10000.0,
        f1, f2, state_name(st->state), esc,
        c_voice, c_game, c_frames, c_kf, c_snap, c_audio, c_pcm, c_err);

    char path[320];
    snprintf(path, sizeof(path), "%s/report.json", dir);
    FILE *f = fopen(path, "wb");
    if (f) { fputs(json, f); fputc('\n', f); fclose(f); }

    snprintf(path, sizeof(path), "%s/report.txt", dir);
    f = fopen(path, "wb");
    if (f) {
        fprintf(f, "ps5-discord-ng self-test\n");
        fprintf(f, "dir:     %s\n", dir);
        fprintf(f, "build:   %s\n", DNG_BUILD_ID);
        fprintf(f, "state:   %s\n", state_name(st->state));
        fprintf(f, "result:  %s\n\n", passed ? "PASS" : "FAIL");
        fprintf(f, "checks:\n");
        fprintf(f, " [%c] in a Discord voice channel\n", c_voice ? 'x' : ' ');
        fprintf(f, " [%c] active game detected\n", c_game ? 'x' : ' ');
        fprintf(f, " [%c] video frames >= 10 (%llu)\n", c_frames ? 'x' : ' ',
                (unsigned long long)st->video_frames);
        fprintf(f, " [%c] keyframes >= 1 (%llu)\n", c_kf ? 'x' : ' ',
                (unsigned long long)st->video_keyframes);
        fprintf(f, " [%c] two IDR keyframes captured (%d / %d bytes)\n",
                c_snap ? 'x' : ' ', f1, f2);
        fprintf(f, " [%c] audio packets >= 10 (%llu)\n", c_audio ? 'x' : ' ',
                (unsigned long long)st->audio_packets);
        fprintf(f, " [%c] audio not silent (peak %.4f)\n", c_pcm ? 'x' : ' ',
                (double)max_peak_x10000 / 10000.0);
        fprintf(f, " [%c] no stream error\n", c_err ? 'x' : ' ');
        if (error[0]) fprintf(f, "\nerror: %s\n", error);
        fprintf(f, "\nDecode frame_1.h264 / frame_2.h264 on a host to verify the picture.\n");
        fclose(f);
    }

    pthread_mutex_lock(&g_mtx);
    snprintf(g_report, sizeof(g_report), "%s", json);
    pthread_mutex_unlock(&g_mtx);
}

static void *selftest_thread(void *arg) {
    run_cfg_t *cfg = (run_cfg_t *)arg;
    stream_status_t st;
    memset(&st, 0, sizeof(st));

    char dir[256];
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    gmtime_r(&ts.tv_sec, &tm);
    char stamp[64];
    strftime(stamp, sizeof(stamp), "%Y%m%dT%H%M%SZ", &tm);
    mkdir(SELFTEST_ROOT, 0777);
    snprintf(dir, sizeof(dir), SELFTEST_ROOT "/%s", stamp);
    if (mkdir(dir, 0777) != 0 && errno != EEXIST) {
        set_phase("failed");
        pthread_mutex_lock(&g_mtx);
        g_running = 0;
        pthread_mutex_unlock(&g_mtx);
        free(cfg);
        return NULL;
    }
    pthread_mutex_lock(&g_mtx);
    snprintf(g_dir, sizeof(g_dir), "%s", dir);
    g_report[0] = '\0';
    pthread_mutex_unlock(&g_mtx);

    char spath[320];
    snprintf(spath, sizeof(spath), "%s/status.jsonl", dir);
    FILE *sf = fopen(spath, "wb");
    time_t t0 = time(NULL);

    const char *error = "";
    int started_by_us = 0;
    int f1 = 0, f2 = 0;
    uint64_t max_peak = 0;

    /* 1. Wait for a voice channel (payload restart / user join can take a while). */
    set_phase("waiting_voice");
    for (;;) {
        stream_gw_get_status(&st);
        if (sf) sample(sf, t0, "waiting_voice", &st);
        if (st.in_voice) break;
        if (time(NULL) - t0 > VOICE_WAIT_S) {
            error = "timed out waiting for a Discord voice channel";
            goto finish;
        }
        sleep(1);
    }

    /* 2. Wait for an actual game (Home captures black by design). */
    set_phase("waiting_game");
    time_t tg = time(NULL);
    for (;;) {
        stream_gw_get_status(&st);
        if (sf) sample(sf, t0, "waiting_game", &st);
        if (st.game_title[0]) break;
        if (time(NULL) - tg > GAME_WAIT_S) {
            error = "timed out waiting for an active game";
            goto finish;
        }
        sleep(1);
    }

    /* 3. Start Go Live unless the user already started it (native button). */
    set_phase("starting");
    int was_live = (st.state == STREAM_STATE_LIVE || st.state == STREAM_STATE_CONNECTING);
    started_by_us = !was_live;
    if (was_live) {
        slog("[selftest] using the already-running live session\n");
    } else if (stream_gw_request_start(cfg->w, cfg->h, cfg->fps, cfg->bps) != 0) {
        error = "start request rejected (not in voice / gateway not ready)";
        goto finish;
    }

    /* 4. Wait for the encoder to produce frames and a keyframe. */
    set_phase("streaming");
    time_t tl = time(NULL);
    for (;;) {
        stream_gw_get_status(&st);
        if (st.pcm_peak > max_peak) max_peak = (uint64_t)(st.pcm_peak * 10000.0f);
        if (sf) sample(sf, t0, "streaming", &st);
        if (st.state == STREAM_STATE_ERROR) {
            error = "stream entered the error state";
            break;
        }
        if (st.video_frames >= 10 && st.video_keyframes >= 1) break;
        if (time(NULL) - tl > LIVE_WAIT_S) {
            error = "timed out waiting for encoded frames";
            break;
        }
        sleep(1);
    }

    if (!error[0]) {
        /* Give the Opus pump a moment to deliver packets before measuring. */
        time_t ta = time(NULL);
        while (st.audio_packets < 10 && time(NULL) - ta < 5) {
            sleep(1);
            stream_gw_get_status(&st);
            if (st.pcm_peak > max_peak) max_peak = (uint64_t)(st.pcm_peak * 10000.0f);
            if (sf) sample(sf, t0, "streaming", &st);
        }
        /* 5. Two IDRs a couple of seconds apart. */
        set_phase("snapshots");
        char p1[320], p2[320];
        snprintf(p1, sizeof(p1), "%s/frame_1.h264", dir);
        snprintf(p2, sizeof(p2), "%s/frame_2.h264", dir);
        stream_avcap_request_snapshot(p1);
        stream_gw_request_keyframe();
        f1 = wait_file(p1, SNAP_WAIT_S);
        usleep(2500 * 1000);
        stream_avcap_request_snapshot(p2);
        stream_gw_request_keyframe();
        f2 = wait_file(p2, SNAP_WAIT_S);
        if (!f1 || !f2) error = "one or more IDR snapshots were not captured";
    }

finish:
    stream_gw_get_status(&st);
    if (st.pcm_peak > max_peak) max_peak = (uint64_t)(st.pcm_peak * 10000.0f);
    if (sf) sample(sf, t0, "done", &st);
    if (sf) fclose(sf);

    if (started_by_us) {
        set_phase("stopping");
        stream_gw_request_stop();
    }

    int c_voice  = st.in_voice;
    int c_game   = st.game_title[0] != 0;
    int c_frames = st.video_frames >= 10;
    int c_kf     = st.video_keyframes >= 1;
    int c_snap   = f1 > 1000 && f2 > 1000;
    int c_audio  = st.audio_packets >= 10;
    int c_pcm    = max_peak > 20; /* 0.0020 */
    int c_err    = st.state != STREAM_STATE_ERROR && !error[0];

    write_report(dir, started_by_us, &st, max_peak, f1, f2,
                 c_voice, c_game, c_frames, c_kf, c_snap, c_audio, c_pcm, c_err, error);
    copy_log_tail(dir);
    set_phase("done");

    slog("[selftest] %s -> %s\n",
         c_voice && c_game && c_frames && c_kf && c_snap && c_audio && c_pcm && c_err
             ? "PASS" : "FAIL", dir);

    pthread_mutex_lock(&g_mtx);
    g_running = 0;
    pthread_mutex_unlock(&g_mtx);
    free(cfg);
    return NULL;
}

int stream_selftest_start(uint32_t width, uint32_t height, uint32_t fps, uint32_t bps) {
    pthread_mutex_lock(&g_mtx);
    if (g_running) {
        pthread_mutex_unlock(&g_mtx);
        return -1;
    }
    g_running = 1;
    g_report[0] = '\0';
    snprintf(g_phase, sizeof(g_phase), "starting");
    pthread_mutex_unlock(&g_mtx);

    run_cfg_t *cfg = (run_cfg_t *)malloc(sizeof(*cfg));
    if (!cfg) {
        pthread_mutex_lock(&g_mtx);
        g_running = 0;
        pthread_mutex_unlock(&g_mtx);
        return -1;
    }
    cfg->w = width ? width : 1920;
    cfg->h = height ? height : 1080;
    cfg->fps = fps ? fps : 60;
    cfg->bps = bps ? bps : 10000000;

    pthread_t th;
    if (pthread_create(&th, NULL, selftest_thread, cfg) != 0) {
        free(cfg);
        pthread_mutex_lock(&g_mtx);
        g_running = 0;
        pthread_mutex_unlock(&g_mtx);
        return -1;
    }
    pthread_detach(th);
    slog("[selftest] started\n");
    return 0;
}

int stream_selftest_status_json(char *out, size_t cap) {
    if (!out || !cap) return -1;
    pthread_mutex_lock(&g_mtx);
    int n = snprintf(out, cap,
        "{\"running\":%s,\"phase\":\"%s\",\"dir\":\"%s\",\"report\":%s}",
        g_running ? "true" : "false", g_phase, g_dir,
        g_report[0] ? g_report : "null");
    pthread_mutex_unlock(&g_mtx);
    return n;
}

int stream_selftest_file_path(const char *name, char *out, size_t cap) {
    if (!name || !out || !cap) return -1;
    size_t len = strlen(name);
    if (len == 0 || len > 64) return -1;
    for (size_t i = 0; i < len; i++) {
        char c = name[i];
        int ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                 (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) return -1;
    }
    if (strstr(name, "..")) return -1;
    pthread_mutex_lock(&g_mtx);
    int rc = 0;
    if (!g_dir[0] || snprintf(out, cap, "%s/%s", g_dir, name) >= (int)cap) rc = -1;
    pthread_mutex_unlock(&g_mtx);
    return rc;
}
