#!/usr/bin/env python3
"""Analyze an e2e_live.py artifact directory on a machine that has ffmpeg.

Use this when the PS5 host ran `e2e_live.py --no-decode --no-ui-shot` (no
ffmpeg/Pillow/Chromium there). It decodes the raw Annex-B IDRs saved by that
run, measures brightness/motion without Pillow, parses the payload log, and
prints the same PASS/FAIL verdict the full harness would have produced.

    python3 scripts/analyze_artifact.py artifacts/20261203T144454Z-1080p60
    python3 scripts/analyze_artifact.py            # newest artifact directory
"""

import json
import pathlib
import re
import subprocess
import sys

W, H = 320, 180
BLACK_MEAN = 24.0
BLACK_STDDEV = 6.0
BLACK_DARK_FRACTION = 0.985


def decode_gray(raw: pathlib.Path):
    cmd = [
        "ffmpeg", "-v", "error", "-f", "h264", "-i", str(raw),
        "-frames:v", "1", "-vf", f"scale={W}:{H},format=gray",
        "-f", "rawvideo", "-",
    ]
    p = subprocess.run(cmd, capture_output=True, timeout=60)
    if p.returncode != 0 or len(p.stdout) < W * H:
        return None, (p.stderr or b"").decode("utf-8", "replace")[-400:]
    return p.stdout[: W * H], ""


def stats(px: bytes):
    n = len(px)
    mean = sum(px) / n
    var = sum((v - mean) ** 2 for v in px) / n
    dark = sum(1 for v in px if v < 20) / n
    return {
        "mean": round(mean, 2),
        "stddev": round(var ** 0.5, 2),
        "dark_fraction": round(dark, 4),
        "black": (mean < BLACK_MEAN and var ** 0.5 < BLACK_STDDEV) or dark > BLACK_DARK_FRACTION,
    }


def newest_artifact():
    root = pathlib.Path(__file__).resolve().parent.parent / "artifacts"
    dirs = sorted((d for d in root.iterdir() if d.is_dir()), key=lambda d: d.stat().st_mtime)
    return dirs[-1] if dirs else None


def main():
    if len(sys.argv) > 1:
        outdir = pathlib.Path(sys.argv[1]).resolve()
    else:
        outdir = newest_artifact()
    if not outdir or not outdir.is_dir():
        print("usage: analyze_artifact.py <artifact-dir>", file=sys.stderr)
        return 2
    print(f"[analyze] {outdir}")

    log = ""
    logp = outdir / "discord-ng.log"
    if not logp.exists():
        logp = outdir / "log.txt"
    if logp.exists():
        log = logp.read_text(encoding="utf-8", errors="replace")

    fw = re.search(r"\[avcap\] fw=(\S+) is_1360=(\d) needs_delta=(\d)", log)
    build = re.search(r"build ([^\s]+ [^\s]+)", log)
    print(f"[analyze] firmware: {fw.groups() if fw else '?'}")
    if build:
        print(f"[analyze] build: {build.group(1)}")

    fields = {}
    snaps = []
    raw_files = sorted(outdir.glob("ps5_frame_*.h264")) + sorted(outdir.glob("frame_*.h264"))
    for raw in raw_files:
        px, err = decode_gray(raw)
        if px is None:
            snaps.append({"ok": False, "raw": raw, "error": err})
            continue
        s = stats(px)
        s.update({"ok": True, "raw": raw, "px": px})
        snaps.append(s)
        print(
            f"[analyze] {raw.name}: mean={s['mean']} stddev={s['stddev']} "
            f"dark={s['dark_fraction']} ({'BLACK' if s['black'] else 'picture'})"
        )

    motion = None
    if len(snaps) >= 2 and all(s.get("ok") for s in snaps[:2]):
        a, b = snaps[0]["px"], snaps[1]["px"]
        motion = round(sum(abs(x - y) for x, y in zip(a, b)) / len(a), 3)
        print(f"[analyze] frame-to-frame difference: {motion} (0 = frozen)")

    peaks = [(float(p), float(m)) for p, m in
             re.findall(r"\[audio\] pcm peak=([\d.]+) mean_abs=([\d.]+)", log)]
    max_peak = max((p for p, _ in peaks), default=0.0)
    max_mean = max((m for _, m in peaks), default=0.0)

    frames = kf = audio = 0
    state = ""
    err_text = ""
    report = {}
    reportp = outdir / "report.json"
    if reportp.exists():
        try:
            report = json.loads(reportp.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            report = {}
        frames = int(report.get("frames") or 0)
        kf = int(report.get("keyframes") or 0)
        audio = int(report.get("audio_packets") or 0)
        state = report.get("state") or state
        err_text = report.get("error") or ""
        if report.get("pcm_peak") is not None:
            max_peak = max(max_peak, float(report["pcm_peak"]))
    finalp = outdir / "final_status.json"
    if finalp.exists():
        try:
            st = json.loads(finalp.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            st = {}
        frames = max(frames, int(st.get("video_frames") or st.get("frames") or 0))
        kf = max(kf, int(st.get("video_keyframes") or st.get("keyframes") or 0))
        audio = max(audio, int(st.get("audio_packets") or st.get("audio") or 0))
        state = st.get("state") or state
        err_text = st.get("last_error") or st.get("error") or ""
    statusp = outdir / "status.jsonl"
    if statusp.exists():
        for line in statusp.read_text(encoding="utf-8", errors="replace").splitlines():
            try:
                obj = json.loads(line)
                st = obj.get("status", obj)
            except json.JSONDecodeError:
                continue
            frames = max(frames, int(st.get("video_frames") or st.get("frames") or 0))
            kf = max(kf, int(st.get("video_keyframes") or st.get("keyframes") or 0))
            audio = max(audio, int(st.get("audio_packets") or st.get("audio") or 0))
            state = st.get("state") or state
            err_text = st.get("last_error") or st.get("error") or err_text

    checks = {
        "video frames produced": frames >= 10,
        "keyframes produced": kf >= 1,
        "two IDR keyframes captured": len(snaps) >= 2 and all(s.get("ok") for s in snaps[:2]),
        "decoded frames are not black": bool(snaps) and all(s.get("ok") and not s.get("black") for s in snaps),
        "frames are moving": motion is None or motion > 0.05,
        "audio packets flowing": audio >= 10,
        "captured audio is not silent": max_peak > 0.002,
        "no stream error": state != "error" and not err_text,
    }
    print(f"[analyze] frames={frames} keyframes={kf} audio={audio} state={state or '?'} "
          f"pcm_peak={max_peak:.4f} pcm_mean_abs={max_mean:.4f} ({len(peaks)} samples)")

    passed = all(checks.values())
    print()
    print(f"[analyze] {'PASS' if passed else 'FAIL'}")
    for k, v in checks.items():
        print(f"  [{'x' if v else ' '}] {k}")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
