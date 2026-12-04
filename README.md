<div align="center">

![ps5-discord-ng — No-PSN Discord voice chat & native 1080p60 Go Live on PS5](assets/readme-banner.png)

# ps5-discord-ng

### Discord on PS5, unchained.

**One ELF. No PSN. Full Game Base voice + native 1080p60 Go Live.**

Standalone PS5 payload that unlocks native Discord Game Base voice chat and adds hardware-accelerated **1080p60 Go Live** streaming with full **DAVE E2EE** — **without PSN**, **without country restrictions**, and **without 13.60 age-assurance gating**. Everything runs in memory; nothing on disk is patched, and a reboot returns the console to stock.

[![PS5](https://img.shields.io/badge/Platform-PlayStation%205-174B91?style=for-the-badge)](#before-installing)
[![Firmware](https://img.shields.io/badge/Firmware-11.20%20%7C%2011.60%20%7C%2012.00%20%7C%2012.20%20%7C%2012.40%20%7C%2012.70%20%7C%2013.xx-168E78?style=for-the-badge)](#testing-and-current-status)
[![DAVE E2EE](https://img.shields.io/badge/Voice%20%26%20Stream-DAVE%20E2EE-5865F2?style=for-the-badge)](#native-1080p60-go-live-streaming)
[![MIT License](https://img.shields.io/badge/License-MIT-556477?style=for-the-badge)](LICENSE)
[![Ko-fi](https://img.shields.io/badge/Support-Ko--fi-FF5E5B?style=for-the-badge&logo=ko-fi&logoColor=white)](https://ko-fi.com/geodox)

[**Before Installing**](#before-installing) · [**Installing & Sign-In**](#installing--first-time-sign-in) · [**Troubleshooting**](#troubleshooting) · [**Native Go Live**](#native-1080p60-go-live-streaming) · [**Building**](#building-from-source)

</div>

---

## Before Installing

> [!IMPORTANT]
> **Your PS5 local user must be offline-activated ("fake signed in") first** (e.g. via an offline account activator) if it has never been signed into PSN — otherwise PS5 hides the **Game Base** panel completely.

- **Supported firmware: PS5 11.20, 11.60, 12.00, 12.20, 12.40, 12.70, and 13.xx.** See [Testing and current status](#testing-and-current-status) for verification details.
- A PS5 with a homebrew environment and a way to load an ELF payload (`elfldr`, autoloader, etc.) is required.
- **No PC, no capture card, and no PSN account required.** Everything — Remote Auth QR sign-in, DAVE E2EE voice, hardware H.264/Opus Go Live encoding, and the native PS5 Voice Chat panel button — lives inside the single `ps5-discord-ng.elf` payload.
- **Compatible with [ps5-wh-widgets](https://github.com/geodox/ps5-wh-widgets):** both payloads share `libhermes`'s `evaluateJavaScript` hook cleanly via chaining in any load order.

## Installing & First-Time Sign-In

There is nothing else to install: `ps5-discord-ng.elf` patches `SceShellUI` and `ScePartyDaemon` in memory and stays resident to watch `SceDiscordDaemon`, serve the local Go Live control API (`:8099`), and stream when you go live. A reboot removes all hooks cleanly.

1. Download the latest `ps5-discord-ng.elf` from [GitHub Releases](https://github.com/geodox/ps5-discord-ng/releases) and send or autoload it with your payload loader (`elfldr` on port `9021` recommended).
2. On first run (no saved credentials), the PS5 shows a system notification:

   ```text
   Discord NG: Open http://<ps5-ip>:8099 to sign in
   ```

3. Open that URL on your phone or browser:
   - Scan the **Discord QR code** (rendered locally as SVG on the PS5) or tap **Open in Discord App** on your phone and confirm login — powered by Discord Remote Auth v2 (`wss://remote-auth-gateway.discord.gg/?v=2`) with RSA-2048 OAEP-SHA256 running directly on the PS5 via `libSceLibreSsl3.sprx`.
   - **Use the QR code.** Pasting a token copied from a browser can get your Discord account disabled for "suspicious activity": Discord sees the same session used from two places at once. The collapsible **Manual token** fallback is only for when QR sign-in keeps failing, and it asks you to confirm that risk before it saves.
4. Your token is encrypted at rest in `/data/discord-ng/vault.bin` (`0600`) using **AES-256-GCM** with a console-bound key derived from the PS5's `OpenPsId` + random salt.
5. **Reload the PS5 UI once** (while `ps5-discord-ng.elf` stays running) so the native **Go Live** button appears in the Discord Voice Chat panel. PS5 Discord is PSN-linked and has no sign-out button, so run `curl -X POST http://<ps5-ip>:8099/api/reload-ui` from a PC. This briefly restarts `SceShellUI`/the home screen and drops voice; the game usually stays running. Then open **Game Base → Discord**, join a voice channel, and use **Go Live**.

> [!TIP]
> To re-authenticate later, create an empty `/data/discord-ng/reauth` file (or delete `/data/discord-ng/vault.bin`) and re-run `ps5-discord-ng.elf`.

## Testing And Current Status

| Firmware | Game Base Voice (No-PSN + DAVE) | Native Voice Chat Panel Go Live (1080p60) | Status |
| :--- | :--- | :--- | :--- |
| **11.20** | Offsets verified | Dynamic on-console HBC patcher | Ready for on-console testing. |
| **11.60** | Verified | Verified (native, 2026-12-03) | Voice + native Go Live at 1080p60 verified on-console: decodable H.264, moving frames, non-silent Opus. |
| **12.00** | Offsets verified | Dynamic on-console HBC patcher | Ready for on-console testing. |
| **12.20** | Verified | Verified | Verified on-console. |
| **12.40** | Offsets verified | Dynamic on-console HBC patcher | Ready for on-console testing. |
| **12.70** | Verified | Verified | Verified on-console. |
| **13.00** | Offsets verified | Dynamic on-console HBC patcher | Ready for on-console testing. |
| **13.20** | Verified | Verified | Verified on-console. |
| **13.40** | Verified | Verified | Verified on-console. |
| **13.42** | Offsets verified | Dynamic on-console HBC patcher | Ready for on-console testing. |
| **13.60** | Verified | Dynamic on-console HBC patcher | Voice + Go Live verified on-console: Go Live button patched live, 1080p60 video at ~60 fps with 20 keyframes, audio at 0.02 peak. Home-screen black video fixed (stream pauses until a game runs). Video packetization fixed in `26.12.3d-beta` (13.60 emits ~68 slices per frame). |

On any unsupported firmware, `ps5-discord-ng.elf` aborts cleanly without patching any process.

### Acceptance harness

`scripts/e2e_live.py` runs the whole check and leaves evidence on disk:

```bash
python3 scripts/e2e_live.py --host <ps5-ip> --preset 1080p60
```

It uploads `out/ps5-discord-ng.elf`, waits for the new build and a Discord voice channel, starts the live, decodes two IDR frames from the hardware encoder to PNG, screenshots the control page with headless Chromium, records the status timeline and `discord-ng.log`, and writes `artifacts/<utc>-<preset>/report.md` with PASS/FAIL. Add `--no-upload` to retest without restarting the payload, or `--wait-game 0` if the console is already in a game.

On a machine without `ffmpeg`, Pillow or Chromium (for example a tester's laptop), add `--no-decode --no-ui-shot`: the harness still verifies firmware, voice, frame/keyframe counters and audio levels, and saves the raw IDR keyframes (`ps5_frame_*.h264`) to be decoded and inspected on the analysis host.

The analysis host then runs:

```bash
python3 scripts/analyze_artifact.py artifacts/<utc>-<preset>
```

It decodes the raw IDRs with `ffmpeg`, checks brightness and frame-to-frame motion without Pillow, reads `final_status.json` and `discord-ng.log`, and prints the same PASS/FAIL verdict. This is the supported way to validate a console you cannot reach directly — the tester only needs Python 3.

To validate the native button on any firmware:

```bash
python3 scripts/check_ui.py --host <ps5-ip>            # report the last injection
python3 scripts/check_ui.py --host <ps5-ip> --reload   # restart the UI and wait for the patch
```

PASS means the hook rebuilt `NPXS40036` and handed it to Hermes; open Game Base → Discord → Voice Chat to use the button.

### On-console self-test

The payload can run the whole acceptance test itself — no PC-side Python needed. Open `http://<ps5-ip>:8099/` and press **Self-test** (or `curl -X POST http://<ps5-ip>:8099/api/selftest`). It:

1. waits up to 5 minutes for you to join a Discord voice channel and launch a game,
2. starts Go Live at the chosen preset,
3. captures two raw IDR keyframes and the real PCM level,
4. stops only if it started the stream itself,
5. writes `/data/discord-ng/selftest/<timestamp>/` with `report.txt`, `report.json`, `frame_1.h264`, `frame_2.h264`, `status.jsonl` and the last 1 MB of the log.

The run's `report` links appear in the web page; the same files can be fetched with `/api/selftest/file?name=report.json` (and `frame_1.h264`, `frame_2.h264`, `log.txt`). Copy the folder to a PC and run `scripts/analyze_artifact.py <folder>` to decode the keyframes and confirm the picture is non-black and moving.

From a PC you can do the whole thing in one command — upload the build, trigger the self-test, wait, pull the folder and analyse it:

```bash
python3 scripts/e2e_live.py --host <ps5-ip> --preset 1080p60 --selftest --wait-voice 600 --wait-game 600
```

`--no-upload` attaches to a payload that is already running. `scripts/fetch_selftest.py --host <ps5-ip>` only downloads the newest run (useful after pressing **Self-test** in the browser), and everything is also visible on the console over FTP at `/data/discord-ng/selftest/`.

## Troubleshooting

> [!IMPORTANT]
> Before opening an issue, make sure you are running the **latest build** from [GitHub Releases](https://github.com/geodox/ps5-discord-ng/releases) and grab your log file from **`http://<ps5-ip>:8099/api/log`** (or via FTP at `/data/discord-ng/discord-ng.log`). Bug reports without `discord-ng.log` cannot be diagnosed.

### No "Go Live" button in the Voice Chat panel
1. **Update to the latest release** from [GitHub Releases](https://github.com/geodox/ps5-discord-ng/releases) — older builds used static per-firmware HBC deltas and missed consoles with different Sony RNPS/CDN revisions of `NPXS40036.hbc`. Current releases patch `NPXS40036.hbc` dynamically on-console.
2. **Nothing to do — the payload fixes it on launch.** `26.12.3e-beta` and later restart `SceShellUI` once, by themselves, about 8 seconds after the ELF starts, because the action-cards bundle is normally evaluated before the hook exists. The restart is skipped when the button is already injected, and deferred while you are in a voice call or streaming. Watch `discord-ng.log` for `[ui] ... restarting SceShellUI (attempt 1 of 2) for the Go Live button` and then `[hermes_ui] DYNAMICALLY PATCHED NPXS40036`.
3. **Check whether it worked** with `http://<ps5-ip>:8099/api/status` — `"ui_patched": true` means the running home UI has the button. `python3 scripts/check_ui.py --host <ps5-ip>` prints the same verdict from the log.
4. **Opt out or force a reload**: create `/data/discord-ng/ui-autofix.off` to stop the automatic restart, then run `curl -X POST http://<ps5-ip>:8099/api/reload-ui` whenever you want. The hook is only invoked when Hermes evaluates `NPXS40036.hbc`; a UI that was already running keeps the unpatched bundle.
5. **Still no button?** The build stores every large HBC it evaluates under `/data/discord-ng/hbc/` and lists them at `http://<ps5-ip>:8099/api/hbc`. Download the `.hbc` files (or run `python3 scripts/dump_fw.py --host <ps5-ip> --hbc-only`) and attach them to a bug report. The log's `[hermes_ui] skipped non-AC HBC (... markers=...)` line shows whether the evaluated bundle is the action-cards one.
6. **Web fallback:** You can always start/stop Go Live and change stream quality from any phone or PC browser at `http://<ps5-ip>:8099/`.

### Viewers see a black screen
- **On the PS5 Home screen** the hardware encoder keeps producing black frames instead of returning the privacy code, and `OpenAudio` fails with `0x81950008` until a game is running. Current builds drop those frames and send `STREAM_SET_PAUSED` (the viewer shows "paused", not a black stream), then resume with a fresh keyframe and open audio once presence sees a game. Start a game, then Go Live.
- If the stream is black **in a game**, check the self-test in the web UI (`Self-test` → `PASS`). Frames are written to `/data/discord-ng/selftest/`; a PASS with a non-black `frame_2.h264` means capture/encode works and the problem is on the Discord viewer side (try another viewer or re-open the stream).
- **Audio works but the picture is black, and self-test passes** — fixed in `26.12.3d-beta`. 13.60's encoder slices one macroblock row at a time (~68 NAL units per 1080p frame) and the RTP packetizer used to send only the first 32, which also truncated the DAVE trailing block so viewers could not decrypt the frame. The log now prints the layout once per session: `[rtp] H.264 frame carries 70 NAL units`. If that line is missing or the count is capped, the build is older than `26.12.3d-beta`.
- **The picture is fine for other people but black for you** — that is Discord, not the payload. Your broadcasting account cannot decode its own outgoing Go Live stream from a second session of the same account; viewers on any other account see it normally. Watch from a different account, or from a device that is not also signed in as the streaming user.

### QR sign-in fails: `Error: Discord requested CAPTCHA (HTTP/1.1 400 Bad Request) - use manual token below.`
- Discord occasionally triggers a CAPTCHA challenge on Remote Auth QR logins (especially on VPNs, new IPs, or repeated login attempts).
- Try the QR code again first, ideally off VPN and after a few minutes.
- **Warning:** a manual token can get your Discord account disabled. At least one tester's account was disabled for "suspicious activity" after pasting a browser token. Use it only as a last resort, and at your own risk.
- Expand **Or paste token manually** right below the QR code on `http://<ps5-ip>:8099/`:
  1. Open [discord.com/app](https://discord.com/app) in a desktop browser and sign in.
  2. Open **DevTools (`F12`) → Network**, filter by `api`, and click any request to `discord.com/api/...`.
  3. Copy the **`Authorization`** request header value and paste it into the manual token field on `http://<ps5-ip>:8099/`.
- Treat your token like a password — **never** post it in GitHub issues or public chats.

### Stuck on `"Switching..."`, `"Joining voice chat..."`, or `"Starting voice chat..."`
1. **Make sure `ps5-discord-ng.elf` is still running** — it stays resident in the background to patch `libdiscord.sprx` (DAVE E2EE) whenever `SceDiscordDaemon` spawns. If it was killed or didn't stay resident, Discord rejects the voice connection.
2. **Update to the latest release** from [GitHub Releases](https://github.com/geodox/ps5-discord-ng/releases) — includes the 25 ms daemon watcher and bridge recovery fixes.
3. **Check DNS / network blockers** — make sure your DNS, router, or PSN blocker is **not** blocking `discord.com`, `*.discord.gg`, or `*.discord.media`.
4. **Check your PS5 date & time** — a wrong system date/year can break TLS and voice handshakes.
5. Still stuck? Open a [Bug Report](https://github.com/geodox/ps5-discord-ng/issues/new/choose) and attach `/data/discord-ng/discord-ng.log`.

### Game Base does not appear at all
- Your local PS5 user must be **offline-activated ("fake signed in")** first if it has never signed into PSN; otherwise PS5 hides Game Base completely.

### `http://<ps5-ip>:8099` does not load / no `discord-ng.log` is created
- Confirm you are opening port **`:8099`** (not `:8089`).
- Send `ps5-discord-ng.elf` with **`elfldr` (`:9021`)** and wait ~10 seconds after `kstuff` finishes initializing before sending payloads.
- Confirm your downloaded `ps5-discord-ng.elf` is the full ~6.4 MB binary (not truncated).

## 🚀 What Powers ps5-discord-ng

### Native Game Base Discord (No PSN)

Hooks `Sce.Vsh.DiscordAccessor.dll.sprx` (`SceShellUI`), `ScePartyDaemon` (`NPXS40109`), and `libdiscord.sprx` (`SceDiscordDaemon`) in memory to unlock Sony's native Discord Game Base UI without PSN sign-in, region checks, or 13.60 age-assurance gates, and patches `libdiscord.sprx + 0xd6997` (`max_dave_protocol_version = 1`) for modern DAVE E2EE voice servers.

<div align="center">

![PS5 Game Base Discord](assets/discord-gamebase.jpg)

</div>

### Native 1080p60 Go Live Streaming

Stream your PS5 gameplay directly to any Discord voice channel **while staying in PS5 Game Base voice chat at the same time** — controlled straight from a native **Go Live** button inside the PS5 **Discord Voice Chat** panel (injected into `NPXS40036` via a tiny Hermes HBC delta, leaving `NPXS40003` untouched):

<div align="center">
<table><tr>
<td width="50%"><img src="assets/voice-panel-go-live.png" alt="Discord Voice Chat panel — Go Live button" width="100%"></td>
<td width="50%"><img src="assets/voice-panel-live.png" alt="Discord Voice Chat panel — Live on Discord" width="100%"></td>
</tr><tr>
<td align="center"><sub>Go Live button in the native Voice Chat panel</sub></td>
<td align="center"><sub>Active stream with live green indicator</sub></td>
</tr></table>
</div>

- **Hardware-encoded H.264 + 48 kHz stereo Opus:** captures directly from `libSceAvcap2` + `ResourceArbitrator` (presets: **720p30**, **720p60**, **1080p30**, **1080p60** up to 10 Mbps) with zero PC or capture card.
- **Full DAVE E2EE:** built-in `libdave` + `mlspp` + BoringSSL MLS session encryption on top of `aead_aes256_gcm_rtpsize` UDP transport with RTCP PLI/FIR keyframe recovery.
- **Simultaneous Game Base Voice + Go Live:** bridges `OP 18 / 19 / 21 / 22` signaling over `SceDiscordDaemon`'s live gateway socket so your PS5 voice call stays connected while you stream.
- **Auto-pause on game close:** sends `OP 22 STREAM_SET_PAUSED` when a game closes and automatically resumes with a fresh keyframe when another game starts.
- **Live Voice Chat panel controls + web fallback:** toggle **Go Live / Stop Go Live**, view live status & viewer count, and switch **Stream Quality** right from the PS5 Voice Chat panel — or from any browser at `http://<ps5-ip>:8099/`.

## Building From Source

Requires WSL / Linux with [ps5-payload-sdk](https://github.com/ps5-payload-dev/ps5-payload-sdk) and `clang` / `ld.lld`.

```bash
wsl -e bash src/build_payload.sh
```

The unified payload is written to `out/ps5-discord-ng.elf`. To rebuild the embedded Hermes HBC deltas (requires stock `NPXS40036.hbc` dumps), run:

```bash
node native_ui/build_hbc_deltas.js
```

### Source Layout

```text
src/            payload entry, process hooks, encrypted vault, QR Remote Auth, Hermes UI installer
caves/          position-independent x86_64 code caves (SceShellUI, ScePartyDaemon, SceDiscordDaemon, libhermes)
stream/         native Go Live engine (Avcap2 H.264/Opus, BoringSSL WS, DAVE E2EE, RTP/RTCP, HTTP API on :8099)
native_ui/      Hermes HBC v89 delta builder for the Voice Chat panel Go Live button
icon-worker/    Cloudflare Worker serving Rich Presence game icons (Discord fetches it; the console never contacts Sony)
scripts/        deployment & status helpers (ctl.py)
assets/         README banner and on-console screenshots
```

## ❤️ Credits

- **PS5 homebrew community** — [ps5-payload-sdk](https://github.com/ps5-payload-dev/ps5-payload-sdk) and the toolchain this project builds with.
- **Discord** — open-source [libdave](https://github.com/discord/libdave) (DAVE E2EE protocol) and [mlspp](https://github.com/cisco/mlspp).

This is an independent, unofficial community homebrew project. It is not affiliated with or endorsed by Sony Interactive Entertainment, PlayStation, or Discord.

## License

Released under the MIT license — see [LICENSE](LICENSE).
