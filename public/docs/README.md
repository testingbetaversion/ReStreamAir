# ReStreamAir

ReStreamAir turns live DASH (`.mpd`) and HLS (`.m3u8`) sources into stable HLS playback URLs. It can download, buffer, decrypt, and remux streams without transcoding, then serve them to VLC, IPTV apps, browsers, or another service.

It is one C/C++ server with a built-in web panel and HTTP API. No JavaScript or Python runtime is required by the server. Provider scripts are optional and only needed for sources that require custom login, channel discovery, short-lived URLs, or external key handling.

Questions, help and updates: join the [ReStreamAir Discord](https://discord.gg/bb59Scbv3g).

## Screenshots

![ReStreamAir panel](images/image.png)
![ReStreamAir stream editor](<images/Screenshot 2026-08-27 at 1.06.58 AM.png>)
![ReStreamAir providers](images/2.png)
![ReStreamAir monitoring](images/3.png)
![ReStreamAir settings](images/4.png)

## Quick start

Build and run:

```bash
cmake -S . -B build
cmake --build build -j
./build/restreamair-server --port 8787 --bind 0.0.0.0 --root public
```

Open `http://localhost:8787`, create the first admin account, then:

1. Create a provider.
2. Add a stream and paste its `.mpd` or `.m3u8` URL.
3. Let the source probe finish.
4. Press **Start**.
5. Copy `/play/<stream-id>/index.m3u8` into your player.

A DASH stream may return `503 Retry-After` for a few seconds while its first segments are buffered. Players normally retry automatically.

## What the main objects mean

- A **provider** groups streams that share network settings, credentials, a webhook, or a provider script.
- A **stream** is one channel or event with its own source, quality selection, buffering, headers, decryption, and output settings.
- A **panel account** signs into the management UI and HTTP API.
- A **playback API key** protects viewing URLs and can be used as an Xtream Codes login (label = username, key = password). It does not grant panel access.
- A **provider script** handles source-specific work such as login or refreshing an expiring manifest URL.

## Web panel

The top navigation contains:

- **Providers** — create providers, edit shared settings, import/export configurations, and run provider scripts.
- **All Streams** — find, start, stop, edit, or delete streams across providers.
- **Server** and **Monitoring** — host health, bandwidth, active viewers, and connections.
- **Logs** — control-plane, script, manifest, segment, proxy, and pipeline events.
- **API Keys** — create or revoke playback keys.
- **Settings** — server bind settings, panel accounts, FFmpeg status, and service controls.
- **Help** — short explanations and examples available inside the application.

Each view has a stable URL such as `/providers`, `/streams`, `/monitoring`, `/logs`, and `/settings`. Provider and stream filters are kept in the query string, so views can be bookmarked.

## Stream setup

Paste a source URL into the stream editor. ReStreamAir probes it using the configured proxy and manifest headers, detects DASH or HLS, lists video/audio tracks, and reports DRM KIDs found in DASH init segments.

The most useful controls are:

| Setting | Purpose |
|---|---|
| Playlist count | Segments advertised to the player. Minimum 3. |
| HLS segment | Approximate output segment duration. Ten seconds is a good default. |
| Keep count | Old segments retained for players that fall behind. |
| Download ahead | How far the engine prefetches. |
| Parallel downloads | Origin media requests in flight, shared across the stream's renditions. The DASH engine starts here and adapts (see the provider's Fixed parallel downloads option). |
| Poll seconds | How often a live MPD is refreshed. |
| Playout buffer | Extra delay used to ride through short origin outages. |
| Audio delay | Positive or negative lip-sync correction in milliseconds. |
| Allow static MPD | Permit VOD/offline DASH manifests. |

Selecting multiple video qualities produces an HLS master playlist. The stream URL stays the same.

## Input and output modes

The internal remuxer is the default and does not need FFmpeg. It supports live DASH-to-HLS, HLS passthrough, live **Smooth Streaming** (`SmoothStreamingMedia`/PIFF: H.264 + AAC, PIFF `tfxd` timelines, synthesized init, CENC/clear-key compatible), buffering, CENC clear-key decryption, and HLS AES-128 decryption. Smooth manifests work with `kind: "mpd"`; PlayReady CDM licensing still uses the external key-script flow.

For a stream running on the internal engine (DASH with the default internal
input, or an HLS source with Internal engine input), the **Output** selector can
also fan the shared MPEG-TS mux out directly, with no FFmpeg process and no disk
writes:

- **SRT Server** listens on a bare port (default `9000`), `[host:]port`, or
  `srt://[host]:port` and fans MPEG-TS out to multiple simultaneous SRT callers
  (up to 32, each with a bounded backlog; a slow caller is dropped without
  blocking the rest).
- **UDP/SRT Push** sends to `udp://host:port` or `srt://host:port` (caller by
  default, `?mode=listener` to listen). UDP options are `pkt_size` (multiple of
  188), `ttl` (1–255), `iface`/`mcast_iface` (multicast outgoing interface
  address or interface name), and `localaddr` (local source IP to bind).
- **Custom TS pipe** runs an argv-style command and writes MPEG-TS to its stdin.
  No shell is implied; invoke `/bin/sh -c` explicitly for shell syntax.

These outputs are live fan-out taps of the same mux used by
`/direct/<id>.ts`: a receiver joins at the newest keyframe, output is bounded in
memory, and a dropped destination reconnects/resumes at the next keyframe with
backoff. HLS/Direct playback stays available on the stream. The stream's
**Additional MPEG-TS outputs** field (`tsOutputs` in the API) adds more sinks
alongside the primary output, one per line in the panel (`udpSrt udp://...`,
`srtServer 9000`, `customPipe command args`), so one stream can feed several
UDP/SRT/pipe destinations without FFmpeg. Native SRT requires
libsrt development files at build time (`libsrt-openssl-dev` or
`libsrt-gnutls-dev`, detected through pkg-config); when absent, those SRT modes
fall back to the supervised FFmpeg pipeline. **Custom FFmpeg output** remains
raw FFmpeg output arguments for FFmpeg-backed inputs and exits.

For HLS downloaded and served entirely by this server, select **Input/output
pipeline → Buffered HLS · download on first viewer**, save, and press **Start**.
Start arms the stream. The first viewer starts a shared FFmpeg downloader;
selected video qualities and audio tracks are copied into a rolling disk buffer
without re-encoding. All viewers read the local segments. Downloading stops
after 30 seconds without viewer requests and restarts with a fresh buffer when
someone returns. FFmpeg must be installed. Initial playback can take a few
seconds while the buffer fills. The first playlist request waits up to 20 seconds;
if the source is still unavailable, it returns 503 and the logs explain why.
Playlist count and HLS segment duration control this buffer; the other DASH
buffer controls do not apply. With no track selection, the first video and
audio track are used.

HLS proxy playlists and source probes try the configured CDNs in order after
an upstream failure, including 403. Once all fail, a stream with Session
manifest enabled runs its manifest action once and retries the fresh sources.
Refresh has a 60-second cooldown to avoid repeated script launches. Logs show
`cdnFallback` and `manifestRefresh`; a provider outage can still make every
fresh URL fail. Once refresh starts, it finishes and saves the new session even
if the requesting player disconnects, provided the stream has not changed.
CDN-specific headers returned by the script follow that CDN's
playlists and segments.

The optional [DLive scripts](scripts/providers/dlive/README.md) return shortly
after the first resolved HLS URL, retaining alternatives completed within a
one-second grace period. Install both Python files together. Use `fast=0` in
stream script parameters to wait for all players and retain the full CDN list.

FFmpeg modes run a supervised resident process for inputs or outputs that need it. Program-pipe mode runs a producer and sends its stdout to FFmpeg. The command is argv-based; shell syntax only works when you explicitly invoke a shell. For MPEG-TS-copy outputs where the source URL does not reveal the container (for example an HLS playlist backed by TS segments, or a program pipe carrying TS), enable **Copy DVB/teletext subtitles into TS output** (`copySubtitles`) to add `-map 0:s?` so DVB subtitle and teletext PES streams are preserved without transcoding. The internal remuxer consumes fMP4/DASH and carries no DVB subtitle PES; HLS TS pass-through already leaves subtitle PES untouched.

Some modes shown by the panel are reserved but not fully wired. In particular, N_m3u8DL-RE resident integration remains unimplemented; custom FFmpeg outputs still require FFmpeg.

## Playback URLs

The canonical URL is:

```text
/play/<stream-id>/index.m3u8
```

Other useful routes:

| Route | Use |
|---|---|
| `/restream/<id>/<generated-filename>` | Internal media URLs emitted by playlists. |
| `/direct/<id>` | Never-ending raw fMP4 tail. |
| `/direct/<id>.ts` | Never-ending muxed MPEG-TS tail. |
| `/download/<id>/<representation>` | Download the media currently buffered in memory. |
| `/source/<id>` | Redirect to the current source URL. |
| `/api/playlist.m3u8` | Export all streams as M3U. |
| `/api/providers/<id>/playlist.m3u8` | Export one provider as M3U. |
| `/player_api.php?username=...&password=...` | Xtream Codes-compatible live-TV API. |
| `/get.php?username=...&password=...&type=m3u_plus` | Credentialed Xtream M3U export. |
| `/xmltv.php?username=...&password=...` | Xtream XMLTV channel metadata. |
| `/ping` | Unauthenticated health check. |

When at least one playback key exists, pass it as `?key=<key>` or `Authorization: Bearer <key>`. With no playback keys, viewing URLs are open to anyone who can reach the server.

The player's **Playback user** selector controls the complete M3U8 URL, the
embedded player, copied links and panel playlist exports. Generating an API key
selects that new user automatically. The choice is remembered in this browser;
revoking it selects a remaining key, or open playback if none remain.

Each entry in **API Keys** shows its Xtream server, username (label), password
(key), and a complete **M3U playlist URL** with a Copy button. This `/get.php`
URL uses that specific account and works without a panel login. It lists all
configured channels; each stream still needs a working source and must be
started before playback. Xtream login success does not prove the source is online.

## HTTP management API

Every server-side action in the panel uses the public HTTP API. Automation does not need to click or imitate the UI.

Use a panel admin account with HTTP Basic authentication:

```bash
base=http://127.0.0.1:8787
auth='admin:your-panel-password'

curl --fail-with-body --user "$auth" "$base/api/state"
```

`/api/state` returns provider and stream IDs. Use those IDs in action routes:

```bash
stream_id=stream_...

curl --fail-with-body --user "$auth" -X POST \
  "$base/api/streams/$stream_id/start"

curl --fail-with-body --user "$auth" -X POST \
  "$base/api/streams/$stream_id/stop"
```

Viewer accounts can read management data but receive `403` for writes. Playback API keys cannot access `/api/*`.

See [API.md](API.md) for request/response fields, authentication, browser examples, provider/stream CRUD, probing, imports/exports, accounts, settings, service tools, and playback. [EVENTS.md](EVENTS.md) covers live SSE payloads, reconnecting browser clients, log events, scheduled provider events, and outgoing webhooks.

CORS allows every website origin. External browser clients send explicit Basic authentication with `credentials: "omit"`; playback uses separate keys. Use streaming `fetch` for cross-origin SSE because native EventSource cannot set an Authorization header.

**Settings → Refresh intervals** controls monitoring snapshots, panel state, logs, and script/install progress independently. Values are milliseconds: `100`–`3600000`, or `0` to pause automatic updates. Settings persist across restarts and apply without restarting. An external subscriber can choose its own rate with `/api/events?intervalMs=1500`. Source manifest `pollInterval` remains a separate seconds-based setting.

## Provider scripts

Use a provider script only when the source needs custom behavior. Common actions are:

| Action | Purpose |
|---|---|
| `login` / `pair` | Create a provider session. |
| `channels` / `events` | Return streams to import. |
| `epg` | Return guide data. |
| `manifest` | Return a fresh source URL and headers. Runs on every start of a session-manifest stream. |
| `start` / `stop` / `heartbeat` | Manage a source-side session. |
| `url`, `downloadmanifest`, `pssh`, `initparse` | Adjust pipeline inputs. |
| `cdm` | Return clear `KID:KEY` pairs from an external key workflow. Runs on every start, after `manifest`. |

Only the actions ticked for a provider are ever invoked, and `cdm` is given every KID and PSSH box ReStreamAir can find — in the manifest, in the initialization segment, or built from the KIDs when the source names no box at all.

Scripts receive flat `key=value` arguments and print text or JSON. ReStreamAir supplies a durable directory at `runtime/sessions/<provider-id>/`; **Clear session** recursively deletes it.

Start with the short working example in [SCRIPTING.md](SCRIPTING.md#five-minute-example). That guide also shows how to call script actions over HTTP.

## Decryption

For DASH CENC, enter one or more `KID:KEY` hex pairs. A single pair is used for all samples; multiple pairs are matched by KID. All four ISO/IEC 23001-7 schemes are decrypted in process, full-sample or per subsample: `cenc` (AES-CTR), `cens` (AES-CTR with a crypt/skip pattern), `cbc1` (AES-CBC) and `cbcs` (AES-CBC with a pattern, usually with a constant IV). The scheme, pattern and IV come from the init segment's `schm` and `tenc`. HLS SAMPLE-AES inside TS segments, and Smooth Streaming, are not supported.

For HLS AES-128, enter the key and optional IV. If the IV is blank, the media sequence number is used as required by HLS.

ReStreamAir does not contain Widevine, PlayReady, or FairPlay CDMs. A provider script may integrate an external authorized key workflow and return clear keys, but ReStreamAir itself does not acquire licenses.

## Authentication and security

Panel accounts have two roles:

- **Admin** — full management access.
- **Viewer** — read-only panel and API access.

Passwords are stored as PBKDF2-HMAC-SHA256 hashes. Session tokens are stored as SHA-256 hashes and survive restarts. Repeated failed sign-ins are throttled per username and client address. The last admin cannot be deleted.

The built-in server is plain HTTP. Use a TLS-terminating reverse proxy when traffic leaves a trusted network. Configure **Trusted proxies** so ReStreamAir can safely use forwarded client addresses and HTTPS status; untrusted forwarded headers are ignored.

`state.json` contains provider-script account passwords, playback keys, and session hashes. Keep it private and back it up securely.

## Install and deploy

### Download a release

Every release is a `.zip` holding the executable, `public/`, and the docs.
Unpack it and run it — there is nothing to install first:

```bash
unzip restreamair-v1.1.0-linux-x86_64.zip
cd restreamair-v1.1.0-linux-x86_64
chmod +x restreamair          # only if your unzip tool dropped the flag
./restreamair -p 1234
```

The Linux build is statically linked against musl, so it depends on no system
libraries at all — not libcurl, not libxml2, not a particular glibc. It runs the
same on a current distro and on one old enough that a normally linked binary
would refuse to start with `version GLIBC_2.38 not found`. It still trusts the
host's own CA certificates: the trust store is located at startup, so `curl`
working on the box means upstream HTTPS works here too.

One line to download the latest Linux release into `/root` and start it in the
background on port 1234 (needs `curl` and `unzip`). It runs from `/root`, so
`state.json`, `runtime/` and `logs/` stay in `/root` across upgrades, and output
goes to `/root/restreamair.log`:

```bash
cd /root && v=$(curl -fsSL https://api.github.com/repos/testingbetaversion/ReStreamAir/releases/latest | grep -m1 '"tag_name"' | cut -d'"' -f4) && curl -fLO "https://github.com/testingbetaversion/ReStreamAir/releases/download/$v/restreamair-$v-linux-x86_64.zip" && unzip -oq "restreamair-$v-linux-x86_64.zip" && chmod +x "restreamair-$v-linux-x86_64/restreamair" && nohup "./restreamair-$v-linux-x86_64/restreamair" -p 1234 --root "restreamair-$v-linux-x86_64/public" > restreamair.log 2>&1 &
```

### Install from source with one command

[`scripts/install.sh`](scripts/install.sh) installs the build dependencies
(apt, dnf, yum, apk or pacman), clones the repository, builds it, and starts the
server in the background. Pass the port and the install location:

```bash
curl -fsSL https://raw.githubusercontent.com/testingbetaversion/ReStreamAir/main/scripts/install.sh | sh -s -- --port 1234 --dir /root
```

The source goes in `<dir>/ReStreamAir-src`. The server runs from `<dir>`, so
`state.json`, `runtime/` and `logs/` live there; output goes to
`<dir>/restreamair.log`, and the process id to `<dir>/restreamair.pid`. Run the
same line again to update: it pulls, rebuilds, and restarts the server that the
previous run started, leaving your data alone. Other options: `--bind ADDR`
(default `0.0.0.0`), `--ref REF` (a branch, tag or commit; default `main`), and
`--no-start` to build only.

### Build requirements

- CMake 3.16+
- A C11/C++17 compiler
- libcurl development files
- libxml2 development files
- optional: libsrt development files (`libsrt-openssl-dev` or `libsrt-gnutls-dev`)
  for native SRT Server / SRT caller output; without them, UDP and custom-pipe
  outputs still work and SRT modes fall back to FFmpeg

Debian/Ubuntu:

```bash
sudo apt-get install -y cmake build-essential libcurl4-openssl-dev libxml2-dev
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

macOS needs Xcode Command Line Tools plus `brew install libxml2 pkg-config`. Windows builds use the repository's vcpkg manifest.

### Checks after building

Building compiles the application. Tests are separate and check behavior with
local fixtures, without using your provider accounts or live channels.
The manual **Build** workflow uses this reduced default set:

| Check | Why it remains / where it runs |
|---|---|
| CTest `selftest` | Parsing, crypto, command generation, state and platform process/thread behavior. Runs on each supported OS. |
| CTest `provider_runtime` | Provider session isolation, concurrency, timeouts and downloader policy. Runs on each supported OS. |
| `api-smoke.py` | Real HTTP server: UI serving, login, playback authorization, keys, permissions and persistence. Once on Linux. |
| `provider-options-smoke.py` | Provider options survive API saves and affect runtime configuration. Once on Linux. |
| `provider-engine-smoke.py` | Real downloader/engine behavior against local sources. Once on Linux. |
| `ts-output-smoke.py` | Native MPEG-TS fan-out: UDP push + options, custom program pipe, multi-output, Smooth/PIFF input and `--srt` multi-caller listener/caller push via libsrt (run with libsrt in Linux CI). Once on Linux. |
| `manifest-recovery-smoke.py` | 403 CDN fallback, fresh manifests/headers, cooldown and stale-request protection. Once on Linux. |
| `panel-playback-smoke.js` | The panel includes playback keys only on local playback links. Once on Linux. |
| `hls-buffer-smoke.py --multi` | First viewer starts downloading; selected qualities/audio are served locally; viewers share a worker; idle stops it. Once on Linux, with FFmpeg. |
| Native/package smoke checks | macOS/Windows binaries launch; Windows needs no third-party DLLs; the separate static Linux artifact starts on an older distro. These check the binaries being shipped. |

**Full checks** defaults off. Enabling it additionally runs ASan/UBSan memory
checks and a MinGW cross-build. Ordinary edits need only a build and the tests
for the changed behavior; the HTTP suites are no longer repeated on all three
operating systems. The standalone DLive `test_fast.py` is an offline timing
check to run when changing those optional scripts; it is not part of core CI.

### Docker

Prebuilt images for `linux/amd64` and `linux/arm64` are published on every
release:

```bash
docker run -d --name restreamair \
  -p 8787:8787 \
  -v restreamair-data:/data \
  ghcr.io/testingbetaversion/restreamair:latest
```

Tags are `latest`, the release (`1.6.0`) and its minor line (`1.6`). To build
the image yourself instead:

```bash
docker build -t restreamair .
docker run -d --name restreamair \
  -p 8787:8787 \
  -v restreamair-data:/data \
  restreamair
```

`docker-compose.yml` and `deploy/Caddyfile` provide a persistent deployment with TLS proxying. `deploy/restreamair.service` is the systemd unit template.

### Server options

```text
--port N          listening port
--bind ADDRESS    listening address
--root DIR        panel public/ directory
--refresh-web     refresh the cached panel files
--web-ref REF     fetch panel files from a tag, branch, or commit
--no-download     never download panel files
--web-refresh M   check GitHub every M minutes for newer panel files (default 10, 0 = off)
--verbose         always record debug logs (otherwise only while Logs → Verbose is open)
--max-open-files N      files held open for viewers at once (default: a quarter of `ulimit -n`)
--file-queue-timeout S  seconds a request waits for a free slot before a 503 (default 15)
--file-open-timeout S   seconds a viewer may hold a file open before it is disconnected (default 60)
```

Saved port and bind settings apply after restart. Command-line values take precedence.

A binary with no `public/` beside it downloads the panel files from GitHub at startup and, while running, swaps in a newer copy whenever `public/` changes on `main` (or `--web-ref`). A local `public/` or `--root` directory is never written to; update a checkout with `git pull`.

Files served to viewers (FFmpeg HLS segments and playlists, panel assets) stay open until the client has downloaded them. To avoid `Too many open files`, the server raises its soft descriptor limit to the hard limit at startup, keeps at most `--max-open-files` served files open, and queues further requests until a slot frees up. A client that stops reading is disconnected after `--file-open-timeout`, releasing its file. Busy replies and timeouts appear in Logs as `fileQueueFull` and `fileOpenTimeout`.

## Data layout

All mutable data is relative to the working directory:

- `state.json` — configuration, accounts, keys, sessions, and totals.
- `runtime/sessions/<provider-id>/` — provider-script session data.
- `runtime/ffmpeg/<stream-id>/` — resident FFmpeg HLS output when used.
- `logs/` — persisted logs where enabled.
- `logo-cache.json` or `logos.json` — logo lookup cache.

Internal live segments are held in bounded memory, not written to disk.

## Troubleshooting

- **`/play` stays at 503:** open Logs and check the manifest fetch or pipeline start.
- **Players request missing segments:** raise Keep count and possibly Playlist count.
- **Origin returns 403/429:** inspect the logged response, reduce poll frequency or parallel downloads, and verify headers/proxy/account limits.
- **No picture after downloading:** verify the stream's KID/key pair. The `initReady` log line names the track's scheme (`cenc`, `cens`, `cbc1` or `cbcs`), IV size and pattern.
- **Audio is out of sync:** adjust Audio delay in the stream editor.
- **`Too many open files` or `fileQueueFull` in Logs:** raise the hard limit (`LimitNOFILE=` in the systemd unit, `ulimit -Hn`, or Docker's `--ulimit nofile=`), or set `--max-open-files` explicitly.
- **Static MPD is rejected:** enable Allow offline/static MPD.
- **A panel action fails from automation:** use `--fail-with-body`; API errors return `{"error":"..."}`.

## Architecture

- `restream_base` contains portable parsing, crypto, state, process, and panel logic.
- `restream_core` contains the HTTP server, live engine, metrics, logs, and playback routing.
- `restreamair-server` registers platform/network handlers and serves the panel.
- `restream_selftest` runs deterministic core tests.
- `scripts/api-smoke.py` starts a real server and tests the management and playback APIs end to end.

## Community

Join the [ReStreamAir Discord](https://discord.gg/bb59Scbv3g) for help, questions and announcements.

## License

ReStreamAir is MIT-licensed; see [LICENSE](LICENSE). Vendored third-party code keeps its own license; see [THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md).
