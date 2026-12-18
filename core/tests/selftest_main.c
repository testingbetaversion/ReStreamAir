// Known-answer self-test for the C core. Three kinds of check live here:
//
//   * Published NIST/FIPS/RFC vectors for the crypto, so a build proves its
//     SHA-256, PBKDF2 and AES produce the right bytes on that platform rather
//     than merely compiling, including the multi-block and streaming cases.
//   * Frozen goldens (goldens.h) for the URL resolver, playlist rewriter and
//     ffmpeg argument builder — the output those modules are contracted to
//     produce for the fixtures in fixtures.h.
//   * Policy tables for decisions the live engine makes under load (the
//     catch-up plan, the falling-behind classifier), which are pure functions
//     precisely so they can be tested without a live origin.
//
// No test framework: a failure prints what broke and exits non-zero, which is
// all ctest and CI need.

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rs_aes.h"
#include "rs_auth.h"
#include "rs_cdm.h"
#include "rs_cenc.h"
#include "rs_crypto.h"
#include "rs_ffargs.h"
#include "rs_json.h"
#include "rs_live.h"
#include "rs_logo.h"
#include "rs_m3u8.h"
#include "rs_mpegts.h"
#include "rs_metrics.h"
#include "rs_netmatch.h"
#include "rs_panel.h"
#include "rs_provider_options.h"
#include "rs_proc.h"
#include "rs_state.h"
#include "rs_thread.h"
#include "rs_tsout.h"
#include "rs_ttml.h"
#include "rs_url.h"

#include "fixtures.h"
#include "goldens.h"

static int checks_run = 0;
static int failures = 0;

typedef struct { int count; long long total; bool saw_ip1; bool saw_ip2; } metrics_capture;
static void capture_connection(void *opaque, const char *stream_id, const char *identity,
                               const char *client_ip, const char *user_agent,
                               long long uptime, int errors, double bps, int64_t total) {
    (void)stream_id; (void)identity; (void)user_agent; (void)uptime; (void)errors; (void)bps;
    metrics_capture *c = (metrics_capture *)opaque;
    c->count++; c->total += total;
    if (strcmp(client_ip, "10.0.0.1") == 0) c->saw_ip1 = true;
    if (strcmp(client_ip, "10.0.0.2") == 0) c->saw_ip2 = true;
}

static void fail(const char *name, const char *detail) {
    failures++;
    fprintf(stderr, "FAIL %s\n", name);
    if (detail && detail[0]) fprintf(stderr, "     %s\n", detail);
}

static void check(const char *name, bool condition) {
    checks_run++;
    if (!condition) fail(name, NULL);
}

static void check_str(const char *name, const char *actual, const char *expected) {
    checks_run++;
    if (!actual || strcmp(actual, expected) != 0) {
        failures++;
        fprintf(stderr, "FAIL %s\n     expected: %s\n     actual:   %s\n",
                name, expected, actual ? actual : "(null)");
    }
}

// Provider "Default video" applied to an HLS master: first rule that keeps a
// variant wins, I-frame variants follow it, and a rule that matches nothing
// falls through instead of leaving the player with an empty master.
static void test_m3u8_filter_master(void) {
    const char *master =
        "#EXTM3U\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"a\",NAME=\"pt\",URI=\"audio.m3u8\"\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=8400000,RESOLUTION=1920x1080,CODECS=\"avc1.640028,mp4a.40.2\",AUDIO=\"a\"\n"
        "v1080.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=4000000,RESOLUTION=1280x720,CODECS=\"avc1.64001f,mp4a.40.2\",AUDIO=\"a\"\n"
        "v720.m3u8\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=1200000,RESOLUTION=640x360,CODECS=\"avc1.4d401e,mp4a.40.2\",AUDIO=\"a\"\n"
        "v360.m3u8\n"
        "#EXT-X-I-FRAME-STREAM-INF:BANDWIDTH=300000,RESOLUTION=1920x1080,URI=\"i1080.m3u8\"\n"
        "#EXT-X-I-FRAME-STREAM-INF:BANDWIDTH=100000,RESOLUTION=640x360,URI=\"i360.m3u8\"\n";
    char *out = rs_m3u8_filter_master_video(master, "height<=720", false);
    check("m3u8/filter: height<=720 drops 1080p", out && !strstr(out, "v1080.m3u8") && !strstr(out, "RESOLUTION=1920x1080"));
    check("m3u8/filter: height<=720 keeps 720p and 360p", out && strstr(out, "v720.m3u8") && strstr(out, "v360.m3u8"));
    check("m3u8/filter: keeps audio and i-frame under the cap", out && strstr(out, "audio.m3u8") && strstr(out, "i360.m3u8"));
    rs_free(out);
    out = rs_m3u8_filter_master_video(master, "height<=240,bandwidth<=2000000", false);
    check("m3u8/filter: falls through to the next rule", out && strstr(out, "v360.m3u8") && !strstr(out, "v720.m3u8"));
    rs_free(out);
    out = rs_m3u8_filter_master_video(master, "height<=100", false);
    check("m3u8/filter: nothing matches, nothing removed", out && strstr(out, "v1080.m3u8") && strstr(out, "v360.m3u8"));
    rs_free(out);
    out = rs_m3u8_filter_master_video(master, "worst", false);
    check("m3u8/filter: worst keeps only the lowest", out && strstr(out, "v360.m3u8") && !strstr(out, "v720.m3u8"));
    rs_free(out);
    out = rs_m3u8_filter_master_video(master, "id=video_1", false);
    check("m3u8/filter: dash-only rule is ignored", out && strstr(out, "v1080.m3u8"));
    rs_free(out);
    check("m3u8/filter: empty filter is a no-op", rs_m3u8_filter_master_video(master, "", false) == NULL);
    check("m3u8/filter: media playlist is a no-op",
          rs_m3u8_filter_master_video("#EXTM3U\n#EXTINF:5,\na.ts\n", "height<=720", false) == NULL);
    out = rs_m3u8_filter_master_video(master, "height<=720", true);
    check("m3u8/filter: single keeps only the best under the cap",
          out && strstr(out, "v720.m3u8") && !strstr(out, "v360.m3u8") && !strstr(out, "v1080.m3u8"));
    check("m3u8/filter: single drops i-frame variants, keeps audio",
          out && !strstr(out, "I-FRAME") && strstr(out, "audio.m3u8"));
    rs_free(out);
    out = rs_m3u8_filter_master_video(master, "", true);
    check("m3u8/filter: single with no rule keeps the best overall",
          out && strstr(out, "v1080.m3u8") && !strstr(out, "v720.m3u8"));
    rs_free(out);
}

// HLS sources for the internal engine: rendition picking from a master and
// reading a media playlist into the engine's segment window.
static void test_hls_engine_source(void) {
    const char *master =
        "#EXTM3U\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",NAME=\"Portugues\",LANGUAGE=\"pt-BR\",DEFAULT=YES,URI=\"a/pt.m3u8?t=1\"\n"
        "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aac\",NAME=\"SAP\",LANGUAGE=\"und\",URI=\"a/sap.m3u8?t=1\"\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=8400000,RESOLUTION=1920x1080,CODECS=\"avc1.640028,mp4a.40.2\",AUDIO=\"aac\"\n"
        "v1080.m3u8?t=1\n"
        "#EXT-X-STREAM-INF:BANDWIDTH=4000000,RESOLUTION=1280x720,CODECS=\"avc1.64001f,mp4a.40.2\",AUDIO=\"aac\"\n"
        "v720.m3u8?t=1\n";
    rs_hls_pick pick;
    check("hls-engine/pick", rs_hls_pick_renditions(master, "https://cdn.example/live/master.m3u8", "height<=720", "", &pick) == 0);
    check_str("hls-engine/video-uri", pick.video_uri, "https://cdn.example/live/v720.m3u8?t=1");
    check_str("hls-engine/video-id-stable", pick.video_id, "hlsv-720p-1");
    rs_hls_pick_dispose(&pick);
    // A live packager re-measures BANDWIDTH on every fetch; the id must not
    // follow it, or each poll reads as a track change and restarts the stream.
    {
        const char *drift =
            "#EXTM3U\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=7490000,RESOLUTION=1280x720,CODECS=\"avc1.640028,mp4a.40.2\"\n"
            "tracks-v1a1/mono.m3u8?token=a\n";
        const char *drift2 =
            "#EXTM3U\n"
            "#EXT-X-STREAM-INF:BANDWIDTH=7660000,RESOLUTION=1280x720,CODECS=\"avc1.640028,mp4a.40.2\"\n"
            "tracks-v1a1/mono.m3u8?token=a\n";
        rs_hls_pick p1, p2;
        bool ok = rs_hls_pick_renditions(drift, "https://cdn.example/x/index.m3u8", "", "", &p1) == 0 &&
                  rs_hls_pick_renditions(drift2, "https://cdn.example/x/index.m3u8", "", "", &p2) == 0;
        check("hls-engine/video-id-ignores-bandwidth-drift", ok && p1.video_id && p2.video_id &&
              strcmp(p1.video_id, p2.video_id) == 0);
        if (ok) { rs_hls_pick_dispose(&p1); rs_hls_pick_dispose(&p2); }
    }
    check("hls-engine/pick", rs_hls_pick_renditions(master, "https://cdn.example/live/master.m3u8", "height<=720", "", &pick) == 0);
    check_str("hls-engine/video-codecs", pick.video_codecs, "avc1.64001f");
    check_str("hls-engine/audio-default", pick.audio_uri, "https://cdn.example/live/a/pt.m3u8?t=1");
    check_str("hls-engine/audio-codecs", pick.audio_codecs, "mp4a.40.2");
    rs_hls_pick_dispose(&pick);
    check("hls-engine/pick-lang", rs_hls_pick_renditions(master, "https://cdn.example/live/master.m3u8", "", "lang=und", &pick) == 0 &&
          pick.audio_uri && strstr(pick.audio_uri, "sap.m3u8") && strstr(pick.video_uri, "v1080"));
    rs_hls_pick_dispose(&pick);

    const char *media =
        "#EXTM3U\n#EXT-X-TARGETDURATION:6\n#EXT-X-MEDIA-SEQUENCE:500\n"
        "#EXT-X-KEY:METHOD=SAMPLE-AES-CTR,URI=\"data:text/plain;base64,AAAA\",KEYFORMAT=\"urn:uuid:edef8ba9-79d6-4ace-a3c8-27dcd51d21ed\"\n"
        "#EXT-X-MAP:URI=\"init.mp4\"\n"
        "#EXTINF:5.005,\nseg500.m4s\n#EXTINF:5.005,\nseg501.m4s\n#EXTINF:4.900,\nseg502.m4s\n";
    rs_hls_media m;
    char err[160];
    check("hls-engine/media-parse", rs_hls_media_parse(media, "https://cdn.example/v/index.m3u8", 2, &m, err, sizeof(err)) == 0);
    check("hls-engine/media-window", m.count == 2 && m.segments[0].sequence == 501 && m.segments[1].sequence == 502);
    check_str("hls-engine/media-init", m.init_url, "https://cdn.example/v/init.mp4");
    check("hls-engine/media-duration", m.target_duration == 6 && m.segments[1].duration > 4.89 && m.segments[1].duration < 4.91 && !m.ended);
    rs_hls_media_dispose(&m);
    check("hls-engine/aes128-refused",
          rs_hls_media_parse("#EXTM3U\n#EXT-X-KEY:METHOD=AES-128,URI=\"k\"\n#EXTINF:4,\na.ts\n", "https://x/y.m3u8", 0, &m, err, sizeof(err)) != 0 &&
          strstr(err, "AES-128"));
    // fMP4 cbcs with EXT-X-KEY written before EXT-X-MAP (TV4's packager).
    check("hls-engine/sample-aes-key-before-map",
          rs_hls_media_parse("#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://k\"\n#EXT-X-MAP:URI=\"init.mp4\"\n#EXTINF:4,\na.m4s\n", "https://x/y.m3u8", 0, &m, err, sizeof(err)) == 0 &&
          m.count == 1 && m.init_url);
    rs_hls_media_dispose(&m);
    check("hls-engine/sample-aes-ts-refused",
          rs_hls_media_parse("#EXTM3U\n#EXT-X-KEY:METHOD=SAMPLE-AES,URI=\"skd://k\"\n#EXTINF:4,\na.ts\n", "https://x/y.m3u8", 0, &m, err, sizeof(err)) != 0);
    check("ffmpeg/version-gate",
          !rs_ffmpeg_version_at_least("ffmpeg version 4.2.7-0ubuntu0.1 Copyright (c) 2000-2022", 4, 4) &&
          rs_ffmpeg_version_at_least("ffmpeg version 4.4.2-0ubuntu0.22.04.1", 4, 4) &&
          rs_ffmpeg_version_at_least("ffmpeg version 7.1 Copyright", 4, 4) &&
          rs_ffmpeg_version_at_least("ffmpeg version n4.4.1", 4, 4) &&
          !rs_ffmpeg_version_at_least("ffmpeg version n4.3", 4, 4) &&
          rs_ffmpeg_version_at_least("ffmpeg version N-112345-gabcdef", 4, 4) &&
          rs_ffmpeg_version_at_least("ffmpeg version 2024-03-01-git-abc-full_build", 4, 4) &&
          rs_ffmpeg_version_at_least(NULL, 4, 4));
    check("hls-engine/ended", rs_hls_media_parse("#EXTM3U\n#EXTINF:4,\na.ts\n#EXT-X-ENDLIST\n", "https://x/y.m3u8", 0, &m, err, sizeof(err)) == 0 && m.ended && m.count == 1);
    rs_hls_media_dispose(&m);
    // A key rotation in the window: each segment keeps the MAP it is under,
    // and the playlist's init is the newest one.
    check("hls-engine/rotation-parse",
          rs_hls_media_parse("#EXTM3U\n#EXT-X-MAP:URI=\"map96.mp4\"\n#EXTINF:2,\na.m4s\n#EXTINF:2,\nb.m4s\n"
                             "#EXT-X-MAP:URI=\"map97.mp4\"\n#EXTINF:2,\nc.m4s\n",
                             "https://x/v/y.m3u8", 0, &m, err, sizeof(err)) == 0 && m.count == 3);
    check_str("hls-engine/rotation-newest-init", m.init_url, "https://x/v/map97.mp4");
    check_str("hls-engine/rotation-old-segment", m.segments[0].init_url, "https://x/v/map96.mp4");
    check_str("hls-engine/rotation-new-segment", m.segments[2].init_url, "https://x/v/map97.mp4");
    rs_hls_media_dispose(&m);
    // Trimming to the newest segments frees the dropped ones' init URLs too.
    check("hls-engine/rotation-window",
          rs_hls_media_parse("#EXTM3U\n#EXT-X-MAP:URI=\"m1.mp4\"\n#EXTINF:2,\na.m4s\n#EXT-X-MAP:URI=\"m2.mp4\"\n#EXTINF:2,\nb.m4s\n",
                             "https://x/y.m3u8", 1, &m, err, sizeof(err)) == 0 && m.count == 1 &&
          m.segments[0].init_url && !strcmp(m.segments[0].init_url, "https://x/m2.mp4"));
    rs_hls_media_dispose(&m);
}

static void test_metrics_connections(void) {
    rs_metrics *m = rs_metrics_create();
    rs_metrics_record(m, "stream-a", "shared-key", "10.0.0.1", "Player A", 1000);
    rs_metrics_record(m, "stream-a", "shared-key", "10.0.0.2", "Player B", 2000);
    metrics_capture capture = {0};
    rs_metrics_each_connection(m, capture_connection, &capture);
    check("metrics/shared-key-keeps-distinct-ips", capture.count == 2 && capture.saw_ip1 && capture.saw_ip2);
    check("metrics/per-client-totals", capture.total == 3000);
    check("metrics/stream-client-count", rs_metrics_active_clients(m, "stream-a") == 2);
    rs_metrics_destroy(m);
}

// --- hex helpers ------------------------------------------------------------

static size_t from_hex(const char *hex, uint8_t *out, size_t out_cap) {
    size_t len = strlen(hex) / 2;
    if (len > out_cap) {
        fprintf(stderr, "internal error: hex literal too long\n");
        exit(2);
    }
    for (size_t i = 0; i < len; i++) {
        unsigned value = 0;
        sscanf(hex + i * 2, "%2x", &value);
        out[i] = (uint8_t)value;
    }
    return len;
}

static void to_hex(const uint8_t *bytes, size_t len, char *out) {
    for (size_t i = 0; i < len; i++) sprintf(out + i * 2, "%02x", bytes[i]);
    out[len * 2] = '\0';
}

static void check_hex(const char *name, const uint8_t *bytes, size_t len, const char *expected) {
    char actual[256];
    if (len * 2 + 1 > sizeof(actual)) {
        fail(name, "digest too long for the comparison buffer");
        return;
    }
    to_hex(bytes, len, actual);
    check_str(name, actual, expected);
}

// A missing key means the goldens and this file have drifted apart, which is a
// broken test rather than
// a failing one.
static const char *golden(const char *key) {
    for (size_t i = 0; i < sizeof(rs_goldens) / sizeof(rs_goldens[0]); i++) {
        if (strcmp(rs_goldens[i].key, key) == 0) return rs_goldens[i].value;
    }
    fprintf(stderr, "internal error: no golden named '%s' — rerun scripts/gen-goldens.py\n", key);
    exit(2);
}

// --- crypto -----------------------------------------------------------------

static void test_sha256(void) {
    uint8_t digest[RS_SHA256_DIGEST_LEN];

    rs_sha256((const uint8_t *)"abc", 3, digest);
    check_hex("sha256/abc", digest, sizeof(digest),
              "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");

    rs_sha256((const uint8_t *)"", 0, digest);
    check_hex("sha256/empty", digest, sizeof(digest),
              "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");

    // 448 bits, so padding spills into a second block.
    const char *two_block = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    rs_sha256((const uint8_t *)two_block, strlen(two_block), digest);
    check_hex("sha256/two-block", digest, sizeof(digest),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    // The same input fed in awkward chunks must land on the same digest — the
    // streaming path has no counterpart in a one-shot implementation.
    rs_sha256_ctx ctx;
    rs_sha256_init(&ctx);
    size_t offsets[] = {1, 13, 64, 65};
    size_t position = 0;
    for (size_t i = 0; i < sizeof(offsets) / sizeof(offsets[0]) && position < strlen(two_block); i++) {
        size_t take = offsets[i];
        if (position + take > strlen(two_block)) take = strlen(two_block) - position;
        rs_sha256_update(&ctx, (const uint8_t *)two_block + position, take);
        position += take;
    }
    if (position < strlen(two_block)) {
        rs_sha256_update(&ctx, (const uint8_t *)two_block + position, strlen(two_block) - position);
    }
    rs_sha256_final(&ctx, digest);
    check_hex("sha256/streaming", digest, sizeof(digest),
              "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");

    // Exactly one block, and one byte past it: the boundary the padding gets
    // wrong most easily.
    uint8_t block[65];
    memset(block, 'a', sizeof(block));
    rs_sha256(block, 64, digest);
    check_hex("sha256/64-bytes", digest, sizeof(digest),
              "ffe054fe7ae0cb6dc65c3af9b61d5209f439851db43d0ba5997337df154668eb");
    rs_sha256(block, 65, digest);
    check_hex("sha256/65-bytes", digest, sizeof(digest),
              "635361c48bb9eab14198e76ea8ab7f1a41685d6ad62aa9146d301d4f17eb0ae0");
}

static void test_hmac(void) {
    uint8_t digest[RS_SHA256_DIGEST_LEN];
    uint8_t key[200];

    // RFC 4231 case 1
    memset(key, 0x0b, 20);
    rs_hmac_sha256(key, 20, (const uint8_t *)"Hi There", 8, digest);
    check_hex("hmac/rfc4231-1", digest, sizeof(digest),
              "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");

    // RFC 4231 case 2 — a key shorter than the digest.
    rs_hmac_sha256((const uint8_t *)"Jefe", 4, (const uint8_t *)"what do ya want for nothing?", 28, digest);
    check_hex("hmac/rfc4231-2", digest, sizeof(digest),
              "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");

    // RFC 4231 case 6 — a 131-byte key, which must be hashed down first.
    memset(key, 0xaa, 131);
    rs_hmac_sha256(key, 131, (const uint8_t *)"Test Using Larger Than Block-Size Key - Hash Key First", 54,
                   digest);
    check_hex("hmac/rfc4231-6", digest, sizeof(digest),
              "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");

    // A key of exactly one block, where the "hash it first" branch must not
    // fire. Value from Python's hmac, an implementation unrelated to this one.
    memset(key, 0x0c, 64);
    rs_hmac_sha256(key, 64, (const uint8_t *)"block-sized key", 15, digest);
    check_hex("hmac/block-sized-key", digest, sizeof(digest),
              "b8f2ae281ed73e99880decadfae4c149bcd78c9d7360cd2f07e5ddf8f44e1e72");
}

static void test_pbkdf2(void) {
    uint8_t derived[64];

    // RFC 7914 section 11: P="passwd", S="salt", c=1, dkLen=64.
    check("pbkdf2/rfc7914-1",
          rs_pbkdf2_sha256((const uint8_t *)"passwd", 6, (const uint8_t *)"salt", 4, 1, derived, 64) == 0);
    check_hex("pbkdf2/rfc7914-1-first-32", derived, 32,
              "55ac046e56e3089fec1691c22544b605f94185216dde0465e68b9d57c20dacbc");

    // A derived length that is not a multiple of the digest exercises the
    // partial final block.
    check("pbkdf2/40-bytes",
          rs_pbkdf2_sha256((const uint8_t *)"passwd", 6, (const uint8_t *)"salt", 4, 2, derived, 40) == 0);
    check_hex("pbkdf2/40-bytes-value", derived, 40,
              "2d412f896e76685e30df569f0a740634e31f031f749d607d9e44210b"
              "ffb91a6ab670f500c7886200");
    check("pbkdf2/rejects-zero-iterations",
          rs_pbkdf2_sha256((const uint8_t *)"p", 1, (const uint8_t *)"s", 1, 0, derived, 32) == -1);
    check("pbkdf2/rejects-zero-length",
          rs_pbkdf2_sha256((const uint8_t *)"p", 1, (const uint8_t *)"s", 1, 1, derived, 0) == -1);

    // RFC 6070 vector re-keyed to SHA-256 (the widely published value), which
    // also proves the many-iteration loop.
    check("pbkdf2/4096",
          rs_pbkdf2_sha256((const uint8_t *)"password", 8, (const uint8_t *)"salt", 4, 4096, derived, 32) == 0);
    check_hex("pbkdf2/4096-value", derived, 32,
              "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a");
}

static void test_aes_blocks(void) {
    uint8_t key[32], in[16], out[16];
    rs_aes aes;

    // FIPS-197 appendix C
    from_hex("000102030405060708090a0b0c0d0e0f", key, sizeof(key));
    check("aes128/init", rs_aes_init(&aes, key, 16) == 0);
    from_hex("00112233445566778899aabbccddeeff", in, sizeof(in));
    rs_aes_encrypt_block(&aes, in, out);
    check_hex("aes128/encrypt", out, 16, "69c4e0d86a7b0430d8cdb78070b4c55a");
    rs_aes_decrypt_block(&aes, out, in);
    check_hex("aes128/decrypt", in, 16, "00112233445566778899aabbccddeeff");

    // AES-192 has no published vector in the set above, so the expected values
    // are frozen goldens (see goldens.h).
    from_hex("000102030405060708090a0b0c0d0e0f1011121314151617", key, sizeof(key));
    check("aes192/init", rs_aes_init(&aes, key, 24) == 0);
    from_hex("00112233445566778899aabbccddeeff", in, sizeof(in));
    rs_aes_encrypt_block(&aes, in, out);
    check_hex("aes192/encrypt", out, 16, golden("aes:192-encrypt"));
    rs_aes_decrypt_block(&aes, out, in);
    check_hex("aes192/decrypt", in, 16, golden("aes:192-decrypt"));

    from_hex("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f", key, sizeof(key));
    check("aes256/init", rs_aes_init(&aes, key, 32) == 0);
    from_hex("00112233445566778899aabbccddeeff", in, sizeof(in));
    rs_aes_encrypt_block(&aes, in, out);
    check_hex("aes256/encrypt", out, 16, "8ea2b7ca516745bfeafc49904b496089");
    rs_aes_decrypt_block(&aes, out, in);
    check_hex("aes256/decrypt", in, 16, "00112233445566778899aabbccddeeff");

    check("aes/rejects-bad-key-length", rs_aes_init(&aes, key, 17) == -1);
}

static void test_aes_ctr(void) {
    uint8_t key[16], iv[16], data[64];
    from_hex("2b7e151628aed2a6abf7158809cf4f3c", key, sizeof(key));
    from_hex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", iv, sizeof(iv));

    // NIST SP 800-38A F.5.1 block 1 — the vector the crypto self-test
    // carries, so it is checked here as a literal too.
    rs_aes_ctr ctr;
    uint8_t block[16];
    from_hex("6bc1bee22e409f96e93d7e117393172a", block, sizeof(block));
    check("ctr/init", rs_aes_ctr_init(&ctr, key, 16, iv, 16) == 0);
    rs_aes_ctr_process(&ctr, block, 16);
    check_hex("ctr/f5.1-block-1", block, 16, "874d6191b620e3261bef6864990db6ce");

    // Four blocks of keystream (golden).
    for (size_t i = 0; i < sizeof(data); i++) data[i] = (uint8_t)i;
    rs_aes_ctr_init(&ctr, key, 16, iv, 16);
    rs_aes_ctr_process(&ctr, data, 64);
    check_hex("ctr/64-bytes", data, 64, golden("aes:ctr-64"));

    // The same keystream produced across ragged calls: the continuity CENC's
    // per-subsample decryption depends on.
    for (size_t i = 0; i < sizeof(data); i++) data[i] = (uint8_t)i;
    rs_aes_ctr_init(&ctr, key, 16, iv, 16);
    size_t chunks[] = {1, 15, 33, 15};
    size_t offset = 0;
    for (size_t i = 0; i < sizeof(chunks) / sizeof(chunks[0]); i++) {
        rs_aes_ctr_process(&ctr, data + offset, chunks[i]);
        offset += chunks[i];
    }
    check("ctr/split-covers-input", offset == 64);
    check_hex("ctr/64-bytes-split", data, 64, golden("aes:ctr-64"));

    // A short IV is zero-padded rather than rejected, as AESCTR does.
    uint8_t short_iv[4] = {0xf0, 0xf1, 0xf2, 0xf3};
    uint8_t short_data[32];
    for (size_t i = 0; i < sizeof(short_data); i++) short_data[i] = (uint8_t)i;
    check("ctr/short-iv", rs_aes_ctr_init(&ctr, key, 16, short_iv, 4) == 0);
    rs_aes_ctr_process(&ctr, short_data, sizeof(short_data));
    check_hex("ctr/short-iv-value", short_data, sizeof(short_data), golden("aes:ctr-short-iv"));
    check("ctr/rejects-bad-key", rs_aes_ctr_init(&ctr, key, 7, iv, 16) == -1);

    // Counter carry across the 128-bit boundary.
    uint8_t max_iv[16];
    from_hex("ffffffffffffffffffffffffffffffff", max_iv, sizeof(max_iv));
    rs_aes_ctr_init(&ctr, key, 16, max_iv, 16);
    uint8_t two_blocks[32];
    memset(two_blocks, 0, sizeof(two_blocks));
    rs_aes_ctr_process(&ctr, two_blocks, 32);
    uint8_t expected_first[16], expected_second[16];
    rs_aes wrapped;
    rs_aes_init(&wrapped, key, 16);
    rs_aes_encrypt_block(&wrapped, max_iv, expected_first);
    uint8_t zero_block[16];
    memset(zero_block, 0, sizeof(zero_block));
    rs_aes_encrypt_block(&wrapped, zero_block, expected_second);
    check("ctr/counter-wraps",
          memcmp(two_blocks, expected_first, 16) == 0 &&
              memcmp(two_blocks + 16, expected_second, 16) == 0);
}

static void test_aes_cbc(void) {
    uint8_t key[16], iv[16], ct[64], out[64];
    size_t out_len = 0;

    from_hex("2b7e151628aed2a6abf7158809cf4f3c", key, sizeof(key));
    from_hex("000102030405060708090a0b0c0d0e0f", iv, sizeof(iv));

    // 48 bytes of content plus a full block of PKCS7 padding, so a correct
    // decrypt hands back 48. Ciphertext and plaintext both from AESCBC.
    size_t ct_len = from_hex(golden("aes:cbc-padded-cipher"), ct, sizeof(ct));
    check("cbc/padded", rs_aes_cbc_decrypt(key, 16, iv, 16, ct, ct_len, out, &out_len) == 0);
    check("cbc/padded-strips-a-full-block", ct_len == 64 && out_len == 48);
    check_hex("cbc/padded-plaintext", out, out_len, golden("aes:cbc-padded-plain"));

    // A plaintext whose final byte is not a valid pad comes back whole rather
    // than as an error — deliberate, and load-bearing for existing streams.
    ct_len = from_hex(golden("aes:cbc-unpadded-cipher"), ct, sizeof(ct));
    check("cbc/invalid-pad", rs_aes_cbc_decrypt(key, 16, iv, 16, ct, ct_len, out, &out_len) == 0);
    check("cbc/invalid-pad-keeps-everything", out_len == 32);
    check_hex("cbc/invalid-pad-plaintext", out, out_len, golden("aes:cbc-unpadded-plain"));

    check("cbc/rejects-empty", rs_aes_cbc_decrypt(key, 16, iv, 16, ct, 0, out, &out_len) == -1);
    check("cbc/rejects-misaligned", rs_aes_cbc_decrypt(key, 16, iv, 16, ct, 31, out, &out_len) == -1);
    check("cbc/rejects-short-iv", rs_aes_cbc_decrypt(key, 16, iv, 12, ct, 32, out, &out_len) == -1);
    check("cbc/rejects-bad-key", rs_aes_cbc_decrypt(key, 13, iv, 16, ct, 32, out, &out_len) == -1);
}

// --- goldens ----------------------------------------------------------------

static const char UNIT_SEP[] = "\x1f";
static const char RECORD_SEP[] = "\x1e";
static const char GROUP_SEP[] = "\x1d";

static const rs_playlist_fixture *find_playlist(const char *name) {
    for (size_t i = 0; i < sizeof(rs_playlist_fixtures) / sizeof(rs_playlist_fixtures[0]); i++) {
        if (strcmp(rs_playlist_fixtures[i].name, name) == 0) return &rs_playlist_fixtures[i];
    }
    return NULL;
}

static const rs_ffargs_inputs *find_ffargs(const char *name) {
    for (size_t i = 0; i < sizeof(rs_ffargs_cases) / sizeof(rs_ffargs_cases[0]); i++) {
        if (strcmp(rs_ffargs_case_names[i], name) == 0) return &rs_ffargs_cases[i];
    }
    return NULL;
}

// The transform the goldens were captured through, so both sides can be
// compared line for line.
static char *media_transform(void *userdata, const char *uri, rs_m3u8_line_kind kind, int64_t seq) {
    (void)userdata;
    const char *kind_name = kind == RS_M3U8_LINE_KEY ? "key" : (kind == RS_M3U8_LINE_MAP ? "map" : "seg");
    size_t size = strlen(uri) + 64;
    char *out = (char *)malloc(size);
    if (!out) return NULL;
    if (seq >= 0) {
        snprintf(out, size, "/p/%s?u=%s&s=%lld", kind_name, uri, (long long)seq);
    } else {
        snprintf(out, size, "/p/%s?u=%s", kind_name, uri);
    }
    return out;
}

static char *master_transform(void *userdata, const char *uri) {
    (void)userdata;
    size_t size = strlen(uri) + 8;
    char *out = (char *)malloc(size);
    if (out) snprintf(out, size, "/m?u=%s", uri);
    return out;
}

static void append_field(char **buffer, size_t *cap, size_t *len, const char *text) {
    size_t needed = *len + strlen(text) + 1;
    if (needed > *cap) {
        while (*cap < needed) *cap = *cap ? *cap * 2 : 256;
        *buffer = (char *)realloc(*buffer, *cap);
        if (!*buffer) {
            fprintf(stderr, "out of memory building a golden comparison\n");
            exit(2);
        }
    }
    memcpy(*buffer + *len, text, strlen(text) + 1);
    *len += strlen(text);
}

static void append_int(char **buffer, size_t *cap, size_t *len, int64_t value) {
    char text[32];
    snprintf(text, sizeof(text), "%lld", (long long)value);
    append_field(buffer, cap, len, text);
}

// Serialises a probe result the way the goldens record it.
static char *serialize_probe(const rs_m3u8_probe *probe) {
    char *buffer = NULL;
    size_t cap = 0, len = 0;
    append_field(&buffer, &cap, &len, "");
    for (size_t i = 0; i < probe->variant_count; i++) {
        const rs_m3u8_variant *v = &probe->variants[i];
        if (i > 0) append_field(&buffer, &cap, &len, RECORD_SEP);
        append_field(&buffer, &cap, &len, v->uri);
        append_field(&buffer, &cap, &len, UNIT_SEP);
        if (v->bandwidth >= 0) append_int(&buffer, &cap, &len, v->bandwidth);
        else append_field(&buffer, &cap, &len, "<nil>");
        append_field(&buffer, &cap, &len, UNIT_SEP);
        if (v->width >= 0) append_int(&buffer, &cap, &len, v->width);
        else append_field(&buffer, &cap, &len, "<nil>");
        append_field(&buffer, &cap, &len, UNIT_SEP);
        if (v->height >= 0) append_int(&buffer, &cap, &len, v->height);
        else append_field(&buffer, &cap, &len, "<nil>");
        append_field(&buffer, &cap, &len, UNIT_SEP);
        append_field(&buffer, &cap, &len, v->codecs ? v->codecs : "<nil>");
    }
    append_field(&buffer, &cap, &len, GROUP_SEP);
    for (size_t i = 0; i < probe->audio_count; i++) {
        const rs_m3u8_audio_track *t = &probe->audio_tracks[i];
        if (i > 0) append_field(&buffer, &cap, &len, RECORD_SEP);
        append_field(&buffer, &cap, &len, t->group_id);
        append_field(&buffer, &cap, &len, UNIT_SEP);
        append_field(&buffer, &cap, &len, t->name);
        append_field(&buffer, &cap, &len, UNIT_SEP);
        append_field(&buffer, &cap, &len, t->language ? t->language : "<nil>");
        append_field(&buffer, &cap, &len, UNIT_SEP);
        append_field(&buffer, &cap, &len, t->uri ? t->uri : "<nil>");
    }
    return buffer;
}

static char *serialize_command(const rs_ffargs_command *command) {
    char *buffer = NULL;
    size_t cap = 0, len = 0;
    append_field(&buffer, &cap, &len, "");
    for (size_t i = 0; i < command->argc; i++) {
        if (i > 0) append_field(&buffer, &cap, &len, UNIT_SEP);
        append_field(&buffer, &cap, &len, command->argv[i]);
    }
    append_field(&buffer, &cap, &len, GROUP_SEP);
    // The goldens sort environment keys; http_proxy precedes https_proxy
    // in that order, which is the order rs_ffargs_build emits them in anyway.
    for (size_t i = 0; i < command->env_count; i++) {
        if (i > 0) append_field(&buffer, &cap, &len, UNIT_SEP);
        append_field(&buffer, &cap, &len, command->env_keys[i]);
        append_field(&buffer, &cap, &len, "=");
        append_field(&buffer, &cap, &len, command->env_values[i]);
    }
    return buffer;
}

static void run_golden(const rs_golden *entry) {
    const char *key = entry->key;

    // The AES goldens are consumed directly by test_aes_* above.
    if (strncmp(key, "aes:", 4) == 0) return;

    if (strncmp(key, "resolve:", 8) == 0) {
        // The key is "resolve:<base><unit separator><ref>".
        const char *base_start = key + 8;
        const char *separator = strchr(base_start, '\x1f');
        if (!separator) { fail(key, "malformed resolve golden"); return; }
        char base[512];
        size_t base_len = (size_t)(separator - base_start);
        if (base_len >= sizeof(base)) { fail(key, "base too long"); return; }
        memcpy(base, base_start, base_len);
        base[base_len] = '\0';

        char *resolved = rs_url_resolve(base, separator + 1);
        check_str(key, resolved ? resolved : "<nil>", entry->value);
        rs_free(resolved);
        return;
    }

    if (strncmp(key, "mediaseq:", 9) == 0) {
        const rs_playlist_fixture *fixture = find_playlist(key + 9);
        if (!fixture) { fail(key, "unknown playlist fixture"); return; }
        char actual[32];
        snprintf(actual, sizeof(actual), "%lld", (long long)rs_m3u8_media_sequence(fixture->text));
        check_str(key, actual, entry->value);
        return;
    }

    if (strncmp(key, "ismaster:", 9) == 0) {
        const rs_playlist_fixture *fixture = find_playlist(key + 9);
        if (!fixture) { fail(key, "unknown playlist fixture"); return; }
        check_str(key, rs_m3u8_is_master(fixture->text) ? "1" : "0", entry->value);
        return;
    }

    if (strncmp(key, "rewrite:", 8) == 0) {
        char name[64];
        const char *rest = key + 8;
        const char *colon = strrchr(rest, ':');
        if (!colon || (size_t)(colon - rest) >= sizeof(name)) { fail(key, "malformed rewrite golden"); return; }
        memcpy(name, rest, (size_t)(colon - rest));
        name[colon - rest] = '\0';
        const rs_playlist_fixture *fixture = find_playlist(name);
        if (!fixture) { fail(key, "unknown playlist fixture"); return; }

        char *actual = rs_m3u8_rewrite(fixture->text, fixture->base, colon[1] == '1',
                                       media_transform, NULL);
        check_str(key, actual, entry->value);
        rs_free(actual);
        return;
    }

    if (strncmp(key, "master:", 7) == 0) {
        const rs_playlist_fixture *fixture = find_playlist(key + 7);
        if (!fixture) { fail(key, "unknown playlist fixture"); return; }
        char *actual = rs_m3u8_rewrite_master(fixture->text, fixture->base, false,
                                              master_transform, NULL);
        check_str(key, actual, entry->value);
        rs_free(actual);
        return;
    }

    if (strncmp(key, "probe:", 6) == 0) {
        const rs_playlist_fixture *fixture = find_playlist(key + 6);
        if (!fixture) { fail(key, "unknown playlist fixture"); return; }
        rs_m3u8_probe probe;
        if (rs_m3u8_probe_master(fixture->text, fixture->base, &probe) != 0) {
            fail(key, "probe failed");
            return;
        }
        char *actual = serialize_probe(&probe);
        check_str(key, actual, entry->value);
        free(actual);
        rs_m3u8_probe_dispose(&probe);
        return;
    }

    if (strncmp(key, "ffargs:", 7) == 0) {
        const rs_ffargs_inputs *inputs = find_ffargs(key + 7);
        if (!inputs) { fail(key, "unknown ffmpeg fixture"); return; }
        rs_ffargs_command command;
        if (rs_ffargs_build(inputs, &command) != 0) {
            fail(key, "build failed");
            return;
        }
        char *actual = serialize_command(&command);
        check_str(key, actual, entry->value);
        free(actual);
        rs_ffargs_command_dispose(&command);
        return;
    }

    fail(key, "no handler for this golden key");
}

// --- checks with no frozen golden behind them -------------------------------

static void test_ffargs_helpers(void) {
    char *key = rs_ffargs_first_clear_key("\n  \nkid1:abc123\nkid2:def\n");
    check_str("ffargs/first-clear-key", key ? key : "(null)", "abc123");
    rs_free(key);

    key = rs_ffargs_first_clear_key("bareKeyOnly");
    check_str("ffargs/bare-key", key ? key : "(null)", "bareKeyOnly");
    rs_free(key);

    key = rs_ffargs_first_clear_key("");
    check("ffargs/no-key", key == NULL);
    rs_free(key);

    char *block = rs_ffargs_header_block(" A: 1 \n\n B: 2 ");
    check_str("ffargs/header-block", block ? block : "(null)", "A: 1\r\nB: 2\r\n");
    rs_free(block);

    block = rs_ffargs_header_block("   \n  ");
    check("ffargs/no-headers", block == NULL);
    rs_free(block);

    char **tokens = NULL;
    size_t count = 0;
    check("ffargs/tokenize", rs_ffargs_tokenize("-f flv 'a b' \"c d\" e", &tokens, &count) == 0);
    check("ffargs/tokenize-count", count == 5);
    check("ffargs/tokenize-argv-terminator", tokens && tokens[count] == NULL);
    if (count == 5) {
        check_str("ffargs/tokenize-0", tokens[0], "-f");
        check_str("ffargs/tokenize-2", tokens[2], "a b");
        check_str("ffargs/tokenize-3", tokens[3], "c d");
        check_str("ffargs/tokenize-4", tokens[4], "e");
    }
    rs_free_strv(tokens, count);

    tokens = NULL; count = 0;
    check("ffargs/tokenize-long-command",
          rs_ffargs_tokenize("program a b c d e f g h i j k l m n o p q r s",
                            &tokens, &count) == 0);
    check("ffargs/tokenize-long-command-count", count == 20);
    check("ffargs/tokenize-long-command-terminator", tokens && tokens[count] == NULL);
    rs_free_strv(tokens, count);

    tokens = NULL; count = 0;
    check("ffargs/tokenize-unclosed-quote",
          rs_ffargs_tokenize("program --name 'unfinished", &tokens, &count) != 0);
    rs_free_strv(tokens, count);

    rs_ffargs_inputs in;
    memset(&in, 0, sizeof(in));
    in.source_url = "https://must.not/appear.mpd";
    in.kind = "mpd";
    in.input_mode = "pipe";
    in.output_mode = "hls";
    in.headers = "Authorization: secret";
    in.decryption_keys = "001122";
    in.temp_dir = "/tmp/restreamair-pipe";
    in.output_playlist = "/tmp/restreamair-pipe/live.m3u8";
    in.playlist_segments = 6;
    in.segment_seconds = 2;
    rs_ffargs_command command;
    memset(&command, 0, sizeof(command));
    check("ffargs/pipe-build", rs_ffargs_build(&in, &command) == 0);
    bool found_pipe = false, leaked_url_options = false;
    for (size_t i = 0; i < command.argc; i++) {
        if (strcmp(command.argv[i], "pipe:0") == 0) found_pipe = true;
        if (strcmp(command.argv[i], "-headers") == 0 ||
            strcmp(command.argv[i], "-cenc_decryption_key") == 0 ||
            strstr(command.argv[i], "must.not")) leaked_url_options = true;
    }
    check("ffargs/pipe-stdin", found_pipe);
    check("ffargs/pipe-ignores-url-options", !leaked_url_options);
    rs_ffargs_command_dispose(&command);
}

// Subtitle mapping. This is not a golden: the original never mapped
// subtitles at all, so there is nothing to be equal to — the rule being checked
// is that the map appears exactly where a subtitle track can survive the remux
// and nowhere else, because a bad `-map` fails ffmpeg at startup rather than
// dropping the track.
static void test_ffargs_subtitles(void) {
    struct {
        const char *name;
        const char *source;
        const char *output_mode;
        const char *target;
        bool expect;
    } cases[] = {
        // MPEG-TS in, MPEG-TS out: DVB subtitles and teletext copy straight
        // across, which is the whole case this exists for.
        {"srt-source-srt-out", "srt://feed.example.com:9000", "srtServer", "9100", true},
        {"udp-source-udp-out", "udp://239.0.0.1:1234", "udpSrt", "udp://239.0.0.2:1234", true},
        {"ts-over-http", "https://origin.example.com/live/stream.ts", "udpSrt", "udp://239.0.0.2:1234", true},
        // A query string naming another format must not decide the question.
        {"ts-with-query", "https://origin.example.com/s.ts?fallback=x.m3u8", "udpSrt", "udp://h:1", true},
        // HLS and DASH sources carry WebVTT or TTML, neither of which has an
        // MPEG-TS mapping — mapping them would abort the process.
        {"hls-source-srt-out", "https://origin.example.com/live/stream.m3u8", "srtServer", "9100", false},
        {"dash-source-udp-out", "https://origin.example.com/live/stream.mpd", "udpSrt", "udp://h:1", false},
        // HLS output has nowhere to put a bitmap subtitle regardless of source.
        {"ts-source-hls-out", "srt://feed.example.com:9000", "hls", "", false},
        // A custom output supplies its own maps; adding one behind the user's
        // back would duplicate or contradict them.
        {"ts-source-custom-out", "srt://feed.example.com:9000", "custom", "-f flv rtmp://x/y", false},
    };

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        rs_ffargs_inputs in;
        memset(&in, 0, sizeof(in));
        in.source_url = cases[i].source;
        in.kind = "m3u8";
        in.input_mode = "ffmpegResident";
        in.output_mode = cases[i].output_mode;
        in.output_target = cases[i].target;
        in.temp_dir = "/tmp/restreamair-fixture";
        in.output_playlist = "/tmp/restreamair-fixture/live.m3u8";
        in.playlist_segments = 6;
        in.segment_seconds = 4;

        rs_ffargs_command cmd;
        char name[96];
        snprintf(name, sizeof(name), "ffargs/subtitles-%s", cases[i].name);
        if (rs_ffargs_build(&in, &cmd) != 0) { fail(name, "build failed"); continue; }
        bool mapped = false;
        for (size_t j = 0; j + 1 < cmd.argc; j++)
            if (strcmp(cmd.argv[j], "-map") == 0 && strcmp(cmd.argv[j + 1], "0:s?") == 0) mapped = true;
        check(name, mapped == cases[i].expect);
        rs_ffargs_command_dispose(&cmd);
    }
    // An ambiguous source (HLS playlist or program pipe carrying MPEG-TS) can
    // opt in explicitly to the optional subtitle map; without the flag the
    // old URL-based rule stays unchanged.
    rs_ffargs_inputs in;
    memset(&in, 0, sizeof(in));
    in.source_url = "https://origin.example.com/live/stream.m3u8";
    in.kind = "m3u8";
    in.input_mode = "ffmpegResident";
    in.output_mode = "srtServer";
    in.output_target = "9100";
    in.temp_dir = "/tmp/restreamair-fixture";
    in.output_playlist = "/tmp/restreamair-fixture/live.m3u8";
    in.playlist_segments = 6;
    in.segment_seconds = 4;
    in.copy_subtitles = true;
    rs_ffargs_command cmd;
    if (rs_ffargs_build(&in, &cmd) != 0) fail("ffargs/subtitles-force-build", "build failed");
    else {
        bool mapped = false;
        for (size_t j = 0; j + 1 < cmd.argc; j++)
            if (strcmp(cmd.argv[j], "-map") == 0 && strcmp(cmd.argv[j + 1], "0:s?") == 0) mapped = true;
        check("ffargs/subtitles-explicit-copy", mapped);
        rs_ffargs_command_dispose(&cmd);
    }
}

// --- JSON DOM ---------------------------------------------------------------

static void test_json(void) {
    // Round-trip every type, compact.
    const char *sample =
        "{\"a\":1,\"b\":-2.5,\"c\":\"hi\",\"d\":true,\"e\":null,"
        "\"f\":[1,2,3],\"g\":{\"nested\":\"x\"},\"h\":\"\\u00e9\\n\\t\\\"\"}";
    rs_json *v = rs_json_parse(sample, strlen(sample));
    check("json/parse", v != NULL);
    if (v) {
        check("json/type", rs_json_type_of(v) == RS_JSON_OBJ);
        check("json/num-int", rs_json_as_num(rs_json_obj_get(v, "a"), 0) == 1.0);
        check("json/num-real", rs_json_as_num(rs_json_obj_get(v, "b"), 0) == -2.5);
        check_str("json/str", rs_json_as_str(rs_json_obj_get(v, "c"), ""), "hi");
        check("json/bool", rs_json_as_bool(rs_json_obj_get(v, "d"), false) == true);
        check("json/null", rs_json_type_of(rs_json_obj_get(v, "e")) == RS_JSON_NULL);
        check("json/arr-len", rs_json_arr_len(rs_json_obj_get(v, "f")) == 3);
        // The escaped string decodes to é (UTF-8), a newline, a tab and a quote.
        check_str("json/unescape", rs_json_as_str(rs_json_obj_get(v, "h"), ""), "\xc3\xa9\n\t\"");

        // Integers stay integers; a re-serialize+parse is stable.
        char *out = rs_json_serialize(v, false);
        rs_json *again = out ? rs_json_parse(out, strlen(out)) : NULL;
        check("json/reparse", again != NULL);
        char *out2 = again ? rs_json_serialize(again, false) : NULL;
        check_str("json/round-trip-stable", out2 ? out2 : "", out ? out : "");
        rs_free(out);
        rs_free(out2);
        rs_json_free(again);
    }
    rs_json_free(v);

    // The load-bearing property: mutating one key must not disturb fields the
    // code never touched — this is what keeps state.json intact.
    const char *stored =
        "{\"providers\":[{\"id\":\"p1\",\"secretField\":42,\"nested\":{\"deep\":[1,2]}}],"
        "\"adminUsers\":[],\"unknownTopLevel\":\"keep me\"}";
    rs_json *state = rs_json_parse(stored, strlen(stored));
    check("json/state-parse", state != NULL);
    if (state) {
        rs_json *users = rs_json_new_arr();
        rs_json *admin = rs_json_new_obj();
        rs_json_obj_set(admin, "username", rs_json_new_str("me"));
        rs_json_arr_push(users, admin);
        rs_json_obj_set(state, "adminUsers", users);  // replace only adminUsers

        char *out = rs_json_serialize(state, false);
        check("json/preserve-unknown-toplevel", out && strstr(out, "\"unknownTopLevel\":\"keep me\"") != NULL);
        check("json/preserve-nested", out && strstr(out, "\"secretField\":42") != NULL);
        check("json/preserve-deep", out && strstr(out, "\"deep\":[1,2]") != NULL);
        check("json/mutation-applied", out && strstr(out, "\"username\":\"me\"") != NULL);
        rs_free(out);
    }
    rs_json_free(state);

    // Malformed input is rejected, not half-parsed.
    check("json/reject-trailing", rs_json_parse("{}x", 3) == NULL);
    check("json/reject-unclosed", rs_json_parse("{\"a\":", 5) == NULL);
    check("json/reject-bare", rs_json_parse("nope", 4) == NULL);

    // clone is independent of its source.
    rs_json *orig = rs_json_parse("{\"x\":[1,{\"y\":2}]}", 17);
    rs_json *copy = rs_json_clone(orig);
    rs_json_free(orig);
    char *copied = copy ? rs_json_serialize(copy, false) : NULL;
    check_str("json/clone", copied ? copied : "", "{\"x\":[1,{\"y\":2}]}");
    rs_free(copied);
    rs_json_free(copy);
}

// --- auth -------------------------------------------------------------------

static void test_auth(void) {
    // A hash verifies with the right password and rejects the wrong one, and a
    // fresh salt each time means two hashes of the same password differ.
    char *hash1 = NULL, *salt1 = NULL, *hash2 = NULL, *salt2 = NULL;
    check("auth/hash", rs_auth_hash_password("correct horse", &hash1, &salt1) == 0);
    check("auth/hash-again", rs_auth_hash_password("correct horse", &hash2, &salt2) == 0);
    check("auth/salted", hash1 && hash2 && strcmp(hash1, hash2) != 0);
    check("auth/verify-ok", rs_auth_verify_password("correct horse", hash1, salt1));
    check("auth/verify-wrong-password", !rs_auth_verify_password("wrong", hash1, salt1));
    check("auth/verify-wrong-salt", !rs_auth_verify_password("correct horse", hash1, salt2));

    // Interop with the AuthStore encoding: verifying against a hash+salt pair
    // computed independently (Python's hashlib.pbkdf2_hmac) proves the base64
    // framing and PBKDF2 parameters match what is already on disk. password
    // "hunter2", salt = base64("0123456789abcdef").
    check("auth/known-vector",
          rs_auth_verify_password("hunter2",
                                  "+wwwi9gM/eAJl7udbNFuJKYu39MDjh1mH7qtv6nNiFw=",
                                  "MDEyMzQ1Njc4OWFiY2RlZg=="));
    rs_free(hash1); rs_free(salt1); rs_free(hash2); rs_free(salt2);

    // Sessions: a created token resolves to its user, logout invalidates it, and
    // an unknown token resolves to nothing.
    rs_auth *auth = rs_auth_create();
    char *token = rs_auth_create_session(auth, "alice", false);
    check("auth/token", token != NULL);
    char *who = rs_auth_username_for_token(auth, token);
    check_str("auth/session-user", who ? who : "", "alice");
    rs_free(who);
    check("auth/unknown-token", rs_auth_username_for_token(auth, "nope") == NULL);
    rs_auth_end_session(auth, token);
    check("auth/logout", rs_auth_username_for_token(auth, token) == NULL);
    rs_free(token);
    rs_auth_destroy(auth);

    // Cookie parsing pulls the session out of a realistic Cookie header.
    char *t = rs_auth_cookie_token("theme=dark; restreamair_session=abc123; other=1");
    check_str("auth/cookie-parse", t ? t : "", "abc123");
    rs_free(t);
    check("auth/cookie-absent", rs_auth_cookie_token("theme=dark; other=1") == NULL);

    // Set-Cookie matches AuthStore.setCookieHeader byte for byte.
    char *set = rs_auth_set_cookie("TOK", false, false);
    check_str("auth/set-cookie", set ? set : "",
              "restreamair_session=TOK; HttpOnly; Path=/; SameSite=Lax");
    rs_free(set);
    char *set_remember = rs_auth_set_cookie("TOK", true, false);
    check_str("auth/set-cookie-remember", set_remember ? set_remember : "",
              "restreamair_session=TOK; HttpOnly; Path=/; SameSite=Lax; Max-Age=2592000");
    rs_free(set_remember);
    // Secure is appended last, and only when the request reached us over TLS.
    char *set_secure = rs_auth_set_cookie("TOK", true, true);
    check_str("auth/set-cookie-secure", set_secure ? set_secure : "",
              "restreamair_session=TOK; HttpOnly; Path=/; SameSite=Lax; Max-Age=2592000; Secure");
    rs_free(set_secure);
    char *clear_secure = rs_auth_clear_cookie(true);
    check_str("auth/clear-cookie-secure", clear_secure ? clear_secure : "",
              "restreamair_session=; HttpOnly; Path=/; Max-Age=0; SameSite=Lax; Secure");
    rs_free(clear_secure);

    // Basic auth decode.
    char *u = NULL, *p = NULL;
    check("auth/basic", rs_auth_parse_basic("Basic YWRtaW46c2VjcmV0", &u, &p) == 0);
    check_str("auth/basic-user", u ? u : "", "admin");
    check_str("auth/basic-pass", p ? p : "", "secret");
    rs_free(u); rs_free(p);
}

// Sessions survive a save/restore cycle, and what gets written is the hash of
// the token rather than the token — the property that makes it safe to keep
// them in state.json at all.
static void test_auth_sessions(void) {
    rs_auth *auth = rs_auth_create();
    char *token = rs_auth_create_session(auth, "alice", true);
    char *other = rs_auth_create_session(auth, "bob", false);
    rs_json *exported = rs_auth_export_sessions(auth);
    check("auth/export-count", rs_json_arr_len(exported) == 2);

    char *rendered = rs_json_serialize(exported, false);
    check("auth/export-hides-token", rendered && token && strstr(rendered, token) == NULL);
    check("auth/export-has-hash", rendered && strstr(rendered, "\"tokenHash\":\"") != NULL);
    // Timestamps use the 2001 reference epoch, which is what existing state.json
    // files already carry, so
    // a session written by either server is understood by the other. A Unix
    // timestamp would be a ten-digit number starting with 17…; this is nine.
    check("auth/export-uses-apple-epoch",
          rendered && strstr(rendered, "\"expiresAt\":8") != NULL);
    rs_free(rendered);

    // A fresh store loaded from the export accepts the original cookie.
    rs_auth *restored = rs_auth_create();
    rs_auth_import_sessions(restored, exported);
    char *who = rs_auth_username_for_token(restored, token);
    check_str("auth/session-restored", who ? who : "", "alice");
    rs_free(who);
    check("auth/session-restored-unknown", rs_auth_username_for_token(restored, "nope") == NULL);

    // Ending every session for one user leaves the others alone.
    check("auth/end-user-sessions", rs_auth_end_sessions_for_user(restored, "alice") == 1);
    check("auth/end-user-gone", rs_auth_username_for_token(restored, token) == NULL);
    char *still = rs_auth_username_for_token(restored, other);
    check_str("auth/end-user-kept-other", still ? still : "", "bob");
    rs_free(still);

    // An expired entry is dropped on import rather than resurrected.
    rs_json *stale = rs_json_new_arr();
    rs_json *entry = rs_json_new_obj();
    rs_json_obj_set_str(entry, "tokenHash", "deadbeef");
    rs_json_obj_set_str(entry, "username", "carol");
    rs_json_obj_set_int(entry, "expiresAt", 1);  // 2001, i.e. long expired
    rs_json_arr_push(stale, entry);
    rs_auth *expired_store = rs_auth_create();
    rs_auth_import_sessions(expired_store, stale);
    rs_json *reexported = rs_auth_export_sessions(expired_store);
    check("auth/import-drops-expired", rs_json_arr_len(reexported) == 0);
    rs_json_free(reexported);
    rs_json_free(stale);
    rs_auth_destroy(expired_store);

    rs_json_free(exported);
    rs_free(token);
    rs_free(other);
    rs_auth_destroy(restored);
    rs_auth_destroy(auth);
}

// The sign-in throttle: free attempts first, then a growing delay, cleared by a
// success.
static void test_auth_throttle(void) {
    rs_auth *auth = rs_auth_create();
    const char *who = "alice|203.0.113.9";

    check("throttle/starts-open", rs_auth_throttle_delay(auth, who) == 0);
    for (int i = 0; i < 5; i++) {
        check("throttle/free-attempt", rs_auth_throttle_record_failure(auth, who) == 0);
    }
    check("throttle/still-open-at-limit", rs_auth_throttle_delay(auth, who) == 0);

    // The sixth failure starts the backoff, and it doubles from there.
    check("throttle/first-delay", rs_auth_throttle_record_failure(auth, who) == 2);
    check("throttle/delay-reported", rs_auth_throttle_delay(auth, who) > 0);
    check("throttle/second-delay", rs_auth_throttle_record_failure(auth, who) == 4);
    check("throttle/third-delay", rs_auth_throttle_record_failure(auth, who) == 8);

    // It is capped, not unbounded.
    for (int i = 0; i < 40; i++) rs_auth_throttle_record_failure(auth, who);
    check("throttle/capped", rs_auth_throttle_record_failure(auth, who) == 15 * 60);

    // Another identity is unaffected — one attacker cannot lock out everyone.
    check("throttle/per-identity", rs_auth_throttle_delay(auth, "alice|198.51.100.4") == 0);

    rs_auth_throttle_reset(auth, who);
    check("throttle/reset", rs_auth_throttle_delay(auth, who) == 0);
    rs_auth_destroy(auth);
}

// --- trusted proxies --------------------------------------------------------

static void test_netmatch(void) {
    uint8_t addr[16];
    check("ip/parse-v4", rs_ip_parse("192.168.1.7", addr));
    check("ip/parse-v6", rs_ip_parse("2001:db8::1", addr));
    check("ip/parse-v6-full", rs_ip_parse("2001:0db8:0000:0000:0000:0000:0000:0001", addr));
    check("ip/parse-v6-loopback", rs_ip_parse("::1", addr));
    check("ip/parse-v6-any", rs_ip_parse("::", addr));
    check("ip/parse-v4-mapped", rs_ip_parse("::ffff:192.0.2.128", addr));
    check("ip/parse-bracketed", rs_ip_parse("[2001:db8::1]", addr));
    check("ip/parse-zone", rs_ip_parse("fe80::1%eth0", addr));
    check("ip/reject-empty", !rs_ip_parse("", addr));
    check("ip/reject-text", !rs_ip_parse("example.com", addr));
    check("ip/reject-octet-range", !rs_ip_parse("192.168.1.256", addr));
    check("ip/reject-leading-zero", !rs_ip_parse("192.168.01.1", addr));
    check("ip/reject-short-v4", !rs_ip_parse("192.168.1", addr));
    check("ip/reject-double-compressor", !rs_ip_parse("1::2::3", addr));
    check("ip/reject-too-many-groups", !rs_ip_parse("1:2:3:4:5:6:7:8:9", addr));

    // CIDR containment, both families.
    check("ip/cidr-v4-in", rs_ip_matches("10.4.5.6", "10.0.0.0/8"));
    check("ip/cidr-v4-out", !rs_ip_matches("11.4.5.6", "10.0.0.0/8"));
    check("ip/cidr-v4-boundary", rs_ip_matches("172.31.255.255", "172.16.0.0/12"));
    check("ip/cidr-v4-just-outside", !rs_ip_matches("172.32.0.0", "172.16.0.0/12"));
    check("ip/cidr-v6-in", rs_ip_matches("2001:db8::dead", "2001:db8::/32"));
    check("ip/cidr-v6-out", !rs_ip_matches("2001:db9::dead", "2001:db8::/32"));
    check("ip/host-exact", rs_ip_matches("192.168.1.7", "192.168.1.7"));
    check("ip/host-mismatch", !rs_ip_matches("192.168.1.8", "192.168.1.7"));

    // A v4 rule never silently swallows v6 and vice versa.
    check("ip/family-isolation", !rs_ip_matches("2001:db8::1", "0.0.0.0/0"));
    check("ip/family-isolation-v4", !rs_ip_matches("10.0.0.1", "::/0"));

    // Named groups.
    check("ip/loopback-v4", rs_ip_matches("127.0.0.1", "loopback"));
    check("ip/loopback-v6", rs_ip_matches("::1", "loopback"));
    check("ip/loopback-rejects-lan", !rs_ip_matches("192.168.1.7", "loopback"));
    check("ip/private-lan", rs_ip_matches("192.168.1.7", "private"));
    check("ip/private-rejects-public", !rs_ip_matches("8.8.8.8", "private"));
    check("ip/any", rs_ip_matches("8.8.8.8", "any"));

    // Lists, with the separators an operator is likely to type.
    check("ip/list", rs_ip_in_list("10.1.2.3", "loopback, 10.0.0.0/8"));
    check("ip/list-spaces", rs_ip_in_list("10.1.2.3", "loopback 10.0.0.0/8"));
    check("ip/list-miss", !rs_ip_in_list("8.8.8.8", "loopback, 10.0.0.0/8"));
    check("ip/list-empty-trusts-nothing", !rs_ip_in_list("127.0.0.1", ""));

    // X-Forwarded-For resolution. An untrusted peer's header is ignored
    // outright — this is the check that stops a client forging its own address
    // past the login throttle.
    char *ip = rs_client_ip("203.0.113.5", "1.2.3.4", "loopback");
    check_str("xff/untrusted-peer-ignored", ip ? ip : "", "203.0.113.5");
    rs_free(ip);

    ip = rs_client_ip("127.0.0.1", "198.51.100.7", "loopback");
    check_str("xff/trusted-peer-honoured", ip ? ip : "", "198.51.100.7");
    rs_free(ip);

    // Rightmost untrusted hop wins: the client may have prepended anything.
    ip = rs_client_ip("127.0.0.1", "9.9.9.9, 198.51.100.7", "loopback");
    check_str("xff/rightmost-untrusted", ip ? ip : "", "198.51.100.7");
    rs_free(ip);

    // A chain of our own proxies is walked through to the real client.
    ip = rs_client_ip("127.0.0.1", "198.51.100.7, 10.0.0.2, 10.0.0.3", "loopback, 10.0.0.0/8");
    check_str("xff/skips-trusted-chain", ip ? ip : "", "198.51.100.7");
    rs_free(ip);

    ip = rs_client_ip("127.0.0.1", NULL, "loopback");
    check_str("xff/absent-header", ip ? ip : "", "127.0.0.1");
    rs_free(ip);

    ip = rs_client_ip("127.0.0.1", "not-an-address", "loopback");
    check_str("xff/garbage-header", ip ? ip : "", "127.0.0.1");
    rs_free(ip);

    // X-Forwarded-Proto, under the same trust rule.
    check("proto/direct-tls", rs_request_is_secure("203.0.113.5", NULL, "", true));
    check("proto/trusted-https", rs_request_is_secure("127.0.0.1", "https", "loopback", false));
    check("proto/trusted-http", !rs_request_is_secure("127.0.0.1", "http", "loopback", false));
    check("proto/untrusted-claim", !rs_request_is_secure("203.0.113.5", "https", "loopback", false));
    check("proto/multi-value", rs_request_is_secure("127.0.0.1", "https, http", "loopback", false));
    check("proto/absent", !rs_request_is_secure("127.0.0.1", NULL, "loopback", false));
}

// --- panel control plane ----------------------------------------------------

// Parses a JSON literal by its own length, so a miscounted constant can't
// silently break a test.
static rs_json *parse_json(const char *text) { return rs_json_parse(text, strlen(text)); }

static void test_state_repeated_save(void) {
    const char *path = "rs-selftest-state-save.json";
    remove(path);
    remove("rs-selftest-state-save.json.tmp");

    rs_state st;
    st.root = parse_json("{\"revision\":1}");
    st.path = rs_strdup(path);
    check("state/first-save", st.root && st.path && rs_state_save(&st) == 0);
    rs_json_obj_set_int(st.root, "revision", 2);
    check("state/replaces-existing-file", rs_state_save(&st) == 0);
    rs_state_dispose(&st);

    rs_state loaded;
    int load_rc = rs_state_load(&loaded, path);
    check("state/replacement-loads", load_rc == 0);
    if (load_rc == 0) {
        check("state/replacement-has-latest-data",
              rs_json_obj_int(loaded.root, "revision", 0) == 2);
        rs_state_dispose(&loaded);
    }
    remove(path);
    remove("rs-selftest-state-save.json.tmp");
}

// The logo cache is what a catalogue import spends its time in, so the two
// properties that keep a 900-channel import from taking minutes are pinned
// here: a name is asked about the network exactly once ever (a miss is
// remembered as one), and a batch defers the file write to its end instead of
// rewriting the whole cache after every single name.
static int g_logo_fetches = 0;
static char *counting_fetch(const char *url, void *ctx) {
    (void)ctx;
    g_logo_fetches++;
    // Only the first name resolves; the second is the miss path.
    if (strstr(url, "Hit")) return rs_strdup("[{\"domain\":\"example.com\"}]");
    return rs_strdup("[]");
}

static bool file_exists(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static void test_logo_cache(void) {
    const char *path = "rs-selftest-logos.json";
    remove(path);
    g_logo_fetches = 0;

    rs_logo_cache *lc = rs_logo_cache_create(path);
    check("logo/empty-cache-knows-nothing", !rs_logo_cache_has(lc, "Hit Channel"));

    char *url = rs_logo_lookup(lc, "Hit Channel", counting_fetch, NULL);
    check_str("logo/resolves", url ? url : "",
              "https://www.google.com/s2/favicons?sz=128&domain=example.com");
    rs_free(url);
    check("logo/one-fetch", g_logo_fetches == 1);
    check("logo/hit-now-cached", rs_logo_cache_has(lc, "Hit Channel"));
    // rs_logo_cache_has must key names exactly as rs_logo_lookup does, or the
    // import's budget check would send already-known names back to the network.
    check("logo/has-normalises", rs_logo_cache_has(lc, "  hit   channel  "));
    check("logo/unbatched-write", file_exists(path));

    // A second ask for the same name is answered from memory.
    url = rs_logo_lookup(lc, "Hit Channel", counting_fetch, NULL);
    check("logo/cached-name-skips-fetch", g_logo_fetches == 1);
    rs_free(url);

    // A miss is remembered too — the name resolves to nothing, but asking
    // about it again must not cost another round trip.
    url = rs_logo_lookup(lc, "Absent Channel", counting_fetch, NULL);
    check("logo/miss-returns-nothing", url == NULL);
    check("logo/miss-fetched-once", g_logo_fetches == 2);
    check("logo/miss-now-cached", rs_logo_cache_has(lc, "Absent Channel"));
    url = rs_logo_lookup(lc, "Absent Channel", counting_fetch, NULL);
    check("logo/cached-miss-skips-fetch", g_logo_fetches == 2);
    rs_free(url);
    rs_logo_cache_destroy(lc);

    // Batched: nothing reaches the file until the batch ends, and what lands
    // then holds every name the batch resolved.
    remove(path);
    lc = rs_logo_cache_create(path);
    rs_logo_cache_begin_batch(lc);
    rs_free(rs_logo_lookup(lc, "Hit One", counting_fetch, NULL));
    rs_free(rs_logo_lookup(lc, "Hit Two", counting_fetch, NULL));
    check("logo/batch-defers-write", !file_exists(path));
    check("logo/batch-still-caches", rs_logo_cache_has(lc, "Hit One"));
    rs_logo_cache_end_batch(lc);
    check("logo/batch-writes-at-end", file_exists(path));
    rs_logo_cache_destroy(lc);

    lc = rs_logo_cache_create(path);
    check("logo/batch-persisted-first", rs_logo_cache_has(lc, "Hit One"));
    check("logo/batch-persisted-second", rs_logo_cache_has(lc, "Hit Two"));
    rs_logo_cache_destroy(lc);
    remove(path);
}

static void test_cdm_pssh(void) {
    // A Widevine box built from a KID: version 0, the Widevine system id, and a
    // WidevinePsshData payload of one `key_ids` field (tag 0x12, length 0x10).
    char *kids[1] = {(char *)"11223344556677889900aabbccddeeff"};
    char *b64 = rs_cdm_pssh_from_kids(kids, 1);
    check("cdm/pssh-built", b64 != NULL);
    uint8_t box[128];
    size_t box_len = 0;
    check("cdm/pssh-decodes", b64 && rs_base64_decode(b64, box, sizeof(box), &box_len) == 0);
    check("cdm/pssh-size", box_len == 4 + 4 + 4 + 16 + 4 + 18);
    check("cdm/pssh-type", box_len > 8 && memcmp(box + 4, "pssh", 4) == 0);
    check("cdm/pssh-version-0", box_len > 8 && box[8] == 0);
    static const uint8_t widevine[16] = {0xed, 0xef, 0x8b, 0xa9, 0x79, 0xd6, 0x4a, 0xce,
                                         0xa3, 0xc8, 0x27, 0xdc, 0xd5, 0x1d, 0x21, 0xed};
    check("cdm/pssh-system-id", box_len >= 28 && memcmp(box + 12, widevine, 16) == 0);
    static const uint8_t payload[18] = {0x12, 0x10, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88,
                                        0x99, 0x00, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
    check("cdm/pssh-key-ids", box_len == 50 && memcmp(box + 32, payload, 18) == 0);

    // Round-trip: the box we built is recognised as Widevine when it comes back
    // in a manifest.
    char xml[512];
    snprintf(xml, sizeof(xml), "<MPD><cenc:pssh>%s</cenc:pssh></MPD>", b64 ? b64 : "");
    rs_drm_challenge ch = rs_cdm_challenge_from_mpd(xml);
    check("cdm/pssh-roundtrip-count", ch.pssh_all_count == 1);
    check_str("cdm/pssh-roundtrip-widevine", ch.pssh_widevine ? ch.pssh_widevine : "", b64 ? b64 : "x");
    rs_drm_challenge_free(&ch);
    rs_free(b64);

    // A KID that isn't 32 hex digits contributes nothing, and a list of only
    // those produces no box at all rather than an empty one.
    char *bad[1] = {(char *)"nothex"};
    check("cdm/pssh-rejects-bad-kid", rs_cdm_pssh_from_kids(bad, 1) == NULL);

    // Synthesis fills the gap only when the source named KIDs but no box.
    rs_drm_challenge kid_only;
    memset(&kid_only, 0, sizeof(kid_only));
    rs_drm_challenge parsed = rs_cdm_challenge_from_mpd(
        "<MPD><ContentProtection default_KID=\"11223344-5566-7788-9900-aabbccddeeff\"/></MPD>");
    check("cdm/kid-from-attribute", parsed.kids_count == 1);
    check("cdm/no-pssh-yet", parsed.pssh_all_count == 0);
    check("cdm/synthesized", rs_cdm_challenge_synthesize_pssh(&parsed));
    check("cdm/synthesized-widevine", parsed.pssh_widevine != NULL);
    check("cdm/synthesize-idempotent", !rs_cdm_challenge_synthesize_pssh(&parsed));
    rs_drm_challenge_free(&parsed);
    check("cdm/empty-challenge", rs_drm_challenge_is_empty(&kid_only));

    // Init-segment scan: a `pssh` box and a `tenc` default_KID, wrapped in the
    // kind of nesting a real initialization segment has.
    uint8_t init[96];
    size_t o = 0;
    memset(init, 0, sizeof(init));
    // pssh box: 4+4+4+16+4 = 32 bytes, empty payload.
    init[o++] = 0; init[o++] = 0; init[o++] = 0; init[o++] = 32;
    memcpy(init + o, "pssh", 4); o += 4;
    o += 4;                                  // version 0, no flags
    memcpy(init + o, widevine, 16); o += 16;
    o += 4;                                  // data size 0
    // tenc box: 8 header + 8 fixed fields + 16 KID = 32 bytes.
    init[o++] = 0; init[o++] = 0; init[o++] = 0; init[o++] = 32;
    memcpy(init + o, "tenc", 4); o += 4;
    o += 8;                                  // FullBox header + the four bytes before the KID
    memcpy(init + o, payload + 2, 16); o += 16;

    rs_drm_challenge from_init;
    memset(&from_init, 0, sizeof(from_init));
    rs_cdm_challenge_add_from_init(&from_init, init, o);
    check("cdm/init-pssh", from_init.pssh_all_count == 1);
    check("cdm/init-widevine", from_init.pssh_widevine != NULL);
    check("cdm/init-kid-count", from_init.kids_count == 1);
    check_str("cdm/init-kid", from_init.kids_count ? from_init.kids[0] : "",
              "11223344556677889900aabbccddeeff");
    rs_drm_challenge_free(&from_init);

    // Key output: the documented JSON shape and the bare "kid:key" lines.
    char *pairs = rs_cdm_parse_key_output(
        "{\"keys\":[{\"kid\":\"c3d43de9ff5b5a45cdc9f4e7f177a1a5\","
        "\"key\":\"11223344556677889900aabbccddeeff\"}]}");
    check_str("cdm/keys-json", pairs ? pairs : "",
              "c3d43de9ff5b5a45cdc9f4e7f177a1a5:11223344556677889900aabbccddeeff");
    rs_free(pairs);
    pairs = rs_cdm_parse_key_output("noise\nc3d43de9ff5b5a45cdc9f4e7f177a1a5:11223344556677889900aabbccddeeff\n");
    check_str("cdm/keys-lines", pairs ? pairs : "",
              "c3d43de9ff5b5a45cdc9f4e7f177a1a5:11223344556677889900aabbccddeeff");
    rs_free(pairs);
    pairs = rs_cdm_parse_key_output("the script printed a traceback");
    check_str("cdm/keys-none", pairs ? pairs : "x", "");
    rs_free(pairs);
}

static void test_provider_options(void) {
    const char *err = NULL;
    rs_state st = {0};
    st.root = parse_json("{\"providers\":[]}");
    rs_json *body = parse_json("{\"name\":\"Options\",\"options\":{\"userAgent\":\"Test/2\",\"xForwardedFor\":\"192.0.2.4\",\"maxStreamsConcurrency\":1,\"maxEventsCount\":1,\"hlsFragmentDurationSeconds\":4,\"hlsPlaylistDurationSeconds\":15}}");
    check("options/create", rs_panel_create_provider(&st, body, &err) == 0);
    rs_json_free(body);
    const rs_json *provider = rs_json_arr_at(rs_json_obj_get(st.root, "providers"), 0);
    const char *pid = rs_json_obj_str(provider, "id", "");
    rs_json *stream = parse_json("{\"playlistSegments\":6,\"hlsSegmentSeconds\":10}");
    check("options/duration-rounds-up", rs_provider_playlist_segments(provider, stream) == 4);
    check("options/fragment-override", rs_provider_segment_seconds(provider, stream) == 4);
    check("options/legacy-playlist", rs_provider_playlist_segments(NULL, stream) == 6);
    check("options/legacy-fragments", rs_provider_segment_seconds(NULL, stream) == 10);
    char *headers = rs_provider_headers(provider);
    check("options/dedicated-headers", strstr(headers, "User-Agent: Test/2") && strstr(headers, "X-Forwarded-For: 192.0.2.4"));
    free(headers);

    body = parse_json("{\"name\":\"Options\",\"headers\":\"user-agent: Custom/3\",\"options\":{\"outputFragmentsCount\":8}}");
    check("options/partial-save", rs_panel_update_provider(&st, pid, body, &err) == 0);
    rs_json_free(body);
    check("options/count-precedes-duration", rs_provider_playlist_segments(provider, stream) == 8);
    check_str("options/omitted-preserved", rs_provider_option_str(provider, "userAgent"), "Test/2");
    headers = rs_provider_headers(provider);
    check("options/generic-header-precedence", strstr(headers, "user-agent: Custom/3") && !strstr(headers, "Test/2"));
    free(headers);
    rs_json_free(stream);

    rs_json *view = rs_panel_view(&st, "localhost");
    const rs_json *schema = rs_json_obj_get(view, "providerOptionFields");
    check("options/screenshot-fields", rs_json_arr_len(schema) == 51);
    {
        rs_source_policy policy;
        rs_provider_source_policy(provider, &policy);
        check("options/proxy-limit-default-off", policy.proxy_limit == 0);
        check("options/manifest-stall-default", policy.manifest_stall == 15);
        rs_json *off = parse_json("{\"manifestStallSeconds\":0,\"proxyConnectionLimit\":8}");
        check("options/manifest-stall-off-valid", rs_provider_options_valid(off, &err));
        rs_json_free(off);
    }
    rs_json *defaults = rs_provider_options_merge(NULL, NULL);
    check("options/defaults-valid", rs_provider_options_valid(defaults, &err));
    rs_json_free(defaults);
    rs_json_free(view);
    const char *invalid[] = {"[]", "null", "{\"scriptTimeoutSeconds\":0}", "{\"playbackDelaySeconds\":121}",
        "{\"outputFragmentsCount\":2}", "{\"maxStreamsConcurrency\":-1}", "{\"scriptTimeoutSeconds\":1.5}",
        "{\"noRestartOnError\":1}", "{\"userAgent\":\"bad\\r\\nInjected: yes\"}",
        "{\"proxyConnectionLimit\":101}", "{\"manifestStallSeconds\":301}"};
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
        rs_json *v = parse_json(invalid[i]);
        check("options/reject-invalid", !rs_provider_options_valid(v, &err));
        rs_json_free(v);
    }
    body = parse_json("{\"name\":\"Should not change\",\"options\":{\"outputFragmentsCount\":2}}");
    check("options/reject-before-mutation", rs_panel_update_provider(&st, pid, body, &err) == -400);
    check_str("options/name-not-mutated", rs_json_obj_str(provider, "name", ""), "Options");
    rs_json_free(body);

    rs_json *exported = rs_panel_export_provider(&st, pid);
    char *imported_id = NULL;
    check("options/export-import", rs_panel_import_provider(&st, exported, "", &imported_id, &err) == 0);
    const rs_json *copy = rs_json_arr_at(rs_json_obj_get(st.root, "providers"), 1);
    check_str("options/exported-agent", rs_provider_option_str(copy, "userAgent"), "Test/2");
    check("options/exported-count", rs_provider_option_int(copy, "outputFragmentsCount") == 8);
    free(imported_id);
    rs_json_free(exported);

    const char *sid[2];
    for (int i = 0; i < 2; i++) {
        body = parse_json("{\"name\":\"Channel\",\"kind\":\"m3u8\",\"url\":\"http://example.test/live.m3u8\"}");
        check("options/add-stream", rs_panel_create_stream(&st, pid, body, &err) == 0);
        rs_json_free(body);
        sid[i] = rs_json_obj_str(rs_json_arr_at(rs_json_obj_get(provider, "streams"), (size_t)i), "id", "");
    }
    check("options/first-start", rs_panel_set_stream_running(&st, sid[0], true, &err) == 0);
    check("options/idempotent-start", rs_panel_set_stream_running(&st, sid[0], true, &err) == 0);
    check("options/limit-enforced", rs_panel_set_stream_running(&st, sid[1], true, &err) == -409);
    check("options/stop-releases-slot", rs_panel_set_stream_running(&st, sid[0], false, &err) == 0 &&
          rs_panel_set_stream_running(&st, sid[1], true, &err) == 0);
    // A restart the supervisor scheduled is saved on the stream, survives an
    // edit, and is settled by any start or stop.
    char *rid = rs_strdup(sid[0]);  // an update replaces the stream object
    rs_panel_set_stream_restart_pending(&st, rid, true);
    body = parse_json("{\"name\":\"Channel renamed\",\"kind\":\"m3u8\",\"url\":\"http://example.test/live.m3u8\"}");
    check("options/restart-pending-survives-edit", rs_panel_update_stream(&st, rid, body, &err) == 0 &&
          rs_json_obj_bool(rs_panel_find_stream(&st, rid), "restartPending", false));
    rs_json_free(body);
    check("options/restart-pending-cleared-by-stop", rs_panel_set_stream_running(&st, rid, false, &err) == 0 &&
          !rs_json_obj_get(rs_panel_find_stream(&st, rid), "restartPending"));
    free(rid);
    body = parse_json("{\"Events\":[{}, {\"Name\":\"Event one\"}, {\"Name\":\"Event two\"}]}");
    int count = 0;
    check("options/event-cap", rs_panel_import_script_entries(&st, pid, "events", body, NULL, &count, &err) == 0 && count == 1);
    check("options/reimport-preserves-id", rs_panel_import_script_entries(&st, pid, "events", body, NULL, &count, &err) == 0 &&
          rs_json_arr_len(rs_json_obj_get(provider, "streams")) == 3);
    rs_json_free(body);
    body = parse_json("{\"name\":\"Options\",\"options\":{\"pipeCommand\":\"cat\"}}");
    check("options/provider-pipe-save", rs_panel_update_provider(&st, pid, body, &err) == 0);
    rs_json_free(body);
    body = parse_json("{\"name\":\"Provider pipe\",\"inputMode\":\"pipe\",\"pipeCommand\":\"\"}");
    check("options/provider-pipe-create", rs_panel_create_stream(&st, pid, body, &err) == 0);
    const rs_json *pipe_stream = rs_json_arr_at(rs_json_obj_get(provider, "streams"), 3);
    char *pipe_id = rs_strdup(rs_json_obj_str(pipe_stream, "id", ""));
    check("options/provider-pipe-update", rs_panel_update_stream(&st, pipe_id, body, &err) == 0);
    free(pipe_id); rs_json_free(body);
    rs_json_free(st.root);
}

static void test_panel(void) {
    // Slug: alphanumeric runs joined by single dashes, lowercased.
    char *slug = rs_panel_slugify("My Cool Stream! (HD)");
    check_str("panel/slugify", slug ? slug : "", "my-cool-stream-hd");
    free(slug);
    slug = rs_panel_slugify("   ");
    check_str("panel/slugify-empty", slug ? slug : "x", "");
    free(slug);

    // A create/update/delete round-trip over an in-memory state, asserting the
    // DOM ends where it should and unknown fields are never disturbed.
    rs_state st;
    st.root = parse_json("{\"providers\":[],\"keepThis\":\"untouched\"}");
    st.path = NULL;
    check("panel/state-seed", st.root != NULL);

    const char *err = NULL;
    rs_json *pbody = parse_json("{\"name\":\"P1\",\"errorWebhookUrl\":\"https://discord.com/api/webhooks/1/token\",\"forceIpv6\":true,\"rotateProxies\":true}");
    check("panel/create-provider", rs_panel_create_provider(&st, pbody, &err) == 0);
    rs_json_free(pbody);
    const rs_json *providers = rs_json_obj_get(st.root, "providers");
    check("panel/provider-count", rs_json_arr_len(providers) == 1);
    const char *pid = rs_json_obj_str(rs_json_arr_at(providers, 0), "id", "");
    check_str("panel/provider-webhook",
              rs_json_obj_str(rs_json_arr_at(providers, 0), "errorWebhookUrl", ""),
              "https://discord.com/api/webhooks/1/token");
    check("panel/provider-force-ipv6",
          rs_json_obj_bool(rs_json_arr_at(providers, 0), "forceIpv6", false));
    check("panel/provider-rotate-proxies",
          rs_json_obj_bool(rs_json_arr_at(providers, 0), "rotateProxies", false));

    rs_json *exported = rs_panel_export_provider(&st, pid);
    check("panel/export-force-ipv6",
          rs_json_obj_bool(rs_json_obj_get(exported, "provider"), "forceIpv6", false));
    check("panel/export-rotate-proxies",
          rs_json_obj_bool(rs_json_obj_get(exported, "provider"), "rotateProxies", false));
    rs_json_free(exported);

    rs_json *bad_provider = parse_json("{\"name\":\"Bad webhook\",\"errorWebhookUrl\":\"discord://not-http\"}");
    check("panel/reject-bad-webhook", rs_panel_create_provider(&st, bad_provider, &err) == -400);
    rs_json_free(bad_provider);

    // Window floors and memory-protection ceilings are enforced server-side;
    // the browser's numeric input is only a convenience and can be bypassed.
    rs_json *sbody = parse_json(
        "{\"name\":\"S1\",\"kind\":\"mpd\",\"url\":\"https://e.com/a.mpd\","
        "\"playlistSegments\":1,\"hlsSegmentSeconds\":999,"
        "\"playbackDelaySeconds\":999,\"keepSegments\":999,"
        "\"tsOutputs\":[\"udpSrt udp://127.0.0.1:1234\",\"bogus x\","
        "\" customPipe python3 -u 'x y' \",{\"mode\":\"srtServer\",\"target\":\"9000\"}]}");
    check("panel/create-stream", rs_panel_create_stream(&st, pid, sbody, &err) == 0);
    rs_json_free(sbody);
    const rs_json *streams = rs_json_obj_get(rs_json_arr_at(providers, 0), "streams");
    check("panel/stream-count", rs_json_arr_len(streams) == 1);
    check("panel/clamp", rs_json_obj_int(rs_json_arr_at(streams, 0), "playlistSegments", 0) == 3);
    check("panel/hls-segment-ceiling",
          rs_json_obj_int(rs_json_arr_at(streams, 0), "hlsSegmentSeconds", 0) == 30);
    check("panel/buffer-ceiling",
          rs_json_obj_int(rs_json_arr_at(streams, 0), "playbackDelaySeconds", 0) == 120);
    check("panel/keep-ceiling",
          rs_json_obj_int(rs_json_arr_at(streams, 0), "keepSegments", 0) == 240);
    const rs_json *tsouts = rs_json_obj_get(rs_json_arr_at(streams, 0), "tsOutputs");
    check("panel/tsOutputs-normalized-count", rs_json_arr_len(tsouts) == 3);
    check("panel/tsOutputs-line-mode",
          !strcmp(rs_json_obj_str(rs_json_arr_at(tsouts, 0), "mode", ""), "udpSrt"));
    check("panel/tsOutputs-line-target",
          !strcmp(rs_json_obj_str(rs_json_arr_at(tsouts, 0), "target", ""),
                  "udp://127.0.0.1:1234"));
    check("panel/tsOutputs-custom-target",
          !strcmp(rs_json_obj_str(rs_json_arr_at(tsouts, 1), "target", ""),
                  "python3 -u 'x y'"));
    check("panel/tsOutputs-object-mode",
          !strcmp(rs_json_obj_str(rs_json_arr_at(tsouts, 2), "mode", ""), "srtServer"));

    // A bad URL is rejected with a 400.
    rs_json *bad = parse_json("{\"name\":\"S2\",\"url\":\"ftp://nope\"}");
    check("panel/reject-bad-url", rs_panel_create_stream(&st, pid, bad, &err) == -400);
    rs_json_free(bad);

    // The view exposes computed fields and a slug-based play URL.
    rs_json *view = rs_panel_view(&st, "host:1");
    char *rendered = rs_json_serialize(view, false);
    check("panel/view-playurl", rendered && strstr(rendered, "http://host:1/play/s1/index.m3u8") != NULL);
    check("panel/view-running", rendered && strstr(rendered, "\"running\":false") != NULL);
    rs_free(rendered);
    rs_json_free(view);

    // A channels import upserts one stream per entry, and re-running it updates
    // those streams in place instead of duplicating them. Entries are matched by
    // (name, sourceType), so the manually created "S1" above is left alone.
    rs_json *channels = parse_json(
        "{\"Channels\":[{\"Name\":\"  News  \",\"Mode\":\"live\",\"SessionManifest\":true,"
        "\"ScriptParams\":\"id=101\",\"CdmType\":\"widevine\",\"UseCdm\":true,"
        "\"Video\":\"best\",\"Autostart\":true},"
        "{\"Name\":\"Sport\"},{\"Name\":\"   \"}]}");
    int imported = -1;
    check("panel/import-channels", rs_panel_import_script_entries(&st, pid, "channels", channels,
                                                                  NULL, &imported, &err) == 0);
    check("panel/import-count", imported == 2);
    check("panel/import-stream-count", rs_json_arr_len(streams) == 3);
    const rs_json *news = rs_json_arr_at(streams, 1);
    check_str("panel/import-name-trimmed", rs_json_obj_str(news, "name", ""), "News");
    check_str("panel/import-source-type", rs_json_obj_str(news, "sourceType", ""), "channel");
    check_str("panel/import-script-params", rs_json_obj_str(news, "scriptParams", ""), "id=101");
    check_str("panel/import-cdm-type", rs_json_obj_str(news, "cdmType", ""), "widevine");
    check_str("panel/import-video-selector", rs_json_obj_str(news, "scriptVideoSelector", ""), "best");
    check("panel/import-session-manifest", rs_json_obj_bool(news, "sessionManifest", false));
    check("panel/import-use-cdm", rs_json_obj_bool(news, "useCdm", false));
    check("panel/import-autostart", rs_json_obj_bool(news, "autostart", false));
    // Defaults the entry didn't mention still come from stream_build.
    check("panel/import-defaults", rs_json_obj_int(news, "playlistSegments", 0) == 6);
    rs_json_free(channels);

    // Re-import: same names, changed fields — updated in place, no duplicates.
    rs_json *again = parse_json("{\"Channels\":[{\"Name\":\"News\",\"UseCdm\":false,"
                                "\"ScriptParams\":\"id=202\"},{\"Name\":\"Sport\"}]}");
    check("panel/reimport", rs_panel_import_script_entries(&st, pid, "channels", again,
                                                           NULL, &imported, &err) == 0);
    check("panel/reimport-no-duplicates", rs_json_arr_len(streams) == 3);
    check("panel/reimport-updates", !rs_json_obj_bool(rs_json_arr_at(streams, 1), "useCdm", true));
    check_str("panel/reimport-replaces-params",
              rs_json_obj_str(rs_json_arr_at(streams, 1), "scriptParams", ""), "id=202");
    // The script is authoritative: a field the new entry omits is cleared, not
    // left over from the previous import.
    check_str("panel/reimport-clears-omitted",
              rs_json_obj_str(rs_json_arr_at(streams, 1), "cdmType", ""), "");
    rs_json_free(again);

    // A static ManifestUrl (and Cdn mirrors) in an entry becomes the stream's
    // source; a later entry without one leaves that source in place.
    rs_json *with_url = parse_json(
        "{\"Channels\":[{\"Name\":\"Sport\",\"ManifestUrl\":\" https://cdn.example/sport/master.m3u8 \","
        "\"Cdn\":[\"https://b1.example/sport/master.m3u8\",{\"ManifestUrl\":\"https://b2.example/x.m3u8\"},"
        "\"ftp://nope\"],\"Logo\":\"https://img.example/sport.png\",\"TvgId\":\"sport.uk\"},"
        "{\"Name\":\"News\",\"ScriptParams\":\"id=202\"}]}");
    check("panel/import-url", rs_panel_import_script_entries(&st, pid, "channels", with_url,
                                                             NULL, &imported, &err) == 0);
    const rs_json *sport = rs_json_arr_at(streams, 2);
    check_str("panel/import-url-set", rs_json_obj_str(sport, "url", ""),
              "https://cdn.example/sport/master.m3u8");
    check_str("panel/import-url-kind", rs_json_obj_str(sport, "kind", ""), "m3u8");
    check("panel/import-url-cdn", rs_json_arr_len(rs_json_obj_get(sport, "cdnUrls")) == 2);
    check_str("panel/import-logo", rs_json_obj_str(sport, "logo", ""), "https://img.example/sport.png");
    check_str("panel/import-tvg-id", rs_json_obj_str(sport, "tvgId", ""), "sport.uk");
    rs_json_free(with_url);
    rs_json *no_url = parse_json("{\"Channels\":[{\"Name\":\"Sport\"},{\"Name\":\"News\",\"ScriptParams\":\"id=202\"}]}");
    check("panel/import-no-url", rs_panel_import_script_entries(&st, pid, "channels", no_url,
                                                                NULL, &imported, &err) == 0);
    check_str("panel/import-url-kept", rs_json_obj_str(rs_json_arr_at(streams, 2), "url", ""),
              "https://cdn.example/sport/master.m3u8");
    check_str("panel/import-tvg-kept", rs_json_obj_str(rs_json_arr_at(streams, 2), "tvgId", ""), "sport.uk");
    rs_json_free(no_url);

    // An events import is a separate namespace: the same name imported as an
    // event is its own stream, and carries the Start/End window.
    rs_json *evs = parse_json("{\"Events\":[{\"Name\":\"News\",\"Start\":1700000000,"
                              "\"End\":1700003600,\"RecordEvent\":true}]}");
    check("panel/import-events", rs_panel_import_script_entries(&st, pid, "events", evs,
                                                                NULL, &imported, &err) == 0);
    check("panel/import-events-count", rs_json_arr_len(streams) == 4);
    const rs_json *event = rs_json_arr_at(streams, 3);
    check_str("panel/import-event-source-type", rs_json_obj_str(event, "sourceType", ""), "event");
    check("panel/import-event-start", rs_json_obj_int(event, "scriptStart", 0) == 1700000000);
    check("panel/import-event-end", rs_json_obj_int(event, "scriptEnd", 0) == 1700003600);
    check("panel/import-event-record", rs_json_obj_bool(event, "recordEvent", false));
    rs_json_free(evs);

    // Auto-remove missing events: an imported event the script no longer lists
    // goes; channels and the same-named channel stay.
    {
        rs_json *prov = (rs_json *)rs_json_arr_at(rs_json_obj_get(st.root, "providers"), 0);
        rs_json *opts = (rs_json *)rs_json_obj_get(prov, "options");
        if (!opts) { rs_json_obj_set(prov, "options", rs_json_new_obj()); opts = (rs_json *)rs_json_obj_get(prov, "options"); }
        rs_json_obj_set_bool(opts, "autoRemoveMissingEvents", true);
        rs_json *next = parse_json("{\"Events\":[{\"Name\":\"Cup Final\"}]}");
        check("panel/missing-events-import", rs_panel_import_script_entries(&st, pid, "events", next,
                                                                            NULL, &imported, &err) == 0);
        const rs_json *now_streams = rs_json_obj_get(prov, "streams");
        int ev = 0, ch = 0; bool old_gone = true;
        for (size_t i = 0; i < rs_json_arr_len(now_streams); i++) {
            const rs_json *x = rs_json_arr_at(now_streams, i);
            bool is_event = !strcmp(rs_json_obj_str(x, "sourceType", ""), "event");
            if (is_event) ev++; else ch++;
            if (is_event && !strcmp(rs_json_obj_str(x, "name", ""), "News")) old_gone = false;
        }
        check("panel/missing-events-removed", ev == 1 && old_gone);
        check("panel/missing-events-keeps-channels", ch == 3);
        rs_json_obj_set_bool(opts, "autoRemoveMissingEvents", false);
        streams = rs_json_obj_get(prov, "streams");
        rs_json_free(next);
    }

    // A document without the expected array is a 400, and an unknown provider a 404.
    rs_json *empty_doc = parse_json("{\"Nope\":[]}");
    check("panel/import-missing-array",
          rs_panel_import_script_entries(&st, pid, "channels", empty_doc, NULL, &imported, &err) == -400);
    check("panel/import-unknown-provider",
          rs_panel_import_script_entries(&st, "nope", "channels", empty_doc, NULL, &imported, &err) == -404);
    rs_json_free(empty_doc);

    // Imported streams survive an editor PUT that knows nothing about them.
    rs_json *edit = parse_json("{\"name\":\"News\",\"url\":\"https://e.com/n.mpd\"}");
    check("panel/import-then-edit",
          rs_panel_update_stream(&st, rs_json_obj_str(rs_json_arr_at(streams, 1), "id", ""), edit, &err) == 0);
    rs_json_free(edit);
    // update_stream swaps in a rebuilt array, so re-read it before looking.
    streams = rs_json_obj_get(rs_json_arr_at(providers, 0), "streams");
    check_str("panel/import-edit-keeps-source-type",
              rs_json_obj_str(rs_json_arr_at(streams, 1), "sourceType", ""), "channel");
    check_str("panel/import-edit-keeps-params",
              rs_json_obj_str(rs_json_arr_at(streams, 1), "scriptParams", ""), "id=202");

    // Script action gating. A brand-new provider declares the account and
    // catalogue actions, so the playback hooks are refused until ticked.
    const rs_json *p1 = rs_json_arr_at(providers, 0);
    check("panel/actions-default-channels", rs_panel_script_action_allowed(p1, NULL, "channels"));
    check("panel/actions-default-no-manifest", !rs_panel_script_action_allowed(p1, NULL, "manifest"));
    check("panel/actions-unwired", !rs_panel_script_action_wired("downloadmedia"));

    // A provider whose set is empty predates the field being populated, so it
    // falls back to the defaults rather than refusing everything on upgrade.
    rs_json *no_actions = parse_json("{\"name\":\"P1\",\"scriptActions\":[]}");
    check("panel/actions-clear", rs_panel_update_provider(&st, pid, no_actions, &err) == 0);
    rs_json_free(no_actions);
    check("panel/actions-empty-falls-back",
          rs_panel_script_action_allowed(rs_json_arr_at(providers, 0), NULL, "channels"));

    rs_json *with_actions = parse_json(
        "{\"name\":\"P1\",\"scriptActions\":[\"login\",\"manifest\",\"cdm\",\"downloadmedia\"]}");
    check("panel/actions-save", rs_panel_update_provider(&st, pid, with_actions, &err) == 0);
    rs_json_free(with_actions);
    p1 = rs_json_arr_at(providers, 0);
    check("panel/actions-manifest-now-allowed", rs_panel_script_action_allowed(p1, NULL, "manifest"));
    check("panel/actions-channels-now-refused", !rs_panel_script_action_allowed(p1, NULL, "channels"));
    // Ticked but not wired to anything is still never invoked.
    check("panel/actions-unwired-stays-off", !rs_panel_script_action_allowed(p1, NULL, "downloadmedia"));

    // A stream's own override replaces its provider's set entirely.
    const rs_json *imported_stream = rs_json_arr_at(streams, 1);
    check("panel/actions-inherited", rs_panel_script_action_allowed(p1, imported_stream, "cdm"));
    // An empty override on a stream does mean "nothing" — that is what the
    // editor offers for keeping a script away from one stream.
    rs_json *silence = parse_json(
        "{\"name\":\"News\",\"url\":\"https://e.com/n.mpd\",\"scriptActionsOverride\":[]}");
    check("panel/actions-empty-override-save",
          rs_panel_update_stream(&st, rs_json_obj_str(imported_stream, "id", ""), silence, &err) == 0);
    rs_json_free(silence);
    streams = rs_json_obj_get(rs_json_arr_at(providers, 0), "streams");
    imported_stream = rs_json_arr_at(streams, 1);
    check("panel/actions-empty-override-blocks",
          !rs_panel_script_action_allowed(p1, imported_stream, "cdm"));
    rs_json *override = parse_json(
        "{\"name\":\"News\",\"url\":\"https://e.com/n.mpd\",\"scriptActionsOverride\":[\"manifest\"]}");
    check("panel/actions-override-save",
          rs_panel_update_stream(&st, rs_json_obj_str(imported_stream, "id", ""), override, &err) == 0);
    rs_json_free(override);
    streams = rs_json_obj_get(rs_json_arr_at(providers, 0), "streams");
    imported_stream = rs_json_arr_at(streams, 1);
    check("panel/actions-override-keeps-manifest",
          rs_panel_script_action_allowed(p1, imported_stream, "manifest"));
    check("panel/actions-override-drops-cdm",
          !rs_panel_script_action_allowed(p1, imported_stream, "cdm"));

    // The effective script path: the stream's override, else the provider's.
    check_str("panel/script-path-provider", rs_panel_effective_script_path(p1, imported_stream), "");

    // A session manifest reply lands on the stream, and the engine's source
    // URL comes from it.
    const char *sid = rs_json_obj_str(imported_stream, "id", "");
    rs_json *mirrors = parse_json("[\"https://backup.example/a.mpd\"]");
    check("panel/session-manifest",
          rs_panel_apply_session_manifest(&st, sid, "https://cdn.example/live/1.mpd", mirrors, NULL,
                                          "Authorization: Bearer x", "", 300, &err) == 0);
    rs_json_free(mirrors);
    imported_stream = rs_json_arr_at(rs_json_obj_get(rs_json_arr_at(providers, 0), "streams"), 1);
    check_str("panel/session-manifest-url", rs_json_obj_str(imported_stream, "url", ""),
              "https://cdn.example/live/1.mpd");
    check("panel/session-manifest-mirrors",
          rs_json_arr_len(rs_json_obj_get(imported_stream, "cdnUrls")) == 1);
    check_str("panel/session-manifest-headers",
              rs_json_obj_str(imported_stream, "manifestHeaders", ""), "Authorization: Bearer x");
    check("panel/session-manifest-heartbeat",
          rs_json_obj_int(imported_stream, "heartbeatSeconds", 0) == 300);
    // An empty header block means "the script didn't say", not "clear it".
    check_str("panel/session-manifest-keeps-media-headers",
              rs_json_obj_str(imported_stream, "mediaHeaders", ""), "");
    check("panel/session-manifest-rejects-bad-url",
          rs_panel_apply_session_manifest(&st, sid, "ftp://nope", NULL, NULL, "", "", 0, &err) == -400);

    check("panel/cdm-keys", rs_panel_set_stream_keys(&st, sid, "aa:bb", &err) == 0);
    check_str("panel/cdm-keys-stored",
              rs_json_obj_str(rs_json_arr_at(rs_json_obj_get(rs_json_arr_at(providers, 0), "streams"), 1),
                              "decryptionKeys", ""), "aa:bb");

    // Delete leaves an empty provider list but keeps the unknown top-level key.
    check("panel/delete-provider", rs_panel_delete_provider(&st, pid, &err) == 0);
    check("panel/empty-after-delete", rs_json_arr_len(rs_json_obj_get(st.root, "providers")) == 0);
    char *final = rs_json_serialize(st.root, false);
    check("panel/preserve-unknown", final && strstr(final, "\"keepThis\":\"untouched\"") != NULL);
    rs_free(final);
    rs_json_free(st.root);
}

// A DASH segment file is not always a single fragment: CMAF sources routinely
// ship several moof/mdat pairs per segment. The decryptor used to stop after
// the first moof, so every later fragment reached the player as ciphertext —
// visible as h264 failing at "MB 0 0" with the whole slice unread and AAC
// decoding to noise, for roughly half of every segment.
//
// This builds a two-fragment segment by hand — fragment 0 subsample-encrypted
// (how video is protected), fragment 1 full-sample (how audio is) — encrypts
// it with a known key, and requires that BOTH fragments come back as the
// original plaintext with their senc/saiz/saio retyped to 'free'. Against the
// pre-fix decryptor, fragment 1 fails both halves of that.
#define PUT32(p, v) do { uint8_t *_p = (p); uint32_t _v = (v); \
    _p[0] = (uint8_t)(_v >> 24); _p[1] = (uint8_t)(_v >> 16); \
    _p[2] = (uint8_t)(_v >> 8);  _p[3] = (uint8_t)_v; } while (0)

// Appends a box header and returns the offset of its size field, so the caller
// can patch the final length once the payload is written.
static size_t open_box(uint8_t *b, size_t *n, const char *type) {
    size_t at = *n;
    PUT32(b + at, 0);
    memcpy(b + at + 4, type, 4);
    *n += 8;
    return at;
}
static void close_box(uint8_t *b, size_t n, size_t at) { PUT32(b + at, (uint32_t)(n - at)); }

// --- The other CENC schemes: cens, cbc1, cbcs ---------------------------------
//
// Each case builds a one-fragment segment, encrypts it with an encryptor
// written here from ISO/IEC 23001-7 (not from the decryptor, so one mistake
// cannot hide on both sides), and requires the samples back exactly:
//   cens: AES-CTR, pattern 1:9, the keystream moving only over encrypted blocks
//   cbc1: AES-CBC, the chain continuing across a sample's subsamples
//   cbcs: AES-CBC, pattern 1:9, a constant IV restarting every subsample
//   cbcs audio: no subsamples, every whole block encrypted, tail clear
// A trailing partial block, or a tail shorter than one encrypted run, stays
// clear in every pattern case.

typedef struct { const char *scheme; int iv_size, const_iv, crypt, skip, nsub; size_t clear[2], prot[2]; size_t whole; } scheme_case;

static void test_cbc_encrypt(const rs_aes *aes, uint8_t *p, size_t nblocks, uint8_t iv[16]) {
    for (size_t i = 0; i < nblocks; i++, p += 16) {
        uint8_t x[16];
        for (int j = 0; j < 16; j++) x[j] = p[j] ^ iv[j];
        rs_aes_encrypt_block(aes, x, p);
        memcpy(iv, p, 16);
    }
}

// Encrypts one protected range in place, the packager's way.
static void test_encrypt_range(const scheme_case *c, const rs_aes *aes, rs_aes_ctr *ctr,
                               uint8_t *p, size_t n, uint8_t chain[16]) {
    bool cbc = c->scheme[2] == 'c';  // cbc1, cbcs
    if (!c->crypt) {
        if (cbc) test_cbc_encrypt(aes, p, n / 16, chain);
        else rs_aes_ctr_process(ctr, p, n);
        return;
    }
    for (size_t off = 0; n - off >= (size_t)c->crypt * 16; ) {
        if (cbc) test_cbc_encrypt(aes, p + off, (size_t)c->crypt, chain);
        else rs_aes_ctr_process(ctr, p + off, (size_t)c->crypt * 16);
        off += (size_t)c->crypt * 16;
        off += n - off < (size_t)c->skip * 16 ? n - off : (size_t)c->skip * 16;
    }
}

static void test_cenc_scheme(const scheme_case *c) {
    enum { NSAMP = 2 };
    uint8_t key[16], const_iv[16] = {0};
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)(0xA0 + i);
    if (c->const_iv) for (int i = 0; i < 16; i++) const_iv[i] = (uint8_t)(0x30 + i);
    rs_aes aes;
    rs_aes_init(&aes, key, 16);
    size_t sample_len = c->nsub ? c->clear[0] + c->prot[0] + (c->nsub > 1 ? c->clear[1] + c->prot[1] : 0) : c->whole;

    uint8_t seg[4096], plain[NSAMP][640], ivs[NSAMP][16];
    memset(ivs, 0, sizeof ivs);
    for (int s = 0; s < NSAMP; s++) {
        if (c->const_iv) memcpy(ivs[s], const_iv, 16);
        else for (int i = 0; i < c->iv_size; i++) ivs[s][i] = (uint8_t)(s * 31 + i + 1);
    }
    size_t n = 0;
    size_t moof = open_box(seg, &n, "moof");
    size_t traf = open_box(seg, &n, "traf");
    size_t tfhd = open_box(seg, &n, "tfhd");
    PUT32(seg + n, 0x020000); PUT32(seg + n + 4, 1); n += 8;
    close_box(seg, n, tfhd);
    size_t trun = open_box(seg, &n, "trun");
    size_t data_offset_at = n + 8;
    PUT32(seg + n, 0x000201); PUT32(seg + n + 4, NSAMP); PUT32(seg + n + 8, 0); n += 12;
    for (int s = 0; s < NSAMP; s++) { PUT32(seg + n, (uint32_t)sample_len); n += 4; }
    close_box(seg, n, trun);
    // senc: with a constant IV it carries only the subsample split; a constant
    // IV with no subsamples needs no senc at all.
    if (!(c->const_iv && !c->nsub)) {
        size_t senc = open_box(seg, &n, "senc");
        PUT32(seg + n, c->nsub ? 0x000002 : 0); PUT32(seg + n + 4, NSAMP); n += 8;
        for (int s = 0; s < NSAMP; s++) {
            if (!c->const_iv) { memcpy(seg + n, ivs[s], (size_t)c->iv_size); n += (size_t)c->iv_size; }
            if (c->nsub) {
                seg[n] = 0; seg[n + 1] = (uint8_t)c->nsub; n += 2;
                for (int k = 0; k < c->nsub; k++) {
                    seg[n] = (uint8_t)(c->clear[k] >> 8); seg[n + 1] = (uint8_t)c->clear[k]; n += 2;
                    PUT32(seg + n, (uint32_t)c->prot[k]); n += 4;
                }
            }
        }
        close_box(seg, n, senc);
    }
    close_box(seg, n, traf);
    close_box(seg, n, moof);
    size_t mdat = open_box(seg, &n, "mdat");
    PUT32(seg + data_offset_at, (uint32_t)(n - moof));
    size_t payload = n;
    bool cbcs = !strcmp(c->scheme, "cbcs");
    for (int s = 0; s < NSAMP; s++) {
        for (size_t i = 0; i < sample_len; i++) plain[s][i] = (uint8_t)(s * 53 + i * 7 + 3);
        memcpy(seg + n, plain[s], sample_len);
        uint8_t chain[16];
        memcpy(chain, ivs[s], 16);
        rs_aes_ctr ctr;
        rs_aes_ctr_init(&ctr, key, 16, ivs[s], 16);
        if (!c->nsub) {
            scheme_case whole = *c;
            whole.crypt = whole.skip = 0;  // no pattern on a whole sample
            test_encrypt_range(&whole, &aes, &ctr, seg + n, sample_len, chain);
        }
        size_t at = n;
        for (int k = 0; k < c->nsub; k++) {
            at += c->clear[k];
            if (cbcs) memcpy(chain, ivs[s], 16);
            test_encrypt_range(c, &aes, &ctr, seg + at, c->prot[k], chain);
            at += c->prot[k];
        }
        n += sample_len;
    }
    close_box(seg, n, mdat);

    rs_cenc_track track;
    memset(&track, 0, sizeof track);
    snprintf(track.scheme, sizeof track.scheme, "%s", c->scheme);
    track.iv_size = c->const_iv ? 0 : c->iv_size;
    track.crypt_blocks = (uint8_t)c->crypt;
    track.skip_blocks = (uint8_t)c->skip;
    if (c->const_iv) { memcpy(track.constant_iv, const_iv, 16); track.constant_iv_size = 16; }
    size_t out_len = 0;
    uint8_t *out = rs_cenc_decrypt_segment_track(seg, n, &out_len, key, &track);
    bool same = out && out_len == n;
    for (int s = 0; same && s < NSAMP; s++)
        same = memcmp(out + payload + (size_t)s * sample_len, plain[s], sample_len) == 0;
    char name[64];
    snprintf(name, sizeof name, "cenc/scheme-%s%s", c->scheme, c->nsub ? "" : "-whole-sample");
    check(name, same);
    rs_free(out);
}

// The init's schm and tenc reach rs_cenc_track: scheme, pattern, constant IV.
static void test_cenc_init_track(void) {
    uint8_t b[1024];
    size_t n = 0;
    size_t moov = open_box(b, &n, "moov");
    size_t trak = open_box(b, &n, "trak");
    size_t mdia = open_box(b, &n, "mdia");
    size_t minf = open_box(b, &n, "minf");
    size_t stbl = open_box(b, &n, "stbl");
    size_t stsd = open_box(b, &n, "stsd");
    PUT32(b + n, 0); PUT32(b + n + 4, 1); n += 8;
    size_t encv = open_box(b, &n, "encv");
    memset(b + n, 0, 78); n += 78;  // visual sample entry fields
    size_t sinf = open_box(b, &n, "sinf");
    size_t frma = open_box(b, &n, "frma");
    memcpy(b + n, "avc1", 4); n += 4;
    close_box(b, n, frma);
    size_t schm = open_box(b, &n, "schm");
    PUT32(b + n, 0); memcpy(b + n + 4, "cbcs", 4); PUT32(b + n + 8, 0x10000); n += 12;
    close_box(b, n, schm);
    size_t schi = open_box(b, &n, "schi");
    size_t tenc = open_box(b, &n, "tenc");
    b[n++] = 1; b[n++] = 0; b[n++] = 0; b[n++] = 0;  // version 1
    b[n++] = 0; b[n++] = 0x19;                       // pattern 1:9
    b[n++] = 1; b[n++] = 0;                          // protected, constant IV
    for (int i = 0; i < 16; i++) b[n++] = (uint8_t)(0xC0 + i);  // KID
    b[n++] = 16;
    for (int i = 0; i < 16; i++) b[n++] = (uint8_t)(0x30 + i);  // constant IV
    close_box(b, n, tenc);
    close_box(b, n, schi);
    close_box(b, n, sinf);
    close_box(b, n, encv);
    size_t ends[] = {stsd, stbl, minf, mdia, trak, moov};
    for (size_t i = 0; i < sizeof ends / sizeof ends[0]; i++) close_box(b, n, ends[i]);

    size_t out_len = 0;
    char *kid = NULL;
    rs_cenc_track t;
    uint8_t *out = rs_cenc_patch_init_track(b, n, &out_len, &kid, &t);
    check("cenc/init-track-scheme", out && !strcmp(t.scheme, "cbcs"));
    check("cenc/init-track-pattern", t.crypt_blocks == 1 && t.skip_blocks == 9);
    check("cenc/init-track-constant-iv", t.iv_size == 0 && t.constant_iv_size == 16 && t.constant_iv[0] == 0x30 && t.constant_iv[15] == 0x3F);
    check("cenc/init-track-kid", kid && !strcmp(kid, "c0c1c2c3c4c5c6c7c8c9cacbcccdcecf"));
    size_t sinf_len = (size_t)b[sinf] << 24 | (size_t)b[sinf + 1] << 16 | (size_t)b[sinf + 2] << 8 | b[sinf + 3];
    check("cenc/init-track-sinf-removed", out && out_len == n - sinf_len);
    rs_free(kid);
    rs_free(out);
}

static void test_cenc_schemes(void) {
    static const scheme_case cases[] = {
        // scheme  iv  const crypt skip nsub  clear      prot         whole
        {"cens",   8,  0,    1,    9,   2,    {10, 5},  {190, 165}, 0},
        {"cbc1",   16, 0,    0,    0,   2,    {8, 4},   {192, 96},  0},
        {"cbcs",   0,  1,    1,    9,   2,    {10, 5},  {190, 330}, 0},
        {"cbcs",   0,  1,    0,    0,   0,    {0, 0},   {0, 0},     100},
        {"cenc",   16, 0,    0,    0,   2,    {10, 5},  {190, 41},  0},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) test_cenc_scheme(&cases[i]);
    test_cenc_init_track();
}

static void test_cenc_multifragment(void) {
    enum { NFRAG = 2, NSAMP = 3, SAMPLE_LEN = 96, CLEAR_PREFIX = 16, IV_SIZE = 8 };
    uint8_t key[16];
    for (int i = 0; i < 16; i++) key[i] = (uint8_t)i;

    uint8_t seg[4096], plain[NFRAG][NSAMP][SAMPLE_LEN];
    size_t n = 0, mdat_payload[NFRAG];

    for (int f = 0; f < NFRAG; f++) {
        bool subsampled = (f == 0);
        uint8_t ivs[NSAMP][IV_SIZE];
        for (int s = 0; s < NSAMP; s++)
            for (int i = 0; i < IV_SIZE; i++) ivs[s][i] = (uint8_t)(f * 16 + s);

        size_t moof = open_box(seg, &n, "moof");
        size_t mfhd = open_box(seg, &n, "mfhd");
        PUT32(seg + n, 0); PUT32(seg + n + 4, (uint32_t)f + 1); n += 8;
        close_box(seg, n, mfhd);

        size_t traf = open_box(seg, &n, "traf");
        size_t tfhd = open_box(seg, &n, "tfhd");
        PUT32(seg + n, 0x020000);  // default-base-is-moof, no optional fields
        PUT32(seg + n + 4, 1); n += 8;
        close_box(seg, n, tfhd);

        // trun: data-offset-present | sample-size-present
        size_t trun = open_box(seg, &n, "trun");
        size_t trun_data_offset_at = n + 8;
        PUT32(seg + n, 0x000201); PUT32(seg + n + 4, NSAMP); PUT32(seg + n + 8, 0); n += 12;
        for (int s = 0; s < NSAMP; s++) { PUT32(seg + n, SAMPLE_LEN); n += 4; }
        close_box(seg, n, trun);

        size_t saiz = open_box(seg, &n, "saiz");
        PUT32(seg + n, 0); n += 4;
        seg[n++] = (uint8_t)(IV_SIZE + (subsampled ? 2 + 6 : 0));  // default_sample_info_size
        PUT32(seg + n, NSAMP); n += 4;
        close_box(seg, n, saiz);

        size_t saio = open_box(seg, &n, "saio");
        PUT32(seg + n, 0); PUT32(seg + n + 4, 1); PUT32(seg + n + 8, 0); n += 12;
        close_box(seg, n, saio);

        size_t senc = open_box(seg, &n, "senc");
        PUT32(seg + n, subsampled ? 0x000002 : 0); PUT32(seg + n + 4, NSAMP); n += 8;
        for (int s = 0; s < NSAMP; s++) {
            memcpy(seg + n, ivs[s], IV_SIZE); n += IV_SIZE;
            if (subsampled) {
                seg[n] = 0; seg[n + 1] = 1; n += 2;                       // subsample_count
                seg[n] = 0; seg[n + 1] = CLEAR_PREFIX; n += 2;            // bytes of clear data
                PUT32(seg + n, SAMPLE_LEN - CLEAR_PREFIX); n += 4;        // bytes of protected data
            }
        }
        close_box(seg, n, senc);
        close_box(seg, n, traf);
        close_box(seg, n, moof);

        size_t mdat = open_box(seg, &n, "mdat");
        PUT32(seg + trun_data_offset_at, (uint32_t)(n - moof));  // trun data_offset is moof-relative
        mdat_payload[f] = n;
        for (int s = 0; s < NSAMP; s++) {
            for (int i = 0; i < SAMPLE_LEN; i++) plain[f][s][i] = (uint8_t)(f * 40 + s * 7 + i);
            memcpy(seg + n, plain[f][s], SAMPLE_LEN);
            // Encrypt exactly the protected span, the way a packager would.
            rs_aes_ctr ctx;
            rs_aes_ctr_init(&ctx, key, sizeof key, ivs[s], IV_SIZE);
            size_t clear = subsampled ? CLEAR_PREFIX : 0;
            rs_aes_ctr_process(&ctx, seg + n + clear, SAMPLE_LEN - clear);
            n += SAMPLE_LEN;
        }
        close_box(seg, n, mdat);
    }

    size_t out_len = 0;
    uint8_t *out = rs_cenc_decrypt_segment(seg, n, &out_len, key, IV_SIZE);
    check("cenc/multifrag-length", out != NULL && out_len == n);
    if (!out) return;

    for (int f = 0; f < NFRAG; f++) {
        char name[64];
        bool samples_clear = true;
        for (int s = 0; s < NSAMP; s++)
            if (memcmp(out + mdat_payload[f] + (size_t)s * SAMPLE_LEN, plain[f][s], SAMPLE_LEN) != 0)
                samples_clear = false;
        snprintf(name, sizeof name, "cenc/multifrag-samples-clear-frag%d", f);
        check(name, samples_clear);

        // Signalling that survives decryption makes the fragment self-
        // contradictory, and Chrome rejects it outright.
        size_t tc = 0;
        bool signalling_gone = true;
        for (size_t i = 0; i + 8 <= out_len; ) {
            uint32_t sz = ((uint32_t)out[i] << 24) | ((uint32_t)out[i + 1] << 16) |
                          ((uint32_t)out[i + 2] << 8) | out[i + 3];
            if (sz < 8) break;
            if (memcmp(out + i + 4, "moof", 4) == 0) {
                if (tc++ == (size_t)f) {
                    for (size_t j = i; j + 8 <= i + sz; j++)
                        if (memcmp(out + j + 4, "senc", 4) == 0 || memcmp(out + j + 4, "saiz", 4) == 0 ||
                            memcmp(out + j + 4, "saio", 4) == 0)
                            signalling_gone = false;
                }
            }
            i += sz;
        }
        snprintf(name, sizeof name, "cenc/multifrag-signalling-cleared-frag%d", f);
        check(name, signalling_gone);
    }
    rs_free(out);
}

// The DASH describe call is anchored at the live edge: it returns the newest N
// segments. A fixed N only covers N * segment_duration seconds of source
// output, so any poll cycle slower than that permanently loses everything
// older than the window — the engine then publishes less media than real time,
// its advertised window shrinks until players stall, and every hole shows up as
// an EXT-X-DISCONTINUITY indistinguishable from ordinary ad-break splicing.
//
// The invariant that has to hold: the window always covers the elapsed time.
// --- MPEG-TS muxer ----------------------------------------------------------
//
// Builds a minimal but structurally real fMP4 (an init with an avcC carrying
// one SPS and one PPS, then fragments of length-prefixed NALs) and checks the
// bytes that come out are a stream a decoder can actually follow: the packet
// grid, the tables, the PES timestamps, and the two indicators that make a live
// stream joinable and splice-tolerant.

// Reads the PID out of a TS packet header.
static uint16_t ts_pid(const uint8_t *pkt) {
    return (uint16_t)(((pkt[1] & 0x1Fu) << 8) | pkt[2]);
}

// The adaptation field's flags byte, or 0 when the packet has no adaptation
// field (or an empty one).
static uint8_t ts_af_flags(const uint8_t *pkt) {
    if (!((pkt[3] >> 4) & 0x2u)) return 0;
    return pkt[4] > 0 ? pkt[5] : 0u;
}

// Writes an init segment for one track. `video` picks an avc1/avcC sample entry
// with parameter sets, otherwise an mp4a/esds with an AudioSpecificConfig.
static size_t build_init(uint8_t *b, bool video, uint32_t track_id, uint32_t timescale) {
    size_t n = 0;
    size_t ftyp = open_box(b, &n, "ftyp");
    memcpy(b + n, "isom", 4); n += 4;
    PUT32(b + n, 0); n += 4;
    close_box(b, n, ftyp);

    size_t moov = open_box(b, &n, "moov");
    size_t trak = open_box(b, &n, "trak");

    size_t tkhd = open_box(b, &n, "tkhd");
    PUT32(b + n, 0); n += 4;                      // version 0 + flags
    PUT32(b + n, 0); PUT32(b + n + 4, 0); n += 8; // creation / modification
    PUT32(b + n, track_id); n += 4;
    PUT32(b + n, 0); PUT32(b + n + 4, 0); n += 8; // reserved + duration
    close_box(b, n, tkhd);

    size_t mdia = open_box(b, &n, "mdia");
    size_t mdhd = open_box(b, &n, "mdhd");
    PUT32(b + n, 0); n += 4;
    PUT32(b + n, 0); PUT32(b + n + 4, 0); n += 8;
    PUT32(b + n, timescale); n += 4;
    PUT32(b + n, 0); n += 4;                      // duration
    PUT32(b + n, 0); n += 4;                      // language + pre_defined
    close_box(b, n, mdhd);

    size_t minf = open_box(b, &n, "minf");
    size_t stbl = open_box(b, &n, "stbl");
    size_t stsd = open_box(b, &n, "stsd");
    PUT32(b + n, 0); n += 4;                      // version + flags
    PUT32(b + n, 1); n += 4;                      // entry_count

    if (video) {
        size_t avc1 = open_box(b, &n, "avc1");
        memset(b + n, 0, 6); n += 6;              // reserved
        b[n] = 0; b[n + 1] = 1; n += 2;           // data_reference_index
        memset(b + n, 0, 70); n += 70;            // VisualSampleEntry body
        size_t avcC = open_box(b, &n, "avcC");
        b[n++] = 1;                               // configurationVersion
        b[n++] = 0x64; b[n++] = 0x00; b[n++] = 0x1E;
        b[n++] = 0xFF;                            // lengthSizeMinusOne = 3 -> 4 bytes
        b[n++] = 0xE1;                            // numOfSPS = 1
        b[n++] = 0; b[n++] = 4;                   // SPS length
        b[n++] = 0x67; b[n++] = 0x64; b[n++] = 0x00; b[n++] = 0x1E;
        b[n++] = 1;                               // numOfPPS
        b[n++] = 0; b[n++] = 3;                   // PPS length
        b[n++] = 0x68; b[n++] = 0xEE; b[n++] = 0x3C;
        close_box(b, n, avcC);
        close_box(b, n, avc1);
    } else {
        size_t mp4a = open_box(b, &n, "mp4a");
        memset(b + n, 0, 6); n += 6;
        b[n] = 0; b[n + 1] = 1; n += 2;           // data_reference_index
        memset(b + n, 0, 20); n += 20;            // AudioSampleEntry body (version 0)
        size_t esds = open_box(b, &n, "esds");
        PUT32(b + n, 0); n += 4;                  // version + flags
        b[n++] = 0x03; b[n++] = 0x19;             // ES_Descriptor
        b[n++] = 0; b[n++] = 1;                   // ES_ID
        b[n++] = 0x00;                            // flags: no dependency/URL/OCR
        b[n++] = 0x04; b[n++] = 0x11;             // DecoderConfigDescriptor
        b[n++] = 0x40; b[n++] = 0x15;             // AAC, audio stream
        memset(b + n, 0, 11); n += 11;            // bufferSize + bitrates
        b[n++] = 0x05; b[n++] = 0x02;             // DecSpecificInfo, 2 bytes
        // AudioSpecificConfig: AAC-LC (2), 48 kHz (index 3), stereo (2).
        b[n++] = 0x11; b[n++] = 0x90;
        close_box(b, n, esds);
        close_box(b, n, mp4a);
    }
    close_box(b, n, stsd);
    close_box(b, n, stbl);
    close_box(b, n, minf);
    close_box(b, n, mdia);
    close_box(b, n, trak);
    close_box(b, n, moov);
    return n;
}

// One fragment of `nsamp` samples, each a single length-prefixed NAL of
// `sample_len` bytes of payload, starting at decode time `base_time`.
static size_t build_frag(uint8_t *b, uint32_t track_id, uint64_t base_time,
                         int nsamp, uint32_t duration, size_t payload_len, bool key) {
    size_t n = 0;
    const size_t sample_len = payload_len + 4;  // 4-byte AVCC length prefix

    size_t moof = open_box(b, &n, "moof");
    size_t mfhd = open_box(b, &n, "mfhd");
    PUT32(b + n, 0); PUT32(b + n + 4, 1); n += 8;
    close_box(b, n, mfhd);

    size_t traf = open_box(b, &n, "traf");
    size_t tfhd = open_box(b, &n, "tfhd");
    PUT32(b + n, 0x020000);                       // default-base-is-moof
    PUT32(b + n + 4, track_id); n += 8;
    close_box(b, n, tfhd);

    size_t tfdt = open_box(b, &n, "tfdt");
    b[n] = 1; b[n + 1] = 0; b[n + 2] = 0; b[n + 3] = 0; n += 4;  // version 1
    PUT32(b + n, (uint32_t)(base_time >> 32));
    PUT32(b + n + 4, (uint32_t)base_time); n += 8;
    close_box(b, n, tfdt);

    // trun: data-offset + first-sample-flags + duration + size + flags
    size_t trun = open_box(b, &n, "trun");
    PUT32(b + n, 0x000705); n += 4;
    PUT32(b + n, (uint32_t)nsamp); n += 4;
    size_t data_offset_at = n;
    PUT32(b + n, 0); n += 4;                      // patched once mdat is placed
    // first_sample_flags: sample_is_non_sync_sample clear on a keyframe.
    PUT32(b + n, key ? 0x02000000u : 0x01010000u); n += 4;
    for (int s = 0; s < nsamp; s++) {
        PUT32(b + n, duration); n += 4;
        PUT32(b + n, (uint32_t)sample_len); n += 4;
        PUT32(b + n, (s == 0 && key) ? 0x02000000u : 0x01010000u); n += 4;
    }
    close_box(b, n, trun);
    close_box(b, n, traf);
    close_box(b, n, moof);

    size_t mdat = open_box(b, &n, "mdat");
    PUT32(b + data_offset_at, (uint32_t)(n - moof));  // relative to the moof
    for (int s = 0; s < nsamp; s++) {
        PUT32(b + n, (uint32_t)payload_len); n += 4;
        b[n] = key && s == 0 ? 0x65 : 0x41;           // IDR / non-IDR NAL header
        for (size_t i = 1; i < payload_len; i++) b[n + i] = (uint8_t)(s + i);
        n += payload_len;
    }
    close_box(b, n, mdat);
    return n;
}

// MPEG-TS hidden behind an image header, the way some CDNs serve it.
static void test_ts_image_wrapper(void) {
    // A complete 1x1 PNG: signature, IHDR, IDAT, IEND — 69 bytes.
    static const uint8_t png[69] = {
        0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A,
        0, 0, 0, 13, 'I', 'H', 'D', 'R', 0, 0, 0, 1, 0, 0, 0, 1, 8, 2, 0, 0, 0, 0x90, 0x77, 0x53, 0xDE,
        // The IDAT payload carries a 0x47 on purpose: a lone sync byte inside
        // the image must not be taken for the start of the stream.
        0, 0, 0, 12, 'I', 'D', 'A', 'T', 0x47, 0x9C, 0x63, 0xF8, 0xCF, 0xC0, 0, 0, 3, 1, 1, 0, 0x18, 0xDD, 0x8D, 0xB0,
        0, 0, 0, 0, 'I', 'E', 'N', 'D', 0xAE, 0x42, 0x60, 0x82
    };
    static uint8_t buf[69 + 188 * 6];
    memcpy(buf, png, sizeof png);
    for (int k = 0; k < 6; k++) {
        uint8_t *pkt = buf + sizeof png + k * 188;
        memset(pkt, 0xFF, 188);
        pkt[0] = 0x47;
    }
    check("ts-wrapper/png-len", rs_png_file_len(buf, sizeof buf) == 69);
    check("ts-wrapper/png", rs_ts_image_wrapper_len(buf, sizeof buf) == 69);
    check("ts-wrapper/plain-ts", rs_ts_image_wrapper_len(buf + 69, sizeof buf - 69) == 0);
    check("ts-wrapper/real-png", rs_ts_image_wrapper_len(png, sizeof png) == 0);
    check("ts-wrapper/truncated-png", rs_png_file_len(png, sizeof png - 1) == 0);

    // A JPEG-style header of arbitrary length: found by the sync scan alone.
    static uint8_t jpg[40 + 188 * 3];
    memset(jpg, 0x47, 40);                 // sync-looking bytes off the grid
    jpg[0] = 0xFF; jpg[1] = 0xD8; jpg[2] = 0xFF; jpg[39] = 0x00;
    for (int k = 0; k < 3; k++) {
        uint8_t *pkt = jpg + 40 + k * 188;
        memset(pkt, 0x00, 188);
        pkt[0] = 0x47;
    }
    check("ts-wrapper/jpeg", rs_ts_image_wrapper_len(jpg, sizeof jpg) == 40);
    // Not an image at the front: left alone even though TS follows.
    jpg[0] = 0x00;
    check("ts-wrapper/no-magic", rs_ts_image_wrapper_len(jpg, sizeof jpg) == 0);
}

static void test_mpegts(void) {
    // The MPEG-2 section CRC over a known PAT body. Same polynomial ffmpeg and
    // every broadcast muxer stamp their sections with; a wrong CRC makes every
    // player discard the table and see an empty program.
    static const uint8_t pat[] = {
        0x00, 0xB0, 0x0D, 0x00, 0x01, 0xC1, 0x00, 0x00, 0x00, 0x01, 0xF0, 0x00
    };
    check("mpegts/crc32", rs_ts_crc32(pat, sizeof pat) == 0x2AB104B2u);

    static uint8_t vinit[1024], ainit[1024], frag[8192];
    size_t vlen = build_init(vinit, true, 1, 90000);
    size_t alen = build_init(ainit, false, 1, 48000);

    rs_ts_mux *m = rs_ts_mux_create();
    int vt = rs_ts_mux_add_track(m, "video", vinit, vlen);
    int at = rs_ts_mux_add_track(m, "audio", ainit, alen);
    check("mpegts/add video track", vt == 0);
    check("mpegts/add audio track", at == 1);
    check("mpegts/reject garbage init", rs_ts_mux_add_track(m, "video", vinit, 8) < 0);

    // Two seconds of each track, video first sample a keyframe.
    size_t n = build_frag(frag, 1, 0, 4, 22500, 64, true);
    check("mpegts/push video", rs_ts_mux_push(m, vt, frag, n) == 4);
    n = build_frag(frag, 1, 0, 4, 12000, 32, true);
    check("mpegts/push audio", rs_ts_mux_push(m, at, frag, n) == 4);

    size_t out_len = 0;
    uint8_t *out = rs_ts_mux_take(m, true, &out_len);
    check("mpegts/produced output", out != NULL && out_len > 0);
    if (!out) { rs_ts_mux_destroy(m); return; }

    check("mpegts/188-byte grid", out_len % RS_TS_PACKET_SIZE == 0);
    bool sync_ok = true, cc_ok = true, saw_pat = false, saw_pmt = false;
    bool saw_video_pes = false, saw_audio_pes = false, saw_pcr = false, saw_rai = false;
    uint8_t expect_cc[0x2000];
    bool seen_pid[0x2000];
    memset(expect_cc, 0, sizeof expect_cc);
    memset(seen_pid, 0, sizeof seen_pid);
    uint8_t stream_type_video = 0, stream_type_audio = 0;

    for (size_t off = 0; off + RS_TS_PACKET_SIZE <= out_len; off += RS_TS_PACKET_SIZE) {
        const uint8_t *pkt = out + off;
        if (pkt[0] != 0x47) { sync_ok = false; continue; }
        uint16_t pid = ts_pid(pkt);
        uint8_t cc = pkt[3] & 0x0Fu;
        if (seen_pid[pid] && cc != expect_cc[pid]) cc_ok = false;
        seen_pid[pid] = true;
        expect_cc[pid] = (uint8_t)((cc + 1) & 0x0Fu);

        uint8_t af = ts_af_flags(pkt);
        if (af & 0x10u) saw_pcr = true;
        if (af & 0x40u) saw_rai = true;

        bool pusi = (pkt[1] & 0x40u) != 0;
        size_t payload = 4;
        if ((pkt[3] >> 4) & 0x2u) payload += (size_t)pkt[4] + 1;
        if (pid == 0x0000 && pusi) {
            saw_pat = true;
            // pointer_field, then the PAT: program 1 must point at the PMT PID.
            const uint8_t *sec = pkt + payload + 1;
            check("mpegts/pat table id", sec[0] == 0x00);
            uint16_t pmt_pid = (uint16_t)(((sec[10] & 0x1Fu) << 8) | sec[11]);
            check("mpegts/pat points at pmt", pmt_pid == 0x1000);
        }
        if (pid == 0x1000 && pusi) {
            saw_pmt = true;
            const uint8_t *sec = pkt + payload + 1;
            check("mpegts/pmt table id", sec[0] == 0x02);
            stream_type_video = sec[12];
            stream_type_audio = sec[17];
        }
        if (pusi && (pid == 0x0100 || pid == 0x0101)) {
            const uint8_t *pes = pkt + payload;
            check("mpegts/pes start code",
                  pes[0] == 0x00 && pes[1] == 0x00 && pes[2] == 0x01);
            if (pid == 0x0100) {
                saw_video_pes = true;
                check("mpegts/video stream id", pes[3] == 0xE0);
            } else {
                saw_audio_pes = true;
                check("mpegts/audio stream id", pes[3] == 0xC0);
                // ADTS sync word right after the PES header.
                size_t hdr = 9 + (size_t)pes[8];
                check("mpegts/adts syncword",
                      pes[hdr] == 0xFF && (pes[hdr + 1] & 0xF0u) == 0xF0u);
                check("mpegts/adts sampling index", ((pes[hdr + 2] >> 2) & 0x0Fu) == 3);
            }
        }
    }
    check("mpegts/sync bytes", sync_ok);
    check("mpegts/continuity counters", cc_ok);
    check("mpegts/pat present", saw_pat);
    check("mpegts/pmt present", saw_pmt);
    check("mpegts/h264 stream type", stream_type_video == 0x1B);
    check("mpegts/aac stream type", stream_type_audio == 0x0F);
    check("mpegts/video pes", saw_video_pes);
    check("mpegts/audio pes", saw_audio_pes);
    check("mpegts/pcr emitted", saw_pcr);
    check("mpegts/random access flagged", saw_rai);

    // A keyframe is a join point, and the parameter sets from the avcC must be
    // in the elementary stream there — a viewer that starts at one has never
    // seen the init segment.
    const size_t *joins = NULL;
    check("mpegts/join point recorded", rs_ts_mux_join_points(m, &joins) > 0);
    bool found_sps = false;
    for (size_t i = 0; i + 8 < out_len; i++)
        if (out[i] == 0 && out[i + 1] == 0 && out[i + 2] == 0 && out[i + 3] == 1 &&
            out[i + 4] == 0x67) found_sps = true;
    check("mpegts/sps in stream", found_sps);
    rs_free(out);

    // CMAF low-latency packaging puts several moof+mdat chunks in one segment
    // (claro's DASH ships two per 2s segment). Parsing only the first drops
    // half the media without erroring — it presents as a periodic hole in the
    // output, so nothing catches it except a check that every sample arrives.
    {
        static uint8_t multi[8192];
        size_t a = build_frag(multi, 1, 90000ull * 100, 4, 22500, 64, true);
        size_t b = build_frag(multi + a, 1, 90000ull * 100 + 90000, 4, 22500, 64, false);
        rs_ts_mux *cm = rs_ts_mux_create();
        static uint8_t vi2[1024];
        size_t vl2 = build_init(vi2, true, 1, 90000);
        int ct = rs_ts_mux_add_track(cm, "video", vi2, vl2);
        check("mpegts/chunked: both chunks parsed",
              rs_ts_mux_push(cm, ct, multi, a + b) == 8);
        rs_ts_mux_destroy(cm);
    }

    // A timeline jump (a splice, or segments the engine skipped) has to be
    // flagged, or a decoder reads it as a broken clock.
    n = build_frag(frag, 1, 90000ull * 30, 4, 22500, 64, true);
    rs_ts_mux_push(m, vt, frag, n);
    n = build_frag(frag, 1, 48000ull * 30, 4, 12000, 32, true);
    rs_ts_mux_push(m, at, frag, n);
    out = rs_ts_mux_take(m, true, &out_len);
    bool saw_disc = false;
    if (out) {
        for (size_t off = 0; off + RS_TS_PACKET_SIZE <= out_len; off += RS_TS_PACKET_SIZE)
            if (ts_af_flags(out + off) & 0x80u) saw_disc = true;
        rs_free(out);
    }
    check("mpegts/discontinuity flagged", saw_disc);

    rs_ts_mux_destroy(m);
}

static void test_tsout(void) {
    char err[256];
    bool srt = rs_tsout_have_srt();
    check("tsout/probe udp", rs_tsout_probe("udpSrt", "udp://127.0.0.1:1234", err, sizeof err) == 0);
    check("tsout/probe udp ipv6+pkt_size",
          rs_tsout_probe("udpSrt", "udp://[::1]:1234?pkt_size=1316", err, sizeof err) == 0);
    check("tsout/probe udp multicast options",
          rs_tsout_probe("udpSrt",
                         "udp://239.1.2.3:1234?pkt_size=1316&ttl=4&iface=127.0.0.1&localaddr=127.0.0.1",
                         err, sizeof err) == 0);
    check("tsout/probe udp mcast_iface alias",
          rs_tsout_probe("udpSrt", "udp://239.1.2.3:1234?mcast_iface=lo&ttl=1", err, sizeof err) == 0);
    err[0] = '\0';
    check("tsout/probe udp rejects bad pkt_size",
          rs_tsout_probe("udpSrt", "udp://127.0.0.1:1234?pkt_size=1317", err, sizeof err) != 0 && err[0]);
    check("tsout/probe udp rejects ttl zero", rs_tsout_probe("udpSrt", "udp://239.1.2.3:1234?ttl=0", err, sizeof err) != 0);
    check("tsout/probe udp rejects ttl high", rs_tsout_probe("udpSrt", "udp://239.1.2.3:1234?ttl=256", err, sizeof err) != 0);
    check("tsout/probe udp rejects empty iface", rs_tsout_probe("udpSrt", "udp://239.1.2.3:1234?iface=", err, sizeof err) != 0);
    check("tsout/probe udp rejects empty localaddr", rs_tsout_probe("udpSrt", "udp://127.0.0.1:1234?localaddr=", err, sizeof err) != 0);
    check("tsout/probe udp requires port", rs_tsout_probe("udpSrt", "udp://127.0.0.1", err, sizeof err) != 0);
    check("tsout/probe udp rejects http", rs_tsout_probe("udpSrt", "http://127.0.0.1:80", err, sizeof err) != 0);
    check("tsout/probe srtServer bare port", (rs_tsout_probe("srtServer", "9000", err, sizeof err) == 0) == srt);
    check("tsout/probe srtServer empty defaults to 9000", (rs_tsout_probe("srtServer", "", err, sizeof err) == 0) == srt);
    check("tsout/probe srtServer srt url", (rs_tsout_probe("srtServer", "srt://127.0.0.1:9000", err, sizeof err) == 0) == srt);
    check("tsout/probe srtServer refuses caller mode",
          rs_tsout_probe("srtServer", "srt://127.0.0.1:9000?mode=caller", err, sizeof err) != 0);
    check("tsout/probe srt caller streamid",
          (rs_tsout_probe("udpSrt", "srt://127.0.0.1:9000?streamid=abc&latency=200", err, sizeof err) == 0) == srt);
    check("tsout/probe srt rejects unknown option",
          rs_tsout_probe("udpSrt", "srt://127.0.0.1:9000?bogus=1", err, sizeof err) != 0);
    check("tsout/probe srt rejects short passphrase",
          rs_tsout_probe("udpSrt", "srt://127.0.0.1:9000?passphrase=short", err, sizeof err) != 0);
    check("tsout/probe customPipe command", rs_tsout_probe("customPipe", "cat", err, sizeof err) == 0);
    check("tsout/probe customPipe quoted",
          rs_tsout_probe("customPipe", "python3 -u '/tmp/a b.py'", err, sizeof err) == 0);
    check("tsout/probe customPipe empty", rs_tsout_probe("customPipe", "", err, sizeof err) != 0);
    check("tsout/probe customPipe bad quote",
          rs_tsout_probe("customPipe", "cat 'unfinished", err, sizeof err) != 0);
    check("tsout/probe hls", rs_tsout_probe("hls", "", err, sizeof err) == 0);
    check("tsout/probe unknown mode", rs_tsout_probe("nope", "x", err, sizeof err) != 0);
}

static void test_live_window(void) {
    // First poll of a representation: no backlog, so stay at the live edge
    // rather than dragging in the whole DVR buffer.
    check("live-window/first-poll", rs_live_window_size(8, 0, 2.0) == 8);
    check("live-window/negative-elapsed", rs_live_window_size(8, -5, 2.0) == 8);

    // Keeping up: elapsed time needs fewer segments than configured, so the
    // configured ask wins and behaviour is unchanged from before the fix.
    check("live-window/keeping-up", rs_live_window_size(8, 2.0, 2.0) == 8);

    // Falling behind: this is the case the old fixed count got wrong. A 30s
    // cycle over 2s segments means 15 segments were published; the ask has to
    // cover them, not stay at 8.
    check("live-window/slow-cycle", rs_live_window_size(8, 30.0, 2.0) == 15 + 1 + RS_LIVE_WINDOW_MARGIN);

    // The whole point: whatever the numbers, the window covers the elapsed
    // time. Sweep well past the point where the old constant broke down.
    bool covers = true;
    for (double elapsed = 0.5; elapsed <= 100.0; elapsed += 0.5) {
        for (double dur = 1.0; dur <= 6.0; dur += 0.5) {
            int n = rs_live_window_size(8, elapsed, dur);
            if (n >= RS_LIVE_MAX_WINDOW) continue;  // clamped, checked separately
            if ((double)n * dur < elapsed) covers = false;
        }
    }
    check("live-window/always-covers-elapsed", covers);

    // A long stall must not turn into an unbounded ask.
    check("live-window/clamped", rs_live_window_size(8, 100000.0, 2.0) == RS_LIVE_MAX_WINDOW);

    // Degenerate inputs must not divide by zero or return something unusable.
    check("live-window/zero-duration", rs_live_window_size(8, 30.0, 0) > 8);
    check("live-window/zero-ahead", rs_live_window_size(0, 0, 2.0) >= 1);
}

static void test_live_lag_level(void) {
    rs_live_lag_state lag = {0};
    check("live-lag/not-started", rs_live_lag_level(0, 0, 60, 2, 0, &lag) == 0 && lag.slow_windows == 0);
    lag = (rs_live_lag_state){0};
    check("live-lag/first-low-is-watch", rs_live_lag_level(1, 40, 60, 2, 0, &lag) == 1 && lag.slow_windows == 1);
    check("live-lag/second-low-is-error", rs_live_lag_level(1, 40, 60, 2, 0, &lag) == 2 && lag.slow_windows == 2);
    check("live-lag/recovery-resets", rs_live_lag_level(1, 62, 60, 2, 0, &lag) == 0 && lag.slow_windows == 0);
    lag = (rs_live_lag_state){0};
    check("live-lag/new-loss-is-immediate", rs_live_lag_level(1, 56, 60, 2, 1, &lag) == 2 && lag.slow_windows == 1);
    lag = (rs_live_lag_state){0};
    check("live-lag/healthy-with-old-loss", rs_live_lag_level(1, 60, 60, 2, 5, &lag) == 0 && lag.slow_windows == 0);
    check("live-lag/null-state-safe", rs_live_lag_level(1, 30, 60, 2, 1, NULL) == 0);

    // Seen in production: an on-time source with 5s segments, judged over 64s
    // windows, reads 0.94x whenever a window holds twelve of them.
    lag = (rs_live_lag_state){0};
    bool on_time_quiet = true;
    double published = 0;
    for (int w = 1; w <= 200; w++) {
        double total = floor(w * 64.0 / 5.005) * 5.005;
        if (rs_live_lag_level(1, total - published, 64, 5.005, 0, &lag) != 0) on_time_quiet = false;
        published = total;
    }
    check("live-lag/on-time-whole-segments-quiet", on_time_quiet);
    // Two whole segments late in one window, on time again in the next.
    lag = (rs_live_lag_state){0};
    check("live-lag/one-late-burst-quiet",
          rs_live_lag_level(1, 55.1, 64, 5.005, 0, &lag) == 0 && rs_live_lag_level(1, 70.1, 64, 5.005, 0, &lag) == 0);

    // A real sustained 0.85x still gets through: watch, then error.
    lag = (rs_live_lag_state){0};
    int l1 = rs_live_lag_level(1, 54.4, 64, 5.005, 0, &lag);
    int l2 = rs_live_lag_level(1, 54.4, 64, 5.005, 0, &lag);
    int l3 = rs_live_lag_level(1, 54.4, 64, 5.005, 0, &lag);
    check("live-lag/sustained-085-detected", l1 == 0 && l2 == 1 && l3 == 2);
    // Media stopping is an error by the second window, and the first window
    // back on time says nothing further.
    lag = (rs_live_lag_state){0};
    l1 = rs_live_lag_level(1, 0, 60, 5.005, 0, &lag);
    l2 = rs_live_lag_level(1, 0, 60, 5.005, 0, &lag);
    l3 = rs_live_lag_level(1, 60, 60, 5.005, 0, &lag);
    check("live-lag/stall-detected-then-quiet", l1 == 1 && l2 == 2 && l3 == 0);
}

// The catch-up policy (live_window.c).
//
// rs_live_window_size deliberately asks for a WIDER window the later a poll is,
// so nothing is missed while the engine is merely a little behind. That is only
// safe because this refuses to let the backlog grow without bound.
//
// The direction matters more than the bound. Dropping the NEW segments to
// protect a queue full of old ones pins the engine a fixed distance behind the
// live edge forever — it keeps publishing stale media and discarding current
// media, and never recovers even once the path does. Observed in production
// exactly that way: a video rendition sat at "20 in flight, depth 20" and 0.31x
// realtime indefinitely while every fresh segment was thrown away.
static void test_live_catch_up(void) {
    int ev = -1, dr = -1;

    // Keeping up: everything fits, nothing is thrown away.
    rs_live_catch_up_plan(8, 0, 0, 4, &ev, &dr);
    check("live-catchup/keeping-up", ev == 0 && dr == 0);
    rs_live_catch_up_plan(8, 2, 2, 4, &ev, &dr);
    check("live-catchup/exactly-full", ev == 0 && dr == 0);
    rs_live_catch_up_plan(8, 0, 8, 0, &ev, &dr);
    check("live-catchup/nothing-new", ev == 0 && dr == 0);

    // Behind, with room made by evicting old queued segments rather than by
    // refusing the new ones. This is the case that was backwards.
    rs_live_catch_up_plan(8, 0, 8, 3, &ev, &dr);
    check("live-catchup/evicts-old-not-new", ev == 3 && dr == 0);
    rs_live_catch_up_plan(20, 2, 18, 4, &ev, &dr);
    check("live-catchup/production-shape", ev == 4 && dr == 0);

    // In-flight work is never thrown away, and it eats the budget.
    rs_live_catch_up_plan(8, 8, 0, 3, &ev, &dr);
    check("live-catchup/inflight-is-untouchable", ev == 0 && dr == 3);
    rs_live_catch_up_plan(8, 6, 2, 4, &ev, &dr);
    check("live-catchup/inflight-eats-budget", ev == 2 && dr == 4 - 2);

    // More new segments than the queue could ever hold: keep the newest, and
    // the oldest of the fresh batch go too.
    rs_live_catch_up_plan(8, 0, 0, 20, &ev, &dr);
    check("live-catchup/huge-find", ev == 0 && dr == 12);

    // Invariants over the whole space.
    bool bounded = true, newest_first = true, no_waste = true, sane = true;
    for (int depth = 1; depth <= 30; depth++) {
        for (int infl = 0; infl <= depth + 3; infl++) {
            for (int wait = 0; wait <= depth + 3; wait++) {
                for (int fresh = 0; fresh <= 40; fresh++) {
                    int e = -1, d = -1;
                    rs_live_catch_up_plan(depth, infl, wait, fresh, &e, &d);
                    if (e < 0 || e > wait || d < 0 || d > fresh) { sane = false; continue; }
                    int held = infl + (wait - e) + (fresh - d);
                    // Never leaves more queued than the depth allows, unless
                    // in-flight work alone already exceeds it.
                    if (held > depth && held > infl) bounded = false;
                    // Never discards anything while there is room for it.
                    if (infl + wait + fresh <= depth && (e || d)) no_waste = false;
                    // Never drops a fresh segment while an older queued one
                    // survives — that is the failure this exists to prevent.
                    if (d > 0 && (wait - e) > 0) newest_first = false;
                }
            }
        }
    }
    check("live-catchup/sane-outputs", sane);
    check("live-catchup/never-exceeds-depth", bounded);
    check("live-catchup/only-drops-when-full", no_waste);
    check("live-catchup/prefers-newest", newest_first);

    // Degenerate inputs.
    rs_live_catch_up_plan(0, 0, 0, 3, &ev, &dr);
    check("live-catchup/zero-depth", ev == 0 && dr >= 0 && dr <= 3);
    rs_live_catch_up_plan(8, -1, -1, -1, &ev, &dr);
    check("live-catchup/negative-inputs", ev == 0 && dr == 0);
}

// Backoff after a failed manifest poll (live_backoff.c).
//
// The invariant that has to hold: a run of failures must make the next poll
// strictly later than the normal cadence would, and a 429 must never be retried
// on anything like the poll period — those two together are what kept a
// rate-limited origin refusing a real stream for 364 seconds.
static void test_live_backoff(void) {
    // A poll that succeeded is not backed off at all: the caller keeps its
    // normal period. This is the overwhelmingly common case and it must be
    // exactly the old behaviour.
    check("live-backoff/success", rs_live_backoff_delay(0, 0, 2.0) == 0);
    check("live-backoff/success-throttle-flag-irrelevant", rs_live_backoff_delay(0, 1, 2.0) == 0);
    check("live-backoff/negative", rs_live_backoff_delay(-3, 0, 2.0) == 0);

    // Plain failures double from the poll period.
    check("live-backoff/first", rs_live_backoff_delay(1, 0, 2.0) == 2.0);
    check("live-backoff/second", rs_live_backoff_delay(2, 0, 2.0) == 4.0);
    check("live-backoff/third", rs_live_backoff_delay(3, 0, 2.0) == 8.0);

    // An explicit rate refusal starts at the floor instead — retrying a 429
    // two seconds later is the behaviour that caused the problem.
    check("live-backoff/throttled-first",
          rs_live_backoff_delay(1, 1, 2.0) == RS_LIVE_THROTTLE_BACKOFF_MIN);
    check("live-backoff/throttled-beats-period",
          rs_live_backoff_delay(1, 1, 2.0) > rs_live_backoff_delay(1, 0, 2.0));

    // The floor is a floor, not an override: once doubling exceeds it, the
    // larger value wins.
    check("live-backoff/throttled-grows", rs_live_backoff_delay(6, 1, 2.0) > RS_LIVE_THROTTLE_BACKOFF_MIN);

    // Never unbounded, however long it has been failing — the stream still has
    // to notice the origin coming back.
    check("live-backoff/capped", rs_live_backoff_delay(500, 0, 2.0) == RS_LIVE_BACKOFF_MAX);
    check("live-backoff/capped-throttled", rs_live_backoff_delay(500, 1, 10.0) == RS_LIVE_BACKOFF_MAX);
    check("live-backoff/no-overflow", rs_live_backoff_delay(1000000, 0, 2.0) == RS_LIVE_BACKOFF_MAX);

    // Monotonic and always positive across a long run of failures: a later
    // failure may never be retried sooner than an earlier one.
    bool monotonic = true, positive = true, bounded = true;
    double prev = 0;
    for (int n = 1; n <= 200; n++) {
        double d = rs_live_backoff_delay(n, 0, 2.0);
        if (d < prev) monotonic = false;
        if (d <= 0) positive = false;
        if (d > RS_LIVE_BACKOFF_MAX) bounded = false;
        prev = d;
    }
    check("live-backoff/monotonic", monotonic);
    check("live-backoff/positive", positive);
    check("live-backoff/bounded", bounded);

    // A zero/absent period must not collapse the backoff to nothing.
    check("live-backoff/zero-period", rs_live_backoff_delay(1, 0, 0) > 0);

    // Which statuses count as "you are asking too often".
    check("live-backoff/429-throttles", rs_live_status_is_throttle(429));
    check("live-backoff/503-throttles", rs_live_status_is_throttle(503));
    check("live-backoff/403-throttles", rs_live_status_is_throttle(403));
    check("live-backoff/404-does-not", !rs_live_status_is_throttle(404));
    check("live-backoff/500-does-not", !rs_live_status_is_throttle(500));
    check("live-backoff/200-does-not", !rs_live_status_is_throttle(200));
    check("live-backoff/unknown-does-not", !rs_live_status_is_throttle(0));
}

// TTML -> WebVTT. Unlike the modules above, this one has no frozen golden
// behind it, so the expectations are read off the TTML1 timing rules
// (section 10.3.1) and the WebVTT syntax directly.
static void test_ttml(void) {
    // Namespace-prefixed elements, clock times, a hard break, entities, and the
    // one styling case WebVTT can express. Every one of these is something a
    // real broadcast packager emits.
    const char *doc =
        "<?xml version=\"1.0\"?>"
        "<tt:tt xmlns:tt=\"http://www.w3.org/ns/ttml\" xmlns:tts=\"http://www.w3.org/ns/ttml#styling\">"
        "<tt:head><tt:styling/></tt:head><tt:body><tt:div>"
        "<tt:p begin=\"00:00:10.500\" end=\"00:00:13\">Hello   &amp; goodbye<tt:br/>second line</tt:p>"
        "<tt:p begin=\"00:00:14\" end=\"00:00:16\">a <tt:span tts:fontStyle=\"italic\">whisper</tt:span> here</tt:p>"
        "<tt:p begin=\"00:00:17\" dur=\"2s\">5 &lt; 6</tt:p>"
        "</tt:div></tt:body></tt:tt>";
    char *vtt = rs_ttml_to_webvtt((const uint8_t *)doc, strlen(doc), -1, 0);
    check("ttml/parsed", vtt != NULL);
    if (vtt) {
        check("ttml/header", strncmp(vtt, "WEBVTT\n", 7) == 0);
        check("ttml/no-timestamp-map-without-start", strstr(vtt, "X-TIMESTAMP-MAP") == NULL);
        check("ttml/clock-time", strstr(vtt, "00:00:10.500 --> 00:00:13.000") != NULL);
        // Whitespace collapses (xml:space="default"), <br/> is a hard newline,
        // and a decoded '&' is re-escaped because WebVTT reads it as markup.
        check("ttml/collapse-and-break", strstr(vtt, "Hello &amp; goodbye\nsecond line") != NULL);
        // The space before a styled span belongs outside the tag.
        check("ttml/italic-span", strstr(vtt, "a <i>whisper</i> here") != NULL);
        check("ttml/dur", strstr(vtt, "00:00:17.000 --> 00:00:19.000") != NULL);
        check("ttml/lt-escaped", strstr(vtt, "5 &lt; 6") != NULL);
        rs_free(vtt);
    }

    // Offset times against ttp:tickRate, plus a <div begin> that shifts its
    // children (TTML's default time container is `par`).
    const char *ticks =
        "<tt xmlns=\"http://www.w3.org/ns/ttml\" ttp:tickRate=\"10000000\"><body><div begin=\"5s\">"
        "<p begin=\"10000000t\" end=\"30000000t\">ticks</p></div></body></tt>";
    vtt = rs_ttml_to_webvtt((const uint8_t *)ticks, strlen(ticks), -1, 0);
    check("ttml/tick-rate-and-container-offset",
          vtt && strstr(vtt, "00:00:06.000 --> 00:00:08.000") != NULL);
    rs_free(vtt);

    // "hh:mm:ss:ff" counts frames in the fourth field, and
    // frameRateMultiplier turns 30 into 29.97 — worth a second of drift over
    // half an hour if it is ignored.
    const char *frames =
        "<tt ttp:frameRate=\"30\" ttp:frameRateMultiplier=\"1000 1001\"><body><div>"
        "<p begin=\"00:00:01:15\" end=\"00:00:02:00\">frames</p></div></body></tt>";
    vtt = rs_ttml_to_webvtt((const uint8_t *)frames, strlen(frames), -1, 0);
    check("ttml/frame-clock-time", vtt && strstr(vtt, "00:00:01.501 --> 00:00:02.000") != NULL);
    rs_free(vtt);

    // stpp carriage: the document arrives inside an fMP4 fragment's mdat, and
    // the segment's own start becomes the X-TIMESTAMP-MAP anchor.
    const char *inner =
        "<tt xmlns=\"http://www.w3.org/ns/ttml\"><body><div>"
        "<p begin=\"00:01:40.000\" end=\"00:01:42.000\">wrapped</p></div></body></tt>";
    size_t inner_len = strlen(inner);
    uint8_t frag[512];
    size_t o = 0;
    memcpy(frag + o, "\0\0\0\10styp", 8); o += 8;
    memcpy(frag + o, "\0\0\0\10moof", 8); o += 8;
    uint32_t mdat_size = (uint32_t)(8 + inner_len);
    frag[o++] = (uint8_t)(mdat_size >> 24); frag[o++] = (uint8_t)(mdat_size >> 16);
    frag[o++] = (uint8_t)(mdat_size >> 8);  frag[o++] = (uint8_t)mdat_size;
    memcpy(frag + o, "mdat", 4); o += 4;
    memcpy(frag + o, inner, inner_len); o += inner_len;
    vtt = rs_ttml_to_webvtt(frag, o, 100.0, 2.0);
    check("ttml/stpp-mdat", vtt && strstr(vtt, "00:01:40.000 --> 00:01:42.000") != NULL);
    // 100s at 90 kHz, and the same instant as a local clock time.
    check("ttml/timestamp-map",
          vtt && strstr(vtt, "X-TIMESTAMP-MAP=MPEGTS:9000000,LOCAL:00:01:40.000") != NULL);
    rs_free(vtt);

    // The same fragment authored from zero instead of on the presentation
    // timeline — cues bounded by one segment while the segment starts much
    // later can only be fragment-relative, so they are lifted onto it.
    const char *rel = "<tt><body><div><p begin=\"0.5s\" end=\"1.5s\">rel</p></div></body></tt>";
    vtt = rs_ttml_to_webvtt((const uint8_t *)rel, strlen(rel), 100.0, 2.0);
    check("ttml/fragment-relative-lift",
          vtt && strstr(vtt, "00:01:40.500 --> 00:01:41.500") != NULL);
    rs_free(vtt);

    // A text/vtt rendition passes through this same call untouched.
    const char *already = "WEBVTT\n\n00:00:01.000 --> 00:00:02.000\nhi\n";
    vtt = rs_ttml_to_webvtt((const uint8_t *)already, strlen(already), 5.0, 2.0);
    check_str("ttml/webvtt-passthrough", vtt, already);
    rs_free(vtt);

    // An empty subtitle fragment is normal and must still render a valid
    // document; input that is not timed text at all must be refused, so the
    // caller can fall back to serving the original bytes.
    const char *empty = "<tt><body><div/></body></tt>";
    vtt = rs_ttml_to_webvtt((const uint8_t *)empty, strlen(empty), -1, 0);
    check("ttml/empty-fragment", vtt && strncmp(vtt, "WEBVTT", 6) == 0);
    rs_free(vtt);
    vtt = rs_ttml_to_webvtt((const uint8_t *)"not xml", 7, -1, 0);
    check("ttml/rejects-non-ttml", vtt == NULL);
    rs_free(vtt);

    // A comment ends at "-->", not at the next '>', or parsing resumes inside
    // it — and "-->" is also the WebVTT cue arrow, so getting this wrong
    // corrupts output rather than merely dropping it.
    const char *cm = "<tt><body><div><!-- a > b --><p begin=\"1s\" end=\"2s\">ok</p></div></body></tt>";
    vtt = rs_ttml_to_webvtt((const uint8_t *)cm, strlen(cm), -1, 0);
    check("ttml/comment-with-gt",
          vtt && strstr(vtt, "00:00:01.000 --> 00:00:02.000\nok\n") != NULL);
    rs_free(vtt);

    // Cues with no begin are skipped rather than guessed at.
    const char *nobegin = "<tt><body><div><p>floating</p><p begin=\"1s\" end=\"2s\">kept</p></div></body></tt>";
    vtt = rs_ttml_to_webvtt((const uint8_t *)nobegin, strlen(nobegin), -1, 0);
    check("ttml/skips-untimed-cue", vtt && strstr(vtt, "floating") == NULL);
    check("ttml/keeps-timed-cue", vtt && strstr(vtt, "kept") != NULL);
    rs_free(vtt);
}


// --- the portability layer ---------------------------------------------------
//
// rs_thread.h and proc.c are the two places where POSIX and Windows are made to
// look the same, and they are the two places where "it compiled" says least
// about whether it works. A deadlock, a condition variable that never wakes, or
// a Windows command line that re-splits an argument in the wrong place are all
// runtime faults. These run on every platform, so the contract is checked
// identically everywhere rather than assumed to hold on the one nobody tests.

#define RS_TEST_THREADS 4
#define RS_TEST_INCREMENTS 20000

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t  cv;
    long long counter;
    int  once_calls;
    int  tls_destructor_calls;
    bool signalled;
} thread_fixture;

static thread_fixture g_tf;
static pthread_key_t  g_tls_key;
static pthread_once_t g_once = PTHREAD_ONCE_INIT;

static void once_body(void) { g_tf.once_calls++; }

static void tls_destructor(void *value) {
    free(value);
    pthread_mutex_lock(&g_tf.mu);
    g_tf.tls_destructor_calls++;
    pthread_mutex_unlock(&g_tf.mu);
}

static void *counter_worker(void *arg) {
    (void)arg;
    pthread_once(&g_once, once_body);

    // Thread-local storage with a destructor: the pattern net.c uses to give
    // each download thread its own reusable CURL handle.
    int *mine = (int *)malloc(sizeof(int));
    *mine = 1;
    pthread_setspecific(g_tls_key, mine);
    if (pthread_getspecific(g_tls_key) != mine) {
        pthread_mutex_lock(&g_tf.mu);
        g_tf.counter = -1;   // poisons the total, so the check below fails loudly
        pthread_mutex_unlock(&g_tf.mu);
        return NULL;
    }

    for (int i = 0; i < RS_TEST_INCREMENTS; i++) {
        pthread_mutex_lock(&g_tf.mu);
        g_tf.counter++;
        pthread_mutex_unlock(&g_tf.mu);
    }
    return NULL;
}

static void *waiter_worker(void *arg) {
    (void)arg;
    pthread_mutex_lock(&g_tf.mu);
    while (!g_tf.signalled) pthread_cond_wait(&g_tf.cv, &g_tf.mu);
    pthread_mutex_unlock(&g_tf.mu);
    return NULL;
}

static void test_threads(void) {
    pthread_t workers[RS_TEST_THREADS];
    pthread_t waiter;
    int started = 0;

    memset(&g_tf, 0, sizeof(g_tf));
    pthread_mutex_init(&g_tf.mu, NULL);
    pthread_cond_init(&g_tf.cv, NULL);
    check("threads: TLS key can be created", pthread_key_create(&g_tls_key, tls_destructor) == 0);

    for (int i = 0; i < RS_TEST_THREADS; i++)
        if (pthread_create(&workers[i], NULL, counter_worker, NULL) == 0) started++;
    check("threads: every worker started", started == RS_TEST_THREADS);
    for (int i = 0; i < started; i++) pthread_join(workers[i], NULL);

    // If the mutex were not actually excluding, this total would come up short.
    check("threads: the mutex serialised every increment",
          g_tf.counter == (long long)started * RS_TEST_INCREMENTS);
    check("threads: pthread_once ran exactly once", g_tf.once_calls == 1);
    // Each worker's TLS value must have been freed by the destructor when that
    // thread exited — the leak that would otherwise strand a socket per thread.
    check("threads: a TLS destructor ran for each thread",
          g_tf.tls_destructor_calls == started);

    // A condition variable that never wakes its waiter is a hang, not a failure,
    // so this would show up as a CI timeout rather than a wrong answer.
    if (pthread_create(&waiter, NULL, waiter_worker, NULL) == 0) {
        rs_proc_sleep_ms(20);
        pthread_mutex_lock(&g_tf.mu);
        g_tf.signalled = true;
        pthread_cond_broadcast(&g_tf.cv);
        pthread_mutex_unlock(&g_tf.mu);
        pthread_join(waiter, NULL);
        check("threads: a broadcast woke the waiter", true);
    } else {
        check("threads: a broadcast woke the waiter", false);
    }

    // A deadline already in the past must return ETIMEDOUT at once rather than
    // blocking forever — the case live_wait() hits whenever it is running late.
    {
        struct timespec past;
        clock_gettime(CLOCK_REALTIME, &past);
        past.tv_sec -= 1;
        pthread_mutex_lock(&g_tf.mu);
        int rc = pthread_cond_timedwait(&g_tf.cv, &g_tf.mu, &past);
        pthread_mutex_unlock(&g_tf.mu);
        check("threads: an elapsed deadline times out immediately", rc == ETIMEDOUT);
    }

    // And a real deadline must actually elapse rather than return at once.
    {
        struct timespec soon;
        double before, after;
        struct timespec t0, t1;
        clock_gettime(CLOCK_MONOTONIC, &t0);
        clock_gettime(CLOCK_REALTIME, &soon);
        soon.tv_nsec += 120 * 1000 * 1000;
        if (soon.tv_nsec >= 1000000000L) { soon.tv_sec++; soon.tv_nsec -= 1000000000L; }
        pthread_mutex_lock(&g_tf.mu);
        g_tf.signalled = false;
        int rc = pthread_cond_timedwait(&g_tf.cv, &g_tf.mu, &soon);
        pthread_mutex_unlock(&g_tf.mu);
        clock_gettime(CLOCK_MONOTONIC, &t1);
        before = (double)t0.tv_sec + (double)t0.tv_nsec / 1e9;
        after  = (double)t1.tv_sec + (double)t1.tv_nsec / 1e9;
        check("threads: a future deadline waits for it", rc == ETIMEDOUT && after - before >= 0.05);
    }

    pthread_key_delete(g_tls_key);
    pthread_cond_destroy(&g_tf.cv);
    pthread_mutex_destroy(&g_tf.mu);
}

// The child half of the process tests. The self-test spawns itself rather than
// some system program, because there is no single command that exists on
// Windows, macOS and Linux alike — and because it means the argument the parent
// sends is compared against the exact bytes the child received.
#define RS_CHILD_ECHO  "--rs-selftest-child-echo"
#define RS_CHILD_SLEEP "--rs-selftest-child-sleep"

// Deliberately awkward: a space, an embedded quote, a trailing backslash and a
// non-ASCII byte. On Windows argv is one string that the child's runtime splits
// again, and each of these is a case the naive quoting gets wrong.
#define RS_TRICKY_ARG "a b\"c\\"

typedef struct {
    char out[512], err[512];
    size_t out_len, err_len;
} proc_stream_capture;

static void capture_proc_output(void *opaque, bool is_stderr, const char *bytes, size_t len) {
    proc_stream_capture *capture = (proc_stream_capture *)opaque;
    char *dst = is_stderr ? capture->err : capture->out;
    size_t *used = is_stderr ? &capture->err_len : &capture->out_len;
    size_t room = sizeof(capture->out) - *used - 1;
    if (len > room) len = room;
    memcpy(dst + *used, bytes, len);
    *used += len;
    dst[*used] = '\0';
}

static int run_child_mode(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], RS_CHILD_ECHO) == 0) {
        printf("OUT[%s]", argv[2]);
        fflush(stdout);
        fprintf(stderr, "ERR[%s]", argv[2]);
        fflush(stderr);
        return 7;
    }
    if (argc >= 2 && strcmp(argv[1], RS_CHILD_SLEEP) == 0) {
        rs_proc_sleep_ms(30000);
        return 0;
    }
    return -1;   // not a child invocation
}

static void test_proc(const char *self) {
    char expect_out[512], expect_err[512];
    snprintf(expect_out, sizeof(expect_out), "OUT[%s]", RS_TRICKY_ARG);
    snprintf(expect_err, sizeof(expect_err), "ERR[%s]", RS_TRICKY_ARG);

    // 1. argv round-trip, both streams captured, exit code propagated.
    {
        const char *argv[] = { self, RS_CHILD_ECHO, RS_TRICKY_ARG, NULL };
        rs_run_result res;
        proc_stream_capture streamed = {{0}, {0}, 0, 0};
        int rc = rs_proc_run_stream(argv, NULL, 30.0, true, true, NULL, &res, NULL, 0,
                                    capture_proc_output, &streamed);
        check("proc: the child ran", rc == 0 && res.spawned);
        // The real point of this one: on Windows argv became a single command
        // line and was split again by the child. If the quoting is wrong, this
        // is where it shows up.
        check_str("proc: argv survived the round trip", res.out, expect_out);
        check_str("proc: stderr was captured separately", res.err, expect_err);
        check_str("proc: stdout was also delivered live", streamed.out, expect_out);
        check_str("proc: stderr was also delivered live", streamed.err, expect_err);
        check("proc: the exit code came back", res.exit_code == 7);
        check("proc: it was not recorded as a timeout", !res.timed_out);
        rs_run_result_dispose(&res);
    }

    // 2. A child that outlives its deadline is killed, and says so.
    {
        const char *argv[] = { self, RS_CHILD_SLEEP, NULL };
        rs_run_result res;
        int rc = rs_proc_run(argv, NULL, 0.4, true, true, NULL, &res, NULL, 0);
        check("proc: a slow child is reaped at the deadline", rc == 0 && res.timed_out);
        rs_run_result_dispose(&res);
    }

    // 3. A missing program is reported as absent, not as a generic failure —
    //    net.c relies on telling those apart to fall back to libcurl.
    {
        const char *argv[] = { "rs-no-such-program-exists-anywhere", NULL };
        rs_run_result res;
        char errbuf[256] = {0};
        int rc = rs_proc_run(argv, NULL, 5.0, true, true, NULL, &res, errbuf, sizeof(errbuf));
        check("proc: a missing program fails to spawn", rc != 0 && !res.spawned);
        check("proc: and is reported as ENOENT", res.spawn_error == ENOENT);
        check("proc: with a reason the caller can log", errbuf[0] != '\0');
        rs_run_result_dispose(&res);
    }

    // 4. Environment overrides reach the child, and the parent's own
    //    environment survives beside them.
    {
        const char *keys[]   = { "RS_SELFTEST_VAR" };
        const char *values[] = { "present" };
        char **env = rs_env_build(keys, values, 1);
        bool found = false, kept_path = false;
        check("proc: an environment could be built", env != NULL);
        for (size_t i = 0; env && env[i]; i++) {
            if (strcmp(env[i], "RS_SELFTEST_VAR=present") == 0) found = true;
            if (strncmp(env[i], "PATH=", 5) == 0 || strncmp(env[i], "Path=", 5) == 0) kept_path = true;
        }
        check("proc: the override is in the child environment", found);
        check("proc: the inherited environment survived it", kept_path);
        rs_env_free(env);
    }

    // 5. A pipe carries bytes and then reports end-of-file once the write end
    //    is gone. drain_stderr in ffrun.c depends on exactly this to notice a
    //    pipeline has died.
    {
        rs_pipe p;
        char buf[64];
        check("proc: a pipe opens", rs_pipe_open(&p) == 0);
        check("proc: an idle pipe reads as empty, not as EOF",
              rs_fd_read_nonblocking(p.read_end, buf, sizeof(buf)) == 0);
        rs_fd_close(p.write_end);
        check("proc: closing the write end reports EOF",
              rs_fd_read_nonblocking(p.read_end, buf, sizeof(buf)) == -1);
        rs_fd_close(p.read_end);
    }
}

int main(int argc, char **argv) {
    // Spawned by test_proc below; not a mode anyone runs by hand.
    int child = run_child_mode(argc, argv);
    if (child >= 0) return child;

    test_threads();
    test_proc(argv[0]);

    test_sha256();
    test_hmac();
    test_pbkdf2();
    test_aes_blocks();
    test_aes_ctr();
    test_aes_cbc();
    test_ffargs_helpers();
    test_ffargs_subtitles();
    test_json();
    test_auth();
    test_auth_sessions();
    test_auth_throttle();
    test_netmatch();
    test_state_repeated_save();
    test_logo_cache();
    test_panel();
    test_provider_options();
    test_cdm_pssh();
    test_cenc_multifragment();
    test_cenc_schemes();
    test_mpegts();
    test_ts_image_wrapper();
    test_tsout();
    test_m3u8_filter_master();
    test_hls_engine_source();
    test_metrics_connections();
    test_live_window();
    test_live_lag_level();
    test_live_catch_up();
    test_live_backoff();
    test_ttml();

    for (size_t i = 0; i < sizeof(rs_goldens) / sizeof(rs_goldens[0]); i++) {
        run_golden(&rs_goldens[i]);
    }

    if (failures > 0) {
        fprintf(stderr, "\nself-test FAILED: %d of %d checks\n", failures, checks_run);
        return 1;
    }
    printf("self-test: all %d checks PASS\n", checks_run);
    return 0;
}
