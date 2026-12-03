#!/usr/bin/env python3
"""Download the latest on-console self-test folder from a PS5.

The payload writes runs to /data/discord-ng/selftest/<timestamp>/ and serves
them at http://<ps5>:8099/api/selftest/. This pulls report.json/report.txt,
the two raw IDRs, status.jsonl and log.txt into artifacts/selftest-<id>/.

    python3 scripts/fetch_selftest.py --host <ps5-ip>
    python3 scripts/fetch_selftest.py --host <ps5-ip> --out /tmp/run
"""

import argparse
import json
import pathlib
import sys
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
FILES = ["report.json", "report.txt", "status.jsonl", "log.txt",
         "frame_1.h264", "frame_2.h264"]


def base_url(host: str) -> str:
    return f"http://{host if ':' in host else host + ':8099'}"


def get(url: str):
    try:
        with urllib.request.urlopen(url, timeout=30) as r:
            return r.status, r.read()
    except urllib.error.HTTPError as e:
        return e.code, e.read()
    except Exception as e:  # noqa: BLE001
        return None, str(e).encode()


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--out", default=None)
    args = ap.parse_args()

    base = base_url(args.host)
    code, body = get(f"{base}/api/selftest")
    if code != 200:
        print(f"[fetch] /api/selftest HTTP {code}: {body[:200]!r}")
        return 2
    st = json.loads(body)
    if st.get("running"):
        print(f"[fetch] still running: {st.get('phase')} — wait for it to finish")
        return 2
    run_dir = (st.get("dir") or "").rstrip("/")
    if not run_dir:
        print("[fetch] no self-test has run yet")
        return 2

    name = run_dir.rsplit("/", 1)[-1]
    out = pathlib.Path(args.out) if args.out else (ROOT / "artifacts" / f"selftest-{name}")
    out.mkdir(parents=True, exist_ok=True)
    print(f"[fetch] {run_dir} -> {out}")

    got = 0
    for f in FILES:
        code, data = get(f"{base}/api/selftest/file?name={f}")
        if code == 200 and data:
            (out / f).write_bytes(data)
            print(f"[fetch] {f}: {len(data)} bytes")
            got += 1
        else:
            print(f"[fetch] {f}: not available (HTTP {code})")

    if not got:
        print("[fetch] nothing downloaded")
        return 1

    report = {}
    rp = out / "report.json"
    if rp.exists():
        try:
            report = json.loads(rp.read_text(encoding="utf-8"))
        except json.JSONDecodeError:
            report = {}
    rt = out / "report.txt"
    if rt.exists():
        print()
        print(rt.read_text(encoding="utf-8", errors="replace").strip())

    passed = bool(report.get("passed"))
    print(f"\n[fetch] {'PASS' if passed else 'FAIL'} — {out}")
    print(f"[fetch] decode with: python3 scripts/analyze_artifact.py {out}")
    return 0 if passed else 1


if __name__ == "__main__":
    raise SystemExit(main())
