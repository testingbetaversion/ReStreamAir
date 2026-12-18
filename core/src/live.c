// The live DASH -> HLS engine. See rs_live.h for what this is and why the
// request-time translation it replaces could not work.
//
// Layout of this file:
//   1. small helpers (string builder, percent-encoding, seen-URL set)
//   2. the data model (segment / representation / stream / manager)
//   3. the representation worker: poll -> parallel download -> decrypt ->
//      append -> prune, i.e. the port of LiveMPDToM3U8.downloadNewSegments
//   4. the director: rendition discovery + master playlist
//   5. playlist rendering (the port of LiveMPDToM3U8.writePlaylist)
//   6. the public API

#include "rs_live.h"
#include "restream.h"

#include "rs_audio_delay.h"
#include "rs_cenc.h"
#include "rs_json.h"
#include "rs_mpegts.h"
#include "rs_ttml.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "rs_thread.h"

// Live engines tracked at once.
#define RS_LIVE_MAX_STREAMS 64
// Renditions per stream (video + audio + sidecar subtitles is the shape every
// source we handle uses; the extra slots leave room for a pinned
// representation alongside them).
#define RS_LIVE_MAX_REPS 6
// Active segment downloads across one stream when nothing is configured. Video
// and audio share this budget: treating the value as a separate allowance for
// every rendition can turn a configured value of four into eight simultaneous
// origin requests, and several signed CDNs and proxies slow down under that.
//
// Sharing the budget is right; setting it to three was not. On a proxied path
// the per-connection rate is what it is — measured on the production proxy at
// roughly 60 KB/s — so aggregate throughput comes almost entirely from how many
// connections are open. A 3 Mbps video rendition needs ~370 KB/s, which is six
// connections at that rate and cannot be had from two, whatever the timeouts
// are set to.
#define RS_LIVE_FETCH_PAR 6

// Ceiling on the stream's persistent download threads, whatever
// parallelDownloads is set to. One pool serves every rendition, so this is the
// most media connections a channel can hold open. Each thread keeps its own HTTP connection alive
// for the life of the stream (see the per-thread handle in the server's net.c),
// so the useful figure is "how many requests should be in flight at once", not
// "how many segments are outstanding" — and past a handful that stops buying
// throughput and starts costing congestion and CDN concurrency refusals.
// streamlink defaults to one download thread and keeps up fine.
#define RS_LIVE_MAX_DL_THREADS 8

// Adaptive in-flight limit (AIMD), unless the provider sets Fixed parallel
// downloads. The limit starts at parallelDownloads. While media is waiting and
// fetches succeed, it climbs by about one per round of fetches, up to twice
// the setting (never past RS_LIVE_ADAPTIVE_MAX). A 429, a 5xx or a fetch that
// got no answer at all halves it (not below RS_LIVE_ADAPTIVE_FLOOR) and holds
// it there for RS_LIVE_ADAPTIVE_HOLD seconds. With nothing waiting, it drifts
// back to the setting. The pool has a thread for the ceiling; only `limit` of
// them fetch at once. A proxy's connection limit still caps what goes through
// each proxy (a request waits for a free slot), so climbing cannot break a
// proxy plan.
#define RS_LIVE_ADAPTIVE_MAX 12
#define RS_LIVE_ADAPTIVE_FLOOR 2
#define RS_LIVE_ADAPTIVE_HOLD 10.0
// Hard ceiling on segments queued but not yet committed. The configured
// downloadAhead sets the working depth; this only bounds the allocation.
#define RS_LIVE_PENDING_MAX 128
// How often the writer reports throughput. Long enough to average over several
// segments, short enough to notice a stream going under within one player's
// buffer.
#define RS_LIVE_REPORT_INTERVAL 5.0
// The window "am I keeping up?" is judged over. Deliberately much longer than
// the report interval: real sources publish in bursts, and a source that emits
// six segments and then nothing for four seconds is perfectly healthy but reads
// as 0.0x realtime over any window short enough to sit inside the quiet part.
// Judging that over five seconds turned fallingBehind — which is supposed to
// mean "this stream is going to stall" — into noise.
#define RS_LIVE_SUSTAIN_INTERVAL 60.0
// How long the segment at the head of the queue may hold up everything behind
// it before it is abandoned. The writer commits in queue order, which is what
// keeps the timeline honest — but it also means one unanswerable request stops
// all publishing even when the next twenty segments are downloaded and waiting.
// Seen in production: an expired URL that the CDN simply never answered held a
// rendition at "+0 segments, 20 in flight" for a minute at a time, then dumped
// +19 at once. Scaled off the segment duration. This is an inactivity limit,
// not a whole-request limit: a large video segment progressing through a slow
// proxy may use the full media timeout below, while a request that receives no
// bytes is removed before it can age out a signed live URL.
// Key rotation while running. A segment under a KID with no key is held at
// the head of its queue while the server licenses the new key; past
// RS_LIVE_KEY_WAIT the engine gives up and stops with wrongKeys, and the
// restart licenses it instead (the behaviour before keys could be added to a
// running stream). The request is repeated every RS_LIVE_KEY_REASK seconds.
#define RS_LIVE_KEY_WAIT 60.0
#define RS_LIVE_KEY_REASK 20.0
#define RS_LIVE_INIT_TAB 4
#define RS_LIVE_KEY_WAITS 4

#define RS_LIVE_HEAD_STALL_FACTOR 6.0
#define RS_LIVE_HEAD_STALL_MIN 12.0
// The same question when later segments are already downloaded and waiting
// behind the head. That is proof the path works and this one request is the
// problem, so it does not get the long benefit of the doubt. With the 12 s
// rule a request that went silent in the tunnel held its channel for 12 s,
// was retried, and was written off about 15 s after that: 27 s of nothing
// published, twenty-odd times an hour per channel on production (669
// abandoned segments in 75 minutes across 21 channels, median "abandoned
// after 15.6s"), and each one froze every viewer and dropped a segment.
// A healthy request through that tunnel answers in under a second, so a few
// silent seconds with finished work queued behind is already a dead request:
// cancel it, which closes its connection, and ask again on a new one.
#define RS_LIVE_HEAD_QUICK_FACTOR 2.5
#define RS_LIVE_HEAD_QUICK_MIN 5.0

// Attempts per segment before it is written off. A segment right at the live
// edge is routinely requested a moment before the origin has finished writing
// it; giving up on the first error dropped it permanently and tore a hole in
// the timeline that surfaced as an EXT-X-DISCONTINUITY.
//
// Two, not three. Every attempt can cost a full transfer timeout, and against a
// CDN that answers an expired URL with silence rather than a refusal that is
// the difference between a bounded 12-30 seconds per try and spending a minute
// and a half on it. A second attempt still covers the case this exists for —
// the live edge arriving a moment late — and nothing beyond that is worth the
// wall clock on a stream that has to stay in real time.
//
// Three since the head-of-line rule got its quick bound: a try that goes
// silent with finished work behind it now costs about 5 s, not 12, so three
// of them fit in less wall clock than two used to, and the third is what
// turns a dropped segment into a late one.
#define RS_LIVE_FETCH_TRIES 3
#define RS_LIVE_FETCH_RETRY_DELAY 0.4
// Backstop for one media request. NOT the liveness guard — that is the
// head-of-line rule, which asks the question that actually matters ("is this
// holding up segments already downloaded") instead of watching a clock.
//
// This floor was 12s and it was cutting transfers off at the knees. The
// timeout has to cover a segment's BYTES, and it was being derived from the
// segment's DURATION, which says nothing about size: on the production proxy a
// 2s video segment is ~745 KB and needs about twelve and a half seconds at the
// rate that path delivers, so nearly every one died fractionally short while
// the 25 KB audio segments beside it sailed through. The giveaway in the logs
// was the split — audio 62 of 63 successful, video 4 of 17 — on one proxy at
// one moment. Failure that tracks segment size is bandwidth, not a dead link.
#define RS_LIVE_MEDIA_TIMEOUT_MIN_MS 20000L
#define RS_LIVE_MEDIA_TIMEOUT_MAX_MS 30000L

// The window-sizing rule itself lives in live_window.c (portable, pure, and
// therefore covered by the self-test) — see rs_live_window_size.
// Upper bound on remembered segment URLs. This set is what stops a segment that
// has aged out of our queue — but is still inside the manifest's much larger
// timeShiftBufferDepth window — from being downloaded and appended a second
// time, which would inflate the media sequence without the window advancing.
// It is never pruned; 8192 entries is over four hours at two
// second segments, so nothing the manifest can still advertise is ever
// forgotten, and the memory stays bounded in a long-lived server.
#define RS_LIVE_SEEN_MAX 8192
#define RS_LIVE_SEEN_BUCKETS 2048
// Per-representation memory ceiling for decrypted segments held in RAM. A
// backstop for the segment-count limit, for sources whose segments are far
// larger than the couple of megabytes this is sized around.
#define RS_LIVE_MAX_BYTES (64u * 1024u * 1024u)
// Base delay before the director re-reads a manifest that failed. Doubles per
// consecutive failure (see live_backoff.c) rather than retrying flat, which is
// what let a rate-limited origin keep refusing indefinitely.
#define RS_LIVE_DIRECTOR_RETRY 3.0

// --- 1. helpers -------------------------------------------------------------

typedef struct {
    char *p;
    size_t len, cap;
} sbuf;

static void sb_init(sbuf *b) { b->p = NULL; b->len = 0; b->cap = 0; }

static bool sb_reserve(sbuf *b, size_t extra) {
    if (b->p && b->len + extra + 1 <= b->cap) return true;
    size_t want = b->cap ? b->cap : 512;
    while (want < b->len + extra + 1) want *= 2;
    char *np = (char *)realloc(b->p, want);
    if (!np) return false;
    b->p = np;
    b->cap = want;
    if (b->len == 0) b->p[0] = '\0';
    return true;
}

static void sb_add(sbuf *b, const char *s) {
    size_t n = strlen(s);
    if (!sb_reserve(b, n)) return;
    memcpy(b->p + b->len, s, n);
    b->len += n;
    b->p[b->len] = '\0';
}

// printf into the buffer. Sized from the formatted length rather than a fixed
// scratch array, because an encoded segment URL is routinely over a kilobyte.
static void sb_addf(sbuf *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n > 0 && sb_reserve(b, (size_t)n)) {
        vsnprintf(b->p + b->len, (size_t)n + 1, fmt, ap2);
        b->len += (size_t)n;
    }
    va_end(ap2);
}

// Percent-encodes everything outside the RFC 3986 unreserved set, so a segment
// URL carrying its own '?', '&' or '=' cannot corrupt the query it is embedded
// in. Same rule as the server's query_encode.
static char *qenc(const char *s) {
    static const char hex[] = "0123456789ABCDEF";
    if (!s) s = "";
    size_t n = strlen(s);
    char *out = (char *)malloc(n * 3 + 1);
    if (!out) return NULL;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 0x0f];
        }
    }
    out[o] = '\0';
    return out;
}

// Appends a LANGUAGE attribute for an EXT-X-MEDIA line, or nothing when the
// manifest gave no language. The value comes from the MPD, so it is filtered to
// the RFC 5646 subset a tag can hold rather than interpolated as-is — an
// embedded quote would otherwise end the attribute early and corrupt every
// attribute after it on that line.
static void sb_add_lang(sbuf *b, const char *lang) {
    if (!lang || !lang[0]) return;
    char safe[32];
    size_t o = 0;
    for (size_t i = 0; lang[i] && o + 1 < sizeof(safe); i++) {
        char c = lang[i];
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '-')
            safe[o++] = c;
    }
    safe[o] = '\0';
    if (o) sb_addf(b, ",LANGUAGE=\"%s\"", safe);
}

static double now_seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

// A segment's identity, stable across session-token rotation.
//
// Token-authenticated origins mint a fresh URL for the same segment on every
// manifest poll — the path carries a per-request token (…/bpk-token/1aa@<40
// chars>/…) and the CDN hostname rotates between mirrors as well. Keying "have
// I already downloaded this?" on the URL therefore makes the entire advertised
// window look new on every single poll: the queue fills with duplicates of the
// same media, and EXT-X-MEDIA-SEQUENCE (the append counter) races ahead of the
// real timeline by the width of the window each time. Players report that as
// "skipping N segments ahead, expired from playlists" and then stall with an
// empty buffer, having never been given two consecutive segments that agree.
//
// What does not rotate is the manifest's own $Time$ value and the segment
// filename, so the identity is those two together. `time` is -1 for the
// initialization segment, whose filename alone is already unique per
// representation.
static void stable_key(const char *url, long long time_val, char *out, size_t outlen) {
    if (!url) url = "";
    const char *q = strchr(url, '?');
    size_t path_len = q ? (size_t)(q - url) : strlen(url);
    const char *base = url;
    for (size_t i = 0; i < path_len; i++)
        if (url[i] == '/') base = url + i + 1;
    size_t base_len = path_len - (size_t)(base - url);
    // Keep the tail if the filename is implausibly long: that end carries the
    // per-segment number/timestamp, the head is the common prefix.
    if (base_len > 192) { base += base_len - 192; base_len = 192; }
    snprintf(out, outlen, "%lld|%.*s", time_val, (int)base_len, base);
}

// --- the seen-URL set -------------------------------------------------------

typedef struct seen_node {
    struct seen_node *next;
    char *url;
    uint32_t hash;
} seen_node;

typedef struct {
    seen_node *buckets[RS_LIVE_SEEN_BUCKETS];
    seen_node *order[RS_LIVE_SEEN_MAX];  // insertion order, for FIFO eviction
    size_t head, count;
} seen_set;

static uint32_t seen_hash(const char *s) {
    uint32_t h = 2166136261u;  // FNV-1a
    for (; *s; s++) {
        h ^= (uint32_t)(unsigned char)*s;
        h *= 16777619u;
    }
    return h;
}

static bool seen_has(const seen_set *s, const char *url) {
    uint32_t h = seen_hash(url);
    for (const seen_node *n = s->buckets[h % RS_LIVE_SEEN_BUCKETS]; n; n = n->next)
        if (n->hash == h && strcmp(n->url, url) == 0) return true;
    return false;
}

static void seen_unlink(seen_set *s, seen_node *victim) {
    seen_node **slot = &s->buckets[victim->hash % RS_LIVE_SEEN_BUCKETS];
    while (*slot) {
        if (*slot == victim) { *slot = victim->next; break; }
        slot = &(*slot)->next;
    }
    free(victim->url);
    free(victim);
}

static void seen_add(seen_set *s, const char *url) {
    if (seen_has(s, url)) return;
    seen_node *n = (seen_node *)calloc(1, sizeof(*n));
    if (!n) return;
    n->url = rs_strdup(url);
    if (!n->url) { free(n); return; }
    n->hash = seen_hash(url);
    size_t b = n->hash % RS_LIVE_SEEN_BUCKETS;
    n->next = s->buckets[b];
    s->buckets[b] = n;

    if (s->count == RS_LIVE_SEEN_MAX) {
        seen_node *old = s->order[s->head];
        s->order[s->head] = n;
        s->head = (s->head + 1) % RS_LIVE_SEEN_MAX;
        if (old) seen_unlink(s, old);
    } else {
        s->order[(s->head + s->count) % RS_LIVE_SEEN_MAX] = n;
        s->count++;
    }
}

static void seen_dispose(seen_set *s) {
    for (size_t i = 0; i < RS_LIVE_SEEN_BUCKETS; i++) {
        seen_node *n = s->buckets[i];
        while (n) {
            seen_node *next = n->next;
            free(n->url);
            free(n);
            n = next;
        }
        s->buckets[i] = NULL;
    }
    s->head = s->count = 0;
}

// --- 2. data model ----------------------------------------------------------

// One downloaded, decrypted, ready-to-serve segment.
typedef struct {
    char *url;             // upstream URL — the identity a /proxy request carries
    uint8_t *data;
    size_t len;
    double duration;       // seconds, from the manifest
    long long seq;         // monotonic; the source of EXT-X-MEDIA-SEQUENCE
    uint64_t start_time;   // tfdt baseMediaDecodeTime, in `timescale` units
    bool have_start;
    bool disc;             // needs an EXT-X-DISCONTINUITY before it
    double disc_gap;       // seconds the timeline jumped, for the log line
    double release_at;     // wall clock when a configured playout buffer may expose it
    double opened_at;      // first source fragment arrival; bounds partial-group latency
    bool complete;         // false only for the newest HLS group still being assembled
} live_seg;

struct live_stream;

// A segment on its way in. The poller appends one of these, a download thread
// fills in the bytes, and the writer commits them — see the comment on the
// pending queue below.
typedef enum {
    PEND_WAITING,   // queued, nobody has started fetching it
    PEND_FETCHING,  // a download thread owns it
    PEND_READY,     // bytes are in hand, waiting its turn to be committed
    PEND_FAILED,    // every attempt failed; commits as a hole in the timeline
} pend_state;

typedef struct {
    char *url;               // refreshed from every poll until the bytes arrive
    char idkey[288];         // token-independent identity (see stable_key)
    long long time_val;      // the manifest's $Time$, for the stable identity
    double duration;
    unsigned long plan_ts;   // manifest timescale, for anchoring text cues
    uint8_t *data;
    size_t len;
    int attempts;
    pend_state state;
    double started;          // when a download thread claimed it
    size_t progress_bytes;   // body bytes received on the current attempt
    double last_progress;    // when progress_bytes most recently increased
    double fetch_seconds;    // wall time the successful transfer took
    // Stamped when the slot is filled and re-stamped whenever it is reused. A
    // download thread captures it alongside the slot pointer and only writes
    // its result back if it still matches, so a slot can be abandoned out from
    // under an in-flight fetch (see the head-of-line rule in writer_main)
    // without the late result landing on whatever occupies the slot next.
    uint64_t gen;
    // The writer increments this to abort one slow network attempt without
    // abandoning the segment. The download thread then retries the same stable
    // segment identity using the URL most recently read from the MPD.
    uint64_t request_gen;
    // The KID of the init segment this one is under, so it is decrypted with
    // that key even after the playlist has moved to a newer one ("" = clear,
    // or no init).
    char kid[33];
    rs_cenc_track enc;  // how that init's samples are encrypted
    char err[192];
} pend_item;

typedef struct {
    struct live_stream *owner;
    char *rep_id;
    char *kind;            // "video" | "audio" | "text"
    int index;             // slot in owner->reps, used as the public URL token

    // No poller thread: manifest reads are the director's, once per stream.
    bool selected;         // referenced by the current master
    bool broken;           // its writer never started; skip it everywhere

    // --- the pending queue --------------------------------------------------
    //
    // The engine used to do everything on this one thread: fetch the manifest,
    // download the whole batch, decrypt it, publish, sleep. That coupling is
    // what made a slow origin unrecoverable. A poll that took 135s did not just
    // deliver its segments late — it stopped the manifest being re-read for
    // 135s, by which time the origin's window had moved on entirely, so the
    // next poll asked for a wider window, which took longer still.
    //
    // Split three ways, the way streamlink and N_m3u8DL-RE both do it:
    //
    //   poller (this rep's `thread`)  re-reads the manifest on a strict cadence
    //                                 and appends new segments here. Never
    //                                 waits for a download.
    //   download threads              take the oldest WAITING item, fetch it,
    //                                 mark it READY. All in flight at once.
    //   writer                        waits for the item at the head to be
    //                                 READY, commits it, moves on.
    //
    // The writer consuming strictly in queue order is what keeps the timeline
    // correct without a barrier: segment N+3 can finish downloading long before
    // N, and simply waits its turn instead of holding the network idle. (This
    // is streamlink's trick of queueing the future rather than the result —
    // SegmentedStreamWriter.put in segmented/segmented.py.)
    //
    // The queue is bounded, and that bound is the whole catch-up policy: when
    // more new segments arrive than there is room for, the OLDEST are dropped
    // and the newest kept, so the engine snaps to the live edge instead of
    // trying to fetch a backlog it can never finish. Guarded by owner->mu,
    // signalled on owner->cv.
    pend_item *pending;
    size_t pend_head;      // index into `pending` of the next item to commit
    size_t pend_count;     // items live in the ring
    size_t pend_cap;
    uint64_t pend_gen;     // monotonic stamp source for pend_item.gen
    int active_downloads;  // requests currently owned by this rendition
    pthread_t wr_thread;
    bool wr_started;
    bool poller_done;      // no more items will be queued; writer may drain+exit

    live_seg *segs;
    size_t nsegs, cap;
    size_t bytes;          // total held by `segs`, for the memory ceiling

    long long total_queued;    // every segment ever appended — see writePlaylist
    long long dropped_disc;    // discontinuities that rolled off the queue
    size_t pruned_total;       // pruned since the writer's last report

    char *init_url;        // the URL the held init was actually fetched from
    char *init_key;        // its token-independent identity (see stable_key)
    uint8_t *init_data;
    size_t init_len;

    uint32_t timescale;    // mdhd timescale of the media track
    uint8_t key[16];
    bool have_key;
    rs_cenc_track enc;  // the current init's scheme, IV size, pattern
    // Every init this rendition has read, by identity: the KID and encryption
    // its segments use. More than one while a key rotation is in the window.
    struct { char key[288]; char kid[33]; rs_cenc_track enc; } init_tab[RS_LIVE_INIT_TAB];
    size_t init_tab_n, init_tab_next;

    seen_set seen;
    char *playlist;        // last rendered media playlist, or NULL
    bool ready;            // a playlist has been rendered at least once
    double last_poll;
    long long polls;

    // Wall clock at which the previous manifest window was requested. The gap
    // to the next request is exactly how much media the source produced in the
    // meantime, which is what the window has to be wide enough to cover.
    double window_anchor;
    double seg_duration;       // last observed segment duration, for sizing
    long long skipped;         // segments the window moved past, never fetched

    // Smoothed media-published-per-second (the pollDone figure), for the
    // panel. Guarded by the stream mutex; rt_at 0 = no report yet.
    double rt;
    double rt_at;

    long long highest_time_val;
} live_rep;

typedef struct live_stream {
    struct rs_live *mgr;
    char *id;

    pthread_mutex_t mu;
    // The newest error any of this stream's workers logged, for the supervisor
    // to say why it stopped the stream. Own lock: lg() runs with and without
    // `mu` held, from every worker.
    pthread_mutex_t err_mu;
    char last_error[256];
    pthread_cond_t cv;
    bool stop;
    // KIDs the engine is waiting on a key for (a key rotation). Guarded by `mu`.
    struct { char kid[33]; double since, asked_at; bool gave_up; } key_wait[RS_LIVE_KEY_WAITS];

    // Config, replaced wholesale by rs_live_start. Guarded by `mu`.
    char *mpd_url, *representation;
    rs_live_representation *representations;
    size_t representation_count;
    // [primary] + cdnUrls. `source` is the one currently in use; it advances
    // when a manifest poll exhausts its retries, and stays there — a mirror
    // that answers is as good as the primary, and flapping back to a source
    // that just failed would only re-pay the failure every poll.
    char **sources;
    size_t nsources;
    size_t source;
    char *manifest_proxy, *media_proxy;
    char *manifest_headers, *media_headers;
    char *downloader, *dl_params, *keys;
    char *segment_url_params;
    int force_ipv6;
    int rotate_proxies;
    int inherit_url_params;
    int reduced_manifest_polling;
    int playlist_segments, hls_segment_seconds, keep_segments, download_ahead;
    int parallel_downloads;
    // Effective stream-wide request budget captured when this engine instance
    // was created. It is both the number of threads in the shared download pool
    // below and the number of requests allowed in flight, so it is exactly the
    // count of media connections this channel holds open at the origin.
    int worker_parallel_downloads;
    int active_downloads;  // active media requests across every rendition
    int fixed_downloads;   // adaptive limit off: in flight = pool size
    double dl_limit;       // adaptive in-flight limit, <= worker_parallel_downloads
    double dl_hold_until;  // no climbing before this, after a back-off
    double dl_last_cut;
    // The download pool, shared by every rendition. One thread is one
    // persistent HTTP connection (see the per-thread easy handle in the
    // server's net.c), so a per-rendition pool made the channel's connection
    // count parallelDownloads x renditions while the budget above still let
    // only parallelDownloads of them work at a time — video+audio at the
    // default held twelve connections to do the work of six. Threads live for
    // the stream and take work from whichever rendition has some.
    pthread_t *dl_threads;
    size_t ndl;
    size_t dl_cursor;      // round-robin start point, so no rendition starves
    int prioritize_oldest;
    rs_source_policy source_policy;
    int dont_wait_for_full_playlist;
    int playback_delay_seconds, audio_delay_ms;
    double poll_interval;

    // Bytes pulled from the origin since the last drain (rs_live_drain_ingest).
    // Counted where the fetch returns rather than where the segment is
    // committed, so a segment that is downloaded and then dropped by the
    // catch-up policy still shows up as bandwidth spent — it was. Guarded by
    // `mu`; the download threads add to it as they finish.
    long long ingest_bytes;
    bool image_wrapper_noted;  // imageWrappedSegments logged for this run
    double last_media_progress, finished_at;
    int terminal; // 1 error, 2 finished broadcast, 3 track change
    bool static_complete;
    int dash_delay;
    char *last_video, *last_audio;

    pthread_t dir_thread;
    bool dir_started, dir_finished;

    char *master;          // rendered master playlist, or NULL until ready
    live_rep *reps[RS_LIVE_MAX_REPS];
    size_t nreps;
} live_stream;

struct rs_live {
    rs_live_fetch_fn fetch;
    rs_live_dash_fn dash;
    rs_live_log_fn log;
    void *log_ctx;
    rs_live_key_fn key;                 // asks the server to license a KID; may be NULL
    void *key_ctx;
    pthread_mutex_t mu;                 // guards the stream table only
    live_stream *streams[RS_LIVE_MAX_STREAMS];
    size_t nstreams;
};

// A worker's private copy of the config, so a panel edit mid-poll cannot free
// strings out from under an in-flight fetch.
typedef struct {
    char *mpd_url, *manifest_proxy, *media_proxy;
    // [primary] + cdnUrls, in the order they are tried. Always at least one.
    char **sources;
    size_t nsources;
    char *manifest_headers, *media_headers;
    char *downloader, *dl_params, *keys;
    char *segment_url_params;
    rs_live_representation *representations;
    size_t representation_count;
    int force_ipv6;
    int rotate_proxies;
    int inherit_url_params;
    int reduced_manifest_polling;
    int playlist_segments, hls_segment_seconds, keep_segments, download_ahead;
    int parallel_downloads;
    int prioritize_oldest;
    rs_source_policy source_policy;
    int dont_wait_for_full_playlist;
    int playback_delay_seconds, audio_delay_ms;
    double poll_interval;
} cfg_snap;

static void cfg_snap_dispose(cfg_snap *c) {
    free(c->mpd_url); free(c->manifest_proxy); free(c->media_proxy);
    free(c->manifest_headers); free(c->media_headers);
    free(c->downloader); free(c->dl_params); free(c->keys);
    free(c->segment_url_params);
    for (size_t i = 0; i < c->representation_count; i++) {
        free((char *)c->representations[i].id); free((char *)c->representations[i].type);
        free((char *)c->representations[i].codecs); free((char *)c->representations[i].language);
    }
    free(c->representations);
    for (size_t i = 0; i < c->nsources; i++) free(c->sources[i]);
    free(c->sources);
    memset(c, 0, sizeof(*c));
}

// Caller must hold st->mu.
static void cfg_snapshot_locked(const live_stream *st, cfg_snap *out) {
    memset(out, 0, sizeof(*out));
    out->mpd_url = rs_strdup(st->mpd_url ? st->mpd_url : "");
    // The primary always leads; the mirrors follow in configured order.
    out->sources = (char **)calloc(st->nsources ? st->nsources : 1, sizeof(char *));
    if (out->sources) {
        for (size_t i = 0; i < st->nsources; i++)
            out->sources[out->nsources++] = rs_strdup(st->sources[i] ? st->sources[i] : "");
        if (out->nsources == 0) {
            out->sources[0] = rs_strdup(out->mpd_url);
            out->nsources = 1;
        }
    }
    out->manifest_proxy = rs_strdup(st->manifest_proxy ? st->manifest_proxy : "");
    out->media_proxy = rs_strdup(st->media_proxy ? st->media_proxy : "");
    out->manifest_headers = rs_strdup(st->manifest_headers ? st->manifest_headers : "");
    out->media_headers = rs_strdup(st->media_headers ? st->media_headers : "");
    out->downloader = rs_strdup(st->downloader ? st->downloader : "");
    out->dl_params = rs_strdup(st->dl_params ? st->dl_params : "");
    out->keys = rs_strdup(st->keys ? st->keys : "");
    out->segment_url_params = rs_strdup(st->segment_url_params ? st->segment_url_params : "");
    out->force_ipv6 = st->force_ipv6;
    out->rotate_proxies = st->rotate_proxies;
    out->representations = (rs_live_representation *)calloc(st->representation_count, sizeof(*out->representations));
    if (out->representations) {
        out->representation_count = st->representation_count;
        for (size_t i = 0; i < st->representation_count; i++) {
            out->representations[i] = st->representations[i];
            out->representations[i].id = rs_strdup(st->representations[i].id);
            out->representations[i].type = rs_strdup(st->representations[i].type);
            out->representations[i].codecs = rs_strdup(st->representations[i].codecs);
            out->representations[i].language = rs_strdup(st->representations[i].language);
        }
    }
    out->inherit_url_params = st->inherit_url_params;
    out->reduced_manifest_polling = st->reduced_manifest_polling;
    out->playlist_segments = st->playlist_segments;
    out->hls_segment_seconds = st->hls_segment_seconds;
    out->keep_segments = st->keep_segments;
    out->download_ahead = st->download_ahead;
    out->parallel_downloads = st->parallel_downloads;
    out->prioritize_oldest = st->prioritize_oldest;
    out->source_policy = st->source_policy;
    out->dont_wait_for_full_playlist = st->dont_wait_for_full_playlist;
    out->playback_delay_seconds = st->playback_delay_seconds;
    out->audio_delay_ms = st->audio_delay_ms;
    out->poll_interval = st->poll_interval;
}

// --- logging ----------------------------------------------------------------

static void lg(live_stream *st, const char *level, const char *event, const char *url,
               long status, long long bytes, const char *message) {
    if (st && message && level && !strcmp(level, "error")) {
        pthread_mutex_lock(&st->err_mu);
        snprintf(st->last_error, sizeof(st->last_error), "%s", message);
        pthread_mutex_unlock(&st->err_mu);
    }
    if (st && st->mgr && st->mgr->log)
        st->mgr->log(st->mgr->log_ctx, st->id, level, event, url, status, bytes, message);
}

static void lgf(live_stream *st, const char *level, const char *event, const char *url,
                long status, long long bytes, const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    lg(st, level, event, url, status, bytes, msg);
}

// Sleeps up to `seconds`, waking early if the stream is asked to stop. Returns
// false when the worker should exit. This is why Stop is instant: no worker
// ever sits in an uninterruptible sleep.
static bool live_wait(live_stream *st, double seconds) {
    if (seconds < 0) seconds = 0;
    struct timespec deadline;
    clock_gettime(CLOCK_REALTIME, &deadline);
    long whole = (long)seconds;
    long nsec = (long)((seconds - (double)whole) * 1e9);
    deadline.tv_sec += (time_t)whole;
    deadline.tv_nsec += nsec;
    if (deadline.tv_nsec >= 1000000000L) { deadline.tv_sec++; deadline.tv_nsec -= 1000000000L; }

    pthread_mutex_lock(&st->mu);
    while (!st->stop) {
        if (pthread_cond_timedwait(&st->cv, &st->mu, &deadline) == ETIMEDOUT) break;
    }
    bool go = !st->stop;
    pthread_mutex_unlock(&st->mu);
    return go;
}

static bool live_stopping(live_stream *st) {
    pthread_mutex_lock(&st->mu);
    bool s = st->stop;
    pthread_mutex_unlock(&st->mu);
    return s;
}

// --- 3. the representation worker ------------------------------------------

// The writer publishes as soon as a segment lands, so it needs the renderer and
// the pruner, both of which belong with the rest of the playlist code further
// down. Declared here rather than moved, so section 5 stays one thing.
static char *rep_render_locked(live_rep *rep, const cfg_snap *cfg);
static void rep_prune_locked(live_rep *rep, int keep);

// --- the pending queue ------------------------------------------------------

// Ring accessors. All of these run with owner->mu held.

static pend_item *pend_at_locked(live_rep *rep, size_t i) {
    return &rep->pending[(rep->pend_head + i) % rep->pend_cap];
}

typedef struct {
    size_t waiting;
    size_t fetching;
    size_t ready;
    size_t failed;
} pend_counts;

// A queue depth is not a count of network requests: it also includes work that
// has not started and completed results waiting for an older segment. Keeping
// the split in one helper prevents diagnostics from calling all of it "in
// flight", which made a six-item burst look like six concurrent connections.
// Caller holds owner->mu.
static pend_counts pend_counts_locked(live_rep *rep) {
    pend_counts out = {0};
    for (size_t i = 0; i < rep->pend_count; i++) {
        switch (pend_at_locked(rep, i)->state) {
        case PEND_WAITING:  out.waiting++; break;
        case PEND_FETCHING: out.fetching++; break;
        case PEND_READY:    out.ready++; break;
        case PEND_FAILED:   out.failed++; break;
        }
    }
    return out;
}

// Appends one segment. Caller has already checked there is room.
static void pend_push_locked(live_rep *rep, const char *url, const char *idkey,
                             long long time_val, double duration, unsigned long plan_ts,
                             const char *kid, const rs_cenc_track *enc) {
    pend_item *it = pend_at_locked(rep, rep->pend_count);
    memset(it, 0, sizeof(*it));
    it->url = rs_strdup(url);
    snprintf(it->kid, sizeof(it->kid), "%s", kid ? kid : "");
    if (enc) it->enc = *enc;
    snprintf(it->idkey, sizeof(it->idkey), "%s", idkey);
    it->time_val = time_val;
    it->duration = duration;
    it->plan_ts = plan_ts;
    it->state = PEND_WAITING;
    it->gen = ++rep->pend_gen;
    rep->pend_count++;
}

// The queued item with this identity, whatever state it is in.
static pend_item *pend_find_locked(live_rep *rep, const char *idkey) {
    for (size_t i = 0; i < rep->pend_count; i++) {
        pend_item *it = pend_at_locked(rep, i);
        if (strcmp(it->idkey, idkey) == 0) return it;
    }
    return NULL;
}

static void pend_item_dispose(pend_item *it) {
    free(it->url);
    free(it->data);
    memset(it, 0, sizeof(*it));
}

// Drops every queued item, for teardown.
static void pend_clear_locked(live_rep *rep) {
    for (size_t i = 0; i < rep->pend_count; i++) pend_item_dispose(pend_at_locked(rep, i));
    rep->pend_count = 0;
    rep->pend_head = 0;
}

// Throws away the oldest `evict` segments that are still WAITING, to make room
// for newer ones. Items already being fetched are left alone: the work is
// already paid for, and a download thread holds a pointer to its slot for the
// duration of the fetch — moving one would invalidate that pointer.
//
// Downloads always claim the oldest WAITING item, so everything in progress is
// a prefix of the ring and the WAITING items are a contiguous suffix. Only
// those get shifted, which is exactly the set no thread holds a pointer into.
static size_t pend_evict_waiting_locked(live_rep *rep, size_t evict) {
    if (evict == 0 || rep->pend_count == 0) return 0;
    size_t first = 0;
    while (first < rep->pend_count && pend_at_locked(rep, first)->state != PEND_WAITING) first++;
    size_t avail = rep->pend_count - first;
    if (evict > avail) evict = avail;
    if (evict == 0) return 0;
    for (size_t i = 0; i < evict; i++) {
        // Mark seen on the way out. Without this the very next poll finds it
        // in the manifest again, queues it again, and the engine spends its
        // whole budget re-fetching what it just decided to skip.
        pend_item *it = pend_at_locked(rep, first + i);
        seen_add(&rep->seen, it->idkey);
        pend_item_dispose(it);
    }
    for (size_t i = first + evict; i < rep->pend_count; i++)
        *pend_at_locked(rep, i - evict) = *pend_at_locked(rep, i);
    rep->pend_count -= evict;
    return evict;
}

// --- download threads -------------------------------------------------------

// Takes the oldest item nobody has started yet. Oldest-first matters: the head
// of the queue is what the writer is blocked on, so fetching in queue order is
// what keeps segments committing steadily rather than in bursts. (This also
// subsumes the old prioritizeOldest option, which used to buy the same ordering
// by running one fetch synchronously ahead of the parallel batch — a whole
// extra round trip per poll on exactly the slow paths that needed it least.)
static long pend_claim_locked(live_rep *rep) {
    for (size_t i = 0; i < rep->pend_count; i++) {
        pend_item *it = pend_at_locked(rep, i);
        if (it->state == PEND_WAITING) {
            it->state = PEND_FETCHING;
            return (long)i;
        }
    }
    return -1;
}

typedef struct {
    live_stream *st;
    pend_item *slot;
    uint64_t slot_gen;
    uint64_t request_gen;
} download_cancel_ctx;

// Called by libcurl's progress hook. It turns a logical queue cancellation into
// a real network cancellation, so a dead CDN request no longer owns a worker
// connection until the request timeout expires.
static int download_should_cancel(void *opaque, size_t downloaded) {
    download_cancel_ctx *ctx = (download_cancel_ctx *)opaque;
    pthread_mutex_lock(&ctx->st->mu);
    bool cancel = ctx->st->stop || ctx->slot->gen != ctx->slot_gen ||
                  ctx->slot->state != PEND_FETCHING ||
                  ctx->slot->request_gen != ctx->request_gen;
    if (!cancel && downloaded > ctx->slot->progress_bytes) {
        ctx->slot->progress_bytes = downloaded;
        ctx->slot->last_progress = now_seconds();
    }
    pthread_mutex_unlock(&ctx->st->mu);
    return cancel ? 1 : 0;
}

static long media_timeout_ms(double duration) {
    long timeout = duration > 0 ? (long)(duration * 10000.0) : RS_LIVE_MEDIA_TIMEOUT_MIN_MS;
    if (timeout < RS_LIVE_MEDIA_TIMEOUT_MIN_MS) timeout = RS_LIVE_MEDIA_TIMEOUT_MIN_MS;
    if (timeout > RS_LIVE_MEDIA_TIMEOUT_MAX_MS) timeout = RS_LIVE_MEDIA_TIMEOUT_MAX_MS;
    return timeout;
}

static int effective_parallel_downloads(int configured) {
    int want = configured > 0 ? configured : RS_LIVE_FETCH_PAR;
    if (want > RS_LIVE_MAX_DL_THREADS) want = RS_LIVE_MAX_DL_THREADS;
    if (want < 1) want = 1;
    return want;
}

// Threads in the stream's download pool: the setting, or the adaptive ceiling.
static int pool_size(int configured, int fixed) {
    int base = effective_parallel_downloads(configured);
    if (fixed) return base;
    int max = base * 2 > RS_LIVE_ADAPTIVE_MAX ? RS_LIVE_ADAPTIVE_MAX : base * 2;
    return max > base ? max : base;
}

// Requests the stream may have in flight right now. Caller holds st->mu.
static int dl_limit_locked(const live_stream *st) {
    if (st->fixed_downloads) return st->worker_parallel_downloads;
    int n = (int)st->dl_limit;
    if (n < 1) n = 1;
    return n > st->worker_parallel_downloads ? st->worker_parallel_downloads : n;
}

static bool pend_has_waiting_locked(live_rep *rep);

// Moves the adaptive limit after one finished fetch (see RS_LIVE_ADAPTIVE_MAX).
// `throttled` is a 429, a 5xx or no answer at all; a 404 or 403 says nothing
// about load. Returns the old whole limit when it changed, else -1, with the
// reason in `why`. Caller holds st->mu.
static int dl_adapt_locked(live_stream *st, bool ok, bool throttled, char *why, size_t cap) {
    if (st->fixed_downloads) return -1;
    double now = now_seconds();
    int before = dl_limit_locked(st);
    int base = effective_parallel_downloads(st->parallel_downloads);
    int floor = base < RS_LIVE_ADAPTIVE_FLOOR ? base : RS_LIVE_ADAPTIVE_FLOOR;
    double limit = st->dl_limit;
    if (throttled) {
        // Every request in flight fails together when a path chokes; count
        // that as one signal, not one halving each.
        if (now - st->dl_last_cut < 2.0) return -1;
        limit /= 2;
        if (limit < floor) limit = floor;
        st->dl_hold_until = now + RS_LIVE_ADAPTIVE_HOLD;
        st->dl_last_cut = now;
        snprintf(why, cap, "the origin or proxy is refusing or timing out — backing off for %.0fs", RS_LIVE_ADAPTIVE_HOLD);
    } else if (ok && now >= st->dl_hold_until) {
        bool waiting = false;
        for (size_t i = 0; i < st->nreps && !waiting; i++) waiting = pend_has_waiting_locked(st->reps[i]);
        if (waiting || limit < base) {
            limit += 1.0 / (limit > 1 ? limit : 1);
            snprintf(why, cap, waiting ? "segments are waiting and fetches are succeeding" : "recovering after a back-off");
        } else if (limit > base) {
            limit -= 0.25 / limit;
            if (limit < base) limit = base;
            snprintf(why, cap, "caught up — easing back toward parallelDownloads (%d)", base);
        }
    }
    if (limit > st->worker_parallel_downloads) limit = st->worker_parallel_downloads;
    st->dl_limit = limit;
    return dl_limit_locked(st) != before ? before : -1;
}

// How many of the stream's shared connections this rendition may hold at once.
//
// The rule is a FLOOR for everyone else, not a ceiling here. It used to be the
// other way round: audio was pinned at exactly one connection whenever video
// was present. That protects audio from being shut out by the much deeper video
// queue, which is a real hazard — but one connection on a slow path is bare
// break-even for a 2s audio rendition (one fetch per segment period, no
// headroom), so audio spent its time skipping to the live edge too. Reserve a
// slot for each OTHER rendition that actually has work waiting, and let this
// one have everything else.
// Caller holds st->mu.
static int rep_active_limit_locked(live_rep *rep) {
    live_stream *st = rep->owner;
    int others = 0;
    for (size_t i = 0; i < st->nreps; i++) {
        live_rep *o = st->reps[i];
        if (o == rep) continue;
        if (pend_has_waiting_locked(o)) others++;
    }
    int limit = dl_limit_locked(st) - others;
    if (limit < 1) limit = 1;
    return limit;
}

// Caller holds st->mu.
static bool pend_has_waiting_locked(live_rep *rep) {
    for (size_t i = 0; i < rep->pend_count; i++)
        if (pend_at_locked(rep, i)->state == PEND_WAITING) return true;
    return false;
}

// One thread of the stream's shared download pool. It belongs to no rendition:
// each pass it looks for a rendition with a segment waiting and takes the
// oldest one, starting the scan where the last claim left off so video's much
// deeper queue cannot monopolise the pool. rep_active_limit_locked still keeps
// a slot free for every other rendition that has work.
static void *download_main(void *arg) {
    live_stream *st = (live_stream *)arg;
    restream_log_set_stream(st->id);

    for (;;) {
        pthread_mutex_lock(&st->mu);
        live_rep *rep = NULL;
        long idx = -1;
        while (!st->stop) {
            if (st->active_downloads < dl_limit_locked(st)) {
                for (size_t k = 0; k < st->nreps && idx < 0; k++) {
                    live_rep *cand = st->reps[(st->dl_cursor + k) % st->nreps];
                    if (cand->active_downloads >= rep_active_limit_locked(cand)) continue;
                    long got = pend_claim_locked(cand);
                    if (got < 0) continue;
                    rep = cand;
                    idx = got;
                    st->dl_cursor = (st->dl_cursor + k + 1) % st->nreps;
                }
            }
            if (idx >= 0) break;
            pthread_cond_wait(&st->cv, &st->mu);
        }
        if (st->stop) { pthread_mutex_unlock(&st->mu); return NULL; }
        st->active_downloads++;
        rep->active_downloads++;
        // The claimed item cannot move while we work: the ring only ever grows
        // at the tail and shrinks at the head, and the writer will not advance
        // past an item that is still FETCHING.
        pend_item *slot = pend_at_locked(rep, (size_t)idx);
        slot->started = now_seconds();
        uint64_t slot_gen = slot->gen;
        cfg_snap cfg;
        cfg_snapshot_locked(st, &cfg);
        pthread_mutex_unlock(&st->mu);

        uint8_t *data = NULL;
        size_t len = 0;
        int attempts = 0;
        double fetch_seconds = 0;
        long long ingest_bytes = 0;
        char err[192] = {0};
        bool ok = false;
        long last_status = 0;
        size_t wrapper_len = 0;  // fake image header removed from the front

        // Retry before writing the segment off. Every abandoned segment becomes
        // a permanent hole in the media timeline, so a single transient 404 at
        // the live edge used to cost a real EXT-X-DISCONTINUITY.
        for (int attempt = 0; attempt < RS_LIVE_FETCH_TRIES; attempt++) {
            if (attempt > 0 && !live_wait(st, RS_LIVE_FETCH_RETRY_DELAY)) break;

            // Re-read the URL for every attempt. Segment identity is based on
            // $Time$/path, while the query string is a short-lived signature;
            // the poller can therefore replace this URL safely while the item
            // remains queued. In particular, attempt two must not repeat the
            // expired URL that made attempt one time out.
            pthread_mutex_lock(&st->mu);
            if (st->stop || slot->gen != slot_gen || slot->state != PEND_FETCHING) {
                pthread_mutex_unlock(&st->mu);
                break;
            }
            char *url = rs_strdup(slot->url);
            uint64_t request_gen = slot->request_gen;
            slot->attempts = attempt + 1;
            slot->started = now_seconds();
            slot->progress_bytes = 0;
            slot->last_progress = 0;
            double duration = slot->duration;
            pthread_mutex_unlock(&st->mu);
            if (!url) {
                snprintf(err, sizeof(err), "out of memory copying the current segment URL");
                break;
            }

            char *body = NULL;
            size_t blen = 0;
            long status = 0;
            err[0] = '\0';
            download_cancel_ctx cancel = {st, slot, slot_gen, request_gen};
            double attempt_start = now_seconds();
            int rc = st->mgr->fetch(url, cfg.media_proxy, cfg.media_headers, NULL,
                                    cfg.downloader, cfg.dl_params, cfg.force_ipv6, cfg.rotate_proxies,
                                    &body, &blen, &status, NULL, NULL, NULL, err, sizeof(err),
                                    media_timeout_ms(duration), download_should_cancel, &cancel, &cfg.source_policy);
            free(url);
            attempts = attempt + 1;
            // Every attempt that put bytes on the wire counts, including the
            // failed ones — a retried segment really was paid for twice.
            ingest_bytes += (long long)blen;
            // MPEG-TS disguised as an image (see rs_mpegts.h). An image with
            // nothing behind it is the CDN's placeholder for a segment that
            // isn't published yet: no media to keep, and worth another try.
            if (rc == 0 && body && blen && rs_png_file_len((const uint8_t *)body, blen) == blen) {
                last_status = status;
                snprintf(err, sizeof(err), "the CDN answered with a placeholder image instead of media");
                free(body);
                continue;
            }
            if (rc == 0 && body) {
                size_t wrap = rs_ts_image_wrapper_len((const uint8_t *)body, blen);
                if (wrap) {
                    memmove(body, body + wrap, blen - wrap);
                    blen -= wrap;
                    wrapper_len = wrap;
                }
                data = (uint8_t *)body;
                len = blen;
                ok = true;
                fetch_seconds = now_seconds() - attempt_start;
                break;
            }
            last_status = status;
            if (!err[0]) snprintf(err, sizeof(err), "fetch failed (status %ld)", status);
            free(body);
        }
        cfg_snap_dispose(&cfg);

        pthread_mutex_lock(&st->mu);
        st->ingest_bytes += ingest_bytes;
        if (st->active_downloads > 0) st->active_downloads--;
        if (rep->active_downloads > 0) rep->active_downloads--;
        // Said once per run: it explains why the source's segments look like
        // images to anyone comparing them with what this serves.
        bool note_wrapper = wrapper_len && !st->image_wrapper_noted;
        if (note_wrapper) st->image_wrapper_noted = true;
        // The slot may no longer be ours: a stop can have cleared the queue,
        // and the writer can have abandoned this item for holding up everything
        // behind it. The generation stamp is what makes that safe to check —
        // the slot address alone would still match after the slot was reused.
        pend_item *dst = NULL;
        for (size_t i = 0; i < rep->pend_count; i++) {
            pend_item *c = pend_at_locked(rep, i);
            if (c == slot && c->gen == slot_gen && c->state == PEND_FETCHING) { dst = c; break; }
        }
        // Only a fetch that still owned its slot says anything about load: one
        // the writer abandoned, or a stop, was cut off on purpose.
        char why[160] = "";
        int was = -1, now_limit = 0;
        if (dst && !st->stop) {
            bool throttled = !ok && (last_status == 429 || last_status >= 500 || last_status == 0);
            was = dl_adapt_locked(st, ok, throttled, why, sizeof(why));
            now_limit = dl_limit_locked(st);
        }
        if (dst) {
            dst->fetch_seconds = fetch_seconds;
            dst->data = data;
            dst->len = len;
            dst->attempts = attempts;
            snprintf(dst->err, sizeof(dst->err), "%s", err);
            dst->state = ok ? PEND_READY : PEND_FAILED;
        } else {
            free(data);
        }
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
        if (was >= 0)
            lgf(st, "info", "downloadLimit", NULL, last_status, -1,
                "requests in flight %d -> %d: %s", was, now_limit, why);
        if (note_wrapper)
            lgf(st, "info", "imageWrappedSegments", NULL, 0, -1,
                "this source hides its MPEG-TS behind a %lu-byte image header; removing it from every segment",
                (unsigned long)wrapper_len);
    }
}

// A segment continues the previous one only if it starts, on the media
// timeline, where the previous one ended. Sources that splice (SCTE-35 ad
// insertion) jump the timeline while the manifest goes on advertising a uniform
// duration, and the tfdt is the only signal that reveals it. Getting this wrong
// is what makes playback "stick" in a browser: the playlist claims the segment
// is 2.000s, the media actually resumes a second later, and MSE is left with a
// hole it can never fill. ffmpeg silently re-offsets instead, which is why the
// same stream plays from the CLI and stalls in the page.
// Signed distance, in seconds, between where `prev` ends on the media timeline
// and where the next segment starts. Zero when either side has no usable tfdt,
// which is indistinguishable from "perfectly contiguous" and is deliberately
// treated as such — see the comment on start==0 in rep_poll.
static double timeline_gap(const live_rep *rep, const live_seg *prev, uint64_t next_start,
                           bool next_has_start) {
    if (!prev || !prev->have_start || !next_has_start) return 0;
    if (rep->timescale == 0) return 0;
    double expected = (double)prev->start_time / (double)rep->timescale + prev->duration;
    double actual = (double)next_start / (double)rep->timescale;
    return actual - expected;
}

// Encoder jitter (AAC frame alignment) is single-digit milliseconds; a real
// splice — or a segment we failed to fetch — moves the timeline by about a
// second or more.
#define RS_LIVE_SPLICE_THRESHOLD 0.25

// Drops the oldest segments until the queue fits both the segment count and the
// memory ceiling. Caller holds st->mu.
static void rep_prune_locked(live_rep *rep, int keep) {
    if (keep < 1) keep = 1;
    while (rep->nsegs > (size_t)keep || (rep->bytes > RS_LIVE_MAX_BYTES && rep->nsegs > 1)) {
        live_seg *g = &rep->segs[0];
        // A discontinuity that rolls off the queue still has to be counted, or
        // EXT-X-DISCONTINUITY-SEQUENCE drifts and players lose track of which
        // timeline they are on across reloads.
        if (g->disc) rep->dropped_disc++;
        rep->bytes -= g->len;
        free(g->url);
        free(g->data);
        memmove(rep->segs, rep->segs + 1, (rep->nsegs - 1) * sizeof(live_seg));
        rep->nsegs--;
    }
}

// Marks the newest group advertisable and assigns its clocked release point.
// Caller holds st->mu.
static void rep_finish_last_locked(live_rep *rep, const cfg_snap *cfg) {
    if (rep->nsegs == 0) return;
    live_seg *s = &rep->segs[rep->nsegs - 1];
    if (s->complete) return;
    s->complete = true;

    double release = now_seconds() + (double)(cfg->playback_delay_seconds > 0
                                                  ? cfg->playback_delay_seconds : 0);
    const live_seg *prev = rep->nsegs > 1 ? &rep->segs[rep->nsegs - 2] : NULL;
    if (prev) {
        double paced = prev->release_at + (prev->duration > 0 ? prev->duration : 10.0);
        if (paced > release) release = paced;
    }
    s->release_at = release;
}

// Caller holds st->mu. Takes ownership of `data`. Short CMAF fragments are
// concatenated into one fMP4 HLS media segment; a CMAF segment may legally
// contain multiple moof/mdat fragment pairs, so this is a remux-free grouping
// operation rather than a timestamp rewrite or fake EXTINF value.
static void rep_append_locked(live_rep *rep, const cfg_snap *cfg,
                              const char *url, uint8_t *data, size_t len,
                              double duration, uint64_t start, bool have_start) {
    double source_duration = duration > 0 ? duration : 2.0;
    int target = cfg->hls_segment_seconds > 0 ? cfg->hls_segment_seconds : 10;
    bool groupable = strcmp(rep->kind, "text") != 0 && source_duration < (double)target;

    live_seg *open = rep->nsegs > 0 ? &rep->segs[rep->nsegs - 1] : NULL;
    if (open && !open->complete && groupable) {
        double gap = timeline_gap(rep, open, start, have_start);
        bool disc = gap > RS_LIVE_SPLICE_THRESHOLD || gap < -RS_LIVE_SPLICE_THRESHOLD;
        if (!disc) {
            uint8_t *joined = (uint8_t *)realloc(open->data, open->len + len);
            if (!joined) { free(data); return; }
            memcpy(joined + open->len, data, len);
            free(data);
            open->data = joined;
            open->len += len;
            open->duration += source_duration;
            rep->bytes += len;
            if (open->duration + 0.001 >= (double)target) rep_finish_last_locked(rep, cfg);
            if (source_duration > 0) rep->seg_duration = source_duration;
            return;
        }
        // Never bridge an actual timeline splice inside one advertised URI.
        // Publish the short group before starting the discontinuous one.
        rep_finish_last_locked(rep, cfg);
    }
    if (open && !open->complete) rep_finish_last_locked(rep, cfg);

    if (rep->nsegs == rep->cap) {
        size_t ncap = rep->cap ? rep->cap * 2 : 32;
        live_seg *ns = (live_seg *)realloc(rep->segs, ncap * sizeof(live_seg));
        if (!ns) { free(data); return; }
        rep->segs = ns;
        rep->cap = ncap;
    }
    const live_seg *prev = rep->nsegs > 0 ? &rep->segs[rep->nsegs - 1] : NULL;
    live_seg *s = &rep->segs[rep->nsegs++];
    memset(s, 0, sizeof(*s));
    s->url = rs_strdup(url);
    s->data = data;
    s->len = len;
    s->duration = source_duration;
    s->start_time = start;
    s->have_start = have_start;
    s->disc_gap = timeline_gap(rep, prev, start, have_start);
    s->disc = s->disc_gap > RS_LIVE_SPLICE_THRESHOLD || s->disc_gap < -RS_LIVE_SPLICE_THRESHOLD;
    s->seq = rep->total_queued++;
    s->opened_at = now_seconds();
    rep->bytes += len;
    // Segment durations drive the window sizing in rep_poll. Track the newest
    // rather than assuming 2s, since sources vary (and vary per rendition).
    if (source_duration > 0) rep->seg_duration = source_duration;
    if (!groupable || s->duration + 0.001 >= (double)target) rep_finish_last_locked(rep, cfg);
}

// Adds to the stream's inbound byte count from a thread that is not already
// holding the lock. See rs_live_drain_ingest.
static void ingest_record(live_stream *st, size_t bytes) {
    if (bytes == 0) return;
    pthread_mutex_lock(&st->mu);
    st->ingest_bytes += (long long)bytes;
    pthread_mutex_unlock(&st->mu);
}

// The 16-byte key for `kid_hex` among "KID:KEY" pairs. PlayReady writes a KID
// as a little-endian GUID, so that form matches too. A NULL kid_hex (an init
// that names none) takes the first key.
static bool key_lookup(const char *keys_text, const char *kid_hex, uint8_t out[16]) {
    rs_cenc_keys keys = rs_cenc_parse_keys(keys_text ? keys_text : "");
    bool found = false;
    if (keys.count > 0 && !kid_hex) {
        memcpy(out, keys.keys[0], 16);
        found = true;
    }
    for (size_t i = 0; kid_hex && i < keys.count && !found; i++)
        if (keys.kids[i] && strcmp(keys.kids[i], kid_hex) == 0) { memcpy(out, keys.keys[i], 16); found = true; }
    if (kid_hex && !found && strlen(kid_hex) == 32) {
        static const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
        char swapped[33];
        for (int b = 0; b < 16; b++) {
            swapped[b * 2] = kid_hex[order[b] * 2];
            swapped[b * 2 + 1] = kid_hex[order[b] * 2 + 1];
        }
        swapped[32] = '\0';
        for (size_t i = 0; i < keys.count && !found; i++)
            if (keys.kids[i] && strcmp(keys.kids[i], swapped) == 0) { memcpy(out, keys.keys[i], 16); found = true; }
    }
    rs_cenc_keys_free(&keys);
    return found;
}

// "8", "16", "constant 16", plus ", pattern 1:9" when one applies: how the
// initReady log line names a track's IVs.
static const char *enc_iv_text(const rs_cenc_track *enc, char *out, size_t cap) {
    int n;
    if (enc->iv_size > 0) n = snprintf(out, cap, "%d", enc->iv_size);
    else if (enc->constant_iv_size) n = snprintf(out, cap, "constant %d", enc->constant_iv_size);
    else n = snprintf(out, cap, "8");
    if (enc->crypt_blocks && n > 0 && (size_t)n < cap)
        snprintf(out + n, cap - (size_t)n, ", pattern %u:%u", enc->crypt_blocks, enc->skip_blocks);
    return out;
}

// The init table entry for an init identity, or NULL. Caller holds st->mu.
static const char *init_tab_kid_locked(const live_rep *rep, const char *idkey, rs_cenc_track *enc) {
    for (size_t i = 0; i < rep->init_tab_n; i++)
        if (!strcmp(rep->init_tab[i].key, idkey)) {
            if (enc) *enc = rep->init_tab[i].enc;
            return rep->init_tab[i].kid;
        }
    return NULL;
}

static void init_tab_put_locked(live_rep *rep, const char *idkey, const char *kid, const rs_cenc_track *enc) {
    size_t slot = rep->init_tab_n;
    for (size_t i = 0; i < rep->init_tab_n; i++)
        if (!strcmp(rep->init_tab[i].key, idkey)) slot = i;
    if (slot == rep->init_tab_n) {
        if (rep->init_tab_n < RS_LIVE_INIT_TAB) rep->init_tab_n++;
        else { slot = rep->init_tab_next; rep->init_tab_next = (rep->init_tab_next + 1) % RS_LIVE_INIT_TAB; }
    }
    snprintf(rep->init_tab[slot].key, sizeof(rep->init_tab[slot].key), "%s", idkey);
    snprintf(rep->init_tab[slot].kid, sizeof(rep->init_tab[slot].kid), "%s", kid ? kid : "");
    rep->init_tab[slot].enc = *enc;
}

// Asks the server for the key of `kid`, once, and again every
// RS_LIVE_KEY_REASK seconds while segments wait for it. Caller holds st->mu.
// Returns false when there is no handler to ask (the stream then stops on the
// mismatch, as it always did).
static bool request_key_locked(live_stream *st, const char *kid) {
    if (!st->mgr->key || !kid || !kid[0]) return false;
    double now = now_seconds();
    size_t slot = RS_LIVE_KEY_WAITS, empty = RS_LIVE_KEY_WAITS;
    for (size_t i = 0; i < RS_LIVE_KEY_WAITS; i++) {
        if (!strcmp(st->key_wait[i].kid, kid)) slot = i;
        else if (!st->key_wait[i].kid[0] && empty == RS_LIVE_KEY_WAITS) empty = i;
    }
    if (slot == RS_LIVE_KEY_WAITS) {
        if (empty == RS_LIVE_KEY_WAITS) return false;
        slot = empty;
        snprintf(st->key_wait[slot].kid, sizeof(st->key_wait[slot].kid), "%s", kid);
        st->key_wait[slot].since = now;
        st->key_wait[slot].asked_at = 0;
        st->key_wait[slot].gave_up = false;
    }
    if (st->key_wait[slot].asked_at == 0 || now - st->key_wait[slot].asked_at >= RS_LIVE_KEY_REASK) {
        st->key_wait[slot].asked_at = now;
        st->mgr->key(st->mgr->key_ctx, st->id, kid);
    }
    return true;
}

// Fetches an initialization segment, records the KID and IV size its segments
// use, and — with `install` — makes it the rendition's init: patched to a clear
// codec for output, with the ClearKey that matches its default KID and the
// media timescale the discontinuity check needs. Without `install` it only
// learns the KID: an older init still in the window during a key rotation.
static void rep_load_init(live_rep *rep, const char *init_url, const cfg_snap *cfg,
                          unsigned long plan_timescale, bool install) {
    live_stream *st = rep->owner;
    char *body = NULL;
    size_t len = 0;
    long status = 0;
    char err[192] = {0};
    lg(st, "info", "initFetch", init_url, 0, -1, rep->rep_id);
    int rc = -1;
    if (!strncmp(init_url, "data:", 5)) {
        // Smooth Streaming has no init segment on the wire; the manifest
        // adapter synthesizes the moov and hands it over as a data: URL.
        const char *b64 = strstr(init_url + 5, ";base64,");
        if (b64) {
            b64 += 8;
            size_t cap = strlen(b64) / 4 * 3 + 4;
            uint8_t *decoded = (uint8_t *)malloc(cap ? cap : 1);
            size_t dlen = 0;
            if (decoded && rs_base64_decode(b64, decoded, cap, &dlen) == 0 && dlen > 0) {
                body = (char *)decoded; len = dlen; status = 200; rc = 0;
            } else {
                free(decoded);
            }
        }
        if (rc != 0) snprintf(err, sizeof(err), "invalid data: init segment");
    } else {
        rc = st->mgr->fetch(init_url, cfg->media_proxy, cfg->media_headers, NULL,
                            cfg->downloader, cfg->dl_params, cfg->force_ipv6, cfg->rotate_proxies,
                            &body, &len, &status, NULL, NULL, NULL, err, sizeof(err),
                            30000, NULL, NULL, &cfg->source_policy);
    }
    ingest_record(st, len);
    if (rc != 0 || !body) {
        free(body);
        lgf(st, "error", "initFetch", init_url, status, -1, "%s: %s", rep->rep_id,
            err[0] ? err : "init segment fetch failed");
        return;
    }

    size_t out_len = 0;
    char *kid_hex = NULL;
    rs_cenc_track enc;
    uint8_t *patched = rs_cenc_patch_init_track((uint8_t *)body, len, &out_len, &kid_hex, &enc);
    if (patched) { free(body); } else { patched = (uint8_t *)body; out_len = len; }

    uint32_t ts = rs_audio_mdhd_timescale(patched, out_len);
    if (ts == 0) ts = (uint32_t)(plan_timescale ? plan_timescale : 1);

    // Pick the key whose KID the init actually declares, rather than assuming
    // the first configured pair — a stream can carry several tracks with
    // different KIDs, and decrypting with the wrong one yields noise. When the
    // init names a KID and none of the configured keys match it, that used to
    // fall back to the first configured key anyway — silently decrypting with
    // the wrong key (logged as "key yes") instead of leaving the segment
    // alone and saying so. `key_mismatch` now distinguishes that case so it
    // shows up as an error instead of looking like it worked.
    uint8_t key[16];
    rs_cenc_keys configured = rs_cenc_parse_keys(cfg->keys ? cfg->keys : "");
    bool any_keys = configured.count > 0;
    rs_cenc_keys_free(&configured);
    bool have_key = any_keys && key_lookup(cfg->keys, kid_hex, key);
    bool key_mismatch = any_keys && !have_key;

    char idkey[288];
    stable_key(init_url, -1, idkey, sizeof(idkey));

    pthread_mutex_lock(&st->mu);
    // A stream with no keys at all plays as it is; its segments need no KID.
    init_tab_put_locked(rep, idkey, any_keys && kid_hex ? kid_hex : "", &enc);
    if (install) {
        free(rep->init_url);
        free(rep->init_key);
        free(rep->init_data);
        rep->init_url = rs_strdup(init_url);
        rep->init_key = rs_strdup(idkey);
        rep->init_data = patched;
        patched = NULL;
        rep->init_len = out_len;
        rep->timescale = ts;
        rep->enc = enc;
        rep->have_key = have_key;
        if (have_key) memcpy(rep->key, key, 16);
    }
    // A key rotation: the media moved to a KID none of the keys cover. Ask for
    // it and keep going — its segments wait at the head of the queue until the
    // key arrives (see writer_main). Only without a handler to ask does the
    // engine stop, as it always did.
    bool asked = key_mismatch && kid_hex && request_key_locked(st, kid_hex);
    pthread_mutex_unlock(&st->mu);
    free(patched);

    if (asked) {
        lgf(st, "info", "keyRotation", init_url, 0, -1,
            "%s: the source moved to KID %s, which none of the keys cover — requesting its key; "
            "segments under it wait until it arrives (at most %.0fs)",
            rep->rep_id, kid_hex, RS_LIVE_KEY_WAIT);
    } else if (key_mismatch) {
        // Wrong keys must not play: decrypting with a key for another KID (or
        // passing ciphertext through) gives a gray or broken picture that looks
        // like a working stream. Stop the engine with a clear error instead;
        // the supervisor's restart runs the key step again, which licenses the
        // init's KID.
        rs_cenc_keys stored = rs_cenc_parse_keys(cfg->keys ? cfg->keys : "");
        char have[200] = "";
        size_t used = 0;
        for (size_t i = 0; i < stored.count && used + 34 < sizeof(have); i++)
            used += (size_t)snprintf(have + used, sizeof(have) - used, "%s%s", i ? ", " : "", stored.kids[i]);
        rs_cenc_keys_free(&stored);
        lgf(st, "error", "wrongKeys", init_url, 0, -1,
            "Wrong decryption keys: %s is encrypted under KID %s, but the keys are for %s",
            rep->rep_id, kid_hex ? kid_hex : "?", have[0] ? have : "no KID");
        pthread_mutex_lock(&st->mu);
        st->terminal = 1;
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
    }
    // Info even on a mismatch: wrongKeys above is the error that names it, and
    // an error here would replace it as the stream's last error.
    char ivtext[48];
    lgf(st, "info", "initReady", init_url, status, (long long)out_len,
        "%s: timescale %u, %s, iv %s, key %s%s%s%s%s", rep->rep_id, ts, enc.scheme[0] ? enc.scheme : "cenc",
        enc_iv_text(&enc, ivtext, sizeof(ivtext)),
        have_key ? "yes" : "no", kid_hex ? ", kid " : "", kid_hex ? kid_hex : "",
        install ? "" : " (an older init still in the window)",
        key_mismatch ? (asked ? " — key requested" : " — none of the configured keys match this KID; segments will stay encrypted") : "");
    free(kid_hex);
}

// One poll of one representation: read the manifest window, download whatever
// is new, decrypt it, and append it in timeline order.
// The dash callback reports failures as a message only — its signature has no
// status out-param, and widening it would reach into restream.h, the server's
// describe implementation and the Windows stub for one integer. But the message
// is ours: both fetch paths in the server's net.c render an HTTP refusal as
// "Upstream returned HTTP <n>.", so recover the code from there. A message that
// does not carry one (a timeout, a parse failure) reads back as 0, which is
// simply "failed, but not a rate refusal" — the generic backoff still applies.
static long status_from_error(const char *msg) {
    if (!msg) return 0;
    const char *p = strstr(msg, "HTTP ");
    if (!p) return 0;
    p += 5;
    long code = 0;
    if (*p < '0' || *p > '9') return 0;
    while (*p >= '0' && *p <= '9') code = code * 10 + (*p++ - '0');
    return code;
}

// Fetches and expands the manifest, retrying a refusal before writing the poll
// off and rotating to a CDN mirror when the current source keeps failing.
//
// This is the one place both the director and the representation workers read
// the MPD, so the retry and the failover apply to every manifest read in the
// engine. `rep_id` is "" for the director (rendition discovery); `want` is
// ignored there. Returns malloc'd JSON (caller frees) or NULL once every
// attempt has failed, with `err` describing the last failure.
static char *manifest_fetch(live_stream *st, const cfg_snap *cfg, const char *rep_id,
                            int want, char *err, size_t errlen) {
    if (cfg->nsources == 0) return NULL;

    pthread_mutex_lock(&st->mu);
    size_t idx = st->source < cfg->nsources ? st->source : 0;
    pthread_mutex_unlock(&st->mu);

    // Enough attempts to retry a flaky source and still give every mirror a
    // turn, so a dead primary cannot hide a working mirror behind the retries.
    size_t tries = (size_t)cfg->source_policy.manifest_retries + 1;
    if (cfg->nsources > tries) tries = cfg->nsources;

    for (size_t attempt = 0; attempt < tries; attempt++) {
        if (attempt > 0 && !live_wait(st, RS_LIVE_FETCH_RETRY_DELAY)) return NULL;
        const char *url = cfg->sources[idx];
        err[0] = '\0';
        char *json = st->mgr->dash(url, cfg->manifest_proxy, cfg->manifest_headers,
                                   cfg->downloader, cfg->dl_params,
                                   cfg->force_ipv6, cfg->rotate_proxies, rep_id, want,
                                   cfg->segment_url_params, cfg->inherit_url_params,
                                   err, errlen, &cfg->source_policy);
        if (json) {
            // Stick to whatever answered, and say so when it is not the primary.
            pthread_mutex_lock(&st->mu);
            bool moved = st->source != idx;
            st->source = idx;
            pthread_mutex_unlock(&st->mu);
            if (moved)
                lgf(st, "info", "cdnFailover", url, 0, -1,
                    "source %lu of %lu answered — staying on it",
                    (unsigned long)(idx + 1), (unsigned long)cfg->nsources);
            if (attempt > 0)
                lgf(st, "info", "manifestRetry", url, 0, -1,
                    "%s%smanifest recovered on attempt %lu",
                    rep_id && rep_id[0] ? rep_id : "renditions",
                    rep_id && rep_id[0] ? ": " : ": ", (unsigned long)(attempt + 1));
            return json;
        }
        // Move to the next mirror for the following attempt. With a single
        // source this is a plain retry, which is the case that matters most:
        // a refusal there is usually transient, not a verdict.
        if (cfg->nsources > 1) idx = (idx + 1) % cfg->nsources;
    }
    return NULL;
}

// How wide a manifest window this representation needs on the next read.
//
// The manifest request is anchored at the live edge: it returns the NEWEST
// `want` segments. So `want` has to cover everything the source produced since
// the previous request, and a fixed download_ahead only ever covers
// download_ahead * segment_duration seconds. Whenever a cycle took longer than
// that — a slow origin, large segments, a proxy in the path — every segment
// older than the window was never requested, and the next one to arrive landed
// a few seconds further down the media timeline. That is what put a permanent
// EXT-X-DISCONTINUITY every few segments into the output and left the engine
// publishing well under 1x realtime, so any player drained its buffer and
// stalled no matter how good the bytes were.
//
// Widening the ask is free: `seen` skips anything already held, so the only
// cost of overshooting is a slightly larger manifest response.
//
// NB: the anchor only advances once a window has actually been retrieved (in
// rep_apply_plan). Advancing it here would mean a failed manifest fetch
// silently reset the clock, so the next poll would ask for a window sized to
// that short interval and lose the backlog the failure created — the very hole
// this sizing exists to prevent.
static int rep_window_want(live_rep *rep, const cfg_snap *cfg, double t0) {
    live_stream *st = rep->owner;
    pthread_mutex_lock(&st->mu);
    double anchor = rep->window_anchor;
    double seg_dur = rep->seg_duration > 0 ? rep->seg_duration : 2.0;
    pthread_mutex_unlock(&st->mu);

    // Wall time since the previous request == media the source produced in the
    // meantime. Zero on the first poll, which deliberately starts at the live
    // edge with just download_ahead rather than pulling the whole DVR window.
    double since_last = anchor > 0 ? t0 - anchor : 0;
    int want = rs_live_window_size(cfg->download_ahead, since_last, seg_dur);

    // First poll: take a short run-up at the live edge rather than the whole
    // downloadAhead window. Asking for twenty segments before a single byte has
    // been fetched hands the download threads twenty seconds of backlog on a
    // path that manages roughly one segment a second, so the stream opens
    // already behind and spends its first minute clawing back. Enough to render
    // a playlist and no more; the window widens by itself from the next poll,
    // which is sized off elapsed time. streamlink does the same thing with
    // --hls-live-edge, defaulting to three segments.
    if (anchor <= 0) {
        int start = cfg->playlist_segments > 0 ? cfg->playlist_segments + 2 : 8;
        if (start < 4) start = 4;
        if (want > start) want = start;
    }
    return want;
}

// Queues whatever is new in one representation's slice of a manifest read.
//
// The read itself belongs to the director: one MPD fetch per cycle serves every
// rendition, so the plan is already in hand and the only network traffic here
// is an init segment that genuinely rotated. `want` is this representation's
// own window from rep_window_want — the request was sized for the widest one,
// so the plan may be wider than this rendition asked for.
static void rep_apply_plan(live_rep *rep, const cfg_snap *cfg, const rs_json *plan,
                           double t0, int want) {
    live_stream *st = rep->owner;

    // A window is genuinely in hand now, so this poll becomes the reference
    // point the next one measures its backlog against.
    pthread_mutex_lock(&st->mu);
    rep->window_anchor = t0;
    rep->polls++;
    rep->last_poll = t0;
    double seg_dur = rep->seg_duration > 0 ? rep->seg_duration : 2.0;
    pthread_mutex_unlock(&st->mu);

    unsigned long plan_ts = (unsigned long)rs_json_as_num(rs_json_obj_get(plan, "timescale"), 1);
    const char *init_url = rs_json_obj_str(plan, "initUrl", "");
    const rs_json *segs = rs_json_obj_get(plan, "segments");
    size_t total = rs_json_arr_len(segs);

    // Narrow the shared window back to this rendition's own ask. Without it a
    // rendition on its first poll would inherit whatever the widest one needed
    // and open with exactly the backlog the clamp in rep_window_want exists to
    // avoid. Indices stay absolute: the stale sweep below still has to see the
    // trimmed-off entries, which are every bit as advertised as the rest.
    size_t skip = (want > 0 && total > (size_t)want) ? total - (size_t)want : 0;

    lgf(st, "info", "manifest", cfg->mpd_url, 0, -1,
        "%s: %lu segments in the manifest window, %lu of them mine (%.2fs)", rep->rep_id,
        (unsigned long)total, (unsigned long)(total - skip), now_seconds() - t0);

    // The init segment is fetched once, and again only if the source genuinely
    // rotates it — compared by stable identity, so a re-tokenized URL for the
    // same init does not trigger a pointless refetch every poll.
    //
    // During a key rotation the window holds segments under the outgoing init
    // too, each with its own KID. Learn those first (once each); the newest
    // init is installed last, so it is the one served to players — the
    // patched inits differ only in the KID they no longer carry.
    for (size_t i = skip; i < total; i++) {
        const char *si = rs_json_obj_str(rs_json_arr_at(segs, i), "initUrl", "");
        if (!si[0] || !strcmp(si, init_url)) continue;
        char sk[288];
        stable_key(si, -1, sk, sizeof(sk));
        pthread_mutex_lock(&st->mu);
        bool known = init_tab_kid_locked(rep, sk, NULL) != NULL;
        pthread_mutex_unlock(&st->mu);
        if (!known) rep_load_init(rep, si, cfg, plan_ts, false);
        if (live_stopping(st)) return;
    }
    char init_key[288];
    stable_key(init_url, -1, init_key, sizeof(init_key));
    bool need_init;
    pthread_mutex_lock(&st->mu);
    need_init = init_url[0] && (!rep->init_key || strcmp(rep->init_key, init_key) != 0);
    pthread_mutex_unlock(&st->mu);
    if (need_init) rep_load_init(rep, init_url, cfg, plan_ts, true);
    if (live_stopping(st)) return;

    // Collect the segments this poll has not already served, in timeline order.
    typedef struct { const char *url; long long tv; double dur; char idkey[288]; char kid[33]; rs_cenc_track enc; } cand;
    cand *found = (cand *)calloc(total ? total : 1, sizeof(cand));
    if (!found) return;
    size_t n = 0;
    unsigned long refreshed = 0;
    // Which manifest entries correspond to something already queued, so the
    // sweep below can tell "still offered by the origin" from "gone".
    bool *still_advertised = (bool *)calloc(total ? total : 1, sizeof(bool));
    if (!still_advertised) { free(found); return; }
    pthread_mutex_lock(&st->mu);
    for (size_t i = skip; i < total; i++) {
        const rs_json *sg = rs_json_arr_at(segs, i);
        const char *u = rs_json_obj_str(sg, "url", "");
        if (!u[0]) continue;
        long long tv = (long long)rs_json_as_num(rs_json_obj_get(sg, "time"), -1);
        char idkey[288];
        stable_key(u, tv, idkey, sizeof(idkey));
        if (seen_has(&rep->seen, idkey)) continue;
        // Already queued? Then this is not new — but the URL almost certainly
        // is. Claro (and every CDN like it) signs each segment URL with a
        // short-lived token; the ones in this manifest are valid for about a
        // minute. Freezing the URL at queue time and fetching it later meant
        // requesting links that had expired 37-81 seconds earlier, which the
        // CDN does not refuse cleanly — it just never answers, so the fetch
        // burned its whole timeout and blocked everything behind it. Take the
        // fresh URL every poll for anything whose bytes are not already in
        // hand. FETCHING is safe too: the request owns a private URL copy, and
        // a retry will snapshot this replacement.
        pend_item *queued_already = pend_find_locked(rep, idkey);
        if (queued_already) {
            if ((queued_already->state == PEND_WAITING ||
                 queued_already->state == PEND_FETCHING) &&
                strcmp(queued_already->url, u) != 0) {
                free(queued_already->url);
                queued_already->url = rs_strdup(u);
                refreshed++;
            }
            still_advertised[i] = true;
            continue;
        }
        if (tv >= 0) {
            // A stale manifest from a rotating proxy might return segments from the past.
            // If they jump backward by a small amount, ignore them so the timeline stays clean.
            if (rep->highest_time_val >= 0 && tv < rep->highest_time_val) {
                // If it jumped backward by an absurd amount (e.g. > 1 day), it's probably
                // an origin reboot rather than a stale proxy, so we let it through.
                // Otherwise, skip it.
                long long diff = rep->highest_time_val - tv;
                // Timescales are usually around 90000 or 10000000. 10^12 handles large timescales.
                if (diff < 1000000000000LL) continue;
            }
            if (tv > rep->highest_time_val) rep->highest_time_val = tv;
        }
        found[n].url = u;
        found[n].tv = tv;
        found[n].dur = rs_json_as_num(rs_json_obj_get(sg, "duration"), 0);
        // The KID of the init this segment is under (its own MAP, else the
        // plan's), so it keeps that key after the playlist moves on.
        const char *si = rs_json_obj_str(sg, "initUrl", "");
        if (!si[0]) si = init_url;
        found[n].kid[0] = '\0';
        memset(&found[n].enc, 0, sizeof(found[n].enc));
        if (si[0]) {
            char sk[288];
            stable_key(si, -1, sk, sizeof(sk));
            const char *kid = init_tab_kid_locked(rep, sk, &found[n].enc);
            if (kid) snprintf(found[n].kid, sizeof(found[n].kid), "%s", kid);
        }
        memcpy(found[n].idkey, idkey, sizeof(idkey));
        n++;
    }

    // How far behind the live edge this representation is allowed to work.
    // downloadAhead already means "how many segments to keep fetched ahead of
    // the advertised playlist", so it is the right knob: the queue may hold
    // that much and no more.
    size_t depth = (size_t)(cfg->download_ahead > 0 ? cfg->download_ahead : 8);
    if (depth < 4) depth = 4;
    if (depth > rep->pend_cap) depth = rep->pend_cap;

    // THE catch-up rule. If more is new than there is room for, the engine is
    // behind, and the one thing it must not do is try to fetch its way out:
    // asking for a bigger window next time is what turned a slow minute into a
    // spiral that never converged (a 139s poll asking for 60 segments, taking
    // 135s, asking for 60 again). Drop the OLDEST and keep the newest, so the
    // next thing published is at the live edge.
    //
    // This is what both reference implementations do — streamlink's
    // valid_segment() simply ignores anything below its cursor and logs a
    // sequence gap; N_m3u8DL-RE only ever takes what is in the current window.
    // The dropped segments are marked seen so the engine never comes back for
    // them, and the tfdt jump they leave behind surfaces honestly as an
    // EXT-X-DISCONTINUITY rather than as silent corruption.
    // Anything still WAITING that the origin no longer advertises is
    // unreachable, so drop it now. An item already FETCHING is different: its
    // worker owns a private URL and may still complete even after the manifest
    // slides. Cancelling it here caused slow requests to be killed just before
    // completion and turned ordinary lag into a permanent discontinuity. The
    // request timeout and the writer's head-of-line rule already bound it.
    size_t stale = 0;
    if (total > 0) {
        for (size_t i = 0; i < rep->pend_count;) {
            pend_item *it = pend_at_locked(rep, i);
            bool advertised = false;
            for (size_t j = 0; j < total && !advertised; j++)
                if (still_advertised[j]) {
                    const rs_json *sg = rs_json_arr_at(segs, j);
                    const char *u = rs_json_obj_str(sg, "url", "");
                    long long tv = (long long)rs_json_as_num(rs_json_obj_get(sg, "time"), -1);
                    char k[288];
                    stable_key(u, tv, k, sizeof(k));
                    if (strcmp(k, it->idkey) == 0) advertised = true;
                }
            if (!advertised) {
                if (it->state == PEND_WAITING) {
                    seen_add(&rep->seen, it->idkey);
                    pend_item_dispose(it);
                    for (size_t m = i + 1; m < rep->pend_count; m++)
                        *pend_at_locked(rep, m - 1) = *pend_at_locked(rep, m);
                    rep->pend_count--;
                    stale++;
                    continue;
                }
            }
            i++;
        }
    }

    size_t inflight = 0;
    for (size_t i = 0; i < rep->pend_count; i++)
        if (pend_at_locked(rep, i)->state != PEND_WAITING) inflight++;
    int evict_n = 0, drop_n = 0;
    rs_live_catch_up_plan((int)depth, (int)inflight, (int)(rep->pend_count - inflight), (int)n,
                          &evict_n, &drop_n);
    size_t evicted = pend_evict_waiting_locked(rep, (size_t)(evict_n > 0 ? evict_n : 0));
    size_t dropped = (size_t)(drop_n > 0 ? drop_n : 0);
    if (dropped > n) dropped = n;
    // Everything discarded is marked seen, so the engine never comes back for
    // it — the point is to be at the live edge, not to retry history.
    for (size_t i = 0; i < dropped; i++) seen_add(&rep->seen, found[i].idkey);
    rep->skipped += (long long)(dropped + evicted + stale);
    unsigned long queued = 0;
    for (size_t i = dropped; i < n; i++) {
        // Deliberately NOT marked seen here. A queued segment has to stay
        // visible to later polls so its signed URL can be refreshed; the writer
        // marks it seen at the moment it leaves the queue, under the same lock,
        // so it is never both un-queued and un-seen.
        pend_push_locked(rep, found[i].url, found[i].idkey, found[i].tv, found[i].dur, plan_ts,
                         found[i].kid, &found[i].enc);
        queued++;
    }
    size_t queue_depth = rep->pend_count;
    pend_counts queue = pend_counts_locked(rep);
    int stream_active = st->active_downloads;
    int stream_budget = dl_limit_locked(st);
    if (queued || evicted || stale) pthread_cond_broadcast(&st->cv);
    pthread_mutex_unlock(&st->mu);
    free(found);
    free(still_advertised);

    if (dropped || evicted || stale)
        lgf(st, "error", "liveEdgeSkip", NULL, 0, -1,
            "%s: skipped %lu segments (%.1fs) to stay at the live edge — %lu never queued, "
            "%lu evicted from a full queue, %lu dropped out of the source's window. Queue is "
            "%lu/%lu deep. This rendition is arriving slower than it plays; a smaller "
            "downloadAhead keeps the delay down, a lower bitrate is the real fix",
            rep->rep_id, (unsigned long)(dropped + evicted + stale),
            (double)(dropped + evicted + stale) * seg_dur,
            (unsigned long)dropped, (unsigned long)evicted, (unsigned long)stale,
            (unsigned long)queue_depth, (unsigned long)depth);

    if (queued == 0 && dropped == 0 && evicted == 0 && stale == 0) {
        lgf(st, "info", "pollIdle", NULL, 0, -1, "%s: no new segments this poll", rep->rep_id);
        return;
    }
    lgf(st, "info", "pollQueued", NULL, 0, -1,
        "%s: queued %lu segments, refreshed %lu signed URLs; pending %lu/%lu "
        "(%lu fetching, %lu waiting, %lu ready, %lu failed), stream requests %d/%d in %.2fs",
        rep->rep_id, queued, refreshed, (unsigned long)queue_depth, (unsigned long)depth,
        (unsigned long)queue.fetching, (unsigned long)queue.waiting,
        (unsigned long)queue.ready, (unsigned long)queue.failed,
        stream_active, stream_budget, now_seconds() - t0);
}

// --- the writer -------------------------------------------------------------

// Commits one downloaded segment: decrypt, read where it sits on the media
// timeline, decide whether it continues the previous one, and append. Runs on
// the writer thread only, strictly in queue order, so none of this depends on
// the order the network happened to deliver things in.
//
// Takes ownership of it->data.
static void commit_one(live_rep *rep, const cfg_snap *cfg, pend_item *it,
                       double seg_dur, size_t *failed, size_t *added,
                       long long *added_bytes, double *added_seconds,
                       bool *prev_failed) {
    live_stream *st = rep->owner;

    if (it->state == PEND_FAILED) {
        (*failed)++;
        *prev_failed = true;
        // A single miss at the live edge is routine — the origin may simply
        // never produce this one. The window slides past it.
        if (it->attempts > 0)
            lgf(st, "error", "downloadSegment", it->url, 0, -1,
                "%s: gave up after %d attempt%s: %s", rep->rep_id, it->attempts,
                it->attempts == 1 ? "" : "s", it->err);
        else
            lgf(st, "error", "downloadSegment", it->url, 0, -1,
                "%s: %s", rep->rep_id, it->err);
        return;
    }

    pthread_mutex_lock(&st->mu);
    bool have_key = rep->have_key;
    rs_cenc_track enc = rep->enc;
    uint8_t key[16];
    if (have_key) memcpy(key, rep->key, 16);
    uint32_t ts = rep->timescale;
    pthread_mutex_unlock(&st->mu);
    // A segment that knows its init's KID uses that key, not whichever init
    // the rendition holds now: across a key rotation the two differ.
    if (it->kid[0]) {
        have_key = key_lookup(cfg->keys, it->kid, key);
        if (it->enc.scheme[0] || it->enc.iv_size || it->enc.constant_iv_size) enc = it->enc;
    }

    uint8_t *data = it->data;
    size_t len = it->len;
    it->data = NULL;  // ownership moves here
    if (have_key) {
        size_t out_len = 0;
        uint8_t *clear = rs_cenc_decrypt_segment_track(data, len, &out_len, key, &enc);
        if (clear) { free(data); data = clear; len = out_len; }
        else lgf(st, "error", "decryptSegment", it->url, 0, -1,
                 "%s: %s decrypt failed, serving as-is", rep->rep_id, enc.scheme[0] ? enc.scheme : "cenc");
    }

    // Lip-sync offset, audio track only — the same knob the panel's
    // applies to whichever worker owns the audio representation.
    if (cfg->audio_delay_ms != 0 && ts > 0 && strcmp(rep->kind, "audio") == 0) {
        int64_t delta = (int64_t)cfg->audio_delay_ms * (int64_t)ts / 1000;
        size_t out_len = 0;
        uint8_t *shifted = rs_audio_shift_segment(data, len, delta, &out_len);
        if (shifted) { free(data); data = shifted; len = out_len; }
    }

    // tfdt baseMediaDecodeTime: where this segment actually starts on the
    // media timeline. A missing box reads back as 0, which is
    // indistinguishable from a genuine zero start, so 0 is treated as
    // "unknown" throughout — timeline_gap then reports no jump
    // rather than reporting a jump. Missing one real splice is recoverable;
    // a spurious EXT-X-DISCONTINUITY on every segment is not.
    uint64_t start = rs_audio_base_decode_time(data, len);
    bool have_start = start != 0;

    // Timed text becomes WebVTT here, once, rather than on every
    // request: TTML — plain or wrapped in stpp fMP4 — is legal to hand
    // an HLS player directly but only Safari and recent hls.js render
    // it, while every player made this century reads WebVTT. The cues
    // have to be anchored to the media timeline, so the segment's own
    // start comes from its tfdt where there is one and from the
    // manifest's $Time$ otherwise (a bare TTML or .vtt segment has no
    // fMP4 boxes to read a tfdt out of).
    if (strcmp(rep->kind, "text") == 0) {
        double sstart = -1;
        if (have_start && ts > 0) sstart = (double)start / (double)ts;
        else if (it->time_val >= 0 && it->plan_ts > 0)
            sstart = (double)it->time_val / (double)it->plan_ts;
        char *vtt = rs_ttml_to_webvtt(data, len, sstart, it->duration > 0 ? it->duration : 2.0);
        if (vtt) {
            free(data);
            data = (uint8_t *)vtt;
            len = strlen(vtt);
        } else {
            // Not timed text we recognise. Serving the original bytes
            // under a .vtt name would only give the player something it
            // cannot parse, so drop the segment and say so.
            lgf(st, "error", "subtitleConvert", it->url, 0, (long long)len,
                "%s: segment is not TTML or WebVTT — skipped", rep->rep_id);
            free(data);
            (*failed)++;
            return;
        }
    }

    pthread_mutex_lock(&st->mu);
    st->last_media_progress = now_seconds();
    bool was_disc = false;
    double gap = 0;
    rep_append_locked(rep, cfg, it->url, data, len,
                      it->duration > 0 ? it->duration : 2.0, start, have_start);
    if (rep->nsegs > 0) {
        was_disc = rep->segs[rep->nsegs - 1].disc;
        gap = rep->segs[rep->nsegs - 1].disc_gap;
    }
    // Only a forward jump means missing content. A backward one is the
    // source rewinding its own timeline, which loses us nothing.
    if (was_disc && gap > 0 && seg_dur > 0)
        rep->skipped += (long long)(gap / seg_dur + 0.5);
    pthread_mutex_unlock(&st->mu);

    (*added)++;
    *added_bytes += (long long)len;
    *added_seconds += it->duration > 0 ? it->duration : 2.0;
    if (it->attempts > 1)
        lgf(st, "info", "downloadSegment", it->url, 200, (long long)len,
            "%s: %.3fs media in %.1fs (%.0f KB/s), recovered on attempt %d",
            rep->rep_id, it->duration, it->fetch_seconds,
            it->fetch_seconds > 0 ? (double)len / it->fetch_seconds / 1024.0 : 0.0, it->attempts);
    else
        lgf(st, "info", "downloadSegment", it->url, 200, (long long)len,
            "%s: %.3fs media in %.1fs (%.0f KB/s)%s", rep->rep_id, it->duration,
            it->fetch_seconds,
            it->fetch_seconds > 0 ? (double)len / it->fetch_seconds / 1024.0 : 0.0,
            was_disc ? " — discontinuity" : "");
    // Say which kind of break this is. A forward jump of a whole number of
    // segments after a failed download is content we lost; anything else is
    // the source splicing its own timeline. They look identical in the
    // playlist, so without this the log cannot tell you which you have.
    if (was_disc)
        lgf(st, *prev_failed ? "error" : "info", "discontinuity", it->url, 0, -1,
            "%s: media timeline jumped %+.3fs (~%.1f segments)%s", rep->rep_id, gap,
            seg_dur > 0 ? gap / seg_dur : 0,
            *prev_failed ? " — after a failed download, so this is content we dropped"
                         : " — no download failed, so the source spliced");
    *prev_failed = false;
}

// Drains the pending queue in order and publishes. One per representation.
// Whether the head of the queue is a downloaded segment whose key has not
// arrived yet (a key rotation in progress). It stays at the head — publishing
// it encrypted would show a broken picture — while the request is repeated;
// past RS_LIVE_KEY_WAIT the engine stops with wrongKeys and the restart
// licenses the key instead. Caller holds st->mu.
static bool head_waits_for_key_locked(live_stream *st, live_rep *rep) {
    if (rep->pend_count == 0) return false;
    pend_item *head = pend_at_locked(rep, 0);
    if (head->state != PEND_READY || !head->kid[0]) return false;
    uint8_t probe[16];
    if (key_lookup(st->keys, head->kid, probe)) return false;
    size_t slot = RS_LIVE_KEY_WAITS;
    for (size_t i = 0; i < RS_LIVE_KEY_WAITS; i++)
        if (!strcmp(st->key_wait[i].kid, head->kid)) slot = i;
    // Never asked (no handler): the init's mismatch already stopped the stream.
    if (slot == RS_LIVE_KEY_WAITS) return request_key_locked(st, head->kid);
    if (now_seconds() - st->key_wait[slot].since <= RS_LIVE_KEY_WAIT) {
        request_key_locked(st, head->kid);
        return true;
    }
    if (!st->key_wait[slot].gave_up) {
        st->key_wait[slot].gave_up = true;
        lgf(st, "error", "wrongKeys", head->url, 0, -1,
            "Wrong decryption keys: %s is encrypted under KID %s, and no key for it arrived within %.0fs",
            rep->rep_id, head->kid, RS_LIVE_KEY_WAIT);
        st->terminal = 1;
        pthread_cond_broadcast(&st->cv);
    }
    return true;
}

static void *writer_main(void *arg) {
    live_rep *rep = (live_rep *)arg;
    live_stream *st = rep->owner;
    restream_log_set_stream(st->id);  // file this thread's HTTP debug lines under the stream

    // Throughput accounting over a reporting window, not over a poll: the
    // number that decides whether playback survives is media published per
    // second of wall clock, and now that publishing is not tied to polling
    // there is no poll to measure it against.
    double report_anchor = now_seconds();
    // Whether the segment committed immediately before this one failed — the
    // only thing that distinguishes "we dropped content" from "the source
    // spliced" when the timeline jumps.
    bool prev_failed = false;
    size_t added = 0, failed = 0;
    long long added_bytes = 0;
    double added_seconds = 0;
    // A second, longer accumulator, used only to decide whether the stream is
    // genuinely falling behind. See RS_LIVE_SUSTAIN_INTERVAL.
    double sustain_anchor = report_anchor;
    double sustain_seconds = 0;
    rs_live_lag_state lag_state = {0};
    long long last_sustain_skipped = 0;

    for (;;) {
        pthread_mutex_lock(&st->mu);
        for (;;) {
            if (st->stop) { pthread_mutex_unlock(&st->mu); return NULL; }
            if (rep->pend_count > 0) {
                pend_state hs = pend_at_locked(rep, 0)->state;
                if (hs == PEND_FAILED) break;
                if (hs == PEND_READY && !head_waits_for_key_locked(st, rep)) break;
            } else if (rep->poller_done) {
                pthread_mutex_unlock(&st->mu);
                return NULL;
            }
            // A timed wait, so the report below still goes out on a stream that
            // has gone quiet — silence is exactly when it matters.
            struct timespec ts_deadline;
            clock_gettime(CLOCK_REALTIME, &ts_deadline);
            ts_deadline.tv_sec += 1;
            pthread_cond_timedwait(&st->cv, &st->mu, &ts_deadline);
            if (now_seconds() - report_anchor >= RS_LIVE_REPORT_INTERVAL) break;
            // A head still being fetched with other work queued behind it is
            // what the head-of-line rule below judges. Leaving this loop only
            // on the report interval meant that rule ran once every 5 s, so a
            // request it should have cancelled at 5 s was cancelled at 10.
            if (rep->pend_count > 1 && pend_at_locked(rep, 0)->state == PEND_FETCHING) break;
        }

        double seg_dur = rep->seg_duration > 0 ? rep->seg_duration : 2.0;

        // Head-of-line rule. If the head has been silent far longer than the
        // segment is worth, and there is finished work stuck behind it, give up
        // on it and let the rest through. A slow request that is still receiving
        // bytes remains governed by the whole-request timeout instead.
        // Re-stamping the generation makes this safe: the download thread that
        // still owns this slot will
        // find its stamp no longer matches and drop its result instead of
        // writing it into whatever occupies the slot by then.
        bool abandoned = false;
        if (rep->pend_count > 1) {
            pend_item *head = pend_at_locked(rep, 0);
            double stall = seg_dur * RS_LIVE_HEAD_STALL_FACTOR;
            if (stall < RS_LIVE_HEAD_STALL_MIN) stall = RS_LIVE_HEAD_STALL_MIN;
            bool ready_behind = false;
            for (size_t i = 1; i < rep->pend_count && !ready_behind; i++)
                if (pend_at_locked(rep, i)->state == PEND_READY) ready_behind = true;
            double now = now_seconds();
            double waited = head->started > 0 ? now - head->started : 0;
            double last_activity = head->last_progress > head->started
                                       ? head->last_progress : head->started;
            double silent = last_activity > 0 ? now - last_activity : waited;
            // Normally we only give up on the head once something behind it is
            // finished — that is the proof it is the head, not the path, that
            // is the problem. But when every thread is stuck on unanswerable
            // requests nothing ever becomes ready, so there is a second, looser
            // bound: past a few times the stall threshold the segment is too
            // old to be worth having whatever the rest of the queue is doing.
            double quick = seg_dur * RS_LIVE_HEAD_QUICK_FACTOR;
            if (quick < RS_LIVE_HEAD_QUICK_MIN) quick = RS_LIVE_HEAD_QUICK_MIN;
            if (quick > stall) quick = stall;
            // With nothing finished behind it there is no proof the path is
            // fine, so the head gets twice as long — but not the 36 s it used
            // to: N_m3u8DL-RE cuts a live segment after two segment lengths
            // without data, unconditionally, and retries.
            bool overdue = ready_behind
                               ? waited > quick && silent > quick
                               : waited > quick * 2.0 && silent > quick * 2.0;
            if (head->state == PEND_FETCHING && overdue && head->started > 0) {
                if (head->attempts < RS_LIVE_FETCH_TRIES) {
                    // Abort only this request. The worker keeps ownership of
                    // the segment and its next attempt takes the URL refreshed
                    // by the newest MPD poll.
                    head->request_gen++;
                    head->started = now_seconds();
                } else {
                    head->gen = ++rep->pend_gen;
                    head->state = PEND_FAILED;
                    snprintf(head->err, sizeof(head->err),
                             ready_behind
                                 ? "abandoned after %.1fs — it was holding up segments already downloaded"
                                 : "abandoned after %.1fs — no answer, and the whole queue is behind it",
                             waited);
                    abandoned = true;
                }
            }
        }

        pend_item item;
        bool have_item = false;
        if (rep->pend_count > 0) {
            pend_state hs = pend_at_locked(rep, 0)->state;
            if (hs == PEND_FAILED || (hs == PEND_READY && !head_waits_for_key_locked(st, rep))) {
                item = *pend_at_locked(rep, 0);
                // Seen at the moment it leaves the queue, under the same lock
                // that removes it: the poller refreshes the URL of anything
                // still queued, so an item must be either in the queue or in
                // the seen set at every instant, never in neither.
                seen_add(&rep->seen, item.idkey);
                memset(pend_at_locked(rep, 0), 0, sizeof(pend_item));
                rep->pend_head = (rep->pend_head + 1) % rep->pend_cap;
                rep->pend_count--;
                have_item = true;
            }
        }

        cfg_snap cfg;
        cfg_snapshot_locked(st, &cfg);
        pthread_mutex_unlock(&st->mu);
        // A slot came free, so the poller may have room it did not have before.
        if (have_item) pthread_cond_broadcast(&st->cv);

        if (have_item) {
            if (abandoned)
                lgf(st, "error", "headOfLine", item.url, 0, -1,
                    "%s: %s", rep->rep_id, item.err);
            commit_one(rep, &cfg, &item, seg_dur, &failed, &added, &added_bytes,
                       &added_seconds, &prev_failed);
            free(item.url);
            free(item.data);

            // Re-render straight away so the next playlist request is served
            // from memory with this segment already in it.
            pthread_mutex_lock(&st->mu);
            size_t before = rep->nsegs;
            rep_prune_locked(rep, cfg.keep_segments);
            rep->pruned_total += before - rep->nsegs;
            char *rendered = rep_render_locked(rep, &cfg);
            bool first = false;
            if (rendered) {
                free(rep->playlist);
                rep->playlist = rendered;
                first = !rep->ready;
                rep->ready = true;
                pthread_cond_broadcast(&st->cv);
            }
            pthread_mutex_unlock(&st->mu);
            if (first)
                lgf(st, "info", "playlistReady", NULL, 0, -1,
                    "%s: first media playlist is ready", rep->rep_id);
        } else {
            // The timed wait above wakes once a second even when the origin is
            // quiet. Finish a partial 10-second group when its wall-clock
            // budget expires, and advance a delayed playlist from the already-
            // downloaded queue during a short manifest/proxy outage.
            pthread_mutex_lock(&st->mu);
            bool finished_partial = false;
            if (rep->nsegs > 0) {
                live_seg *tail = &rep->segs[rep->nsegs - 1];
                int target = cfg.hls_segment_seconds > 0 ? cfg.hls_segment_seconds : 10;
                if (!tail->complete && now_seconds() - tail->opened_at >= (double)target) {
                    rep_finish_last_locked(rep, &cfg);
                    finished_partial = true;
                }
            }
            char *rendered = (finished_partial || cfg.playback_delay_seconds > 0)
                                 ? rep_render_locked(rep, &cfg) : NULL;
            bool first = false;
            if (rendered) {
                free(rep->playlist);
                rep->playlist = rendered;
                first = !rep->ready;
                rep->ready = true;
                pthread_cond_broadcast(&st->cv);
            }
            pthread_mutex_unlock(&st->mu);
            if (first)
                lgf(st, "info", "playlistReady", NULL, 0, -1,
                    "%s: buffered media playlist is ready", rep->rep_id);
        }

        double elapsed = now_seconds() - report_anchor;
        if (elapsed >= RS_LIVE_REPORT_INTERVAL) {
            pthread_mutex_lock(&st->mu);
            size_t held = rep->nsegs, held_bytes = rep->bytes;
            pend_counts queue = pend_counts_locked(rep);
            size_t pending = rep->pend_count;
            size_t pruned = rep->pruned_total;
            rep->pruned_total = 0;
            long long skipped = rep->skipped;
            bool started = rep->ready;
            bool static_complete = st->static_complete;
            double seg_duration = rep->seg_duration > 0 ? rep->seg_duration : 2.0;
            int stream_active = st->active_downloads;
            int stream_budget = dl_limit_locked(st);
            pthread_mutex_unlock(&st->mu);

            // Media published per second of wall clock. This is THE number for
            // whether the engine is keeping up: sustained below 1.0 means the
            // output window grows shorter than real time, so every player
            // drains its buffer and stalls regardless of how correct the
            // segments are.
            double realtime = elapsed > 0 ? added_seconds / elapsed : 0;
            // One 5s window holds two or three 2s segments, so a single report
            // swings 0.8x/1.2x on a source that is exactly on time; smooth it.
            // Only once the rep is playing: the startup fill is a burst.
            if (started) {
                pthread_mutex_lock(&st->mu);
                rep->rt = rep->rt_at > 0 ? 0.75 * rep->rt + 0.25 * realtime : realtime;
                rep->rt_at = now_seconds();
                pthread_mutex_unlock(&st->mu);
            }
            lgf(st, "info", "pollDone", NULL, 0, added_bytes,
                "%s: +%lu segments (%.1fs media) %.2fx realtime, %lu downloads failed; "
                "pending %lu (%lu fetching, %lu waiting, %lu ready, %lu failed), "
                "stream requests %d/%d, %lu pruned, %lu held (%.1f MB) in %.2fs",
                rep->rep_id, (unsigned long)added, added_seconds, realtime,
                (unsigned long)failed, (unsigned long)pending,
                (unsigned long)queue.fetching, (unsigned long)queue.waiting,
                (unsigned long)queue.ready, (unsigned long)queue.failed,
                stream_active, stream_budget, (unsigned long)pruned,
                (unsigned long)held, (double)held_bytes / (1024.0 * 1024.0), elapsed);

            sustain_seconds += added_seconds;
            double sustained = now_seconds() - sustain_anchor;
            if (sustained >= RS_LIVE_SUSTAIN_INTERVAL) {
                double srt = sustained > 0 ? sustain_seconds / sustained : 0;
                long long newly_skipped = skipped > last_sustain_skipped
                                             ? skipped - last_sustain_skipped : 0;
                // A finished static manifest has nothing left to publish.
                int lag = rs_live_lag_level(started && !static_complete, sustain_seconds, sustained,
                                            seg_duration, newly_skipped, &lag_state);

                // Burst-published sources routinely have one quiet 30-60s
                // interval followed by a >1x catch-up burst. Treat the first
                // low window as a diagnostic unless it lost new media. It only
                // becomes an error when loss is observed or two full windows
                // agree that the deficit is persistent.
                if (lag == 2) {
                    if (newly_skipped > 0)
                        lgf(st, "error", "fallingBehind", NULL, 0, -1,
                            "%s: publishing %.2fx realtime (%.1fs of media in %.1fs) — the "
                            "advertised window will shrink and players will stall; %lld segments "
                            "skipped so far, %lld newly skipped in this window",
                            rep->rep_id, srt, sustain_seconds, sustained, skipped, newly_skipped);
                    else
                        lgf(st, "error", "fallingBehind", NULL, 0, -1,
                            "%s: publishing %.2fx realtime (%.1fs of media in %.1fs) for %d "
                            "consecutive windows — the advertised window will shrink and players "
                            "will stall; no new loss yet, %lld segments skipped previously",
                            rep->rep_id, srt, sustain_seconds, sustained, lag_state.slow_windows,
                            skipped);
                }
                else if (lag == 1)
                    lgf(st, "info", "lagWatch", NULL, 0, -1,
                        "%s: one low-throughput window at %.2fx (%.1fs media in %.1fs), "
                        "but no new segments were skipped — waiting for another window before "
                        "calling it falling behind",
                        rep->rep_id, srt, sustain_seconds, sustained);
                last_sustain_skipped = skipped;
                sustain_anchor = now_seconds();
                sustain_seconds = 0;
            }

            report_anchor = now_seconds();
            added = failed = 0;
            added_bytes = 0;
            added_seconds = 0;
        }
        cfg_snap_dispose(&cfg);
    }
}

// --- 5. playlist rendering --------------------------------------------------

// Renders this representation's media playlist. Caller holds st->mu.
//
// The port of LiveMPDToM3U8.writePlaylist: a window of `playlist_segments`
// ending `hold_back` segments before the newest one on disk, a media sequence
// that advances by exactly one per segment, and a discontinuity sequence that
// accounts for every break that has already scrolled out of the window.
static char *rep_render_locked(live_rep *rep, const cfg_snap *cfg) {
    if (rep->nsegs == 0) return NULL;

    // A configured playout buffer releases committed segments by wall clock.
    // This is deliberately separate from the ordinary live-edge hold-back:
    // the latter keeps players away from the edge, while the former is future
    // media that can continue to be exposed during a short upstream outage.
    // The newest entry may still be accumulating short source fragments. Its
    // bytes and EXTINF are mutable until the target duration is reached, so it
    // must never be advertised or handed to a player early.
    long long complete = 0;
    while (complete < (long long)rep->nsegs && rep->segs[complete].complete) complete++;
    long long released = complete;
    if (cfg->playback_delay_seconds > 0) {
        double now = now_seconds();
        released = 0;
        while (released < complete && rep->segs[released].release_at <= now)
            released++;
    }
    // With a clocked cushion, the first finished segment is already safely
    // behind live and can be advertised immediately; waiting for three full
    // ten-second groups on top of the cushion made Start look like a failure.
    int startup_segments = rep->owner->static_complete || cfg->dont_wait_for_full_playlist || cfg->playback_delay_seconds > 0
                               ? 1 : (cfg->playlist_segments < 3 ? cfg->playlist_segments : 3);
    if (released < startup_segments) return NULL;

    // Live-edge hold-back: end the advertised window this many segments before
    // the newest one we hold, so the player always has that many segments
    // already downloaded and queued ahead of the playlist end and cannot drain
    // to the true edge and stall.
    // downloadAhead's historical hold-back is the legacy minimum-latency
    // behaviour. A clocked buffer already defines the live-edge distance, so
    // stacking both would turn a requested 30 seconds into roughly 60.
    int base_hold = (cfg->playback_delay_seconds > 0 || cfg->hls_segment_seconds > 1)
                        ? 0 : cfg->download_ahead - cfg->playlist_segments;
    if (base_hold < 0) base_hold = 0;
    long long hold = base_hold;
    // Never hold back so far that a full window is not available yet (startup).
    int window_count = released < cfg->playlist_segments ? (int)released : cfg->playlist_segments;
    long long slack = released - window_count;
    if (hold > slack) hold = slack;
    if (hold < 0) hold = 0;

    long long window_end = released - hold;
    if (window_end < 1) window_end = released;
    long long window_start = window_end - window_count;
    if (window_start < 0) window_start = 0;

    double maxdur = 0;
    for (long long i = window_start; i < window_end; i++)
        if (rep->segs[i].duration > maxdur) maxdur = rep->segs[i].duration;
    int target = (int)(maxdur + 0.999);
    if (target < 1) target = 1;

    // Every break that isn't rendered as an inline tag still has to be folded
    // into the count: the ones that fell off the queue entirely, the ones
    // still held but behind the window's first segment, and — this has to be
    // "<=", not "<" — window_start's own break. A break landing exactly on
    // window_start gets no tag (see the loop below: meaningless on the first
    // segment) and used to get skipped here too, so it vanished from this
    // poll's playlist entirely, only to reappear a poll later once that
    // segment scrolled one further back and the "<" finally included it. A
    // client that reloads across that boundary sees the same segment's
    // discontinuity generation change retroactively and (rightly) treats the
    // two playlists as inconsistent — hls.js calls this a "discontinuity
    // sequence mismatch" and stops loading rather than risk misaligning A/V.
    long long disc_seq = rep->dropped_disc;
    for (long long i = 0; i <= window_start; i++)
        if (rep->segs[i].disc) disc_seq++;

    sbuf b;
    sb_init(&b);
    sb_add(&b, "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-INDEPENDENT-SEGMENTS\n");
    sb_addf(&b, "#EXT-X-TARGETDURATION:%d\n", target);
    // Advances by exactly one per segment (RFC 8216 4.3.3.2) because it is the
    // append counter, not anything derived from the manifest's $Time$.
    sb_addf(&b, "#EXT-X-MEDIA-SEQUENCE:%lld\n", rep->segs[window_start].seq);
    if (disc_seq > 0) sb_addf(&b, "#EXT-X-DISCONTINUITY-SEQUENCE:%lld\n", disc_seq);

    // Opaque URLs: "<repIndex>_<sequence>.m4s", resolved against this queue.
    //
    // These used to embed the upstream URL as ?u=<encoded>, which handed every
    // viewer the origin address complete with its session token — anyone with
    // the playlist could fetch from the CDN directly and skip the restream. The
    // segment is already downloaded and decrypted in memory by the time it is
    // advertised, so the playlist has no reason to name where it came from.
    //
    // The filename still ends in a real media extension because ffmpeg's HLS
    // demuxer rejects any segment URL whose extension is not on its allow-list.
    //
    // A subtitle rendition is the exception: its segments left the worker as
    // WebVTT documents, which are self-contained text with no initialization
    // segment to map. Advertising the source's stpp init here would hand the
    // player an fMP4 header for a track it is about to receive as text.
    bool is_text = rep->kind && strcmp(rep->kind, "text") == 0;
    const char *ext = is_text ? "vtt" : "m4s";
    if (!is_text && rep->init_data && rep->init_len) {
        sb_addf(&b, "#EXT-X-MAP:URI=\"/restream/%s/%d_init.mp4\"\n",
                rep->owner->id, rep->index);
    }
    for (long long i = window_start; i < window_end; i++) {
        live_seg *s = &rep->segs[i];
        // The tag marks a break *between* two segments, so it is meaningless on
        // the first one in the window — that break is already carried by
        // EXT-X-DISCONTINUITY-SEQUENCE above.
        if (s->disc && i > window_start) sb_add(&b, "#EXT-X-DISCONTINUITY\n");
        sb_addf(&b, "#EXTINF:%.3f,\n/restream/%s/%d_%lld.%s\n",
                s->duration, rep->owner->id, rep->index, s->seq, ext);
    }
    if (rep->owner->static_complete && released == complete) sb_add(&b, "#EXT-X-ENDLIST\n");
    return b.p;
}

// --- the representation thread ---------------------------------------------

// Starts this representation's queue and writer. The download threads are not
// here: they belong to the stream (see stream_start_pool) and are shared with
// every other rendition, because one thread is one held-open connection.
static bool rep_start_workers(live_rep *rep) {
    live_stream *st = rep->owner;

    rep->pend_cap = RS_LIVE_PENDING_MAX;
    rep->pending = (pend_item *)calloc(rep->pend_cap, sizeof(pend_item));
    if (!rep->pending) return false;

    if (pthread_create(&rep->wr_thread, NULL, writer_main, rep) == 0) rep->wr_started = true;
    else return false;
    (void)st;
    return true;
}

static void rep_stop_workers(live_rep *rep) {
    live_stream *st = rep->owner;
    pthread_mutex_lock(&st->mu);
    rep->poller_done = true;
    pthread_cond_broadcast(&st->cv);
    // Pool threads are shared and are joined once, by the director. Any of them
    // may still be inside a fetch that writes into this rendition's ring, so
    // wait for the rendition's own count to fall to zero before freeing it.
    // They stop retrying as soon as st->stop is set, which is the only way this
    // function is reached.
    while (rep->active_downloads > 0) pthread_cond_wait(&st->cv, &st->mu);
    pthread_mutex_unlock(&st->mu);

    if (rep->wr_started) pthread_join(rep->wr_thread, NULL);

    pthread_mutex_lock(&st->mu);
    pend_clear_locked(rep);
    pend_item *ring = rep->pending;
    rep->pending = NULL;
    rep->pend_cap = 0;
    pthread_mutex_unlock(&st->mu);
    rep->wr_started = false;
    free(ring);
}

// --- 4. the director --------------------------------------------------------

// Caller holds st->mu.
static live_rep *rep_find_locked(live_stream *st, const char *rep_id) {
    for (size_t i = 0; i < st->nreps; i++)
        if (strcmp(st->reps[i]->rep_id, rep_id) == 0) return st->reps[i];
    return NULL;
}

// Creates and starts a representation worker if it does not exist yet.
// Caller holds st->mu.
static void rep_ensure_locked(live_stream *st, const char *rep_id, const char *kind) {
    if (!rep_id || !rep_id[0]) return;
    live_rep *existing = rep_find_locked(st, rep_id);
    if (existing) { existing->selected = true; return; }
    if (st->nreps >= RS_LIVE_MAX_REPS) return;

    live_rep *rep = (live_rep *)calloc(1, sizeof(*rep));
    if (!rep) return;
    rep->owner = st;
    rep->selected = true;
    rep->rep_id = rs_strdup(rep_id);
    rep->kind = rs_strdup(kind && kind[0] ? kind : "video");
    rep->highest_time_val = -1;
    rep->index = (int)st->nreps;
    st->reps[st->nreps++] = rep;
    // No poller thread: the director reads the manifest once for the whole
    // stream and hands this rendition its plan. What the rendition still owns
    // is its writer, which commits downloaded segments in queue order.
    // Deliberately not logged from here — the caller holds st->mu, and the log
    // sink is the server's, so announcing the rendition is left to the director
    // once it has let the lock go.
    if (!rep_start_workers(rep)) rep->broken = true;
}

// The director's retry-after-failure delay, on the same rule as the
// representation workers. It polls the same MPD as they do, so a flat retry
// here would keep an IP-based rate limit armed no matter how well the workers
// behaved — it is the third of the three request streams that trips these
// limits in the first place.
static double director_retry_delay(int failures, bool throttled) {
    double d = rs_live_backoff_delay(failures, throttled, RS_LIVE_DIRECTOR_RETRY);
    return d > 0 ? d : RS_LIVE_DIRECTOR_RETRY;
}

// A failed manifest poll ends this engine on the FIRST failure, and that is
// deliberate. It reads like a missing retry — it was once changed to a
// four-strike limit for exactly that reason — but the retries it looks for
// already exist, one layer out on either side:
//
//   retryNewManifestCount  extra fresh MPD fetches inside a single poll, so by
//                          the time a poll is counted failed here it has already
//                          spent the operator's retry budget;
//   restartDelaySeconds    what the supervisor waits before building a NEW
//   coolDownAutoRestart    engine, doubling for as long as failures continue.
//
// Retrying a third time here multiplies both budgets by a constant nobody
// configured, and scripts/provider-engine-smoke.py pins the resulting request
// counts: one fetch with retries off, 1+retryNewManifestCount with them on.
// director_retry_delay still sizes the wait before the loop parks, so a stream
// whose supervisor leaves it alone is not spinning on the origin.

// The stream's download pool. Sized once, from parallelDownloads, and shared
// by every rendition for the life of the stream — a thread that comes and goes
// throws away the keep-alive connection that is the whole reason it is
// persistent. Threads block until a rendition exists and has work, so the pool
// can be up before the director has even read the rendition list.
static size_t stream_start_pool(live_stream *st) {
    size_t want = (size_t)st->worker_parallel_downloads;
    st->dl_threads = (pthread_t *)calloc(want ? want : 1, sizeof(pthread_t));
    if (!st->dl_threads) return 0;
    for (size_t i = 0; i < want; i++)
        if (pthread_create(&st->dl_threads[st->ndl], NULL, download_main, st) == 0) st->ndl++;
    return st->ndl;
}

static void stream_stop_pool(live_stream *st) {
    pthread_mutex_lock(&st->mu);
    st->stop = true;
    pthread_cond_broadcast(&st->cv);
    pthread_mutex_unlock(&st->mu);
    for (size_t i = 0; i < st->ndl; i++) pthread_join(st->dl_threads[i], NULL);
    free(st->dl_threads);
    st->dl_threads = NULL;
    st->ndl = 0;
}

static void *director_main(void *arg) {
    live_stream *st = (live_stream *)arg;
    restream_log_set_stream(st->id);
    lg(st, "info", "liveStart", NULL, 0, -1, "live DASH engine started");

    size_t pool = stream_start_pool(st);
    if (pool == 0) {
        lg(st, "error", "liveStart", NULL, 0, -1,
           "could not start the download pool");
        pthread_mutex_lock(&st->mu);
        st->stop = true;
        st->dir_finished = true;
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
        return NULL;
    }
    lgf(st, "info", "liveStart", NULL, 0, -1,
        "%lu download connection%s for this channel, shared by every rendition",
        (unsigned long)pool, pool == 1 ? "" : "s");

    int fails = 0;              // consecutive failed manifest polls
    bool throttled = false;     // ...and whether the last was a rate refusal
    double interval = 2.0;      // the source's minimumUpdatePeriod, once known

    for (;;) {
        if (live_stopping(st)) break;
        pthread_mutex_lock(&st->mu);
        bool complete = st->static_complete || st->terminal;
        pthread_mutex_unlock(&st->mu);
        if (complete) { if (!live_wait(st, 1.0)) break; continue; }
        double cycle_start = now_seconds();

        cfg_snap cfg;
        char *pinned = NULL;
        pthread_mutex_lock(&st->mu);
        cfg_snapshot_locked(st, &cfg);
        pinned = rs_strdup(st->representation ? st->representation : "");
        pthread_mutex_unlock(&st->mu);

        // One manifest read serves the whole stream. Every rendition that
        // already exists is named in the same request, so the origin sees one
        // fetch per cycle and the engine holds ONE manifest connection instead
        // of one per rendition — which is what made a channel's connection
        // count "parallelDownloads plus a poller each" rather than just
        // parallelDownloads. (Representation ids are template substitutions in
        // segment URLs, so a comma in one is not a case that occurs.)
        //
        // The window is sized for the widest asker; each rendition narrows it
        // back to its own in rep_apply_plan.
        live_rep *polled[RS_LIVE_MAX_REPS];
        int wants[RS_LIVE_MAX_REPS];
        size_t npolled = 0;
        pthread_mutex_lock(&st->mu);
        for (size_t r = 0; r < st->nreps; r++)
            if (st->reps[r]->selected && !st->reps[r]->broken) polled[npolled++] = st->reps[r];
        size_t reps_before = st->nreps;
        pthread_mutex_unlock(&st->mu);

        int want = 0;
        char ids[1024];
        size_t idlen = 0;
        ids[0] = '\0';
        for (size_t r = 0; r < npolled; r++) {
            wants[r] = rep_window_want(polled[r], &cfg, cycle_start);
            if (wants[r] > want) want = wants[r];
            int n = snprintf(ids + idlen, sizeof(ids) - idlen, "%s%s",
                             idlen ? "," : "", polled[r]->rep_id);
            if (n > 0 && (size_t)n < sizeof(ids) - idlen) idlen += (size_t)n;
            else ids[idlen] = '\0';
        }

        if (npolled)
            lgf(st, "info", "pollStart", cfg.mpd_url, 0, -1,
                "requesting %d segments for %lu rendition%s in one manifest read",
                want, (unsigned long)npolled, npolled == 1 ? "" : "s");

        char err[256] = {0};
        char *json = manifest_fetch(st, &cfg, ids, want, err, sizeof(err));
        if (!json) {
            pthread_mutex_lock(&st->mu); st->terminal = 1; pthread_mutex_unlock(&st->mu);
            fails++;
            throttled = rs_live_status_is_throttle(status_from_error(err)) != 0;
            double wait = director_retry_delay(fails, throttled);
            lgf(st, "error", "manifest", cfg.mpd_url, 0, -1,
                "%s — giving up on this engine; the supervisor decides what happens next",
                err[0] ? err : "could not read the MPD");
            free(pinned);
            cfg_snap_dispose(&cfg);
            if (!live_wait(st, wait)) break;
            continue;
        }

        rs_json *root = rs_json_parse(json, strlen(json));
        free(json);
        if (!root) {
            pthread_mutex_lock(&st->mu); st->terminal = 1; pthread_mutex_unlock(&st->mu);
            fails++;
            throttled = false;
            double wait = director_retry_delay(fails, throttled);
            lgf(st, "error", "manifest", cfg.mpd_url, 0, -1,
                "malformed DASH description — giving up on this engine; "
                "the supervisor decides what happens next");
            free(pinned);
            cfg_snap_dispose(&cfg);
            if (!live_wait(st, wait)) break;
            continue;
        }
        fails = 0;
        throttled = false;

        const rs_json *video = rs_json_obj_get(root, "video");
        const rs_json *audio = rs_json_obj_get(root, "audio");
        const rs_json *text = rs_json_obj_get(root, "text");
        const rs_json *cc = rs_json_obj_get(root, "cc");
        bool have_video = video && rs_json_type_of(video) == RS_JSON_OBJ;
        bool have_audio = audio && rs_json_type_of(audio) == RS_JSON_OBJ;
        bool have_text = text && rs_json_type_of(text) == RS_JSON_OBJ;
        size_t ncc = (cc && rs_json_type_of(cc) == RS_JSON_ARR) ? rs_json_arr_len(cc) : 0;
        bool dynamic = cfg.source_policy.ignore_static || rs_json_as_bool(rs_json_obj_get(root, "dynamic"), true);
        if (cfg.source_policy.use_dash_delay) {
            double delay = rs_json_obj_num(root, "suggestedDelay", 0);
            int seconds = delay <= 0 ? 0 : delay >= 120 ? 120 : (int)(delay + 0.999);
            pthread_mutex_lock(&st->mu);
            st->dash_delay = seconds;
            if (st->playback_delay_seconds < seconds) st->playback_delay_seconds = seconds;
            cfg.playback_delay_seconds = st->playback_delay_seconds;
            int retain = st->playlist_segments + (st->playback_delay_seconds + st->hls_segment_seconds - 1) / st->hls_segment_seconds + 8;
            if (retain > st->keep_segments) st->keep_segments = retain > 240 ? 240 : retain;
            cfg.keep_segments = st->keep_segments;
            pthread_mutex_unlock(&st->mu);
        }

        // A pinned representation overrides the auto-selected video rendition;
        // the audio and subtitle renditions are still picked up so the master
        // keeps its separate groups.
        const char *vid = have_video ? rs_json_obj_str(video, "id", "") : "";
        if (pinned && pinned[0]) vid = pinned;
        const char *vcodecs = have_video ? rs_json_obj_str(video, "codecs", "") : "";
        long long vbw = have_video ? (long long)rs_json_as_num(rs_json_obj_get(video, "bandwidth"), 0) : 0;
        const char *aid = have_audio ? rs_json_obj_str(audio, "id", "") : "";
        const char *acodecs = have_audio ? rs_json_obj_str(audio, "codecs", "") : "";
        const char *alang = have_audio ? rs_json_obj_str(audio, "lang", "") : "";
        const rs_json *audio_tracks = rs_json_obj_get(root, "audioTracks");
        const char *remapped_from = NULL;
        const rs_live_representation *video_choices[RS_LIVE_MAX_REPS];
        size_t video_choice_count = 0;
        for (size_t i = 0; i < cfg.representation_count; i++) {
            const rs_live_representation *choice = &cfg.representations[i];
            if (!choice->id || !choice->id[0]) continue;
            if (choice->type && strcmp(choice->type, "audio") == 0) {
                if (!have_audio) continue;
                // A saved pin is an id plus the language it had when it was
                // picked. CDNs renumber (claro dropped a video rendition and
                // every id after it shifted, so the "por" pin became "sap"):
                // when the pinned id now carries another language, or is gone,
                // and the manifest's own pick has the saved language, keep that.
                const char *now_lang = audio_tracks ? rs_json_obj_str(audio_tracks, choice->id, NULL) : NULL;
                bool stale = audio_tracks && choice->language && choice->language[0] &&
                             (!now_lang || strcmp(now_lang, choice->language) != 0) &&
                             alang && !strcmp(alang, choice->language) && strcmp(aid, choice->id) != 0;
                if (stale) remapped_from = choice->id;
                else { aid = choice->id; acodecs = choice->codecs; alang = choice->language; }
            } else if (!choice->type || strcmp(choice->type, "video") == 0) {
                if (video_choice_count < RS_LIVE_MAX_REPS) video_choices[video_choice_count++] = choice;
            }
        }
        if (video_choice_count > 0) vid = video_choices[0]->id;
        if (aid[0] && vid[0] && strcmp(aid, vid) == 0) { aid = ""; acodecs = ""; have_audio = false; }
        const char *tid = have_text ? rs_json_obj_str(text, "id", "") : "";
        const char *tlang = have_text ? rs_json_obj_str(text, "lang", "") : "";
        if (tid[0] && ((vid[0] && strcmp(tid, vid) == 0) || (aid[0] && strcmp(tid, aid) == 0))) {
            tid = ""; have_text = false;
        }

        if (!vid[0]) {
            pthread_mutex_lock(&st->mu); st->terminal = 1; pthread_mutex_unlock(&st->mu);
            lg(st, "error", "renditions", cfg.mpd_url, 0, -1, "no video representation matches the configured selection");
            rs_json_free(root);
            free(pinned);
            cfg_snap_dispose(&cfg);
            if (!live_wait(st, 5.0)) break;
            continue;
        }

        pthread_mutex_lock(&st->mu);
        bool new_remap = remapped_from && (!st->last_audio || strcmp(st->last_audio, aid));
        pthread_mutex_unlock(&st->mu);
        if (new_remap) {
            char msg[256];
            snprintf(msg, sizeof(msg), "saved audio %s no longer carries language \"%s\" in the manifest; playing %s, which does",
                     remapped_from, alang ? alang : "", aid);
            lg(st, "warn", "audioRemapped", NULL, 0, -1, msg);
        }
        pthread_mutex_lock(&st->mu);
        bool changed_tracks = st->last_video && (strcmp(st->last_video, vid) || strcmp(st->last_audio, aid));
        if (changed_tracks && !cfg.source_policy.no_restart_track) st->terminal = 3;
        free(st->last_video); free(st->last_audio);
        st->last_video = rs_strdup(vid); st->last_audio = rs_strdup(aid);
        pthread_mutex_unlock(&st->mu);
        if (changed_tracks && !cfg.source_policy.no_restart_track) {
            lg(st, "info", "trackChanged", NULL, 0, -1, "selected tracks changed; requesting a clean pipeline restart");
            rs_json_free(root); free(pinned); cfg_snap_dispose(&cfg); continue;
        }

        // Render the master playlist.
        sbuf b;
        sb_init(&b);
        sb_add(&b, "#EXTM3U\n#EXT-X-VERSION:7\n#EXT-X-INDEPENDENT-SEGMENTS\n");
        if (have_audio && aid[0]) {
            char *aenc = qenc(aid);
            sb_add(&b, "#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"Audio\"");
            sb_add_lang(&b, alang);
            sb_addf(&b, ",DEFAULT=YES,AUTOSELECT=YES,"
                        "URI=\"/play/%s/index.m3u8?rep=%s&mtype=audio\"\n",
                    st->id, aenc ? aenc : "");
            free(aenc);
        }
        // Sidecar subtitles (TTML/stpp or WebVTT), converted to WebVTT by the
        // rendition worker. DEFAULT=NO so a player does not switch them on
        // unasked; AUTOSELECT=YES so it still picks them when the viewer's
        // language preference asks for them.
        if (have_text && tid[0]) {
            char *tenc = qenc(tid);
            sb_add(&b, "#EXT-X-MEDIA:TYPE=SUBTITLES,GROUP-ID=\"subs\",NAME=\"Subtitles\"");
            sb_add_lang(&b, tlang);
            sb_addf(&b, ",DEFAULT=NO,AUTOSELECT=YES,FORCED=NO,"
                        "URI=\"/play/%s/index.m3u8?rep=%s&mtype=text\"\n",
                    st->id, tenc ? tenc : "");
            free(tenc);
        }
        // In-band CEA-608/708. These have no URI: the caption bytes are already
        // inside the video segments we pass through untouched, so this tag is
        // the whole of the work — without it a player has no reason to look for
        // them and shows nothing.
        for (size_t i = 0; i < ncc; i++) {
            const rs_json *entry = rs_json_arr_at(cc, i);
            const char *iid = rs_json_obj_str(entry, "instreamId", "");
            const char *clang = rs_json_obj_str(entry, "lang", "");
            if (!iid[0]) continue;
            sb_addf(&b, "#EXT-X-MEDIA:TYPE=CLOSED-CAPTIONS,GROUP-ID=\"cc\",NAME=\"%s\"", iid);
            sb_add_lang(&b, clang);
            sb_addf(&b, ",AUTOSELECT=YES,INSTREAM-ID=\"%s\"\n", iid);
        }

        size_t variants = video_choice_count ? video_choice_count : 1;
        for (size_t i = 0; i < variants; i++) {
            const rs_live_representation *choice = video_choice_count ? video_choices[i] : NULL;
            const char *variant_id = choice ? choice->id : vid;
            const char *variant_codecs = choice && choice->codecs ? choice->codecs : vcodecs;
            long long variant_bw = choice && choice->bandwidth > 0 ? choice->bandwidth : vbw;
            sb_addf(&b, "#EXT-X-STREAM-INF:BANDWIDTH=%lld", variant_bw > 0 ? variant_bw : 3000000 + (long long)i);
            if (choice && choice->width > 0 && choice->height > 0)
                sb_addf(&b, ",RESOLUTION=%dx%d", choice->width, choice->height);
            if (variant_codecs[0] && acodecs[0]) sb_addf(&b, ",CODECS=\"%s,%s\"", variant_codecs, acodecs);
            else if (variant_codecs[0]) sb_addf(&b, ",CODECS=\"%s\"", variant_codecs);
            if (have_audio && aid[0]) sb_add(&b, ",AUDIO=\"aud\"");
            if (have_text && tid[0]) sb_add(&b, ",SUBTITLES=\"subs\"");
            sb_add(&b, ncc > 0 ? ",CLOSED-CAPTIONS=\"cc\"" : ",CLOSED-CAPTIONS=NONE");
            char *venc = qenc(variant_id);
            sb_addf(&b, "\n/play/%s/index.m3u8?rep=%s&mtype=video\n", st->id, venc ? venc : "");
            free(venc);
        }

        pthread_mutex_lock(&st->mu);
        bool first = st->master == NULL;
        for (size_t r = 0; r < st->nreps; r++) st->reps[r]->selected = false;
        free(st->master);
        st->master = b.p;  // ownership moves to the stream
        if (video_choice_count) {
            for (size_t i = 0; i < video_choice_count; i++) rep_ensure_locked(st, video_choices[i]->id, "video");
        } else rep_ensure_locked(st, vid, "video");
        if (have_audio && aid[0]) rep_ensure_locked(st, aid, "audio");
        if (have_text && tid[0]) rep_ensure_locked(st, tid, "text");
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);

        // The chosen video's size, so "is it really 720p?" is answered by the log.
        char vres[48] = "";
        long long vh = have_video ? (long long)rs_json_as_num(rs_json_obj_get(video, "height"), 0) : 0;
        long long vw = have_video ? (long long)rs_json_as_num(rs_json_obj_get(video, "width"), 0) : 0;
        if (vh > 0 && vw > 0) snprintf(vres, sizeof(vres), ", %lldx%lld", vw, vh);
        else if (vh > 0) snprintf(vres, sizeof(vres), ", %lldp", vh);
        if (first)
            lgf(st, "info", "renditions", cfg.mpd_url, 0, -1,
                "%s MPD — %lu video %s (first \"%s\"%s)%s%s%s%s%s%s%s, master playlist ready",
                dynamic ? "dynamic" : "static",
                (unsigned long)variants, variants == 1 ? "quality" : "qualities", vid, vres,
                (have_audio && aid[0]) ? ", audio \"" : "",
                (have_audio && aid[0]) ? aid : "",
                (have_audio && aid[0]) ? "\"" : "",
                (have_text && tid[0]) ? ", subtitles \"" : "",
                (have_text && tid[0]) ? tid : "",
                (have_text && tid[0]) ? "\"" : "",
                ncc > 0 ? ", in-band closed captions" : "");

        // Announce anything the rendition list just added, now that st->mu is
        // free again (rep_ensure_locked cannot log from under it).
        for (size_t r = reps_before; r < st->nreps; r++) {
            live_rep *fresh = st->reps[r];
            if (fresh->broken)
                lgf(st, "error", "repStart", NULL, 0, -1,
                    "%s (%s): rendition could not start its writer", fresh->rep_id, fresh->kind);
            else
                lgf(st, "info", "repStart", NULL, 0, -1,
                    "%s (%s): rendition ready, sharing the stream's %d download connection%s%s",
                    fresh->rep_id, fresh->kind, dl_limit_locked(st), dl_limit_locked(st) == 1 ? "" : "s",
                    st->fixed_downloads ? "" : " (adaptive, up to the pool's ceiling)");
        }

        // Hand every rendition its slice of this read. Renditions created just
        // above were not in the request, so they have no plan yet; the poll
        // below runs again immediately for them rather than making a brand new
        // rendition wait out a full cycle before its first segment.
        const rs_json *plans = rs_json_obj_get(root, "plans");
        size_t nplans = (plans && rs_json_type_of(plans) == RS_JSON_ARR) ? rs_json_arr_len(plans) : 0;
        for (size_t r = 0; r < npolled; r++) {
            if (!polled[r]->selected) continue;
            const rs_json *mine = NULL;
            for (size_t i = 0; i < nplans && !mine; i++) {
                const rs_json *pj = rs_json_arr_at(plans, i);
                if (strcmp(rs_json_obj_str(pj, "repId", ""), polled[r]->rep_id) == 0) mine = pj;
            }
            if (!mine) {
                lgf(st, "error", "manifest", cfg.mpd_url, 0, -1,
                    "%s: representation not present in the MPD", polled[r]->rep_id);
                continue;
            }
            rep_apply_plan(polled[r], &cfg, mine, cycle_start, wants[r]);
            if (live_stopping(st)) break;
        }

        double mup = rs_json_as_num(rs_json_obj_get(root, "mup"), 0);
        if (mup > 0 && cfg.poll_interval <= 0) interval = mup;

        pthread_mutex_lock(&st->mu);
        bool discovered = st->nreps > reps_before;
        bool drained = !dynamic && !discovered && npolled > 0 && nplans >= npolled;
        for (size_t r = 0; r < st->nreps; r++) {
            live_rep *rep = st->reps[r];
            if (!rep->selected || !strcmp(rep->kind, "text")) continue;
            if (rep->pend_count || rep->active_downloads || !rep->nsegs) drained = false;
        }
        // Wait for the writer to finish committing the last popped item.
        if (drained && now_seconds() - st->last_media_progress >= 1.0) {
            st->static_complete = true;
            st->terminal = 2;
            double drain = 0;
            for (size_t r = 0; r < st->nreps; r++) {
                live_rep *rep = st->reps[r];
                if (!rep->selected) continue;
                rep_finish_last_locked(rep, &cfg);
                char *rendered = rep_render_locked(rep, &cfg);
                if (rendered) { free(rep->playlist); rep->playlist = rendered; rep->ready = true; }
                double duration = 0;
                for (size_t k = 0; k < rep->nsegs; k++) duration += rep->segs[k].duration;
                if (duration > drain) drain = duration;
            }
            st->finished_at = now_seconds() + drain + cfg.playback_delay_seconds;
        }
        double seg_dur = 2.0;
        for (size_t r = 0; r < st->nreps; r++)
            if (st->reps[r]->seg_duration > seg_dur) seg_dur = st->reps[r]->seg_duration;
        pthread_mutex_unlock(&st->mu);

        bool reduced = cfg.reduced_manifest_polling != 0;
        rs_json_free(root);
        free(pinned);

        // The poll interval is a PERIOD, not a delay: sleeping the full
        // interval after the work made the real cycle interval + work, which at
        // a two second minimumUpdatePeriod was exactly break-even and never
        // built a cushion.
        double period = cfg.poll_interval > 0 ? cfg.poll_interval : interval;
        if (period > 10.0) period = 10.0;

        // Never poll so slowly that segments can age out of the manifest window
        // between reads. N_m3u8DL-RE takes the same guarantee from the other
        // direction, setting its refresh to half the window's duration minus a
        // two second margin; here the period is already short, so this only
        // caps a source that advertises an absurd minimumUpdatePeriod.
        double window_seconds = (double)(cfg.download_ahead > 0 ? cfg.download_ahead : 8) * seg_dur;
        double safety = window_seconds / 2.0 - 2.0;
        if (safety < 1.0) safety = 1.0;
        if (period > safety) period = safety;

        // reducedManifestPolling used to mean "back the rendition-list poll off
        // so it stops being a third concurrent manifest fetch". There is only
        // one fetch now, so it means the thing its name always said: never read
        // the manifest more than once per segment the source produces. Still
        // opt-in, because it trades live-edge responsiveness for request rate.
        if (reduced && period < seg_dur) period = seg_dur;

        double spent = now_seconds() - cycle_start;
        double sleep_for = period - spent;
        if (sleep_for < 0.1) sleep_for = 0.1;
        // A manifest read that on its own overruns the safety margin is the one
        // case where segments can still be missed, because the window moves on
        // while the read is in flight. Downloads do not share this thread, so
        // this means the manifest path itself is too slow.
        if (spent > safety)
            lgf(st, "error", "pollSlow", NULL, 0, -1,
                "the manifest read alone took %.2fs, over the %.2fs safety margin for a "
                "%.0fs window — segments can age out between reads",
                spent, safety, window_seconds);
        if (discovered) sleep_for = 0.1;

        cfg_snap_dispose(&cfg);
        if (!live_wait(st, sleep_for)) break;
    }

    // Renditions have no thread of their own any more, so their teardown is
    // the director's. Each one waits for the shared pool's in-flight fetches
    // into its ring to land before freeing it, which is why the pool is stopped
    // only afterwards.
    for (size_t r = 0; r < st->nreps; r++) {
        if (st->reps[r]->broken) continue;
        rep_stop_workers(st->reps[r]);
        lgf(st, "info", "repStop", NULL, 0, -1, "%s: rendition stopped after %lld polls",
            st->reps[r]->rep_id, st->reps[r]->polls);
    }
    stream_stop_pool(st);

    lg(st, "info", "liveStop", NULL, 0, -1, "live DASH engine stopped");
    pthread_mutex_lock(&st->mu);
    st->dir_finished = true;
    pthread_mutex_unlock(&st->mu);
    return NULL;
}

// --- 6. public API ----------------------------------------------------------

static void rep_dispose(live_rep *rep) {
    for (size_t i = 0; i < rep->nsegs; i++) {
        free(rep->segs[i].url);
        free(rep->segs[i].data);
    }
    free(rep->segs);
    // Normally already released by rep_stop_workers; a representation whose
    // thread never started never gets there.
    if (rep->pending) {
        for (size_t i = 0; i < rep->pend_count; i++)
            pend_item_dispose(&rep->pending[(rep->pend_head + i) % rep->pend_cap]);
        free(rep->pending);
    }
    free(rep->init_url);
    free(rep->init_key);
    free(rep->init_data);
    free(rep->rep_id);
    free(rep->kind);
    free(rep->playlist);
    seen_dispose(&rep->seen);
    free(rep);
}

static void stream_dispose(live_stream *st) {
    for (size_t i = 0; i < st->nreps; i++) rep_dispose(st->reps[i]);
    // Normally released by stream_stop_pool; a pool that never got a thread
    // started (the director bails out immediately) still owns the array.
    free(st->dl_threads);
    free(st->last_video); free(st->last_audio);
    free(st->id);
    for (size_t i = 0; i < st->representation_count; i++) {
        free((char *)st->representations[i].id); free((char *)st->representations[i].type);
        free((char *)st->representations[i].codecs); free((char *)st->representations[i].language);
    }
    free(st->representations);
    free(st->mpd_url); free(st->representation);
    free(st->manifest_proxy); free(st->media_proxy);
    free(st->manifest_headers); free(st->media_headers);
    free(st->downloader); free(st->dl_params); free(st->keys);
    free(st->segment_url_params);
    for (size_t i = 0; i < st->nsources; i++) free(st->sources[i]);
    free(st->sources);
    free(st->master);
    pthread_mutex_destroy(&st->mu);
    pthread_mutex_destroy(&st->err_mu);
    pthread_cond_destroy(&st->cv);
    free(st);
}

// Caller holds live->mu.
//
// An engine that has been asked to stop is deliberately invisible here: its
// threads may take a moment to unwind, and until rs_live_reap joins them the
// object is still in the table. Treating it as absent is what lets a stream be
// stopped and started again straight away — the restart gets a fresh engine
// beside the retiring one instead of being refused for the second or so the old
// one takes to notice the flag.
static live_stream *stream_find_locked(rs_live *live, const char *stream_id) {
    for (size_t i = 0; i < live->nstreams; i++) {
        live_stream *st = live->streams[i];
        if (strcmp(st->id, stream_id) != 0) continue;
        pthread_mutex_lock(&st->mu);
        bool stopping = st->stop;
        pthread_mutex_unlock(&st->mu);
        if (!stopping) return st;
    }
    return NULL;
}

// Replaces every configured string on `st`. Caller holds st->mu.
static void stream_apply_config_locked(live_stream *st, const rs_live_config *cfg) {
#define SET(field, value) do { free(st->field); st->field = rs_strdup((value) ? (value) : ""); } while (0)
    SET(mpd_url, cfg->mpd_url);
    SET(representation, cfg->representation);
    SET(manifest_proxy, cfg->manifest_proxy);
    SET(media_proxy, cfg->media_proxy);
    SET(manifest_headers, cfg->manifest_headers);
    SET(media_headers, cfg->media_headers);
    SET(downloader, cfg->downloader);
    SET(dl_params, cfg->dl_params);
    SET(keys, cfg->decryption_keys);
    SET(segment_url_params, cfg->segment_url_params);
#undef SET

    for (size_t i = 0; i < st->representation_count; i++) {
        free((char *)st->representations[i].id); free((char *)st->representations[i].type);
        free((char *)st->representations[i].codecs); free((char *)st->representations[i].language);
    }
    free(st->representations);
    st->representations = (rs_live_representation *)calloc(cfg->representation_count, sizeof(*st->representations));
    st->representation_count = st->representations ? cfg->representation_count : 0;
    for (size_t i = 0; i < st->representation_count; i++) {
        st->representations[i] = cfg->representations[i];
        st->representations[i].id = rs_strdup(cfg->representations[i].id ? cfg->representations[i].id : "");
        st->representations[i].type = rs_strdup(cfg->representations[i].type ? cfg->representations[i].type : "video");
        st->representations[i].codecs = rs_strdup(cfg->representations[i].codecs ? cfg->representations[i].codecs : "");
        st->representations[i].language = rs_strdup(cfg->representations[i].language ? cfg->representations[i].language : "");
    }

    // Rebuild the source list: primary first, then the mirrors. A config edit
    // resets the cursor to the primary, since the operator changing the sources
    // is the one case where "whatever answered last" is not the right memory.
    for (size_t i = 0; i < st->nsources; i++) free(st->sources[i]);
    free(st->sources);
    st->sources = NULL;
    st->nsources = 0;
    st->source = 0;
    size_t want_sources = 1 + cfg->cdn_url_count;
    st->sources = (char **)calloc(want_sources, sizeof(char *));
    if (st->sources) {
        st->sources[st->nsources++] = rs_strdup(cfg->mpd_url ? cfg->mpd_url : "");
        for (size_t i = 0; i < cfg->cdn_url_count; i++) {
            const char *u = cfg->cdn_urls ? cfg->cdn_urls[i] : NULL;
            if (u && u[0]) st->sources[st->nsources++] = rs_strdup(u);
        }
    }

    st->inherit_url_params = cfg->inherit_url_params;
    st->force_ipv6 = cfg->force_ipv6;
    st->rotate_proxies = cfg->rotate_proxies;
    st->reduced_manifest_polling = cfg->reduced_manifest_polling;
    st->playlist_segments = cfg->playlist_segments > 0 ? cfg->playlist_segments : 6;
    if (st->playlist_segments < 3) st->playlist_segments = 3;
    st->hls_segment_seconds = cfg->hls_segment_seconds > 0 ? cfg->hls_segment_seconds : 10;
    if (st->hls_segment_seconds > 30) st->hls_segment_seconds = 30;
    st->download_ahead = cfg->download_ahead > 0 ? cfg->download_ahead : 16;
    st->parallel_downloads = cfg->parallel_downloads;
    st->prioritize_oldest = cfg->prioritize_oldest;
    int previous_buffer_seconds = st->playback_delay_seconds;
    st->source_policy = cfg->source_policy;
    st->dont_wait_for_full_playlist = cfg->dont_wait_for_full_playlist;
    st->playback_delay_seconds = cfg->playback_delay_seconds > 0 ? cfg->playback_delay_seconds : 0;
    st->audio_delay_ms = cfg->audio_delay_ms;
    st->poll_interval = cfg->poll_interval;

    // The queue has to be able to hold the advertised window plus the whole
    // hold-back, or the playlist would be rebuilt from segments that were
    // already pruned.
    //
    // The upper clamp is the one place this deliberately departs from the original
    // worker. That one kept `keepSegments` (60 by default) on disk, where the
    // count costs nothing; here the segments are decrypted and held in RAM so
    // they can be served without touching the network, and 60 of them per
    // rendition would be well over a hundred megabytes per stream. Everything
    // past the window plus a lag allowance only serves players that have fallen
    // badly behind, which the hold-back already exists to prevent.
    int hold = st->hls_segment_seconds > 1
                   ? 0 : st->download_ahead - st->playlist_segments;
    if (hold < 0) hold = 0;
    // Retain the delayed future as well as the visible window and normal edge
    // hold-back. Segment duration is not known until media arrives; two seconds
    // is the common DASH duration and the 64MB per-rendition ceiling remains
    // the final memory guard for unusually large/short segments.
    if (st->source_policy.use_dash_delay && st->playback_delay_seconds < st->dash_delay)
        st->playback_delay_seconds = st->dash_delay;

    int buffer_segments = (st->playback_delay_seconds + st->hls_segment_seconds - 1)
                            / st->hls_segment_seconds;
    int need = st->playlist_segments + hold + buffer_segments + 8;
    st->keep_segments = cfg->keep_segments > 0 ? cfg->keep_segments : 60;
    if (st->keep_segments < need) st->keep_segments = need;
    if (st->keep_segments > 240) st->keep_segments = 240;

    // Buffer edits apply without restarting the download pool. Rebase held
    // segments so increasing/decreasing the value takes effect predictably
    // instead of leaving the old release schedule in place indefinitely.
    if (previous_buffer_seconds != st->playback_delay_seconds) {
        double newest_release = now_seconds() + (double)st->playback_delay_seconds;
        for (size_t i = 0; i < st->nreps; i++) {
            live_rep *rep = st->reps[i];
            double release = newest_release;
            // Work backwards from the newest held segment. Anchoring the
            // oldest at now+buffer would accidentally add all retained history
            // to the requested delay when the option is edited on a live stream.
            for (size_t j = rep->nsegs; j > 0; j--) {
                if (!rep->segs[j - 1].complete) continue;
                rep->segs[j - 1].release_at = release;
                if (j > 1)
                    release -= rep->segs[j - 2].duration > 0
                                   ? rep->segs[j - 2].duration : 2.0;
            }
        }
        pthread_cond_broadcast(&st->cv);
    }
}

rs_live *rs_live_create(rs_live_fetch_fn fetch, rs_live_dash_fn dash,
                        rs_live_log_fn log, void *log_ctx) {
    if (!fetch || !dash) return NULL;
    rs_live *live = (rs_live *)calloc(1, sizeof(*live));
    if (!live) return NULL;
    live->fetch = fetch;
    live->dash = dash;
    live->log = log;
    live->log_ctx = log_ctx;
    pthread_mutex_init(&live->mu, NULL);
    return live;
}

void rs_live_set_key_handler(rs_live *live, rs_live_key_fn key, void *ctx) {
    if (!live) return;
    pthread_mutex_lock(&live->mu);
    live->key = key;
    live->key_ctx = ctx;
    pthread_mutex_unlock(&live->mu);
}

int rs_live_add_keys(rs_live *live, const char *stream_id, const char *keys) {
    if (!live || !stream_id || !keys) return -1;
    rs_cenc_keys add = rs_cenc_parse_keys(keys);
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    if (!st) { pthread_mutex_unlock(&live->mu); rs_cenc_keys_free(&add); return -1; }
    pthread_mutex_lock(&st->mu);
    int added = 0;
    char arrived[RS_LIVE_KEY_WAITS][33];
    double waited[RS_LIVE_KEY_WAITS];
    size_t narrived = 0;
    for (size_t i = 0; i < add.count; i++) {
        uint8_t probe[16];
        if (!add.kids[i] || key_lookup(st->keys, add.kids[i], probe)) continue;
        char hex[33];
        for (int b = 0; b < 16; b++) snprintf(hex + b * 2, 3, "%02x", add.keys[i][b]);
        size_t old_len = st->keys ? strlen(st->keys) : 0;
        size_t need = old_len + strlen(add.kids[i]) + 34 + 2;
        char *merged = (char *)malloc(need);
        if (!merged) break;
        snprintf(merged, need, "%s%s%s:%s", st->keys ? st->keys : "", old_len ? "\n" : "",
                 add.kids[i], hex);
        free(st->keys);
        st->keys = merged;
        added++;
    }
    // Release whatever was waiting on these KIDs.
    for (size_t w = 0; w < RS_LIVE_KEY_WAITS; w++) {
        uint8_t probe[16];
        if (!st->key_wait[w].kid[0] || !key_lookup(st->keys, st->key_wait[w].kid, probe)) continue;
        snprintf(arrived[narrived], sizeof(arrived[narrived]), "%s", st->key_wait[w].kid);
        waited[narrived++] = now_seconds() - st->key_wait[w].since;
        memset(&st->key_wait[w], 0, sizeof(st->key_wait[w]));
    }
    // The rendition's own init key, for status: it may be one of the new ones.
    for (size_t r = 0; r < st->nreps; r++) {
        live_rep *rep = st->reps[r];
        const char *kid = rep->init_key ? init_tab_kid_locked(rep, rep->init_key, NULL) : NULL;
        if (kid && kid[0] && !rep->have_key && key_lookup(st->keys, kid, rep->key)) rep->have_key = true;
    }
    pthread_cond_broadcast(&st->cv);
    pthread_mutex_unlock(&st->mu);
    for (size_t i = 0; i < narrived; i++)
        lgf(st, "info", "keyRotation", NULL, 0, -1,
            "the key for KID %s arrived after %.1fs — its segments are playing", arrived[i], waited[i]);
    pthread_mutex_unlock(&live->mu);
    rs_cenc_keys_free(&add);
    return added;
}

int rs_live_start(rs_live *live, const char *stream_id, const rs_live_config *cfg) {
    if (!live || !stream_id || !stream_id[0] || !cfg) return -1;
    if (!cfg->mpd_url || !cfg->mpd_url[0]) return -1;

    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    if (st) {
        pthread_mutex_lock(&st->mu);
        int desired_workers = pool_size(cfg->parallel_downloads, cfg->fixed_downloads);
        if (st->worker_parallel_downloads == desired_workers && st->fixed_downloads == (cfg->fixed_downloads != 0)) {
            // Polling, headers and window settings are snapshots and can change
            // in place without throwing away the warm segment queue.
            stream_apply_config_locked(st, cfg);
            pthread_mutex_unlock(&st->mu);
            pthread_mutex_unlock(&live->mu);
            return 0;
        }

        // The download pool is structural: changing parallelDownloads after a
        // stream started used to update only the number stored in the config,
        // leaving the old pthread count alive indefinitely. Mark this instance
        // for asynchronous teardown and create its replacement immediately.
        // stream_find_locked deliberately hides stopping instances, so playback
        // and later config updates address the replacement while rs_live_reap
        // joins the old one in the background.
        if (live->nstreams >= RS_LIVE_MAX_STREAMS) {
            pthread_mutex_unlock(&st->mu);
            pthread_mutex_unlock(&live->mu);
            return -1;
        }
        st->stop = true;
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
        st = NULL;
    }
    if (live->nstreams >= RS_LIVE_MAX_STREAMS) {
        pthread_mutex_unlock(&live->mu);
        return -1;
    }

    st = (live_stream *)calloc(1, sizeof(*st));
    if (!st) { pthread_mutex_unlock(&live->mu); return -1; }
    st->mgr = live;
    st->id = rs_strdup(stream_id);
    pthread_mutex_init(&st->mu, NULL);
    pthread_mutex_init(&st->err_mu, NULL);
    pthread_cond_init(&st->cv, NULL);
    stream_apply_config_locked(st, cfg);
    st->worker_parallel_downloads = pool_size(cfg->parallel_downloads, cfg->fixed_downloads);
    st->fixed_downloads = cfg->fixed_downloads != 0;
    st->dl_limit = effective_parallel_downloads(cfg->parallel_downloads);
    st->last_media_progress = now_seconds();
    live->streams[live->nstreams++] = st;
    pthread_mutex_unlock(&live->mu);

    if (pthread_create(&st->dir_thread, NULL, director_main, st) == 0) {
        st->dir_started = true;
        return 0;
    }
    st->dir_finished = true;
    lg(st, "error", "liveStart", NULL, 0, -1, "could not start the live engine thread");
    return -1;
}

void rs_live_stop(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    if (st) {
        // Flag and wake, then return. Threads unwind on their own and are
        // joined by rs_live_reap, so the Stop request never waits on a segment
        // download that is already in flight.
        pthread_mutex_lock(&st->mu);
        st->stop = true;
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
}

bool rs_live_is_running(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return false;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    bool running = false;
    if (st) {
        pthread_mutex_lock(&st->mu);
        running = !st->stop;
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return running;
}

void rs_live_reap(rs_live *live) {
    if (!live) return;
    pthread_mutex_lock(&live->mu);
    for (size_t i = 0; i < live->nstreams;) {
        live_stream *st = live->streams[i];
        pthread_mutex_lock(&st->mu);
        // The director owns every other thread in the stream — the shared
        // download pool and each rendition's writer — and finishes last.
        bool done = st->stop && (!st->dir_started || st->dir_finished);
        pthread_mutex_unlock(&st->mu);
        if (!done) { i++; continue; }

        if (st->dir_started) pthread_join(st->dir_thread, NULL);
        live->streams[i] = live->streams[live->nstreams - 1];
        live->nstreams--;
        pthread_mutex_unlock(&live->mu);
        stream_dispose(st);
        pthread_mutex_lock(&live->mu);
    }
    pthread_mutex_unlock(&live->mu);
}

void rs_live_destroy(rs_live *live) {
    if (!live) return;
    pthread_mutex_lock(&live->mu);
    for (size_t i = 0; i < live->nstreams; i++) {
        live_stream *st = live->streams[i];
        pthread_mutex_lock(&st->mu);
        st->stop = true;
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
    }
    size_t n = live->nstreams;
    live_stream *all[RS_LIVE_MAX_STREAMS];
    for (size_t i = 0; i < n; i++) all[i] = live->streams[i];
    live->nstreams = 0;
    pthread_mutex_unlock(&live->mu);

    for (size_t i = 0; i < n; i++) {
        live_stream *st = all[i];
        if (st->dir_started) pthread_join(st->dir_thread, NULL);
        stream_dispose(st);
    }
    pthread_mutex_destroy(&live->mu);
    free(live);
}

// Caller holds st->mu. The master is only usable once every rendition it points
// at can actually answer: a player that fetches a variant playlist and gets a
// 404 abandons the stream instead of retrying.
// Subtitles are the exception: they are an optional, DEFAULT=NO rendition a
// player only fetches once a viewer asks for them, so a slow or broken text
// track must not hold back the video and audio the stream actually exists to
// deliver. Its EXT-X-MEDIA line is advertised either way — a player that finds
// it not ready yet retries, which is the same thing it does for any rendition.
static bool stream_ready_locked(const live_stream *st) {
    if (!st->master || st->nreps == 0) return false;
    bool any_media = false;
    for (size_t i = 0; i < st->nreps; i++) {
        if (!st->reps[i]->selected || strcmp(st->reps[i]->kind, "text") == 0) continue;
        if (!st->reps[i]->ready) return false;
        any_media = true;
    }
    return any_media;
}

bool rs_live_is_ready(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return false;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    bool ready = false;
    if (st) {
        pthread_mutex_lock(&st->mu);
        ready = stream_ready_locked(st);
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return ready;
}

char *rs_live_master_playlist(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return NULL;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    char *copy = NULL;
    if (st) {
        pthread_mutex_lock(&st->mu);
        if (stream_ready_locked(st)) copy = rs_strdup(st->master);
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return copy;
}

char *rs_live_media_playlist(rs_live *live, const char *stream_id, const char *rep) {
    if (!live || !stream_id || !rep) return NULL;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    char *copy = NULL;
    if (st) {
        pthread_mutex_lock(&st->mu);
        live_rep *r = rep_find_locked(st, rep);
        if (r && r->playlist) copy = rs_strdup(r->playlist);
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return copy;
}

uint8_t *rs_live_take_indexed(rs_live *live, const char *stream_id, int rep_index,
                              long long seq, bool want_init, size_t *out_len) {
    if (!live || !stream_id || !out_len || rep_index < 0) return NULL;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    uint8_t *copy = NULL;
    if (st) {
        pthread_mutex_lock(&st->mu);
        if ((size_t)rep_index < st->nreps) {
            live_rep *r = st->reps[rep_index];
            if (want_init) {
                if (r->init_data) {
                    copy = (uint8_t *)malloc(r->init_len ? r->init_len : 1);
                    if (copy) { memcpy(copy, r->init_data, r->init_len); *out_len = r->init_len; }
                }
            } else {
                // The queue is small (a couple of dozen entries) and ordered, so
                // a scan costs nothing next to the memcpy that follows.
                for (size_t j = 0; j < r->nsegs; j++) {
                    if (r->segs[j].seq != seq || !r->segs[j].complete) continue;
                    size_t len = r->segs[j].len;
                    copy = (uint8_t *)malloc(len ? len : 1);
                    if (copy) { memcpy(copy, r->segs[j].data, len); *out_len = len; }
                    break;
                }
            }
        }
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return copy;
}

size_t rs_live_reps(rs_live *live, const char *stream_id, rs_live_rep_desc **out) {
    if (out) *out = NULL;
    if (!live || !stream_id || !out) return 0;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    size_t n = 0;
    if (st) {
        pthread_mutex_lock(&st->mu);
        if (st->nreps) {
            rs_live_rep_desc *descs = (rs_live_rep_desc *)calloc(st->nreps, sizeof(*descs));
            if (descs) {
                for (size_t i = 0; i < st->nreps; i++) {
                    descs[i].rep_id = rs_strdup(st->reps[i]->rep_id ? st->reps[i]->rep_id : "");
                    descs[i].kind = rs_strdup(st->reps[i]->kind ? st->reps[i]->kind : "");
                    descs[i].index = st->reps[i]->index;
                    descs[i].timescale = st->reps[i]->timescale;
                    size_t complete = st->reps[i]->nsegs;
                    if (complete > 0 && !st->reps[i]->segs[complete - 1].complete) complete--;
                    descs[i].held = complete;
                    descs[i].segment_duration = complete > 0
                                                    ? st->reps[i]->segs[complete - 1].duration : 10.0;
                    if (complete) {
                        descs[i].oldest_seq = st->reps[i]->segs[0].seq;
                        descs[i].newest_seq = st->reps[i]->segs[complete - 1].seq;
                    }
                }
                *out = descs;
                n = st->nreps;
            }
        }
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return n;
}

void rs_live_reps_free(rs_live_rep_desc *reps, size_t count) {
    if (!reps) return;
    for (size_t i = 0; i < count; i++) {
        free(reps[i].rep_id);
        free(reps[i].kind);
    }
    free(reps);
}

uint8_t *rs_live_take_after(rs_live *live, const char *stream_id, int rep_index,
                            long long after_seq, long long *out_seq,
                            double *out_duration, size_t *out_len) {
    if (!live || !stream_id || !out_len || !out_seq || rep_index < 0) return NULL;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    uint8_t *copy = NULL;
    if (st) {
        pthread_mutex_lock(&st->mu);
        if ((size_t)rep_index < st->nreps) {
            live_rep *r = st->reps[rep_index];
            // segs is kept in ascending sequence order by rep_append_locked, so
            // the first entry past the cursor is the one to send. A tail that
            // fell behind far enough for its next segment to have been pruned
            // lands on the oldest one still held instead — the gap is real and
            // already lost, and stalling forever would be worse.
            for (size_t j = 0; j < r->nsegs; j++) {
                if (r->segs[j].seq <= after_seq || !r->segs[j].complete) continue;
                size_t len = r->segs[j].len;
                copy = (uint8_t *)malloc(len ? len : 1);
                if (copy) {
                    memcpy(copy, r->segs[j].data, len);
                    *out_len = len;
                    *out_seq = r->segs[j].seq;
                    if (out_duration) *out_duration = r->segs[j].duration;
                }
                break;
            }
        }
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return copy;
}

char *rs_live_status_line(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return NULL;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    char *out = NULL;
    if (st) {
        sbuf b;
        sb_init(&b);
        pthread_mutex_lock(&st->mu);
        sb_addf(&b, "master %s", st->master ? "ready" : "pending");
        for (size_t i = 0; i < st->nreps; i++) {
            live_rep *r = st->reps[i];
            sb_addf(&b, "; %s (%s) %lu held, seq %lld-%lld, %lld disc dropped, %.1f MB, %lld polls",
                    r->rep_id, r->kind, (unsigned long)r->nsegs,
                    r->nsegs ? r->segs[0].seq : 0,
                    r->nsegs ? r->segs[r->nsegs - 1].seq : 0, r->dropped_disc,
                    (double)r->bytes / (1024.0 * 1024.0), r->polls);
        }
        pthread_mutex_unlock(&st->mu);
        out = b.p;
    }
    pthread_mutex_unlock(&live->mu);
    return out;
}

bool rs_live_last_error(rs_live *live, const char *stream_id, char *out, size_t cap) {
    if (out && cap) out[0] = '\0';
    if (!live || !stream_id || !out || !cap) return false;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    if (st) {
        pthread_mutex_lock(&st->err_mu);
        snprintf(out, cap, "%s", st->last_error);
        pthread_mutex_unlock(&st->err_mu);
    }
    pthread_mutex_unlock(&live->mu);
    return out[0] != '\0';
}

double rs_live_realtime(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return -1;
    double slowest = -1;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    if (st) {
        pthread_mutex_lock(&st->mu);
        double now = now_seconds();
        for (size_t i = 0; i < st->nreps; i++) {
            const live_rep *r = st->reps[i];
            if (!r || r->rt_at <= 0 || now - r->rt_at > 4 * RS_LIVE_REPORT_INTERVAL) continue;
            if (slowest < 0 || r->rt < slowest) slowest = r->rt;
        }
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return slowest;
}

long long rs_live_drain_ingest(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return 0;
    long long bytes = 0;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    if (st) {
        pthread_mutex_lock(&st->mu);
        bytes = st->ingest_bytes;
        st->ingest_bytes = 0;
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return bytes;
}

bool rs_live_resume(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return false;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    bool resumed = false;
    if (st) {
        pthread_mutex_lock(&st->mu);
        if (st->terminal == 1) {
            st->terminal = 0;
            // A new source gets a new stall clock: the time spent parked while
            // the session was refreshed is not the source failing to deliver.
            st->last_media_progress = now_seconds();
            resumed = true;
            pthread_cond_broadcast(&st->cv);
        }
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    if (resumed) lg(st, "info", "liveResume", NULL, 0, -1, "new session source applied — polling again without a restart");
    return resumed;
}

int rs_live_condition(rs_live *live, const char *stream_id) {
    if (!live || !stream_id) return 0;
    pthread_mutex_lock(&live->mu);
    live_stream *st = stream_find_locked(live, stream_id);
    int result = 0;
    if (st) {
        pthread_mutex_lock(&st->mu);
        result = st->terminal;
        if (result == 2 && now_seconds() < st->finished_at) result = 0;
        if (!result && !st->static_complete && st->source_policy.stalled_seconds > 0 &&
            now_seconds() - st->last_media_progress >= st->source_policy.stalled_seconds) result = 1;
        pthread_mutex_unlock(&st->mu);
    }
    pthread_mutex_unlock(&live->mu);
    return result;
}
