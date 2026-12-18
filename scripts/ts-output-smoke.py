#!/usr/bin/env python3
"""Native MPEG-TS fan-out checks: UDP push and custom program pipe.

Runs the real server against a small local DASH origin serving structurally
valid fMP4 init/media segments, so the internal live engine binds its MPEG-TS
mux and feeds the selected output without FFmpeg. The optional --srt flag also
exercises SRT listener and caller outputs through libsrt (ctypes), when the
server was built with native SRT support.

    python3 scripts/ts-output-smoke.py --binary build/restreamair-server
"""
import argparse
import ctypes
import importlib.util
import shlex
import socket
import struct
import sys
import tempfile
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location("api_smoke", Path(__file__).with_name("api-smoke.py"))
api = importlib.util.module_from_spec(spec)
spec.loader.exec_module(api)


def box(kind, payload):
    return struct.pack(">I", 8 + len(payload)) + kind + payload


def u32(*vals):
    return struct.pack(">" + "I" * len(vals), *vals)


def build_init(video, track_id, timescale):
    ftyp = box(b"ftyp", b"isom" + u32(0))
    tkhd = box(b"tkhd", u32(0, 0, 0, track_id, 0, 0))
    mdhd = box(b"mdhd", u32(0, 0, 0, timescale, 0, 0))
    if video:
        avcC = box(b"avcC", bytes([1, 0x64, 0, 0x1E, 0xFF, 0xE1, 0, 4,
                                   0x67, 0x64, 0, 0x1E, 1, 0, 3, 0x68, 0xEE, 0x3C]))
        entry = box(b"avc1", b"\0" * 6 + bytes([0, 1]) + b"\0" * 70 + avcC)
    else:
        esds = (u32(0) + bytes([0x03, 0x19, 0, 1, 0, 0x04, 0x11, 0x40, 0x15]) +
                b"\0" * 11 + bytes([0x05, 0x02, 0x11, 0x90]))
        entry = box(b"mp4a", b"\0" * 6 + bytes([0, 1]) + b"\0" * 20 + box(b"esds", esds))
    stsd = box(b"stsd", u32(0, 1) + entry)
    return ftyp + box(b"moov", box(b"trak", tkhd + box(b"mdia", mdhd +
                      box(b"minf", box(b"stbl", stsd)))))


def build_frag(track_id, base_time, nsamp, duration, payload_len, key):
    mfhd = box(b"mfhd", u32(0, 1))
    tfhd = box(b"tfhd", u32(0x020000, track_id))
    tfdt = box(b"tfdt", bytes([1, 0, 0, 0]) + u32((base_time >> 32) & 0xFFFFFFFF,
                                                   base_time & 0xFFFFFFFF))
    trun_body = bytearray(u32(0x000705, nsamp, 0, 0x02000000 if key else 0x01010000))
    for s in range(nsamp):
        trun_body += u32(duration, payload_len + 4,
                         0x02000000 if (s == 0 and key) else 0x01010000)
    def moof_with(offset):
        body = bytearray(trun_body)
        body[8:12] = u32(offset)
        return box(b"moof", mfhd + box(b"traf", tfhd + tfdt + box(b"trun", bytes(body))))
    moof = moof_with(0)
    moof = moof_with(len(moof) + 8)
    mdat_body = bytearray()
    for s in range(nsamp):
        mdat_body += u32(payload_len)
        mdat_body.append(0x65 if (s == 0 and key) else 0x41)
        for i in range(1, payload_len):
            mdat_body.append((s + i) & 0xFF)
    return moof + box(b"mdat", bytes(mdat_body))


def build_piff_frag(track_id, base_time, nsamp, duration, payload_len, key):
    mfhd = box(b"mfhd", u32(0, 1))
    tfhd = box(b"tfhd", u32(0x020000, track_id))
    tfxd = box(b"tfxd", bytes([1, 0, 0, 0]) + struct.pack(">Q", base_time) +
               struct.pack(">Q", duration * nsamp))
    trun_body = bytearray(u32(0x000705, nsamp, 0, 0x02000000 if key else 0x01010000))
    for s in range(nsamp):
        trun_body += u32(duration, payload_len + 4,
                         0x02000000 if s == 0 and key else 0x01010000)
    def moof_with(offset):
        body = bytearray(trun_body)
        body[8:12] = u32(offset)
        return box(b"moof", mfhd + box(b"traf", tfhd + tfxd + box(b"trun", bytes(body))))
    moof = moof_with(0)
    moof = moof_with(len(moof) + 8)
    mdat_body = bytearray()
    for s in range(nsamp):
        mdat_body += u32(payload_len)
        mdat_body.append(0x65 if s == 0 and key else 0x41)
        for i in range(1, payload_len):
            mdat_body.append((s + i) & 0xFF)
    return moof + box(b"mdat", bytes(mdat_body))


class SmoothOrigin:
    """Tiny live Smooth Streaming/PIFF origin for the internal engine."""

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            path = self.path.split("?", 1)[0]
            if path.endswith("Manifest"):
                tick = int(time.monotonic())
                vt, at = tick * 10000000, tick * 48000
                body = (
                    '<SmoothStreamingMedia MajorVersion="2" MinorVersion="2" IsLive="TRUE" '
                    'Duration="0" LookAheadFragmentCount="2" DvrWindowLength="0">'
                    '<StreamIndex Type="video" Name="video" Chunks="0" TimeScale="10000000" '
                    'Url="QualityLevels({bitrate})/Fragments(video={start time})">'
                    '<QualityLevel Index="0" Bitrate="1000000" FourCC="H264" MaxWidth="640" '
                    'MaxHeight="360" CodecPrivateData="000000016764001E0000000168EE3C"/>'
                    f'<c t="{vt}" d="10000000" r="1"/></StreamIndex>'
                    '<StreamIndex Type="audio" Name="audio" Chunks="0" TimeScale="48000" '
                    'Url="QualityLevels({bitrate})/Fragments(audio={start time})">'
                    '<QualityLevel Index="0" Bitrate="128000" FourCC="AAC" SamplingRate="48000" '
                    'Channels="2" CodecPrivateData="1190"/>'
                    f'<c t="{at}" d="48000" r="1"/></StreamIndex></SmoothStreamingMedia>').encode()
                ctype = "application/vnd.ms-sstr+xml"
            elif "/Fragments(video=" in path or "/Fragments(audio=" in path:
                video = "/Fragments(video=" in path
                try:
                    t = int(path.split("=", 1)[1].rstrip(")"))
                except ValueError:
                    self.send_error(404)
                    return
                body = build_piff_frag(1, t, 2, 5000000 if video else 24000, 64 if video else 32, True)
                ctype = "video/mp4" if video else "audio/mp4"
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    def __init__(self):
        self.port = api.free_port()
        self.httpd = ThreadingHTTPServer(("127.0.0.1", self.port), self.Handler)
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    def __enter__(self):
        self.thread.start()
        return self

    def __exit__(self, *_):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=5)


class DashOrigin(api.HLSOrigin):
    """Serves a live MPD whose timeline advances once a second."""

    class Handler(BaseHTTPRequestHandler):
        def do_GET(self):
            path = self.path.split("?", 1)[0]
            if path == "/live.mpd":
                tick = int(time.monotonic())
                vt, at = tick * 90000, tick * 48000
                body = (
                    '<MPD type="dynamic" minimumUpdatePeriod="PT0.2S" '
                    'availabilityStartTime="1970-01-01T00:00:00Z"><Period>'
                    '<AdaptationSet contentType="video" mimeType="video/mp4">'
                    f'<SegmentTemplate timescale="90000" initialization="v-init.mp4" media="v-$Time$.m4s">'
                    f'<SegmentTimeline><S t="{vt}" d="90000" r="1"/></SegmentTimeline></SegmentTemplate>'
                    '<Representation id="v" bandwidth="1000000" codecs="avc1.64001e" width="640" height="360"/>'
                    '</AdaptationSet><AdaptationSet contentType="audio" mimeType="audio/mp4" lang="en">'
                    f'<SegmentTemplate timescale="48000" initialization="a-init.mp4" media="a-$Time$.m4s">'
                    f'<SegmentTimeline><S t="{at}" d="48000" r="1"/></SegmentTimeline></SegmentTemplate>'
                    '<Representation id="a" bandwidth="128000" codecs="mp4a.40.2"/>'
                    '</AdaptationSet></Period></MPD>').encode()
                ctype = "application/dash+xml"
            elif path == "/v-init.mp4":
                body, ctype = build_init(True, 1, 90000), "video/mp4"
            elif path == "/a-init.mp4":
                body, ctype = build_init(False, 1, 48000), "audio/mp4"
            elif path.startswith(("/v-", "/a-")) and path.endswith(".m4s"):
                video = path.startswith("/v-")
                try:
                    t = int(path[3:-4])
                except ValueError:
                    self.send_error(404)
                    return
                body = build_frag(1, t, 2, 45000 if video else 24000, 64 if video else 32, True)
                ctype = "video/iso.segment" if video else "audio/iso.segment"
            else:
                self.send_error(404)
                return
            self.send_response(200)
            self.send_header("Content-Type", ctype)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

        def log_message(self, *_):
            pass

    def __init__(self):
        self.port = api.free_port()
        self.httpd = ThreadingHTTPServer(("127.0.0.1", self.port), self.Handler)
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)


def ts_ok(data):
    return len(data) >= 188 and len(data) % 188 == 0 and all(
        data[i] == 0x47 for i in range(0, len(data), 188))


def add_stream(client, base, name, mode, target, extra=None, url_path="/live.mpd"):
    status, state, _ = client.json("POST", "/api/providers", {"name": name})
    assert status == 200, state
    provider = next(p for p in state["providers"] if p["name"] == name)
    route = f"/api/providers/{provider['id']}"
    options = {
        "httpGetAttempts": 1, "httpGetTimeoutSeconds": 2, "retryNewManifestCount": 0,
        "noRestartOnError": True, "restartDelaySeconds": 1, "dontWaitForFullPlaylist": True,
        "hlsFragmentDurationSeconds": 1, "stalledStreamTimeoutSeconds": 20,
    }
    status, state, _ = client.json("PUT", route, {"name": name, "options": options})
    assert status == 200, state
    body = {"name": "Out", "kind": "mpd", "url": base + url_path, "inputMode": "internal",
            "outputMode": mode, "outputTarget": target, "parallelDownloads": 2}
    if extra:
        body.update(extra)
    status, state, _ = client.json("POST", route + "/streams", body)
    assert status == 200, state
    stream = next(s for p in state["providers"] if p["id"] == provider["id"] for s in p["streams"])
    if mode == "customPipe" or not mode.startswith(("srt", "udp")):
        pass
    return stream["id"]


def logs(client, sid):
    status, result, _ = client.json("GET", f"/api/logs?streamId={sid}&limit=400")
    assert status == 200
    return result["entries"]


def wait_for(predicate, seconds=10, message="condition"):
    until = time.time() + seconds
    while time.time() < until:
        value = predicate()
        if value:
            return value
        time.sleep(0.1)
    raise AssertionError(f"timed out waiting for {message}")


class SrtLib:
    def __init__(self):
        self.lib = None
        for name in ("libsrt-gnutls.so.1.5", "libsrt-openssl.so.1.5", "libsrt.so.1.5", "libsrt.so"):
            try:
                self.lib = ctypes.CDLL(name)
                break
            except OSError:
                continue
        if not self.lib:
            raise RuntimeError("libsrt shared library not found")
        lib = self.lib
        lib.srt_startup.restype = ctypes.c_int
        lib.srt_create_socket.restype = ctypes.c_int32
        lib.srt_bind.argtypes = [ctypes.c_int32, ctypes.c_void_p, ctypes.c_int]
        lib.srt_listen.argtypes = [ctypes.c_int32, ctypes.c_int]
        lib.srt_accept.argtypes = [ctypes.c_int32, ctypes.c_void_p, ctypes.c_void_p]
        lib.srt_accept.restype = ctypes.c_int32
        lib.srt_connect.argtypes = [ctypes.c_int32, ctypes.c_void_p, ctypes.c_int]
        lib.srt_recvmsg.argtypes = [ctypes.c_int32, ctypes.c_char_p, ctypes.c_int]
        lib.srt_close.argtypes = [ctypes.c_int32]
        lib.srt_setsockflag.argtypes = [ctypes.c_int32, ctypes.c_int, ctypes.c_void_p, ctypes.c_int]
        lib.srt_getsockstate.argtypes = [ctypes.c_int32]
        lib.srt_getsockstate.restype = ctypes.c_int
        lib.srt_startup()

    def addr(self, port):
        class SockaddrIn(ctypes.Structure):
            _fields_ = [("sin_family", ctypes.c_ushort), ("sin_port", ctypes.c_ushort),
                        ("sin_addr", ctypes.c_uint32), ("sin_zero", ctypes.c_ubyte * 8)]
        a = SockaddrIn()
        a.sin_family = socket.AF_INET
        a.sin_port = socket.htons(port)
        a.sin_addr = struct.unpack("=I", socket.inet_aton("127.0.0.1"))[0]
        return a

    def socket(self):
        lib = self.lib
        s = lib.srt_create_socket()
        syn = ctypes.c_bool(False)
        lib.srt_setsockflag(s, 2, ctypes.byref(syn), ctypes.sizeof(syn))   # RCVSYN
        lib.srt_setsockflag(s, 1, ctypes.byref(syn), ctypes.sizeof(syn))   # SNDSYN
        live = ctypes.c_int(0)                                              # SRTT_LIVE
        lib.srt_setsockflag(s, 50, ctypes.byref(live), ctypes.sizeof(live))  # TRANSTYPE
        return s

    def receive(self, sock, want=1316 * 4, timeout=8.0):
        buf = ctypes.create_string_buffer(1316)
        data = bytearray()
        until = time.time() + timeout
        while time.time() < until and len(data) < want:
            n = self.lib.srt_recvmsg(sock, buf, 1316)
            if n > 0:
                data += buf.raw[:n]
            elif n < 0:
                time.sleep(0.02)
        return bytes(data)


def test_udp(client, base, workdir):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 0))
    port = sock.getsockname()[1]
    sock.settimeout(0.5)
    sid = add_stream(client, base, "TS UDP", "udpSrt",
                     f"udp://127.0.0.1:{port}?pkt_size=1316&ttl=1&iface=127.0.0.1&localaddr=127.0.0.1")
    status, _, _ = client.json("POST", f"/api/streams/{sid}/start", {})
    assert status == 200
    packets = []
    until = time.time() + 10
    while time.time() < until and sum(len(p) for p in packets) < 1316 * 6:
        try:
            packets.append(sock.recvfrom(65535)[0])
        except socket.timeout:
            pass
    assert len(packets) >= 4 and all(len(p) == 1316 and p[0] == 0x47 for p in packets)
    assert ts_ok(b"".join(packets))
    events = {e["event"] for e in logs(client, sid)}
    assert "tsOutput" in events and "tsOutputReady" in events and "ffmpegStart" not in events
    status, _, _ = client.json("POST", f"/api/streams/{sid}/stop", {})
    assert status == 200
    time.sleep(0.8)
    sock.settimeout(0.2)
    drained = 0
    while True:
        try:
            sock.recvfrom(65535)
            drained += 1
        except socket.timeout:
            break
    sock.close()
    assert drained == 0, f"{drained} UDP packets arrived after stop"
    print("PASS: native UDP push without FFmpeg (options applied, 1316-byte TS datagrams, stops cleanly)",
          flush=True)


def test_pipe(client, base, workdir):
    capture = Path(workdir) / "capture.py"
    output = Path(workdir) / "captured.ts"
    capture.write_text(
        "import sys\n"
        "with open(sys.argv[1], 'wb') as f:\n"
        "    while True:\n"
        "        b = sys.stdin.buffer.read(4096)\n"
        "        if not b: break\n"
        "        f.write(b); f.flush()\n")
    target = f"{shlex.quote(sys.executable)} {shlex.quote(str(capture))} {shlex.quote(str(output))}"
    sid = add_stream(client, base, "TS Pipe", "customPipe", target)
    status, _, _ = client.json("POST", f"/api/streams/{sid}/start", {})
    assert status == 200
    wait_for(lambda: output.exists() and output.stat().st_size >= 188 * 20, 10, "pipe output bytes")
    events = {e["event"] for e in logs(client, sid)}
    assert "tsOutput" in events and "tsPipeStart" in events and "ffmpegStart" not in events
    status, _, _ = client.json("POST", f"/api/streams/{sid}/stop", {})
    assert status == 200
    time.sleep(0.8)
    data = output.read_bytes()
    assert len(data) >= 188 * 10 and ts_ok(data[:len(data) // 188 * 188])
    print("PASS: native custom TS pipe without FFmpeg (argv command fed on stdin)", flush=True)


def test_smooth(client, workdir):
    with SmoothOrigin() as origin:
        udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        udp.bind(("127.0.0.1", 0))
        udp.settimeout(0.5)
        port = udp.getsockname()[1]
        base = f"http://127.0.0.1:{origin.port}"
        sid = add_stream(client, base, "Smooth TS", "udpSrt", f"udp://127.0.0.1:{port}",
                         url_path="/Manifest")
        status, _, _ = client.json("POST", f"/api/streams/{sid}/start", {})
        assert status == 200
        packets = []
        until = time.time() + 12
        while time.time() < until and sum(len(p) for p in packets) < 1316 * 4:
            try:
                packets.append(udp.recvfrom(65535)[0])
            except socket.timeout:
                pass
        assert packets and all(len(p) == 1316 and p[0] == 0x47 for p in packets)
        assert ts_ok(b"".join(packets))
        entries = logs(client, sid)
        assert any(e["event"] == "tsOutputReady" for e in entries)
        assert not any(e["event"] == "ffmpegStart" for e in entries)
        assert client.json("POST", f"/api/streams/{sid}/stop", {})[0] == 200
        udp.close()
        print("PASS: Smooth Streaming / PIFF input (synthesized init, tfxd timeline, live TS output)",
              flush=True)


def test_multi_output(client, base, workdir):
    udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    udp.bind(("127.0.0.1", 0))
    udp.settimeout(0.5)
    udp_port = udp.getsockname()[1]
    capture = Path(workdir) / "capture-multi.py"
    output = Path(workdir) / "captured-multi.ts"
    capture.write_text(
        "import sys\n"
        "with open(sys.argv[1], 'wb') as f:\n"
        "    while True:\n"
        "        b = sys.stdin.buffer.read(4096)\n"
        "        if not b: break\n"
        "        f.write(b); f.flush()\n")
    command = f"{shlex.quote(sys.executable)} {shlex.quote(str(capture))} {shlex.quote(str(output))}"
    extras = [
        {"mode": "udpSrt", "target": f"udp://127.0.0.1:{udp_port}"},
        {"mode": "customPipe", "target": command},
    ]
    sid = add_stream(client, base, "TS Multi", "hls", "", extra={"tsOutputs": extras})
    status, state, _ = client.json("GET", "/api/state")
    assert status == 200
    stream = next(s for p in state["providers"] for s in p["streams"] if s["id"] == sid)
    assert len(stream.get("tsOutputs", [])) == 2
    status, _, _ = client.json("POST", f"/api/streams/{sid}/start", {})
    assert status == 200
    packets = []
    until = time.time() + 10
    while time.time() < until:
        try:
            packets.append(udp.recvfrom(65535)[0])
        except socket.timeout:
            pass
        if packets and output.exists() and output.stat().st_size >= 188 * 20:
            break
    assert len(packets) >= 2 and all(len(p) == 1316 and p[0] == 0x47 for p in packets)
    assert ts_ok(b"".join(packets))
    data = output.read_bytes() if output.exists() else b""
    assert len(data) >= 188 * 10 and ts_ok(data[:len(data) // 188 * 188])
    entries = logs(client, sid)
    assert sum(1 for e in entries if e["event"] == "tsOutput") >= 2
    assert not any(e["event"] == "ffmpegStart" for e in entries)
    assert client.json("POST", f"/api/streams/{sid}/stop", {})[0] == 200
    time.sleep(0.8)
    udp.close()
    print("PASS: multiple native TS outputs on one stream (UDP + custom pipe alongside HLS)", flush=True)


def test_srt(client, base, workdir):
    try:
        srt = SrtLib()
    except RuntimeError as exc:
        print(f"SKIP: native SRT ({exc})", flush=True)
        return
    # Server listens, test caller pulls raw TS bytes.
    port = api.free_port()
    sid = add_stream(client, base, "TS SRT Server", "srtServer", f"127.0.0.1:{port}")
    status, _, _ = client.json("POST", f"/api/streams/{sid}/start", {})
    if status != 200:
        print("SKIP: native SRT is not compiled into this build (and FFmpeg is unavailable)", flush=True)
        return
    def native_configured():
        entries = logs(client, sid)
        if any("native MPEG-TS output configured: srtServer" in e.get("message", "") for e in entries):
            return "native"
        if any(e.get("event") == "ffmpegStart" for e in entries):
            return "fallback"
        return None
    outcome = wait_for(native_configured, 6, "SRT output mode selection")
    if outcome != "native":
        client.json("POST", f"/api/streams/{sid}/stop", {})
        print("SKIP: native SRT is not compiled into this build", flush=True)
        return
    wait_for(lambda: "tsOutputReady" in {e["event"] for e in logs(client, sid)}, 8, "SRT listener")
    sock1 = srt.socket()
    sock2 = srt.socket()
    a = srt.addr(port)
    assert srt.lib.srt_connect(sock1, ctypes.byref(a), ctypes.sizeof(a)) == 0
    assert srt.lib.srt_connect(sock2, ctypes.byref(a), ctypes.sizeof(a)) == 0
    data1 = srt.receive(sock1)
    assert len(data1) >= 1316 * 2 and ts_ok(data1)
    # The second caller is served concurrently, and keeps receiving after the
    # first disconnects.
    srt.lib.srt_close(sock1)
    data2 = srt.receive(sock2)
    assert len(data2) >= 1316 * 2 and ts_ok(data2)
    srt.lib.srt_close(sock2)
    events = logs(client, sid)
    assert sum(1 for e in events if e["event"] == "tsOutputConnect" and "connected" in e.get("message", "")) >= 2
    client.json("POST", f"/api/streams/{sid}/stop", {})
    time.sleep(0.5)

    # Server pushes (caller) to our listener.
    port2 = api.free_port()
    listener = srt.socket()
    reuse = ctypes.c_int(1)
    srt.lib.srt_setsockflag(listener, 15, ctypes.byref(reuse), 4)  # REUSEADDR
    a2 = srt.addr(port2)
    assert srt.lib.srt_bind(listener, ctypes.byref(a2), ctypes.sizeof(a2)) == 0
    assert srt.lib.srt_listen(listener, 2) == 0
    accepted = {}
    def accept_and_read():
        client_sock = -1
        until = time.time() + 8
        while time.time() < until and client_sock < 0:
            client_sock = srt.lib.srt_accept(listener, None, None)
            if client_sock < 0:
                time.sleep(0.02)
        if client_sock >= 0:
            accepted["data"] = srt.receive(client_sock)
            srt.lib.srt_close(client_sock)
    thread = threading.Thread(target=accept_and_read)
    thread.start()
    sid2 = add_stream(client, base, "TS SRT Push", "udpSrt", f"srt://127.0.0.1:{port2}?latency=120")
    status, _, _ = client.json("POST", f"/api/streams/{sid2}/start", {})
    assert status == 200
    thread.join(timeout=12)
    data2 = accepted.get("data", b"")
    assert len(data2) >= 1316 * 2 and ts_ok(data2)
    client.json("POST", f"/api/streams/{sid2}/stop", {})
    srt.lib.srt_close(listener)
    print("PASS: native multi-caller SRT listener and caller push without FFmpeg", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--binary", default="build/restreamair-server")
    parser.add_argument("--srt", action="store_true", help="also test native SRT listener/caller via libsrt")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="rs-tsout-") as workdir:
        with api.Server(args.binary, workdir, api.free_port()) as server, DashOrigin() as origin:
            client = api.Client(server.port)
            status, _, _ = client.request("POST", "/api/auth/setup",
                                          {"username": api.ADMIN_USER, "password": api.ADMIN_PASS})
            assert status == 200
            base = f"http://127.0.0.1:{origin.port}"
            test_udp(client, base, workdir)
            test_pipe(client, base, workdir)
            test_smooth(client, workdir)
            test_multi_output(client, base, workdir)
            if args.srt:
                test_srt(client, base, workdir)
    print("TS output smoke: all checks PASS", flush=True)


if __name__ == "__main__":
    main()
