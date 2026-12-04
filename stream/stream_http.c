#include "stream_http.h"
#include "selftest.h"
#include "stream_avcap.h"
#include "stream_gw.h"
#include "stream_log.h"
#include "version.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static const char *state_str(stream_state_t s) {
    switch (s) {
        case STREAM_STATE_IDLE:       return "idle";
        case STREAM_STATE_CONNECTING: return "connecting";
        case STREAM_STATE_LIVE:       return "live";
        case STREAM_STATE_STOPPING:   return "stopping";
        case STREAM_STATE_ERROR:      return "error";
        default:                      return "unknown";
    }
}

static const char INDEX_HTML[] =
"<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'>"
"<meta name='viewport' content='width=device-width,initial-scale=1'>"
"<title>PS5 Discord Go Live</title>"
"<style>"
"*{box-sizing:border-box;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,sans-serif}"
"body{margin:0;background:#1e1f22;color:#dbdee1;display:flex;justify-content:center;padding:20px}"
".card{width:100%;max-width:540px;background:#2b2d31;border-radius:12px;padding:22px;box-shadow:0 8px 24px rgba(0,0,0,.35)}"
"h1{margin:0 0 6px;font-size:20px;color:#fff;display:flex;align-items:center;gap:10px}"
".pill{font-size:12px;padding:3px 9px;border-radius:99px;font-weight:700;text-transform:uppercase}"
".p-idle{background:#4e5058;color:#dbdee1}.p-connecting{background:#f0b232;color:#111}"
".p-live{background:#da373c;color:#fff}.p-paused{background:#5865f2;color:#fff}.p-error{background:#ed4245;color:#fff}"
".sub{color:#949ba4;font-size:13px;margin-bottom:18px}"
".row{display:flex;justify-content:space-between;padding:8px 0;border-bottom:1px solid #383a40;font-size:14px}"
".row b{color:#fff}"
".grid{display:grid;grid-template-columns:1fr 1fr;gap:10px;margin:16px 0}"
".stat{background:#1e1f22;border-radius:8px;padding:10px 12px}"
".stat .k{font-size:11px;color:#949ba4;text-transform:uppercase}.stat .v{font-size:18px;font-weight:700;color:#fff;margin-top:2px}"
"select{width:100%;padding:10px;border-radius:8px;border:1px solid #3f4147;background:#1e1f22;color:#fff;font-size:14px;margin-bottom:12px}"
".btns{display:flex;gap:10px}"
"button{flex:1;padding:12px;border:0;border-radius:8px;font-size:15px;font-weight:700;cursor:pointer}"
".b-go{background:#5865f2;color:#fff}.b-go:disabled{opacity:.45;cursor:not-allowed}"
".b-stop{background:#da373c;color:#fff}"
".b-test{background:#23a559;color:#fff;flex:0.9;font-size:13px}"
".err{margin-top:12px;padding:10px;border-radius:8px;background:rgba(237,66,69,.15);color:#ff8a8d;font-size:13px;display:none}"
"</style></head><body><div class='card'>"
"<h1>PS5 Discord Go Live <span id='pill' class='pill p-idle'>IDLE</span></h1>"
"<div class='sub'>Native HW H.264 (Avcap2) + Opus + DAVE E2EE</div>"
"<div class='row'><span>Account</span><b id='user'>...</b></div>"
"<div class='row'><span>Voice Channel</span><b id='voice'>Not in voice</b></div>"
"<div class='row'><span>DAVE E2EE</span><b id='dave'>-</b></div>"
"<div class='row'><span>Viewers</span><b id='viewers'>0</b></div>"
"<div class='grid'>"
"<div class='stat'><div class='k'>Video FPS</div><div class='v' id='fps'>0</div></div>"
"<div class='stat'><div class='k'>Video Bitrate</div><div class='v' id='kbps'>0 kbps</div></div>"
"<div class='stat'><div class='k'>Frames / Keyframes</div><div class='v' id='frames'>0 / 0</div></div>"
"<div class='stat'><div class='k'>Audio Packets</div><div class='v' id='audio'>0</div></div>"
"</div>"
"<select id='preset'>"
"<option value='1280x720x30x5000000'>720p 30 fps (5 Mbps)</option>"
"<option value='1280x720x60x8000000'>720p 60 fps (8 Mbps)</option>"
"<option value='1920x1080x30x8000000'>1080p 30 fps (8 Mbps)</option>"
"<option value='1920x1080x60x10000000' selected>1080p 60 fps (10 Mbps — Recommended)</option>"
"</select>"
"<div class='btns'>"
"<button id='btnGo' class='b-go' onclick='startStream()'>Go Live</button>"
"<button id='btnStop' class='b-stop' onclick='stopStream()'>Stop</button>"
"<button class='b-test' onclick='runTest()'>Self-test</button>"
"</div>"
"<div id='test' class='sub' style='margin:14px 0 0'>Self-test: idle</div>"
"<div id='err' class='err'></div>"
"<div style='margin-top:16px;display:flex;justify-content:space-between;align-items:center;font-size:12px;color:#72767d'>"
"<span>ps5-discord-ng " DNG_VERSION_FULL "</span>"
"<a href='/api/log' style='color:#00a8fc;text-decoration:none'>Download discord-ng.log</a>"
" · <a href='/api/hbc' style='color:#00a8fc;text-decoration:none'>HBC captures</a>"
"</div>"
"</div><script>"
"async function refresh(){"
"try{const r=await fetch('/api/status');const s=await r.json();"
"const p=document.getElementById('pill');const st=(s.state==='live'&&s.paused)?'paused':s.state;p.textContent=st.toUpperCase();p.className='pill p-'+st;"
"document.getElementById('user').textContent=s.gw_connected?(s.username+' ('+s.user_id+')'):'Connecting...';"
"document.getElementById('voice').textContent=s.in_voice?('Connected ('+s.channel_id+')'):'Not in a voice channel';"
"document.getElementById('dave').textContent=s.dave_version>0?('ACTIVE (v'+s.dave_version+')'):(s.state==='live'?'Passthrough':'-');"
"document.getElementById('viewers').textContent=s.viewer_count;"
"document.getElementById('fps').textContent=s.live_fps+' fps';"
"document.getElementById('kbps').textContent=s.live_video_kbps+' kbps';"
"document.getElementById('frames').textContent=s.video_frames+' / '+s.video_keyframes;"
"document.getElementById('audio').textContent=s.audio_packets;"
"document.getElementById('btnGo').disabled=(!s.in_voice || s.state==='live' || s.state==='connecting');"
"document.getElementById('btnStop').disabled=(s.state!=='live' && s.state!=='connecting');"
"const e=document.getElementById('err');if(s.last_error){e.textContent=s.last_error;e.style.display='block';}else{e.style.display='none';}"
"}catch(x){}}"
"async function startStream(){"
"const [w,h,f,b]=document.getElementById('preset').value.split('x');"
"await fetch('/api/start?w='+w+'&h='+h+'&fps='+f+'&bps='+b,{method:'POST'});refresh();}"
"async function stopStream(){await fetch('/api/stop',{method:'POST'});refresh();}"
"async function runTest(){"
"const [w,h,f,b]=document.getElementById('preset').value.split('x');"
"const r=await fetch('/api/selftest?w='+w+'&h='+h+'&fps='+f+'&bps='+b,{method:'POST'});"
"const j=await r.json();const e=document.getElementById('test');"
"if(!j.ok){e.textContent='Self-test: '+(j.error||'failed');return;}"
"e.textContent='Self-test: starting...';pollTest();}"
"async function pollTest(){"
"try{const r=await fetch('/api/selftest');const j=await r.json();const e=document.getElementById('test');"
"let s='Self-test: '+j.phase;if(j.report){s+=' — '+(j.report.passed?'PASS':'FAIL');}e.textContent=s;"
"if(j.running){setTimeout(pollTest,2000);}"
"else if(j.dir){e.innerHTML=s+\" · <a style='color:#00a8fc' href='/api/selftest/report'>report</a> · <a style='color:#00a8fc' href='/api/selftest/file?name=report.json'>json</a> · <a style='color:#00a8fc' href='/api/selftest/file?name=frame_1.h264'>frame 1</a> · <a style='color:#00a8fc' href='/api/selftest/file?name=frame_2.h264'>frame 2</a>\";}"
"}catch(x){}}"
"setInterval(refresh,1500);refresh();pollTest();"
"</script></body></html>";

static void send_http(int fd, int code, const char *ctype, const char *body, size_t blen) {
    char hdr[320];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        "Connection: close\r\n\r\n",
        code, code == 200 ? "OK" : (code == 204 ? "No Content" : "Bad Request"), ctype, blen);
    send(fd, hdr, (size_t)hlen, 0);
    if (blen > 0) send(fd, body, blen, 0);
}

static void send_file(int fd, const char *ctype, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        send_http(fd, 404, "text/plain", "Not captured yet.\n", 19);
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        send_http(fd, 404, "text/plain", "Empty.\n", 7);
        return;
    }
    char hdr[320];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %ld\r\n"
        "Cache-Control: no-store\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "Connection: close\r\n\r\n", ctype, sz);
    send(fd, hdr, (size_t)hlen, 0);
    char buf[16384];
    size_t got;
    while ((got = fread(buf, 1, sizeof(buf), f)) > 0) {
        size_t sent = 0;
        while (sent < got) {
            ssize_t w = send(fd, buf + sent, got - sent, 0);
            if (w <= 0) { fclose(f); return; }
            sent += (size_t)w;
        }
    }
    fclose(f);
}

/* Present while main.c's watcher knows the running SceShellUI serves the
 * patched action-cards bundle (i.e. the native Go Live button is injected). */
#define UI_READY_PATH "/data/discord-ng/ui-ready"

/* SceShellUI's pid is written to the state file by main.c. Reading it here keeps
 * this module independent of main.c's globals. */
static pid_t shell_pid_from_state(void) {
    FILE *f = fopen("/data/discord-ng/state.txt", "r");
    if (!f) return -1;
    char line[128];
    pid_t pid = -1;
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "shell_pid=%d", &pid) == 1) break;
    }
    fclose(f);
    return pid;
}

static int g_preset_idx = 3; /* default: 3 = 1080p60 */
static const struct { uint32_t w, h, fps, bps; } G_PRESETS[4] = {
    { 1280,  720, 30,  5000000 },
    { 1280,  720, 60,  8000000 },
    { 1920, 1080, 30,  8000000 },
    { 1920, 1080, 60, 10000000 },
};

static uint32_t parse_qparam(const char *path, const char *key, uint32_t def) {
    char pat[32];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char *p = strstr(path, pat);
    if (!p) return def;
    p += strlen(pat);
    char *end = NULL;
    uint32_t v = (uint32_t)strtoul(p, &end, 10);
    return (end != p) ? v : def;
}

static void parse_qstr(const char *path, const char *key, char *out, size_t cap) {
    out[0] = '\0';
    char pat[32];
    snprintf(pat, sizeof(pat), "%s=", key);
    const char *p = strstr(path, pat);
    if (!p) return;
    p += strlen(pat);
    size_t o = 0;
    while (*p && *p != '&' && o + 1 < cap) out[o++] = *p++;
    out[o] = '\0';
}

static void handle_client(int cfd) {
    char req[2048];
    struct timeval tv = { .tv_sec = 2, .tv_usec = 0 };
    setsockopt(cfd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    ssize_t n = recv(cfd, req, sizeof(req) - 1, 0);
    if (n <= 0) { close(cfd); return; }
    req[n] = '\0';

    char method[16] = {0}, path[256] = {0};
    sscanf(req, "%15s %255s", method, path);

    if (strcmp(method, "OPTIONS") == 0) {
        send_http(cfd, 204, "text/plain", "", 0);
    } else if (strcmp(path, "/") == 0 || strncmp(path, "/index", 6) == 0) {
        send_http(cfd, 200, "text/html; charset=utf-8", INDEX_HTML, sizeof(INDEX_HTML) - 1);
    } else if (strcmp(path, "/api/log") == 0) {
        FILE *lf = fopen(DNG_LOG_PATH, "rb");
        if (!lf) {
            send_http(cfd, 404, "text/plain", "Log file not found.\n", 20);
        } else {
            fseek(lf, 0, SEEK_END);
            long sz = ftell(lf);
            if (sz < 0) sz = 0;
            if (sz > 2 * 1024 * 1024) { fseek(lf, sz - 2 * 1024 * 1024, SEEK_SET); sz = 2 * 1024 * 1024; }
            else fseek(lf, 0, SEEK_SET);
            char *lbuf = (char *)malloc((size_t)sz + 1);
            if (lbuf) {
                size_t got = fread(lbuf, 1, (size_t)sz, lf);
                char hdr[320];
                int hlen = snprintf(hdr, sizeof(hdr),
                    "HTTP/1.1 200 OK\r\n"
                    "Content-Type: text/plain; charset=utf-8\r\n"
                    "Content-Disposition: attachment; filename=\"discord-ng.log\"\r\n"
                    "Content-Length: %zu\r\n"
                    "Access-Control-Allow-Origin: *\r\n"
                    "Connection: close\r\n\r\n", got);
                send(cfd, hdr, (size_t)hlen, 0);
                size_t sent = 0;
                while (sent < got) {
                    ssize_t w = send(cfd, lbuf + sent, got - sent, 0);
                    if (w <= 0) break;
                    sent += (size_t)w;
                }
                free(lbuf);
            }
            fclose(lf);
        }
    } else if (strcmp(path, "/api/snapshot.h264") == 0) {
        send_file(cfd, "video/h264", "/data/discord-ng/snapshot.h264");
    } else if (strcmp(path, "/api/snapshot") == 0) {
        unlink("/data/discord-ng/snapshot.h264"); /* stale frame must not be served */
        stream_avcap_request_snapshot("/data/discord-ng/snapshot.h264");
        stream_gw_request_keyframe();
        send_http(cfd, 200, "application/json", "{\"ok\":true}", 11);
    } else if (strcmp(path, "/api/status") == 0) {
        stream_status_t st;
        stream_gw_get_status(&st);
        char json_buf[1536];
        int jlen = snprintf(json_buf, sizeof(json_buf),
            "{\"version\":\"%s\",\"build\":\"%s\",\"gw_connected\":%s,\"username\":\"%s\",\"user_id\":\"%s\","
            "\"guild_id\":\"%s\",\"channel_id\":\"%s\",\"in_voice\":%s,"
            "\"game_title_id\":\"%s\",\"game_title\":\"%s\","
            "\"state\":\"%s\",\"paused\":%s,\"preset\":%d,\"last_error\":\"%s\","
            "\"width\":%u,\"height\":%u,\"fps\":%u,\"bitrate\":%u,"
            "\"dave_version\":%u,\"viewer_count\":%u,"
            "\"video_frames\":%llu,\"video_keyframes\":%llu,\"video_bytes\":%llu,"
            "\"audio_packets\":%llu,\"audio_bytes\":%llu,"
            "\"live_video_kbps\":%u,\"live_fps\":%u,\"pcm_peak\":%.4f,\"pcm_mean\":%.4f,\"ui_patched\":%s}",
            DNG_VERSION_FULL, DNG_BUILD_ID, st.gw_connected ? "true" : "false", st.username, st.user_id,
            st.guild_id, st.channel_id, st.in_voice ? "true" : "false",
            st.game_title_id, st.game_title,
            state_str(st.state), st.paused ? "true" : "false", g_preset_idx, st.last_error,
            st.width, st.height, st.fps, st.bitrate,
            (unsigned)st.dave_version, st.viewer_count,
            (unsigned long long)st.video_frames,
            (unsigned long long)st.video_keyframes,
            (unsigned long long)st.video_bytes,
            (unsigned long long)st.audio_packets,
            (unsigned long long)st.audio_bytes,
            st.live_video_kbps, st.live_fps, st.pcm_peak, st.pcm_mean,
            access(UI_READY_PATH, F_OK) == 0 ? "true" : "false");
        send_http(cfd, 200, "application/json", json_buf, (size_t)jlen);
    } else if (strncmp(path, "/api/selftest", 13) == 0) {
        const char *q = path + 13;
        if (*q == '\0' || *q == '?') {
            if (strcmp(method, "POST") == 0) {
                uint32_t w   = parse_qparam(path, "w", 1920);
                uint32_t h   = parse_qparam(path, "h", 1080);
                uint32_t fps = parse_qparam(path, "fps", 60);
                uint32_t bps = parse_qparam(path, "bps", 10000000);
                int rc = stream_selftest_start(w, h, fps, bps);
                const char *resp = (rc == 0) ? "{\"ok\":true}"
                                             : "{\"ok\":false,\"error\":\"already running\"}";
                send_http(cfd, rc == 0 ? 200 : 409, "application/json", resp, strlen(resp));
            } else {
                char js[4600];
                int n = stream_selftest_status_json(js, sizeof(js));
                send_http(cfd, 200, "application/json", js, (size_t)n);
            }
        } else if (strncmp(q, "/file", 5) == 0) {
            char name[80], fp[400];
            parse_qstr(path, "name", name, sizeof(name));
            if (stream_selftest_file_path(name, fp, sizeof(fp)) == 0) {
                const char *ct = "text/plain; charset=utf-8";
                if (strstr(name, ".h264")) ct = "video/h264";
                else if (strstr(name, ".json")) ct = "application/json";
                send_file(cfd, ct, fp);
            } else {
                send_http(cfd, 400, "text/plain", "bad file name\n", 14);
            }
        } else if (strncmp(q, "/report", 7) == 0) {
            char fp[400];
            if (stream_selftest_file_path("report.txt", fp, sizeof(fp)) == 0)
                send_file(cfd, "text/plain; charset=utf-8", fp);
            else
                send_http(cfd, 404, "text/plain", "No self-test yet.\n", 19);
        } else {
            send_http(cfd, 404, "text/plain", "Not Found", 9);
        }
    } else if (strcmp(path, "/api/hbc") == 0) {
        DIR *d = opendir("/data/discord-ng/hbc");
        char js[2048];
        size_t n = 0;
        n += (size_t)snprintf(js + n, sizeof(js) - n,
                              "{\"dir\":\"/data/discord-ng/hbc\",\"files\":[");
        int first = 1;
        struct dirent *e;
        if (d) {
            while ((e = readdir(d)) != NULL) {
                size_t nl = strlen(e->d_name);
                if (nl < 4 || strcmp(e->d_name + nl - 4, ".hbc") != 0) continue;
                char fp[256];
                struct stat st;
                snprintf(fp, sizeof(fp), "/data/discord-ng/hbc/%s", e->d_name);
                if (stat(fp, &st) != 0) continue;
                if (n > sizeof(js) - 160) break;
                n += (size_t)snprintf(js + n, sizeof(js) - n,
                                      "%s{\"name\":\"%s\",\"size\":%ld}",
                                      first ? "" : ",", e->d_name, (long)st.st_size);
                first = 0;
            }
            closedir(d);
        }
        n += (size_t)snprintf(js + n, sizeof(js) - n, "]}");
        send_http(cfd, 200, "application/json", js, n);
    } else if (strncmp(path, "/api/hbc/file", 13) == 0) {
        char name[96], fp[256];
        parse_qstr(path, "name", name, sizeof(name));
        int ok = name[0] != '\0' && strstr(name, "..") == NULL;
        for (const char *p = name; ok && *p; p++)
            if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') ||
                  (*p >= '0' && *p <= '9') || *p == '.' || *p == '-' || *p == '_'))
                ok = 0;
        size_t nl = strlen(name);
        if (!ok || nl < 4 || strcmp(name + nl - 4, ".hbc") != 0) {
            send_http(cfd, 400, "text/plain", "bad file name\n", 14);
        } else {
            snprintf(fp, sizeof(fp), "/data/discord-ng/hbc/%s", name);
            send_file(cfd, "application/octet-stream", fp);
        }
    } else if (strncmp(path, "/api/toggle", 11) == 0) {
        stream_status_t st;
        stream_gw_get_status(&st);
        if (st.state == STREAM_STATE_LIVE || st.state == STREAM_STATE_CONNECTING) {
            slog("[http] POST /api/toggle -> stop (state=%s)\n", state_str(st.state));
            stream_gw_request_stop();
            send_http(cfd, 200, "application/json", "{\"ok\":true,\"action\":\"stop\"}", 27);
        } else {
            int p = g_preset_idx;
            if (p < 0 || p > 3) p = 3;
            int rc = stream_gw_request_start(G_PRESETS[p].w, G_PRESETS[p].h,
                                             G_PRESETS[p].fps, G_PRESETS[p].bps);
            slog("[http] POST /api/toggle -> start preset=%d rc=%d in_voice=%d gw=%d\n",
                 p, rc, st.in_voice, st.gw_connected);
            const char *resp = (rc == 0) ? "{\"ok\":true,\"action\":\"start\"}" : "{\"ok\":false}";
            send_http(cfd, 200, "application/json", resp, strlen(resp));
        }
    } else if (strncmp(path, "/api/preset", 11) == 0) {
        int p = (int)parse_qparam(path, "i", 99);
        if (p == 99) p = (g_preset_idx + 1) & 3;
        if (p >= 0 && p <= 3) g_preset_idx = p;
        slog("[http] POST %s -> preset=%d\n", path, g_preset_idx);
        char resp[64];
        int rlen = snprintf(resp, sizeof(resp), "{\"ok\":true,\"preset\":%d}", g_preset_idx);
        send_http(cfd, 200, "application/json", resp, (size_t)rlen);
    } else if (strncmp(path, "/api/start", 10) == 0) {
        uint32_t w   = parse_qparam(path, "w", 1280);
        uint32_t h   = parse_qparam(path, "h", 720);
        uint32_t fps = parse_qparam(path, "fps", 30);
        uint32_t bps = parse_qparam(path, "bps", 5000000);
        int rc = stream_gw_request_start(w, h, fps, bps);
        const char *resp = (rc == 0) ? "{\"ok\":true}" : "{\"ok\":false}";
        send_http(cfd, 200, "application/json", resp, strlen(resp));
    } else if (strncmp(path, "/api/stop", 9) == 0) {
        stream_gw_request_stop();
        send_http(cfd, 200, "application/json", "{\"ok\":true}", 11);
    } else if (strcmp(path, "/api/reload-ui") == 0) {
        /* Force SceShellUI to restart so Hermes re-evaluates NPXS40036 through
         * the hook. This is the no-sign-out-button equivalent; the resident
         * watcher reinstalls the hook on the new pid. */
        pid_t sp = shell_pid_from_state();
        char resp[64];
        if (sp > 0 && kill(sp, SIGKILL) == 0) {
            slog("[http] POST /api/reload-ui -> SIGKILL SceShellUI pid=%d (watcher will reinstall)\n",
                 (int)sp);
            int rlen = snprintf(resp, sizeof(resp), "{\"ok\":true,\"pid\":%d}", (int)sp);
            send_http(cfd, 200, "application/json", resp, (size_t)rlen);
        } else {
            slog("[http] POST /api/reload-ui failed (pid=%d errno=%d)\n", (int)sp, errno);
            send_http(cfd, 503, "application/json", "{\"ok\":false}", 12);
        }
    } else if (strncmp(path, "/api/keyframe", 13) == 0) {
        stream_gw_request_keyframe();
        send_http(cfd, 200, "application/json", "{\"ok\":true}", 11);
    } else {
        send_http(cfd, 404, "text/plain", "Not Found", 9);
    }
    close(cfd);
}

int stream_http_run(uint16_t port, volatile int *stop_flag) {
    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) return -1;
    int one = 1;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
#ifdef SO_REUSEPORT
    setsockopt(sfd, SOL_SOCKET, SO_REUSEPORT, &one, sizeof(one));
#endif

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    int bound = 0;
    for (int attempt = 0; attempt < 15; attempt++) {
        if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            bound = 1;
            break;
        }
        usleep(100000);
    }
    if (!bound) {
        slog("[http] bind(:%u) failed: errno=%d\n", (unsigned)port, errno);
        close(sfd);
        return -1;
    }
    if (listen(sfd, 8) != 0) {
        close(sfd);
        return -1;
    }
    slog("[http] Go Live Web UI listening on http://0.0.0.0:%u/\n", (unsigned)port);

    while (!(*stop_flag)) {
        struct pollfd pfd = { .fd = sfd, .events = POLLIN, .revents = 0 };
        int pr = poll(&pfd, 1, 500);
        if (pr <= 0) continue;
        int cfd = accept(sfd, NULL, NULL);
        if (cfd >= 0) handle_client(cfd);
    }

    close(sfd);
    return 0;
}
