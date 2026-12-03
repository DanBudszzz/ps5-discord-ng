#!/usr/bin/env python3
"""Verify the native Voice Chat Go Live button injection on a PS5.

The button is injected when SceShellUI's Hermes runtime evaluates the
NPXS40036 action-cards bundle through the ps5-discord-ng hook. PS5 Discord
has no per-app sign-out, so a running UI may never re-read the bundle.

    python3 scripts/check_ui.py --host <ps5-ip>
        report the last injection result in the current log

    python3 scripts/check_ui.py --host <ps5-ip> --reload
        restart SceShellUI once, wait for the HBC to pass through the hook,
        and report PASS/FAIL

This does not take a screenshot of the PS5 panel; PASS means the hook
successfully built and handed a patched NPXS40036 to Hermes.
"""

import argparse
import json
import re
import sys
import time
import urllib.error
import urllib.request

PATCH_RE = re.compile(r"DYNAMICALLY PATCHED NPXS40036 \(hash=([0-9a-f]+), src=(\d+), (.*)\)")
SKIP_RE = re.compile(r"skipped non-AC HBC \(hash=([0-9a-f]+), len=(\d+), (.*)\)")
FW_RE = re.compile(r"\[avcap\] fw=(\S+) is_1360=(\d) needs_delta=(\d)")


def get(host, path, method="GET", timeout=10):
    base = host if ":" in host else f"{host}:8099"
    req = urllib.request.Request(f"http://{base}{path}", method=method)
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()
    except Exception:
        return None, b""


def log_text(host):
    code, body = get(host, "/api/log", timeout=15)
    return body.decode("utf-8", "replace") if code == 200 else ""


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--reload", action="store_true",
                    help="SIGKILL SceShellUI once so it re-reads NPXS40036 (brief UI restart)")
    ap.add_argument("--timeout", type=int, default=90,
                    help="seconds to wait for the patch after --reload")
    args = ap.parse_args()

    code, body = get(args.host, "/api/status")
    if code != 200:
        print(f"[ui] engine not reachable at {args.host}:8099")
        return 2
    st = json.loads(body)
    print(f"[ui] build {st.get('build', '?')} | game {st.get('game_title') or 'none'}")

    text = log_text(args.host)
    fw = FW_RE.search(text)
    if fw:
        print(f"[ui] firmware fw={fw.group(1)} is_1360={fw.group(2)}")

    patches = PATCH_RE.findall(text)
    before = len(patches)

    if patches:
        h, src, detail = patches[-1]
        print(f"[ui] last injection: NPXS40036 hash={h} src={src} B ({detail})")

    if not args.reload:
        if patches:
            print("\n[ui] PASS — the current log already contains a successful injection.")
            print("[ui] Open Game Base -> Discord -> Voice Chat; the Go Live button should be there.")
            return 0
        print("\n[ui] no injection in the current log. The UI has not re-read NPXS40036 since boot.")
        print("[ui] Run again with --reload to restart SceShellUI and force it through the hook.")
        return 1

    print("[ui] reloading SceShellUI (brief home-screen restart)...")
    code, _ = get(args.host, "/api/reload-ui", method="POST")
    if code != 200:
        print(f"[ui] /api/reload-ui failed (HTTP {code}) — is this build new enough?")
        return 2

    deadline = time.time() + args.timeout
    last_skips = 0
    while time.time() < deadline:
        time.sleep(2)
        text = log_text(args.host)
        patches = PATCH_RE.findall(text)
        skips = SKIP_RE.findall(text)
        if len(patches) > before:
            h, src, detail = patches[-1]
            print(f"[ui] injected: NPXS40036 hash={h} src={src} B ({detail})")
            print("\n[ui] PASS — open Game Base -> Discord -> Voice Chat.")
            return 0
        if len(skips) > last_skips:
            last_skips = len(skips)
            h, ln, detail = skips[-1]
            print(f"[ui] saw non-AC HBC hash={h} len={ln} ({detail}) — still waiting...")
        if "INSTALLED dynamic Hermes hook" in text:
            pass

    print(f"\n[ui] FAIL — no NPXS40036 injection within {args.timeout}s after reload.")
    print("[ui] Send the log to the developer: /api/log")
    return 1


if __name__ == "__main__":
    raise SystemExit(main())
