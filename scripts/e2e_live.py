#!/usr/bin/env python3
"""One-command on-console acceptance test for ps5-discord-ng Go Live.

What it does:
  1. uploads out/ps5-discord-ng.elf to the console's elfldr (:9021)
  2. waits until the *new* build is answering on :8099 (build id changed)
  3. waits for the console to be in a Discord voice channel
  4. starts a live at the requested preset
  5. records the full status timeline + discord-ng.log
  6. captures two decoded IDR frames from the PS5 hardware encoder
     (proves the capture is real video, not a black screen)
  7. captures the control page with headless Chromium
  8. stops the live and writes artifacts/<utc>/report.md with PASS/FAIL

Usage:
  python3 scripts/e2e_live.py --host 192.168.1.10 --preset 1080p60
  python3 scripts/e2e_live.py --host 192.168.1.10 --no-upload --no-start
  python3 scripts/e2e_live.py --host 192.168.1.10 --seconds 60 --wait-voice 300

Exit codes: 0 pass, 1 fail, 2 setup needed (no Discord vault), 3 voice timeout.
"""
from __future__ import annotations

import argparse
import datetime as dt
import json
import pathlib
import re
import socket
import subprocess
import sys
import time
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
ELF = ROOT / "out" / "ps5-discord-ng.elf"
ELF_PORT = 9021
HTTP_PORT = 8099

PRESETS = {
    "720p30": (1280, 720, 30, 5_000_000),
    "720p60": (1280, 720, 60, 8_000_000),
    "1080p30": (1920, 1080, 30, 8_000_000),
    "1080p60": (1920, 1080, 60, 10_000_000),
}


# ---------- HTTP ----------
def http(host: str, path: str, method: str = "GET", timeout: float = 6.0):
    req = urllib.request.Request(f"http://{host}:{HTTP_PORT}{path}", method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()
    except Exception:
        return None, b""


def status(host: str):
    code, body = http(host, "/api/status")
    if code != 200:
        return None
    try:
        return json.loads(body)
    except Exception:
        return None


def setup_page_active(host: str) -> bool:
    code, _ = http(host, "/api/qr/status")
    return code == 200


# ---------- payload upload ----------
def upload(host: str, elf: pathlib.Path) -> int:
    data = elf.read_bytes()
    with socket.create_connection((host, ELF_PORT), timeout=30) as s:
        s.sendall(data)
    return len(data)


def wait_new_payload(host: str, old_build, timeout: float):
    deadline = time.time() + timeout
    saw_setup = False
    while time.time() < deadline:
        st = status(host)
        if st is not None:
            # The previous payload (21:30 build) has no "build" field. Requiring it
            # avoids accepting the old instance during the replacement window.
            if st.get("build") and (old_build is None or st.get("build") != old_build):
                return st
        elif setup_page_active(host):
            saw_setup = True
        time.sleep(0.5)
    if saw_setup:
        raise SystemExit(
            "setup page is active: this console has no Discord vault.\n"
            f"Open http://{host}:{HTTP_PORT}/ and sign in, then rerun.\n"
        )
    return None


# ---------- capture helpers ----------
def chromium_shot(host: str, out: pathlib.Path) -> bool:
    base = [
        "chromium", "--no-sandbox", "--disable-gpu", "--hide-scrollbars",
        "--window-size=1280,1000", "--virtual-time-budget=4000",
        f"--screenshot={out}", f"http://{host}:{HTTP_PORT}/",
    ]
    for headless in ("--headless=new", "--headless"):
        try:
            p = subprocess.run([base[0], headless, *base[1:]], capture_output=True, timeout=45)
        except Exception:
            continue
        if out.exists() and out.stat().st_size > 1000:
            return True
        if p.returncode == 0 and out.exists():
            return True
    return False


def save_snapshot(host: str, outdir: pathlib.Path, tag: str, decode: bool = True):
    """Ask the payload for the next IDR and decode it to PNG. Returns evidence dict."""
    code, _ = http(host, "/api/snapshot", method="POST")
    if code != 200:
        return {"ok": False, "error": f"snapshot trigger HTTP {code}"}
    raw = outdir / f"ps5_frame_{tag}.h264"
    png = outdir / f"ps5_frame_{tag}.png"
    data = b""
    deadline = time.time() + 15
    while time.time() < deadline:
        code, data = http(host, "/api/snapshot.h264", timeout=10)
        if code == 200 and len(data) > 1000:
            break
        time.sleep(0.25)
    if not data:
        return {"ok": False, "error": "no keyframe returned"}
    raw.write_bytes(data)
    if not decode:
        return {"ok": True, "raw": raw, "deferred": True}
    cmd = [
        "ffmpeg", "-y", "-loglevel", "error", "-f", "h264", "-i", str(raw),
        "-frames:v", "1", str(png),
    ]
    try:
        p = subprocess.run(cmd, capture_output=True, timeout=30)
    except Exception as e:
        return {"ok": False, "error": f"ffmpeg: {e}", "raw": raw}
    if not png.exists() or png.stat().st_size == 0:
        return {"ok": False, "error": (p.stderr or b"").decode("utf-8", "replace")[-400:], "raw": raw}
    try:
        from PIL import Image, ImageStat  # type: ignore
    except Exception:
        return {"ok": True, "png": png, "raw": raw, "note": "PIL unavailable; decoded only"}
    im = Image.open(png).convert("L")
    stat = ImageStat.Stat(im)
    mean = float(stat.mean[0])
    stddev = float(stat.stddev[0])
    px = list(im.getdata())
    dark = sum(1 for v in px if v < 20) / max(1, len(px))
    return {
        "ok": True, "png": png, "raw": raw, "size": im.size,
        "mean": round(mean, 2), "stddev": round(stddev, 2),
        "dark_fraction": round(dark, 4),
        "black": (mean < 24.0 and stddev < 6.0) or dark > 0.985,
    }


def frame_difference(a: pathlib.Path, b: pathlib.Path):
    try:
        from PIL import Image, ImageChops, ImageStat  # type: ignore
    except Exception:
        return None
    try:
        ia = Image.open(a).convert("L").resize((320, 180))
        ib = Image.open(b).convert("L").resize((320, 180))
        return round(float(ImageStat.Stat(ImageChops.difference(ia, ib)).mean[0]), 3)
    except Exception:
        return None


# ---------- reporting ----------
def parse_fw(log_text: str):
    fw = re.search(r"detected FW ([^\s(]+)", log_text)
    av = re.search(r"\[avcap\] fw=(\S+) is_1360=(\d) needs_delta=(\d)", log_text)
    return (fw.group(1) if fw else "?"), (av.groups() if av else None)


def write_report(outdir: pathlib.Path, args, st_new, st_final, samples, snaps, checks,
                 log_text, ui_idle, ui_live):
    fw, av = parse_fw(log_text)
    passed = all(checks.values())
    peaks = [(float(p), float(m)) for p, m in
             re.findall(r"\[audio\] pcm peak=([\d.]+) mean_abs=([\d.]+)", log_text)]
    max_peak = max((p for p, _ in peaks), default=0.0)
    max_mean = max((m for _, m in peaks), default=0.0)
    now = dt.datetime.now(dt.timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC")
    lines = [
        f"# ps5-discord-ng Go Live acceptance — {now}",
        "",
        f"- **Host:** `{args.host}`",
        f"- **Payload:** `{st_new.get('version', '?')}` build `{st_new.get('build', '?')}`",
        f"- **Firmware:** {fw}" + (f" (`fw={av[0]} is_1360={av[1]} needs_delta={av[2]}`)" if av else ""),
        f"- **Preset:** {args.preset} — {PRESETS[args.preset][0]}x{PRESETS[args.preset][1]} @ "
        f"{PRESETS[args.preset][2]} fps, {PRESETS[args.preset][3] // 1000} kbps",
        f"- **Result: {'PASS' if passed else 'FAIL'}**",
        "",
        "## Evidence",
        "",
    ]
    for i, s in enumerate(snaps, 1):
        if s.get("ok") and s.get("deferred"):
            lines.append(
                f"- raw PS5 keyframe {i}: `{s['raw'].name}` ({s['raw'].stat().st_size} bytes) "
                f"— decoding deferred to the analysis host"
            )
        elif s.get("ok"):
            lines.append(
                f"- decoded PS5 frame {i}: `{s['png'].name}` — {s['size'][0]}x{s['size'][1]}, "
                f"mean={s.get('mean')}, stddev={s.get('stddev')}, dark={s.get('dark_fraction')} "
                f"({'BLACK' if s.get('black') else 'picture'})"
            )
        else:
            lines.append(f"- decoded PS5 frame {i}: **failed** — {s.get('error')}")
    if len(snaps) == 2 and snaps[0].get("png") and snaps[1].get("png"):
        d = frame_difference(snaps[0]["png"], snaps[1]["png"])
        if d is not None:
            lines.append(f"- frame-to-frame difference: **{d}** (0 = frozen)")
    lines.append(
        f"- captured game audio: peak=**{max_peak:.4f}**, mean_abs=**{max_mean:.4f}** "
        f"({len(peaks)} one-second level samples)"
    )
    lines += [
        f"- control page (live): `{ui_live.name if ui_live else 'not captured'}`",
        f"- control page (idle): `{ui_idle.name if ui_idle else 'not captured'}`",
        "- full log: `discord-ng.log`",
        "",
        "## Checks",
        "",
    ]
    for k, v in checks.items():
        lines.append(f"- [{'x' if v else ' '}] {k}")
    lines += ["", "## Timeline", "", "| t | state | frames | kf | audio | fps | kbps | error |", "|---|---|---|---|---|---|---|---|"]
    t0 = samples[0]["t"] if samples else 0
    for s in samples:
        st = s["status"]
        lines.append(
            f"| {s['t'] - t0:.1f}s | {st.get('state')} | {st.get('video_frames')} | "
            f"{st.get('video_keyframes')} | {st.get('audio_packets')} | {st.get('live_fps')} | "
            f"{st.get('live_video_kbps')} | {st.get('last_error') or ''} |"
        )
    lines += ["", "## Log highlights", "", "```"]
    keep = [l for l in log_text.splitlines()
            if re.search(r"\[avcap\]|\[stream\]|\[video\]|\[audio\]|\[ws\]|\[gw\] (READY|stream|sending)|snapshot", l)]
    lines += keep[-80:]
    lines += ["```", ""]
    (outdir / "report.md").write_text("\n".join(lines), encoding="utf-8")
    return passed


# ---------- on-console self-test ----------
SELFTEST_FILES = ["report.json", "report.txt", "status.jsonl", "log.txt",
                  "frame_1.h264", "frame_2.h264"]


def run_selftest(host: str, preset: str, outdir: pathlib.Path,
                 wait_voice: float, wait_game: float) -> int:
    """Trigger the payload's built-in acceptance test and pull the results.

    The console does the work (waits for voice/game, starts the stream, grabs
    two IDRs and the PCM level), so nothing has to stay attached on this side
    except this poll loop. The run lands in /data/discord-ng/selftest/<stamp>/
    and is mirrored into outdir.
    """
    w, h, fps, bps = PRESETS[preset]
    url = f"/api/selftest?w={w}&h={h}&fps={fps}&bps={bps}"
    code, body = http(host, url, method="POST")
    print(f"[selftest] start -> HTTP {code} {body[:100]!r}")
    if code == 409:
        print("[selftest] a run is already in progress; attaching to it")
    elif code != 200:
        print("[selftest] FAIL: could not start the on-console self-test")
        return 1

    deadline = time.time() + wait_voice + wait_game + 240
    last_phase = None
    state = {}
    while time.time() < deadline:
        code, body = http(host, "/api/selftest", timeout=15)
        if code == 200:
            try:
                state = json.loads(body)
            except Exception:
                state = {}
            phase = state.get("phase")
            if phase != last_phase:
                print(f"[selftest] phase: {phase}")
                last_phase = phase
            if not state.get("running"):
                break
        time.sleep(2)
    else:
        print("[selftest] FAIL: timed out waiting for the run to finish")
        return 1

    run_dir = (state.get("dir") or "").rstrip("/")
    report = state.get("report") or {}
    if not run_dir:
        print("[selftest] FAIL: console reported no run directory")
        return 1
    print(f"[selftest] console wrote {run_dir}")

    got = 0
    for name in SELFTEST_FILES:
        code, data = http(host, f"/api/selftest/file?name={name}", timeout=30)
        if code == 200 and data:
            (outdir / name).write_bytes(data)
            print(f"[selftest] {name}: {len(data)} bytes")
            got += 1
        else:
            print(f"[selftest] {name}: not available (HTTP {code})")
    if not got:
        print("[selftest] FAIL: nothing downloaded")
        return 1

    # Pull a final status snapshot for the artifact, like the host-driven flow.
    st = status(host)
    if st:
        (outdir / "final_status.json").write_text(
            json.dumps(st, indent=2) + "\n", encoding="utf-8")

    print()
    verdict = "PASS" if report.get("passed") else "FAIL"
    print(f"[selftest] console verdict: {verdict}")

    analyzer = ROOT / "scripts" / "analyze_artifact.py"
    if analyzer.exists() and (outdir / "frame_1.h264").exists():
        print()
        subprocess.run([sys.executable, str(analyzer), str(outdir)], check=False)

    print()
    print(f"[selftest] {verdict} — {outdir}")
    return 0 if report.get("passed") else 1


# ---------- main ----------
def main() -> int:
    try:
        sys.stdout.reconfigure(line_buffering=True)
    except Exception:
        pass
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--elf", type=pathlib.Path, default=ELF)
    ap.add_argument("--preset", choices=sorted(PRESETS), default="1080p60")
    ap.add_argument("--seconds", type=float, default=45, help="max observation time after start")
    ap.add_argument("--wait-voice", type=float, default=180, help="seconds to wait for a voice channel")
    ap.add_argument("--start-delay", type=float, default=5.0,
                    help="seconds after voice before starting, so the PS5 overlay can be dismissed")
    ap.add_argument("--wait-game", type=float, default=120,
                    help="seconds to wait for an active game after joining voice; 0 disables")
    ap.add_argument("--out", type=pathlib.Path, default=None)
    ap.add_argument("--no-upload", action="store_true")
    ap.add_argument("--no-start", action="store_true")
    ap.add_argument("--no-stop", action="store_true")
    ap.add_argument("--allow-no-audio", action="store_true")
    ap.add_argument("--no-decode", action="store_true",
                    help="save raw IDR keyframes without ffmpeg/Pillow (analysis done on the host)")
    ap.add_argument("--no-ui-shot", action="store_true",
                    help="skip the headless-Chromium control-page screenshot")
    ap.add_argument("--selftest", action="store_true",
                    help="run the payload's on-console self-test and pull "
                         "/data/discord-ng/selftest/<stamp>/ instead of driving /api/start")
    args = ap.parse_args()

    tag = dt.datetime.now(dt.timezone.utc).strftime("%Y%m%dT%H%M%SZ")
    outdir = args.out or (ROOT / "artifacts" / f"{tag}-{args.preset}")
    outdir.mkdir(parents=True, exist_ok=True)

    old = status(args.host)
    old_build = old.get("build") if old else None
    print(f"[e2e] old payload build: {old_build}")

    if not args.no_upload:
        n = upload(args.host, args.elf)
        print(f"[e2e] uploaded {args.elf.name} ({n} bytes) -> {args.host}:{ELF_PORT}")
        st_new = wait_new_payload(args.host, old_build, timeout=90)
        if st_new is None:
            print("[e2e] FAIL: new payload did not answer on :8099")
            return 1
    else:
        st_new = status(args.host)
        if st_new is None:
            print("[e2e] FAIL: no payload answering on :8099 (and --no-upload)")
            return 1
    print(f"[e2e] engine up: {st_new.get('version')} build {st_new.get('build')} "
          f"gw={st_new.get('gw_connected')} in_voice={st_new.get('in_voice')}")

    if args.selftest:
        return run_selftest(args.host, args.preset, outdir,
                            args.wait_voice, args.wait_game)

    if not st_new.get("gw_connected"):
        print("[e2e] waiting for Discord gateway...")
        deadline = time.time() + 30
        while time.time() < deadline:
            st_new = status(args.host) or st_new
            if st_new.get("gw_connected"):
                break
            time.sleep(1)

    if not st_new.get("in_voice"):
        print(f"[e2e] join a Discord voice channel on the PS5 (waiting up to {args.wait_voice:.0f}s)...")
        deadline = time.time() + args.wait_voice
        last_msg = 0
        while time.time() < deadline:
            st = status(args.host)
            if st and st.get("in_voice"):
                st_new = st
                print(f"[e2e] in voice: channel {st.get('channel_id')} "
                      f"game={st.get('game_title') or '(none)'}")
                break
            if time.time() - last_msg > 20:
                last_msg = time.time()
                print("[e2e] still waiting for voice...")
            time.sleep(1)
        else:
            print("[e2e] FAIL: not in a voice channel")
            return 3

    if args.wait_game > 0 and not (st_new.get("game_title") or "").strip():
        print(f"[e2e] no active game detected — launch a game (waiting up to {args.wait_game:.0f}s)")
        deadline = time.time() + args.wait_game
        while time.time() < deadline:
            st = status(args.host)
            if st and (st.get("game_title") or "").strip():
                st_new = st
                print(f"[e2e] active game: {st.get('game_title')} ({st.get('game_title_id')})")
                break
            time.sleep(1)
        else:
            print("[e2e] WARN: still no game title; capture may be the black Home screen")

    ui_idle = outdir / "ui_idle.png"
    if args.no_ui_shot:
        print("[e2e] --no-ui-shot: skipping idle UI screenshot")
        ui_idle = None
    elif chromium_shot(args.host, ui_idle):
        print(f"[e2e] idle UI screenshot: {ui_idle}")
    else:
        ui_idle = None
        print("[e2e] WARN: chromium idle screenshot failed")

    w, h, fps, bps = PRESETS[args.preset]
    samples = []
    snaps = []
    if args.no_start:
        print("[e2e] --no-start: not starting the live")
        st_final = status(args.host) or st_new
    else:
        if args.start_delay > 0:
            print(f"[e2e] starting in {args.start_delay:.0f}s — return to the game / close the PS5 overlay now")
            time.sleep(args.start_delay)
        code, body = http(args.host, f"/api/start?w={w}&h={h}&fps={fps}&bps={bps}", method="POST")
        print(f"[e2e] start -> HTTP {code} {body[:80]!r}")
        t0 = time.time()
        deadline = t0 + args.seconds
        want_frames = max(10, fps)
        while time.time() < deadline:
            st = status(args.host)
            if st is None:
                time.sleep(1)
                continue
            samples.append({"t": time.time() - t0, "status": st})
            if st.get("state") == "live" or st.get("video_frames", 0) > 0:
                if st.get("video_frames", 0) >= want_frames and st.get("video_keyframes", 0) >= 1:
                    break
            if st.get("state") == "error":
                print(f"[e2e] stream error: {st.get('last_error')}")
                break
            time.sleep(1)

        # two snapshots a couple of seconds apart -> proves moving video
        decode = not args.no_decode
        snaps.append(save_snapshot(args.host, outdir, "1", decode=decode))
        time.sleep(2.5)
        snaps.append(save_snapshot(args.host, outdir, "2", decode=decode))
        for i, s in enumerate(snaps, 1):
            print(f"[e2e] snapshot {i}: {'ok' if s.get('ok') else 'FAIL'} {s}")

        st_final = status(args.host) or st_new

    ui_live = outdir / "ui_live.png"
    if args.no_ui_shot:
        print("[e2e] --no-ui-shot: skipping live UI screenshot")
        ui_live = None
    elif chromium_shot(args.host, ui_live):
        print(f"[e2e] live UI screenshot: {ui_live}")
    else:
        ui_live = None
        print("[e2e] WARN: chromium live screenshot failed")

    code, log_bytes = http(args.host, "/api/log", timeout=15)
    log_text = log_bytes.decode("utf-8", "replace") if code == 200 else ""
    (outdir / "discord-ng.log").write_text(log_text, encoding="utf-8")
    (outdir / "status.jsonl").write_text(
        "\n".join(json.dumps(s) for s in samples) + "\n", encoding="utf-8")
    (outdir / "final_status.json").write_text(
        json.dumps(st_final, indent=2) + "\n", encoding="utf-8")

    if not args.no_stop:
        http(args.host, "/api/stop", method="POST")

    frames = st_final.get("video_frames", 0)
    kf = st_final.get("video_keyframes", 0)
    audio = st_final.get("audio_packets", 0)
    audio_peaks = [float(p) for p, _ in
                   re.findall(r"\[audio\] pcm peak=([\d.]+) mean_abs=([\d.]+)", log_text)]
    audio_peak = max(audio_peaks, default=0.0)
    def snap_ok(s):
        return bool(s and s.get("ok") and (s.get("deferred") or not s.get("black")))

    if args.no_decode:
        first_label = "first IDR keyframe captured (decode deferred)"
        second_label = "second IDR keyframe captured (decode deferred)"
    else:
        first_label = "first decoded frame is not black"
        second_label = "second decoded frame is not black"

    checks = {
        "engine reachable": True,
        "in a Discord voice channel": bool(st_final.get("in_voice")),
        "stream produced video frames": frames >= 10,
        "stream produced keyframes": kf >= 1,
        first_label: snap_ok(snaps[0] if snaps else None),
        second_label: snap_ok(snaps[1] if len(snaps) > 1 else None),
        "audio packets flowing": audio >= 10 or args.allow_no_audio,
        "captured game audio is not silent": audio_peak > 0.002 or args.allow_no_audio,
        "no stream error": st_final.get("state") != "error",
    }
    passed = write_report(outdir, args, st_new, st_final, samples, snaps, checks,
                          log_text, ui_idle, ui_live)
    print()
    print(f"[e2e] {'PASS' if passed else 'FAIL'} — {outdir / 'report.md'}")
    for k, v in checks.items():
        print(f"  [{'x' if v else ' '}] {k}")
    print(f"  frames={frames} keyframes={kf} audio={audio} state={st_final.get('state')} "
          f"err={st_final.get('last_error')!r}")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
