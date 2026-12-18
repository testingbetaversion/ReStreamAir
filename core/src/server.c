#include "restream.h"
#include "rs_common.h"
#include "rs_auth.h"
#include "rs_cdm.h"
#include "rs_url.h"
#include "rs_cenc.h"
#include "rs_hls_decrypt.h"
#include "rs_ffargs.h"
#include "rs_json.h"
#include "rs_live.h"
#include "rs_logo.h"
#include "rs_m3u8.h"
#include "rs_metrics.h"
#include "rs_mpegts.h"
#include "rs_tsout.h"
#include "rs_netmatch.h"
#include "rs_nm3u8dlre.h"
#include "rs_panel.h"
#include "rs_provider_options.h"
#include "rs_script.h"
#include "rs_state.h"
#include "rs_internal.h"
#include "rs_file_gate.h"
#include "rs_sysstats.h"
#include "../deps/mongoose.h"
#ifdef RS_HAVE_ZLIB
#define ZLIB_CONST
#include <zlib.h>
#endif
#include <stdarg.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <ctype.h>
#include <errno.h>
#include <math.h>
#include <sys/stat.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
// live.c spawns threads unconditionally (director/rep/prefetch workers), so the
// same primitives are needed here for the log ring those workers write into.
// rs_thread.h is <pthread.h> on POSIX and a SRWLOCK/CONDITION_VARIABLE shim on
// Windows, so there is exactly one spelling of this in the tree.
#include "rs_thread.h"
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define RS_MKDIR(path) _mkdir(path)
#else
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#define RS_MKDIR(path) mkdir((path), 0755)
#endif

// In-memory log ring buffer. Each entry is a panel/stream event the Logs tab
// renders: the synthetic stream id "__panel__" holds server/auth/start-stop and
// access lines, "script:<providerId>" holds script output, and real stream ids
// hold per-stream fetch/download activity.
//
// Sized for the live engine, which reports every poll, every segment, every
// discontinuity and every prune for every representation of every running
// stream. At roughly one line per segment per rendition that is a few thousand
// lines an hour per stream, so the ring has to be deep enough to still hold
// something useful from before whatever the user is currently investigating.
#define RS_LOG_CAP 20000
// Debug entries (level "debug") live in a ring of their own so a verbose session
// — one line per HTTP attempt, with headers and timings — cannot push the normal
// history out. They are only recorded while verbose logging is on: forced by
// --verbose, or leased for RS_DEBUG_LEASE_MS by each /api/logs?verbose=1 read.
#define RS_DEBUG_LOG_CAP 20000
#define RS_DEBUG_LEASE_MS 60000.0
typedef struct {
    double ts_ms;     // milliseconds since the epoch (what the UI's Date() wants)
    char *level;      // "info" | "warn" | "error" | "debug"
    char *sid;        // stream id / "__panel__" / "script:<id>"
    char *event;
    char *message;    // optional detail
    char *url;        // optional
    long status;      // optional HTTP status (0 = none)
    long long bytes;  // optional byte count (-1 = none)
} rs_log_entry;

// An in-flight HLS-passthrough fetch (playlist or segment/key/init), dispatched
// to a worker thread so it never blocks the mongoose poll loop. Full definition
// and the machinery around it sit just above serve_hls_playlist, the only
// callers. Forward-declared here so restream_server can hold the pending list.
typedef struct rs_pending_job rs_pending_job;

// Per-sid "cleared before" cutoffs for the log ring — see log_clear_cutoff,
// defined with log_clear/log_view further down. Forward-declared here so
// restream_server can hold the list.
typedef struct rs_log_clear_entry rs_log_clear_entry;

// Direct-link viewers and the per-stream MPEG-TS muxes they share. Full
// definitions sit with the direct-link routes further down; forward-declared
// here so restream_server can hold the lists.
typedef struct rs_direct_client rs_direct_client;
typedef struct rs_ts_client rs_ts_client;
typedef struct rs_ts_session rs_ts_session;
typedef struct rs_ts_retired rs_ts_retired;

// Provider webhook configuration is copied out of the mutable state DOM into
// this small immutable-under-lock cache. Live workers can therefore route an
// error without racing a provider/stream edit on the mongoose thread.
typedef struct rs_webhook_target {
    char *provider_id;
    char *provider_name;
    char *url;
    char **stream_ids;
    char **stream_names;
    size_t stream_count;
    double last_queued_ms;
    unsigned suppressed;
    struct rs_webhook_target *next;
} rs_webhook_target;

// What an alert says about a stream. Streams alert only on outages (see
// "outage alerts" below); RS_ALERT_ERROR is the plain per-error alert that
// provider-script failures (not tied to one stream) still use.
enum {
    RS_ALERT_ERROR = 0,
    RS_ALERT_DOWN,
    RS_ALERT_RECOVERED,
    RS_ALERT_LOOP,
    RS_ALERT_STOPPED,
};

typedef struct rs_webhook_job {
    char *url;
    char *provider_name;
    char *stream_name;
    char *event;
    char *message;
    char *extra_name;   // optional fourth field, e.g. "Down for"
    char *extra_value;
    long status;
    unsigned suppressed;
    int kind;
    bool test;
    struct rs_webhook_job *next;
} rs_webhook_job;

// Per-stream outage tracking, guarded by webhook_mu. Exists only for a stream
// that has reported a failure since it last started.
#define RS_ALERT_LOOP_N 3
typedef struct rs_alert_state {
    char *sid;
    bool failing;            // a failure seen and not yet cleared by healthy media
    bool down;               // the down (or restart-loop) alert went out
    bool loop_alerted;
    double bad_since_ms;     // start of this failure episode
    double last_bad_ms;
    double last_ok_ms;       // last sign of media flowing
    double restarts[RS_ALERT_LOOP_N];  // most recent restart times, a ring
    unsigned restart_next;
    unsigned episode_restarts;
    char *reason_event;
    char *reason;
    char *detail;            // a failed script's output, shown under the reason
    struct rs_alert_state *next;
} rs_alert_state;

#define RS_FETCH_POOL 24

struct restream_server {
    struct mg_mgr mgr;
    struct mg_connection *c;
    bool is_running;
    bool wakeup_ok;          // mg_wakeup_init succeeded — async fetches are safe to dispatch
    char *web_root;         // static file directory, or NULL
    rs_state state;         // state.json as a preserved DOM
    rs_auth *auth;          // admin accounts + sessions
    rs_sysstats *sysstats;  // live host stats for the monitoring view
    rs_metrics *metrics;    // per-stream client/bytes network monitor
    rs_pending_job *pending_head; // async jobs waiting on a worker or on event-loop delivery
    unsigned pending_workers;       // worker threads that may still touch the server/mgr
    pthread_mutex_t pending_mu;     // guards pending_head, pending_workers, and per-job lifecycle flags
    pthread_cond_t pending_cv;      // signalled whenever pending job ownership changes
    bool ffmpeg_install_running;    // guarded by pending_mu; installer thread holds the server alive
    pthread_mutex_t logo_mu;        // serialises RS_PENDING_LOGO workers' access to logo_cache (not itself thread-safe)
    // Keys the live engine asked for mid-stream (a key rotation). Engine
    // threads only queue here; the event loop turns them into cdm jobs.
    pthread_mutex_t key_req_mu;
    struct { char sid[160]; char kid[33]; } key_req[32];
    size_t key_req_n;
    char pipeline_feed_key[65];  // random per-process credential, accepted only from this host
    char pipeline_feed_origin[256];
    uint16_t listen_port;   // the port actually bound, which is what /api/state must report
    // A restart requested from Settings. Restarting replaces this process, so it
    // cannot happen inside the request handler — the reply would never reach the
    // browser. The one-second timer performs it instead, by which point mongoose
    // has flushed the response and the operator has seen it succeed.
    bool restart_pending;
    long long last_backup_s;  // newest backup's time; -1 until read from disk
    // HLS pass-through delivery speed, poll thread only:
    // {streamId: {renditionDir: {"r": seconds of media per second of fetch, "t": unix s}}}
    rs_json *speed;
    // Shared HLS pass-through segments, poll thread only: one upstream fetch
    // per segment however many viewers ask for it (see seg_cache_serve).
    struct rs_seg_entry *seg_cache;
    size_t seg_cache_bytes;
    // Persistent workers for HLS pass-through fetches. A thread per request
    // threw its libcurl handle away with it, so every playlist and segment paid
    // a fresh TCP + TLS handshake to the proxy and again to the origin — over a
    // distant proxy that was ~1.5s of a ~2.2s time-to-first-byte, per request.
    // These threads keep their handle (and its warm connections) between jobs.
    pthread_mutex_t fetch_mu;
    pthread_cond_t fetch_cv;
    rs_pending_job *fetch_head, *fetch_tail;
    pthread_t fetch_threads[RS_FETCH_POOL];
    int fetch_threads_n;
    int fetch_idle;     // threads waiting for work
    int fetch_queued;   // jobs queued but not yet picked up
    bool fetch_stop;
    unsigned long long next_start_token;
    rs_json *provider_timers; // event-loop-owned scheduling state, never persisted
    rs_live *live;          // background DASH->HLS engines, one per running stream
    rs_direct_client *direct_head;  // open fMP4 byte-tail viewers
    rs_ts_client *ts_head;          // open muxed-MPEG-TS viewers
    rs_ts_session *ts_sessions;     // one mux per stream with .ts viewers/outputs on it
    rs_ts_retired *tsout_retired;   // native TS outputs stopped, awaiting worker exit
    struct rs_od_waiter *od_waiters; // viewers held while an On Demand stream starts
    size_t od_count, od_cap;
    rs_logo_cache *logo_cache;
    rs_file_gate *file_gate;        // bounds served files: open limit, wait queue, open timeout
    uint64_t file_gate_rejected_logged;
    uint64_t file_gate_timed_out_logged;
    rs_log_entry log_ring[RS_LOG_CAP];
    size_t log_head;        // next write slot
    size_t log_count;       // entries in use (<= RS_LOG_CAP)
    rs_log_clear_entry *log_clears; // per-sid "cleared before" cutoffs; guarded by log_mu
    // The same entries, appended to logs/YYYY-MM-DD.jsonl (owner-only) so they
    // survive restarts and can be read on the box itself. Guarded by log_mu.
    FILE *log_file;
    int log_file_day;               // yyyymmdd of log_file, 0 = none open
    rs_log_entry *debug_ring;       // RS_DEBUG_LOG_CAP entries; guarded by log_mu
    size_t debug_head;
    size_t debug_count;
    double debug_until_ms;          // verbose lease from /api/logs?verbose=1; guarded by log_mu
    pthread_mutex_t log_mu; // the live engine's worker threads write here too
    pthread_mutex_t webhook_mu;
    pthread_cond_t webhook_cv;
    pthread_t webhook_thread;
    bool webhook_thread_started;
    bool webhook_stop;
    rs_webhook_target *webhook_targets;
    rs_webhook_job *webhook_head;
    rs_webhook_job *webhook_tail;
    size_t webhook_count;
    rs_alert_state *alerts;
};

// A live Server-Sent Events subscriber is marked in mongoose's per-connection
// scratch space, so the broadcast timer can find them.
#define RS_SSE_MARKER 'S'

// Copied into Mongoose's scratch bytes (which need not be aligned).
typedef struct {
    char marker;
    bool override_interval;
    uint32_t interval_ms;
    uint64_t last_frame_ms;
    uint64_t last_write_ms;
} rs_sse_state;
_Static_assert(sizeof(rs_sse_state) <= MG_DATA_SIZE, "SSE state exceeds connection scratch space");

#define RS_REFRESH_MIN_MS 100
#define RS_REFRESH_MAX_MS 3600000
static const struct { const char *name; uint32_t fallback; } refresh_fields[] = {
    {"eventsIntervalMs", 1000}, {"stateRefreshMs", 4000},
    {"logsRefreshMs", 2000}, {"activityRefreshMs", 1000},
};

// Periodic state.json backups (see rs_state_backup). They land in backups/
// beside state.json, which is the working directory.
#define RS_BACKUP_DIR "backups"
#define RS_BACKUP_HOURS_DEFAULT 24
#define RS_BACKUP_KEEP_DEFAULT 14

static long long backup_setting(restream_server_t *s, const char *name, long long fallback) {
    const rs_json *settings = rs_json_obj_get(s->state.root, "settings");
    return (long long)rs_json_obj_num(settings, name, (double)fallback);
}

static bool valid_refresh_ms(double value) {
    return isfinite(value) && (value == 0 ||
        (value >= RS_REFRESH_MIN_MS && value <= RS_REFRESH_MAX_MS && (double)(uint32_t)value == value));
}

static uint32_t refresh_ms(restream_server_t *s, size_t field) {
    const rs_json *settings = rs_json_obj_get(s->state.root, "settings");
    double value = rs_json_obj_num(settings, refresh_fields[field].name, refresh_fields[field].fallback);
    return valid_refresh_ms(value) ? (uint32_t)value : refresh_fields[field].fallback;
}

static rs_json *refresh_view(restream_server_t *s) {
    rs_json *out = rs_json_new_obj();
    for (size_t i = 0; i < sizeof(refresh_fields) / sizeof(refresh_fields[0]); i++)
        rs_json_obj_set_int(out, refresh_fields[i].name, refresh_ms(s, i));
    return out;
}

// The probe/fetch handlers are registered by the C++ app; the core only calls
// through them, so libcurl/libxml2 never reach a core-only build. Declared here so
// everything below (including the logo fetcher and the live engine) can
// reference them before their setters are defined.
static restream_probe_fn g_probe_handler = NULL;
static restream_epg_fn g_epg_handler = NULL;
static restream_fetch_fn g_fetch_handler = NULL;
static restream_webhook_fn g_webhook_handler = NULL;
static restream_proxy_stats_fn g_proxy_stats_handler = NULL;
static restream_stream_traffic_fn g_stream_traffic_handler = NULL;
static restream_proxy_test_fn g_proxy_test_handler = NULL;
static restream_dash_fn g_dash_handler = NULL;
static restream_service_status_fn g_service_status = NULL;
static restream_service_action_fn g_service_action = NULL;
static restream_pipeline_start_fn g_pipeline_start = NULL;
static restream_pipeline_stop_fn g_pipeline_stop = NULL;
static restream_pipeline_running_fn g_pipeline_running = NULL;
static restream_pipeline_poll_fn g_pipeline_poll = NULL;

// The live-engine control plane is defined with the playback handlers, further
// down, but the /api/streams/*/start|stop|update|delete routes above them have
// to be able to start and stop engines.
static int live_sync_stream(restream_server_t *s, const char *stream_id);
static void live_stop_stream(restream_server_t *s, const char *stream_id);
static int pipeline_sync_stream(restream_server_t *s, const char *stream_id,
                                char *errbuf, size_t errbuf_len);
static void pipeline_stop_stream(const char *stream_id);
static int ts_output_sync_stream(restream_server_t *s, const char *stream_id,
                                 char *errbuf, size_t errbuf_len);
static void ts_output_stop_stream(restream_server_t *s, const char *stream_id);
static void tsout_reap(restream_server_t *s, bool all);
static void live_sync_all(restream_server_t *s);
static void provider_maintenance(restream_server_t *s);
// On Demand streams; see on_demand_intercept.
#define RS_OD_WAIT_S 45.0     // how long a viewer is held for a start
#define RS_OD_IDLE_S 60.0     // no viewer this long -> an On Demand stream stops
#define RS_OD_MAX_WAITERS 256
static void on_demand_free(restream_server_t *s);
static void backup_tick(restream_server_t *s);
static double stream_delivery_speed(restream_server_t *server, const char *stream_id);
static void speed_prune(restream_server_t *server);
static char *playback_key(struct mg_http_message *hm);

// True for a stream the internal live engine runs: a DASH source on the
// default input, or an HLS source given the "engine" input mode (the engine's
// prefetch, decryption and MPEG-TS outputs instead of per-request pass-through).
static bool stream_uses_engine(const rs_json *stream) {
    const char *kind = rs_json_obj_str(stream, "kind", "mpd");
    const char *input = rs_json_obj_str(stream, "inputMode", "internal");
    return (!strcmp(kind, "mpd") && !strcmp(input, "internal")) ||
           (!strcmp(kind, "m3u8") && !strcmp(input, "engine"));
}

static bool stream_has_extra_ts_outputs(const rs_json *stream) {
    const rs_json *extra = rs_json_obj_get(stream, "tsOutputs");
    return extra && rs_json_type_of(extra) == RS_JSON_ARR && rs_json_arr_len(extra) > 0;
}

// Outputs the internal engine drives natively. hls and customPipe always belong
// to the engine when the stream itself does (customPipe is a program fed the
// muxed TS, not an FFmpeg command line). SRT Server and UDP/SRT are native when
// their target parses and, for SRT, this build has libsrt; otherwise they keep
// the existing FFmpeg supervisor fallback. A stream with extra tsOutputs is
// also owned by the internal engine, since those sinks only exist there.
static bool stream_engine_owns_output(const rs_json *stream) {
    const char *output = rs_json_obj_str(stream, "outputMode", "hls");
    if (!strcmp(output, "hls") || !strcmp(output, "customPipe")) return true;
    if (stream_has_extra_ts_outputs(stream)) return true;
    if (!strcmp(output, "srtServer") || !strcmp(output, "udpSrt")) {
        const char *target = rs_json_obj_str(stream, "outputTarget", "");
        return rs_tsout_probe(output, target, NULL, 0) == 0;
    }
    return false;
}
struct rs_seg_entry;
static void seg_cache_complete(restream_server_t *server, rs_pending_job *fetch);
static bool seg_cache_serve(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf);
static void seg_cache_evict(restream_server_t *server, bool everything);
static void record_delivery_speed(restream_server_t *server, const rs_pending_job *pf);
static void pending_job_finish_item(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf);
static int backup_now(restream_server_t *s, char *name, size_t name_cap);
static int clear_provider_session(const char *provider_id);
static bool provider_job_busy(restream_server_t *s, const rs_json *provider);
static rs_json *provider_timer(restream_server_t *s, const char *id);
static bool reset_idle_provider_session(restream_server_t *s, const rs_json *provider);
static const rs_json *provider_of(rs_state *st, const rs_json *stream);
static const char *stream_source_target(const rs_json *stream);

// Forward declaration: query helpers are defined with the routing code below,
// but the playback handlers above them need it.
static char *query_var(struct mg_http_message *hm, const char *name);
static char *query_encode(const char *s);

// Forward declarations: the async HLS-passthrough fetch machinery is defined
// just above serve_hls_playlist (its only dispatcher), but ev_handler,
// restream_server_create and restream_server_destroy all need to reach it.
static void pending_job_cancel(restream_server_t *s, unsigned long conn_id);
static void pending_job_finish(restream_server_t *s, struct mg_connection *c, struct mg_str *data);
static void pending_job_wait_idle(restream_server_t *s);
static void webhook_rebuild_targets(restream_server_t *s);
static bool webhook_enqueue_test(restream_server_t *s, const char *provider_id);
static void log_record(restream_server_t *s, const char *sid, const char *level,
                       const char *event, const char *url, long status, long long bytes,
                       const char *message);
static char *primary_proxy(const char *list);
static char *effective_proxy(const rs_json *provider, const rs_json *stream, bool category_on);
static rs_json *proxy_view(const rs_json *provider, const char *list);
static char *effective_headers(const rs_json *provider, const rs_json *stream, const char *field);
static void pending_job_finish_buffer(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf);

// Forward declaration: apply_cenc is defined between serve_hls_playlist and
// serve_restream_item, but pending_job_finish_item (defined just above
// serve_hls_playlist) needs it too.
static uint8_t *apply_cenc(const char *decryption_keys, const char *selected_kid,
                           bool is_map, uint8_t *body, size_t body_len,
                           size_t *out_len, bool *transformed);

// Forward declarations: dispatch_logo_lookup/dispatch_probe/dispatch_script_action
// are defined alongside pending_job_dispatch (just above serve_hls_playlist),
// but handle_api — defined well before that — is their only caller. Each always
// replies to `c` itself, either immediately with an error or (once dispatched)
// asynchronously once the worker finishes.
static void dispatch_logo_lookup(restream_server_t *server, struct mg_connection *c, const char *name);
static void dispatch_probe(restream_server_t *server, struct mg_connection *c,
                           char *url, char *proxy, char *headers,
                           bool force_ipv6, bool rotate_proxies, const rs_json *provider,
                           const rs_json *stream, const rs_json *mirrors);
static void dispatch_script_action(restream_server_t *server, struct mg_connection *c,
                                   const char *sid, const char *action, const char *script_path,
                                   char **args, int argc, double timeout, char *proxies);
static bool dispatch_stream_start(restream_server_t *server, struct mg_connection *c,
                                  struct mg_http_message *hm, const char *stream_id,
                                  const char *ip);

static char *logo_fetch_wrapper(const char *url, void *ctx) {
    (void)ctx;
    if (!g_fetch_handler) return NULL;
    char *body = NULL;
    size_t body_len = 0;
    long status = 0;
    char err[128] = {0};
    int rc = g_fetch_handler(url, NULL, NULL, NULL, NULL, NULL, 0, 0, &body, &body_len, &status,
                             NULL, NULL, NULL, err, sizeof(err), 30000, NULL, NULL, NULL);
    if (rc == 0 && status == 200 && body) return body;
    free(body);
    return NULL;
}

// --- log store -------------------------------------------------------------

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_REALTIME, &t);
    return (double)t.tv_sec * 1000.0 + (double)t.tv_nsec / 1e6;
}

#define RS_WEBHOOK_QUEUE_CAP 64
#define RS_WEBHOOK_BURST_MS 5000.0

static void webhook_target_free(rs_webhook_target *t) {
    if (!t) return;
    free(t->provider_id);
    free(t->provider_name);
    free(t->url);
    for (size_t i = 0; i < t->stream_count; i++) {
        if (t->stream_ids) free(t->stream_ids[i]);
        if (t->stream_names) free(t->stream_names[i]);
    }
    free(t->stream_ids);
    free(t->stream_names);
    free(t);
}

static void webhook_targets_free(rs_webhook_target *head) {
    while (head) {
        rs_webhook_target *next = head->next;
        webhook_target_free(head);
        head = next;
    }
}

static void webhook_job_free(rs_webhook_job *job) {
    if (!job) return;
    free(job->url);
    free(job->provider_name);
    free(job->stream_name);
    free(job->event);
    free(job->message);
    free(job->extra_name);
    free(job->extra_value);
    free(job);
}

static void alert_state_free(rs_alert_state *a) {
    if (!a) return;
    free(a->sid);
    free(a->reason_event);
    free(a->reason);
    free(a->detail);
    free(a);
}

static bool webhook_url_valid(const char *url) {
    return url && (strncmp(url, "https://", 8) == 0 || strncmp(url, "http://", 7) == 0);
}

static char *webhook_redact_message(const char *message) {
    const char *input = message && message[0] ? message : "An error was reported.";
    rs_buf out = RS_BUF_INIT;
    for (const char *p = input; *p;) {
        bool url = strncmp(p, "https://", 8) == 0 || strncmp(p, "http://", 7) == 0;
        // Scripts print access tokens (JWTs, "Bearer …") in their tracebacks;
        // an alert channel is no place for a live session token.
        bool at_word = p == input || !(isalnum((unsigned char)p[-1]) || p[-1] == '_' || p[-1] == '-');
        if (at_word && strncmp(p, "eyJ", 3) == 0) {
            size_t n = 0;
            while (isalnum((unsigned char)p[n]) || p[n] == '_' || p[n] == '-' || p[n] == '.' || p[n] == '=') n++;
            if (n >= 40) { rs_buf_append_str(&out, "[redacted token]"); p += n; continue; }
        }
        if (strncmp(p, "Bearer ", 7) == 0 || strncmp(p, "bearer ", 7) == 0) {
            rs_buf_append_str(&out, "Bearer [redacted]");
            p += 7;
            while (*p && *p != ' ' && *p != '\'' && *p != '"' && *p != '\n' && *p != ',' && *p != '}') p++;
            continue;
        }
        if (!url) {
            rs_buf_append_char(&out, *p++);
            continue;
        }
        rs_buf_append_str(&out, "[redacted URL]");
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
               *p != '"' && *p != '<' && *p != '>') p++;
    }
    char *redacted = rs_buf_take(&out);
    return redacted ? redacted : rs_strdup("An error was reported.");
}

static void webhook_rebuild_targets(restream_server_t *s) {
    rs_webhook_target *fresh = NULL;
    const rs_json *providers = rs_state_providers(&s->state);
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *provider = rs_json_arr_at(providers, i);
        const char *url = rs_json_obj_str(provider, "errorWebhookUrl", "");
        if (!webhook_url_valid(url)) continue;
        rs_webhook_target *t = (rs_webhook_target *)calloc(1, sizeof(*t));
        if (!t) continue;
        t->provider_id = rs_strdup(rs_json_obj_str(provider, "id", ""));
        t->provider_name = rs_strdup(rs_json_obj_str(provider, "name", "Provider"));
        t->url = rs_strdup(url);
        const rs_json *streams = rs_json_obj_get(provider, "streams");
        t->stream_count = rs_json_arr_len(streams);
        t->stream_ids = (char **)calloc(t->stream_count ? t->stream_count : 1, sizeof(char *));
        t->stream_names = (char **)calloc(t->stream_count ? t->stream_count : 1, sizeof(char *));
        if (!t->provider_id || !t->provider_name || !t->url || !t->stream_ids || !t->stream_names) {
            webhook_target_free(t);
            continue;
        }
        for (size_t j = 0; j < t->stream_count; j++) {
            const rs_json *stream = rs_json_arr_at(streams, j);
            t->stream_ids[j] = rs_strdup(rs_json_obj_str(stream, "id", ""));
            t->stream_names[j] = rs_strdup(rs_json_obj_str(stream, "name", "Stream"));
        }
        t->next = fresh;
        fresh = t;
    }

    pthread_mutex_lock(&s->webhook_mu);
    rs_webhook_target *old = s->webhook_targets;
    // Ordinary state mutations (including Start/Stop) rebuild this cache. Keep
    // the provider's burst window when its webhook did not change, otherwise a
    // button click could accidentally reset the Discord flood protection.
    for (rs_webhook_target *n = fresh; n; n = n->next) {
        for (rs_webhook_target *o = old; o; o = o->next) {
            if (strcmp(n->provider_id, o->provider_id) == 0 && strcmp(n->url, o->url) == 0) {
                n->last_queued_ms = o->last_queued_ms;
                n->suppressed = o->suppressed;
                break;
            }
        }
    }
    s->webhook_targets = fresh;
    pthread_mutex_unlock(&s->webhook_mu);
    webhook_targets_free(old);
}

static rs_webhook_target *webhook_target_for_sid_locked(restream_server_t *s, const char *sid,
                                                         const char **stream_name) {
    if (!sid) return NULL;
    const char *script_provider = strncmp(sid, "script:", 7) == 0 ? sid + 7 : NULL;
    for (rs_webhook_target *t = s->webhook_targets; t; t = t->next) {
        if (script_provider && strcmp(t->provider_id, script_provider) == 0) {
            *stream_name = "Provider script";
            return t;
        }
        for (size_t i = 0; i < t->stream_count; i++) {
            if (t->stream_ids[i] && strcmp(t->stream_ids[i], sid) == 0) {
                *stream_name = t->stream_names[i] ? t->stream_names[i] : "Stream";
                return t;
            }
        }
    }
    return NULL;
}

static bool webhook_queue_locked(restream_server_t *s, rs_webhook_target *target,
                                 const char *stream_name, const char *event,
                                 const char *message, long status, bool test,
                                 int kind, const char *extra_name, const char *extra_value) {
    if (!target || s->webhook_count >= RS_WEBHOOK_QUEUE_CAP) return false;
    rs_webhook_job *job = (rs_webhook_job *)calloc(1, sizeof(*job));
    if (!job) return false;
    job->url = rs_strdup(target->url);
    job->provider_name = rs_strdup(target->provider_name);
    job->stream_name = rs_strdup(stream_name ? stream_name : "Provider");
    job->event = rs_strdup(event ? event : "error");
    job->message = webhook_redact_message(message);
    job->status = status;
    // Outage alerts are rare by construction; only plain errors share the
    // provider's burst window and report what it swallowed.
    job->suppressed = kind == RS_ALERT_ERROR ? target->suppressed : 0;
    job->kind = kind;
    job->test = test;
    if (extra_name && extra_value) {
        job->extra_name = rs_strdup(extra_name);
        job->extra_value = rs_strdup(extra_value);
    }
    if (!job->url || !job->provider_name || !job->stream_name || !job->event || !job->message) {
        webhook_job_free(job);
        return false;
    }
    if (kind == RS_ALERT_ERROR) target->suppressed = 0;
    if (s->webhook_tail) s->webhook_tail->next = job;
    else s->webhook_head = job;
    s->webhook_tail = job;
    s->webhook_count++;
    pthread_cond_signal(&s->webhook_cv);
    return true;
}

// --- outage alerts -------------------------------------------------------------
// A stream used to send every error-level log line to its provider's webhook,
// so a channel saw a "fallingBehind" at 0.94x every few minutes per stream and
// the alerts that mattered drowned. A stream now alerts only on transitions:
//   down       a failure has lasted RS_ALERT_DOWN_MS with no media since
//   restart loop  RS_ALERT_LOOP_N restarts inside RS_ALERT_LOOP_MS
//   recovered  media flowing again with no failure for RS_ALERT_QUIET_MS
//   stopped    a stream that was down was stopped or reached its end
// A failure that clears inside the grace period (one restart that works, one
// slow minute) sends nothing. Degradation that keeps media flowing stays in
// the log. Provider-script failures not tied to one stream still alert at once.
// Grace before "down"; RESTREAMAIR_ALERT_DOWN_SECONDS overrides it (read at
// startup), e.g. a test that cannot wait 90 s.
#define RS_ALERT_DOWN_MS (90.0 * 1000.0)
static double g_alert_down_ms = RS_ALERT_DOWN_MS;
// Longer than the engine's 60s throughput window (RS_LIVE_SUSTAIN_INTERVAL),
// so a stream still reporting "media stopped" each window cannot look quiet
// between two reports and flap recovered/down.
#define RS_ALERT_QUIET_MS (150.0 * 1000.0)
#define RS_ALERT_LOOP_MS (10.0 * 60.0 * 1000.0)
#define RS_ALERT_TICK_MS 5000.0
// A sustained-throughput report below this is "media stopped", not "slow".
#define RS_ALERT_STALL_X 0.5

static rs_alert_state *alert_find_locked(restream_server_t *s, const char *sid, bool create) {
    for (rs_alert_state *a = s->alerts; a; a = a->next)
        if (strcmp(a->sid, sid) == 0) return a;
    if (!create) return NULL;
    rs_alert_state *a = (rs_alert_state *)calloc(1, sizeof(*a));
    if (!a || !(a->sid = rs_strdup(sid))) { free(a); return NULL; }
    a->next = s->alerts;
    s->alerts = a;
    return a;
}

static void alert_drop_locked(restream_server_t *s, rs_alert_state *gone) {
    for (rs_alert_state **pp = &s->alerts; *pp; pp = &(*pp)->next) {
        if (*pp == gone) {
            *pp = gone->next;
            alert_state_free(gone);
            return;
        }
    }
}

static void alert_format_duration(double ms, char *out, size_t cap) {
    long secs = ms > 0 ? (long)(ms / 1000.0 + 0.5) : 0;
    if (secs >= 3600) snprintf(out, cap, "%ldh %02ldm", secs / 3600, (secs % 3600) / 60);
    else if (secs >= 60) snprintf(out, cap, "%ldm %02lds", secs / 60, secs % 60);
    else snprintf(out, cap, "%lds", secs);
}

static void alert_send_locked(restream_server_t *s, rs_alert_state *a, int kind, double now) {
    const char *stream_name = NULL;
    rs_webhook_target *target = webhook_target_for_sid_locked(s, a->sid, &stream_name);
    if (!target) return;
    const char *reason = a->reason && a->reason[0] ? a->reason : "The stream stopped delivering media.";
    char duration[32], count[64];
    alert_format_duration(now - a->bad_since_ms, duration, sizeof(duration));
    rs_buf m = RS_BUF_INIT;
    const char *event = a->reason_event ? a->reason_event : "error";
    const char *extra_name = NULL, *extra_value = NULL;
    switch (kind) {
    case RS_ALERT_DOWN:
        rs_buf_append_str(&m, reason);
        if (a->episode_restarts > 0) {
            snprintf(count, sizeof(count), "%u", a->episode_restarts);
            extra_name = "Restarts"; extra_value = count;
        }
        break;
    case RS_ALERT_LOOP:
        rs_buf_appendf(&m, "Restarted %d times in %d minutes and still failing. Last error: %s",
                       RS_ALERT_LOOP_N, (int)(RS_ALERT_LOOP_MS / 60000.0), reason);
        extra_name = "Down for"; extra_value = duration;
        break;
    case RS_ALERT_RECOVERED:
        rs_buf_appendf(&m, "Media is flowing again. It was down for %s.", duration);
        event = "recovered";
        extra_name = "Down for"; extra_value = duration;
        break;
    default:  // RS_ALERT_STOPPED
        rs_buf_appendf(&m, "The stream was stopped while it was down. Last error: %s", reason);
        event = "stopped";
        extra_name = "Down for"; extra_value = duration;
        break;
    }
    // A failed script's output goes last: the payload keeps the first line
    // and the end of a multi-line message, where a traceback names the error.
    if ((kind == RS_ALERT_DOWN || kind == RS_ALERT_LOOP) && a->detail && a->detail[0]) {
        rs_buf_append_char(&m, '\n');
        rs_buf_append_str(&m, a->detail);
    }
    char *message = rs_buf_take(&m);
    webhook_queue_locked(s, target, stream_name, event, message ? message : reason, 0, false,
                         kind, extra_name, extra_value);
    rs_free(message);
}

static void alert_bad_locked(restream_server_t *s, rs_alert_state *a, const char *event,
                             const char *message, bool restart, double now) {
    if (!a->failing) {
        a->failing = true;
        a->bad_since_ms = now;
        a->episode_restarts = 0;
    }
    a->last_bad_ms = now;
    free(a->reason_event);
    a->reason_event = rs_strdup(event);
    free(a->reason);
    a->reason = rs_strdup(message ? message : "");
    if (!restart) return;
    a->episode_restarts++;
    a->restarts[a->restart_next % RS_ALERT_LOOP_N] = now;
    a->restart_next++;
    if (a->loop_alerted || a->restart_next < RS_ALERT_LOOP_N) return;
    // The ring holds the last N restarts; the oldest is the slot about to be
    // overwritten next. All N inside the window is a loop.
    double oldest = a->restarts[a->restart_next % RS_ALERT_LOOP_N];
    if (now - oldest <= RS_ALERT_LOOP_MS) {
        alert_send_locked(s, a, RS_ALERT_LOOP, now);
        a->loop_alerted = true;
        a->down = true;
    }
}

// Runs every RS_ALERT_TICK_MS on the webhook thread: fires "down" once a
// failure has outlasted the grace period, and "recovered" once media has
// flowed with no failure for RS_ALERT_QUIET_MS.
static void alert_tick_locked(restream_server_t *s, double now) {
    rs_alert_state *a = s->alerts;
    while (a) {
        rs_alert_state *next = a->next;
        const char *unused = NULL;
        if (!webhook_target_for_sid_locked(s, a->sid, &unused)) {
            // Stream deleted, or its provider's webhook removed.
            alert_drop_locked(s, a);
            a = next;
            continue;
        }
        if (a->failing) {
            bool healthy = a->last_ok_ms > a->last_bad_ms && now - a->last_bad_ms >= RS_ALERT_QUIET_MS;
            if (healthy) {
                if (a->down) alert_send_locked(s, a, RS_ALERT_RECOVERED, now);
                a->failing = a->down = a->loop_alerted = false;
                free(a->detail);
                a->detail = NULL;
            } else if (!a->down && now - a->bad_since_ms >= g_alert_down_ms) {
                alert_send_locked(s, a, RS_ALERT_DOWN, now);
                a->down = true;
            }
        } else if (now - a->last_bad_ms > RS_ALERT_LOOP_MS) {
            // Healthy and long past its last restart: nothing left to track.
            alert_drop_locked(s, a);
        }
        a = next;
    }
}

// "START of <stream id> from <who> failed: …" is logged under __panel__.
static bool alert_start_failure_sid(const char *message, char *sid, size_t cap) {
    if (!message || strncmp(message, "START of ", 9) != 0) return false;
    const char *p = message + 9;
    size_t n = strcspn(p, " ");
    if (n == 0 || n >= cap || strncmp(p, "stream_", 7) != 0) return false;
    memcpy(sid, p, n);
    sid[n] = '\0';
    return true;
}

// Fed every log line (cheap string checks before the lock). Decides what a
// stream's line means for its outage state; only provider-script errors take
// the old immediate path.
static void alert_observe(restream_server_t *s, const char *sid, const char *level,
                          const char *event, const char *message, long status) {
    if (!sid || !event) return;
    bool error = level && strcmp(level, "error") == 0;
    char started_sid[96];
    if (error && strcmp(event, "streamStart") == 0 &&
        alert_start_failure_sid(message, started_sid, sizeof(started_sid)))
        sid = started_sid;

    enum { A_IGNORE, A_PLAIN, A_BAD, A_RESTART, A_OK, A_STOP, A_SCRIPT } what = A_IGNORE;
    if (strncmp(sid, "stream_", 7) != 0) {
        // A failed script logs its stderr line by line and once whole
        // (webhook_script_failure); only the whole one is alerted.
        if (error && strcmp(event, "scriptError") != 0 && strcmp(event, "scriptEnd") != 0)
            what = A_PLAIN;
    } else if (strcmp(event, "pollDone") == 0) {
        // "<rep>: +N segments …" with N > 0 is media flowing.
        const char *plus = message ? strstr(message, ": +") : NULL;
        if (plus && strtoul(plus + 3, NULL, 10) > 0) what = A_OK;
    } else if (!error) {
        if (strcmp(event, "ffmpegStart") == 0) what = A_OK;
        else if (strcmp(event, "streamStop") == 0 || strcmp(event, "eventRemoved") == 0 ||
                 strcmp(event, "streamDelete") == 0)
            what = A_STOP;
    } else if (strcmp(event, "scriptFailed") == 0) {
        what = A_SCRIPT;
    } else if (strcmp(event, "streamStart") == 0 || strcmp(event, "ffmpegStart") == 0 ||
               strcmp(event, "ffmpegSpawn") == 0 || strcmp(event, "ffmpegStalled") == 0 ||
               (message && strstr(message, "giving up on this engine"))) {
        what = A_RESTART;
    } else if (strcmp(event, "ffmpegHalted") == 0) {
        what = A_BAD;
    } else if (strcmp(event, "fallingBehind") == 0) {
        const char *x = message ? strstr(message, "publishing ") : NULL;
        if (x && strtod(x + 11, NULL) < RS_ALERT_STALL_X) what = A_BAD;
    }
    if (what == A_IGNORE) return;

    double now = now_ms();
    pthread_mutex_lock(&s->webhook_mu);
    if (what == A_PLAIN) {
        const char *stream_name = NULL;
        rs_webhook_target *target = webhook_target_for_sid_locked(s, sid, &stream_name);
        if (target) {
            if (target->last_queued_ms > 0 && now - target->last_queued_ms < RS_WEBHOOK_BURST_MS) {
                target->suppressed++;
            } else if (webhook_queue_locked(s, target, stream_name, event, message, status, false,
                                            RS_ALERT_ERROR, NULL, NULL)) {
                target->last_queued_ms = now;
            }
        }
    } else if (what == A_OK || what == A_STOP) {
        rs_alert_state *a = alert_find_locked(s, sid, false);
        if (a && what == A_OK) a->last_ok_ms = now;
        if (a && what == A_STOP) {
            if (a->down) alert_send_locked(s, a, RS_ALERT_STOPPED, now);
            alert_drop_locked(s, a);
        }
    } else {
        const char *unused = NULL;
        rs_alert_state *a = webhook_target_for_sid_locked(s, sid, &unused)
                                ? alert_find_locked(s, sid, true) : NULL;
        if (a && what == A_SCRIPT) {
            // The start failure that follows names the failure; keep the
            // script's own output to show under it.
            free(a->detail);
            a->detail = rs_strdup(message ? message : "");
        } else if (a) {
            alert_bad_locked(s, a, event, message, what == A_RESTART, now);
        }
    }
    pthread_mutex_unlock(&s->webhook_mu);
}

static void webhook_enqueue_error(restream_server_t *s, const char *sid, const char *event,
                                  const char *message, long status) {
    alert_observe(s, sid, "error", event, message, status);
}

// One alert per failed script run: its exit status and everything it wrote to
// stderr (stdout when stderr is empty), whole.
static void webhook_script_failure(restream_server_t *s, const char *sid, const char *action,
                                   int rc, const char *stderr_text, const char *stdout_text) {
    const char *text = stderr_text && stderr_text[0] ? stderr_text : stdout_text;
    rs_buf m = RS_BUF_INIT;
    char head[160];
    snprintf(head, sizeof(head), "The %s action exited %d.", action && action[0] ? action : "script", rc);
    rs_buf_append_str(&m, head);
    if (text && text[0]) {
        rs_buf_append_char(&m, '\n');
        size_t n = strlen(text);
        while (n && (text[n - 1] == '\n' || text[n - 1] == '\r' || text[n - 1] == ' ')) n--;
        rs_buf_append(&m, text, n);
    }
    char *message = rs_buf_take(&m);
    webhook_enqueue_error(s, sid, "scriptFailed", message ? message : head, 0);
    rs_free(message);
}

static bool webhook_enqueue_test(restream_server_t *s, const char *provider_id) {
    if (!g_webhook_handler) return false;
    bool queued = false;
    pthread_mutex_lock(&s->webhook_mu);
    for (rs_webhook_target *t = s->webhook_targets; t; t = t->next) {
        if (strcmp(t->provider_id, provider_id ? provider_id : "") == 0) {
            queued = webhook_queue_locked(s, t, "Webhook test", "test",
                                           "The provider error webhook is configured correctly.",
                                           0, true, RS_ALERT_ERROR, NULL, NULL);
            break;
        }
    }
    pthread_mutex_unlock(&s->webhook_mu);
    return queued;
}

static char *webhook_payload(const rs_webhook_job *job) {
    rs_json *root = rs_json_new_obj();
    rs_json_obj_set_str(root, "username", "ReStreamAir");
    rs_json *allowed = rs_json_new_obj();
    rs_json_obj_set(allowed, "parse", rs_json_new_arr());
    rs_json_obj_set(root, "allowed_mentions", allowed);
    rs_json *embeds = rs_json_new_arr();
    rs_json *embed = rs_json_new_obj();
    const char *title = "Provider error";
    long color = 15548997;  // red
    switch (job->kind) {
    case RS_ALERT_DOWN:      title = "Stream down"; break;
    case RS_ALERT_LOOP:      title = "Stream restart loop"; color = 15105570; break;   // orange
    case RS_ALERT_RECOVERED: title = "Stream recovered"; color = 5763719; break;       // green
    case RS_ALERT_STOPPED:   title = "Stream stopped while down"; color = 9807270; break;  // grey
    default: break;
    }
    if (job->test) { title = "Webhook test"; color = 5763719; }
    rs_json_obj_set_str(embed, "title", title);
    rs_json_obj_set_int(embed, "color", color);
    // Discord caps an embed description at 4096 characters. A script failure
    // carries its whole stderr; when even that is too long, keep the first
    // line and the end, where a traceback names the actual exception.
    const char *msg = job->message;
    size_t len = strlen(msg);
    bool multiline = strchr(msg, '\n') != NULL;
    const size_t cap = 3900;
    rs_buf d = RS_BUF_INIT;
    const char *nl = strchr(msg, '\n');
    if (multiline) {
        size_t head = (size_t)(nl - msg);
        if (head > 400) head = 400;
        rs_buf_append(&d, msg, head);
        rs_buf_append_str(&d, "\n```\n");
        const char *body = nl + 1;
        size_t blen = strlen(body);
        if (blen > cap - head) {
            rs_buf_append_str(&d, "…\n");
            body += blen - (cap - head);
        }
        for (const char *q = body; *q; q++) rs_buf_append_char(&d, *q == '`' ? '\'' : *q);
        rs_buf_append_str(&d, "\n```");
    } else {
        rs_buf_append(&d, msg, len > cap ? cap : len);
        if (len > cap) rs_buf_append_str(&d, "…");
    }
    char *description = rs_buf_take(&d);
    rs_json_obj_set_str(embed, "description", description ? description : "");
    rs_free(description);
    rs_json *fields = rs_json_new_arr();
    const char *names[] = {"Provider", "Stream", "Event"};
    const char *values[] = {job->provider_name, job->stream_name, job->event};
    for (size_t i = 0; i < 3; i++) {
        rs_json *field = rs_json_new_obj();
        rs_json_obj_set_str(field, "name", names[i]);
        rs_json_obj_set_str(field, "value", values[i] && values[i][0] ? values[i] : "—");
        rs_json_obj_set_bool(field, "inline", true);
        rs_json_arr_push(fields, field);
    }
    if (job->extra_name && job->extra_value) {
        rs_json *field = rs_json_new_obj();
        rs_json_obj_set_str(field, "name", job->extra_name);
        rs_json_obj_set_str(field, "value", job->extra_value);
        rs_json_obj_set_bool(field, "inline", true);
        rs_json_arr_push(fields, field);
    }
    if (job->status > 0) {
        char status[32];
        snprintf(status, sizeof(status), "%ld", job->status);
        rs_json *field = rs_json_new_obj();
        rs_json_obj_set_str(field, "name", "HTTP status");
        rs_json_obj_set_str(field, "value", status);
        rs_json_obj_set_bool(field, "inline", true);
        rs_json_arr_push(fields, field);
    }
    rs_json_obj_set(embed, "fields", fields);
    if (job->suppressed > 0) {
        char text[128];
        snprintf(text, sizeof(text), "%u additional error%s collapsed since the previous alert",
                 job->suppressed, job->suppressed == 1 ? "" : "s");
        rs_json *footer = rs_json_new_obj();
        rs_json_obj_set_str(footer, "text", text);
        rs_json_obj_set(embed, "footer", footer);
    }
    rs_json_arr_push(embeds, embed);
    rs_json_obj_set(root, "embeds", embeds);
    char *payload = rs_json_serialize(root, false);
    rs_json_free(root);
    return payload;
}

static void *webhook_worker(void *opaque) {
    restream_server_t *s = (restream_server_t *)opaque;
    for (;;) {
        pthread_mutex_lock(&s->webhook_mu);
        // Wakes every RS_ALERT_TICK_MS even when idle: a stream going down is
        // the absence of log lines, so no log line can trigger that alert.
        while (!s->webhook_stop && !s->webhook_head) {
            struct timespec deadline;
            clock_gettime(CLOCK_REALTIME, &deadline);
            deadline.tv_sec += (time_t)(RS_ALERT_TICK_MS / 1000.0);
            pthread_cond_timedwait(&s->webhook_cv, &s->webhook_mu, &deadline);
            alert_tick_locked(s, now_ms());
        }
        if (s->webhook_stop) {
            pthread_mutex_unlock(&s->webhook_mu);
            break;
        }
        rs_webhook_job *job = s->webhook_head;
        s->webhook_head = job->next;
        if (!s->webhook_head) s->webhook_tail = NULL;
        if (s->webhook_count > 0) s->webhook_count--;
        pthread_mutex_unlock(&s->webhook_mu);

        char *payload = webhook_payload(job);
        long status = 0;
        char err[192] = {0};
        int rc = (!payload || !g_webhook_handler)
                     ? -1 : g_webhook_handler(job->url, payload, &status, err, sizeof(err));
        if (rc != 0) {
            char msg[384];
            snprintf(msg, sizeof(msg), "Webhook delivery for provider \"%s\" failed: %s",
                     job->provider_name, err[0] ? err : "webhook delivery is unavailable");
            // Informational level prevents delivery failures recursively
            // creating more webhook deliveries.
            log_record(s, "__panel__", "info", "webhookDelivery", NULL, status, -1, msg);
        }
        rs_free(payload);
        webhook_job_free(job);
    }
    return NULL;
}

static void webhook_stop(restream_server_t *s) {
    pthread_mutex_lock(&s->webhook_mu);
    s->webhook_stop = true;
    pthread_cond_broadcast(&s->webhook_cv);
    pthread_mutex_unlock(&s->webhook_mu);
    if (s->webhook_thread_started) pthread_join(s->webhook_thread, NULL);
    s->webhook_thread_started = false;
}

// Lifecycle events that must reach the log verbatim, however often they repeat.
// Start/stop in particular: a stop-then-start inside the de-duplication window
// used to leave no trace at all, so the Logs tab could not answer the one
// question it is opened for — "did my click do anything?".
static bool log_always(const char *event) {
    static const char *keep[] = {
        "serverStart", "streamStart", "streamStop", "streamCreate", "streamUpdate",
        "streamDelete", "liveStart", "liveStop", "repStart", "repStop",
        "playlistReady", "renditions", "initReady", "discontinuity",
        "login", "logout", "loginFailed", "scriptStart", "scriptCommand", "scriptOutput",
        "scriptError", "scriptEnd", "scriptImport", "scriptManifest", "cdm",
        "playbackDenied", "manifestFetch", "cdnFallback", "manifestRefresh",
    };
    if (!event) return false;
    for (size_t i = 0; i < sizeof(keep) / sizeof(keep[0]); i++)
        if (strcmp(event, keep[i]) == 0) return true;
    return false;
}

static void log_lock(restream_server_t *s)   { pthread_mutex_lock(&s->log_mu); }
static void log_unlock(restream_server_t *s) { pthread_mutex_unlock(&s->log_mu); }

static bool g_verbose_forced;  // --verbose: record debug entries unconditionally

static bool debug_active_locked(restream_server_t *s) {
    return g_verbose_forced || (s->debug_ring && now_ms() < s->debug_until_ms);
}

static void log_entry_dispose(rs_log_entry *e) {
    free(e->level); free(e->sid); free(e->event); free(e->message); free(e->url);
    memset(e, 0, sizeof(*e));
}

static void log_entry_fill(rs_log_entry *e, const char *sid, const char *level, const char *event,
                           const char *url, long status, long long bytes, const char *message) {
    e->ts_ms = now_ms();
    e->level = rs_strdup(level ? level : "info");
    e->sid = rs_strdup(sid ? sid : "__panel__");
    e->event = rs_strdup(event ? event : "");
    e->message = message ? rs_strdup(message) : NULL;
    e->url = url ? rs_strdup(url) : NULL;
    e->status = status;
    e->bytes = bytes;
}

// Debug entries: no de-duplication (repeats are the point when tracing a
// retry loop) and no webhooks. Dropped outright while verbose is off.
static void log_record_debug(restream_server_t *s, const char *sid, const char *event,
                             const char *url, long status, long long bytes, const char *message) {
    log_lock(s);
    if (!debug_active_locked(s)) { log_unlock(s); return; }
    rs_log_entry *e = &s->debug_ring[s->debug_head];
    if (s->debug_count == RS_DEBUG_LOG_CAP) log_entry_dispose(e);
    log_entry_fill(e, sid, "debug", event, url, status, bytes, message);
    s->debug_head = (s->debug_head + 1) % RS_DEBUG_LOG_CAP;
    if (s->debug_count < RS_DEBUG_LOG_CAP) s->debug_count++;
    log_unlock(s);
}

// Records one log entry (ring buffer overwrites the oldest). url/message may be
// NULL; status 0 and bytes -1 mean "absent". Never blocks on I/O, and is safe to
// call from the live engine's worker threads.
#define RS_LOG_DIR "logs"
#define RS_LOG_KEEP_DAYS 3

static rs_json *log_entry_json(const rs_log_entry *e);

// Deletes this server's own day files older than RS_LOG_KEEP_DAYS. Only names
// of the exact form YYYY-MM-DD.jsonl are considered.
static bool log_file_name_day(const char *name, int *day) {
    int y, m, dd;
    char tail[16];
    if (strlen(name) != 16 || sscanf(name, "%4d-%2d-%2d%15s", &y, &m, &dd, tail) != 4 ||
        strcmp(tail, ".jsonl") != 0) return false;
    *day = y * 10000 + m * 100 + dd;
    return true;
}

static void log_files_prune(int today) {
    time_t now = time(NULL);
    struct tm cut;
    time_t cutoff = now - (time_t)RS_LOG_KEEP_DAYS * 86400;
#ifdef _WIN32
    gmtime_s(&cut, &cutoff);
#else
    gmtime_r(&cutoff, &cut);
#endif
    int oldest_kept = (cut.tm_year + 1900) * 10000 + (cut.tm_mon + 1) * 100 + cut.tm_mday;
#ifdef _WIN32
    struct _finddata_t entry;
    intptr_t handle = _findfirst(RS_LOG_DIR "\\*.jsonl", &entry);
    if (handle == -1) return;
    do {
        const char *name = entry.name;
#else
    DIR *d = opendir(RS_LOG_DIR);
    if (!d) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
#endif
        int day = 0;
        if (!log_file_name_day(name, &day) || day >= oldest_kept || day >= today) continue;
        char path[64];
        snprintf(path, sizeof(path), RS_LOG_DIR "/%s", name);
        remove(path);
#ifdef _WIN32
    } while (_findnext(handle, &entry) == 0);
    _findclose(handle);
#else
    }
    closedir(d);
#endif
}

// Appends one entry to today's file, rolling to a new file at UTC midnight.
// Caller holds log_mu. Failures are silent: the in-memory log still has it.
// The engine's per-segment and per-poll bookkeeping: several lines a second
// per stream, ~93% of the day file (1.2 GB/day for 16 streams on production)
// and long signed CDN URLs on every download line. They stay in the in-memory
// log the panel shows; the day file keeps everything else, which is what a
// later investigation needs (errors, starts/stops, keys, proxies, slow polls).
static bool log_event_is_routine(const rs_log_entry *e) {
    static const char *const routine[] = {
        "downloadSegment", "pollDone", "pollQueued", "pollStart", "pollIdle", "poll",
        "manifest", "playlist", "master", "serveSegment", "serveInit",
    };
    if (!e->event || (e->level && strcmp(e->level, "info") != 0)) return false;
    for (size_t i = 0; i < sizeof(routine) / sizeof(routine[0]); i++)
        if (strcmp(e->event, routine[i]) == 0) return true;
    return false;
}

static void log_file_append(restream_server_t *s, const rs_log_entry *e) {
    if (log_event_is_routine(e)) return;
    time_t now = time(NULL);
    struct tm utc;
#ifdef _WIN32
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    int today = (utc.tm_year + 1900) * 10000 + (utc.tm_mon + 1) * 100 + utc.tm_mday;
    if (!s->log_file || s->log_file_day != today) {
        if (s->log_file) fclose(s->log_file);
        s->log_file = NULL;
        s->log_file_day = today;
#ifdef _WIN32
        _mkdir(RS_LOG_DIR);
#else
        mkdir(RS_LOG_DIR, 0700);
#endif
        char path[64];
        snprintf(path, sizeof(path), RS_LOG_DIR "/%04d-%02d-%02d.jsonl",
                 utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday);
#ifdef _WIN32
        s->log_file = fopen(path, "ab");
#else
        int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (fd >= 0) {
            fchmod(fd, 0600);  // an existing file written with a wider mode
            s->log_file = fdopen(fd, "a");
            if (!s->log_file) close(fd);
        }
#endif
        log_files_prune(today);
    }
    if (!s->log_file) return;
    rs_json *o = log_entry_json(e);
    char *line = o ? rs_json_serialize(o, false) : NULL;
    rs_json_free(o);
    if (line) { fputs(line, s->log_file); fputc('\n', s->log_file); rs_free(line); }
}

static void log_record(restream_server_t *s, const char *sid, const char *level,
                       const char *event, const char *url, long status, long long bytes,
                       const char *message) {
    if (level && strcmp(level, "debug") == 0) {
        log_record_debug(s, sid, event, url, status, bytes, message);
        return;
    }
    log_lock(s);
    // Collapse only an exact repeat inside one second, which exists purely to
    // stop a pathological retry loop from filling the ring in a few seconds.
    // Everything else is recorded: the point of this log is to show what the
    // server actually did, and an earlier thirty-second window was hiding the
    // per-poll and per-segment activity that makes a stalled stream diagnosable.
    if (s->log_count > 0 && !log_always(event)) {
        double cutoff = now_ms() - 1000.0;
        for (size_t i = 0; i < s->log_count && i < 8; i++) {
            size_t idx = (s->log_head + RS_LOG_CAP - 1 - i) % RS_LOG_CAP;
            rs_log_entry *p = &s->log_ring[idx];
            if (p->ts_ms < cutoff) break;
            if (strcmp(p->sid, sid ? sid : "__panel__") != 0) continue;
            if (strcmp(p->event, event ? event : "") != 0) continue;
            const char *pm = p->message ? p->message : "";
            const char *nm = message ? message : "";
            const char *pu = p->url ? p->url : "";
            const char *nu = url ? url : "";
            if (strcmp(pm, nm) == 0 && strcmp(pu, nu) == 0) { log_unlock(s); return; }
        }
    }
    rs_log_entry *e = &s->log_ring[s->log_head];
    // Overwriting the oldest live entry — free its strings first.
    if (s->log_count == RS_LOG_CAP) log_entry_dispose(e);
    log_entry_fill(e, sid, level, event, url, status, bytes, message);
    log_file_append(s, e);
    s->log_head = (s->log_head + 1) % RS_LOG_CAP;
    if (s->log_count < RS_LOG_CAP) s->log_count++;
    log_unlock(s);
    // Every line, not only errors: a stream's recovery is told by its healthy
    // lines (see "outage alerts").
    alert_observe(s, sid ? sid : "__panel__", level, event, message, status);
}

// printf-style log_record, for the many call sites that have to assemble a
// message from counts and timings.
static void log_recordf(restream_server_t *s, const char *sid, const char *level,
                        const char *event, const char *url, long status, long long bytes,
                        const char *fmt, ...) {
    char msg[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    log_record(s, sid, level, event, url, status, bytes, msg);
}

// --- verbose (debug) logging for code outside this file ----------------------
//
// The HTTP client (apps/server/net.c) and the live engine's threads have no
// server pointer or stream id at hand. The server registers itself here, and a
// worker thread names the stream it is working for, so their debug lines land
// under that stream in Logs.

#ifdef _MSC_VER
#define RS_THREAD_LOCAL __declspec(thread)
#else
#define RS_THREAD_LOCAL _Thread_local
#endif

static restream_server_t *g_debug_server;
static RS_THREAD_LOCAL char t_log_stream[160];

void restream_log_set_stream(const char *stream_id) {
    snprintf(t_log_stream, sizeof(t_log_stream), "%s", stream_id ? stream_id : "");
}

const char *restream_log_current_stream(void) { return t_log_stream; }

bool restream_debug_enabled(void) {
    restream_server_t *s = g_debug_server;
    if (!s) return false;
    if (g_verbose_forced) return true;
    log_lock(s);
    bool on = debug_active_locked(s);
    log_unlock(s);
    return on;
}

void restream_debug_log(const char *event, const char *url, long status, long long bytes,
                        const char *message) {
    restream_server_t *s = g_debug_server;
    if (!s) return;
    log_record_debug(s, t_log_stream[0] ? t_log_stream : "__panel__", event, url, status, bytes, message);
}

void restream_log_event(const char *level, const char *event, const char *message) {
    restream_server_t *s = g_debug_server;
    if (!s) return;
    log_record(s, t_log_stream[0] ? t_log_stream : "__panel__", level, event, NULL, 0, -1, message);
}

// The live engine's log sink. Called from its worker threads, which is why
// log_record takes a lock.
// The live engine's key-rotation hook: a running stream's media moved to a KID
// none of its keys cover. Called on engine threads, possibly under engine
// locks, so it only queues; key_requests_dispatch runs the cdm action.
static void live_key_request(void *ctx, const char *stream_id, const char *kid) {
    restream_server_t *s = (restream_server_t *)ctx;
    if (!s || !stream_id || !kid) return;
    pthread_mutex_lock(&s->key_req_mu);
    bool queued = false;
    for (size_t i = 0; i < s->key_req_n && !queued; i++)
        queued = !strcmp(s->key_req[i].sid, stream_id) && !strcmp(s->key_req[i].kid, kid);
    if (!queued && s->key_req_n < sizeof(s->key_req) / sizeof(s->key_req[0])) {
        snprintf(s->key_req[s->key_req_n].sid, sizeof(s->key_req[0].sid), "%s", stream_id);
        snprintf(s->key_req[s->key_req_n].kid, sizeof(s->key_req[0].kid), "%s", kid);
        s->key_req_n++;
    }
    pthread_mutex_unlock(&s->key_req_mu);
}

static void live_log_sink(void *ctx, const char *stream_id, const char *level,
                          const char *event, const char *url, long status,
                          long long bytes, const char *message) {
    log_record((restream_server_t *)ctx, stream_id, level, event, url, status, bytes, message);
}

typedef struct { restream_server_t *server; char *command; } ffmpeg_install_job;

#ifndef _WIN32
static void *ffmpeg_install_worker(void *opaque) {
    ffmpeg_install_job *job = (ffmpeg_install_job *)opaque;
    log_record(job->server, "ffmpeg-install", "info", "installStart", NULL, 0, -1,
               "Installing the full FFmpeg package and development libraries…");
    FILE *pipe = popen(job->command, "r");
    int status = -1;
    if (!pipe) {
        log_record(job->server, "ffmpeg-install", "error", "installOutput", NULL, 0, -1,
                   "Could not start the package manager.");
    } else {
        char line[768];
        while (fgets(line, sizeof(line), pipe)) {
            size_t len = strlen(line);
            while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
            if (len) log_record(job->server, "ffmpeg-install", "info", "installOutput", NULL, 0, -1, line);
        }
        status = pclose(pipe);
    }
    char message[160];
    if (status == 0) snprintf(message, sizeof(message), "FFmpeg installation completed successfully.");
    else snprintf(message, sizeof(message), "FFmpeg installation exited with status %d.", status);
    log_record(job->server, "ffmpeg-install", status == 0 ? "info" : "error",
               "installExit", NULL, status, -1, message);
    pthread_mutex_lock(&job->server->pending_mu);
    job->server->ffmpeg_install_running = false;
    pthread_cond_broadcast(&job->server->pending_cv);
    pthread_mutex_unlock(&job->server->pending_mu);
    free(job->command);
    free(job);
    return NULL;
}

static int start_ffmpeg_install(restream_server_t *server, char *command) {
    ffmpeg_install_job *job = (ffmpeg_install_job *)calloc(1, sizeof(*job));
    if (!job) { free(command); return -1; }
    job->server = server;
    size_t command_len = strlen(command);
    job->command = (char *)malloc(command_len + 6);
    if (!job->command) { free(command); free(job); return -1; }
    snprintf(job->command, command_len + 6, "%s 2>&1", command);
    free(command);
    pthread_mutex_lock(&server->pending_mu);
    if (server->ffmpeg_install_running) {
        pthread_mutex_unlock(&server->pending_mu);
        free(job->command); free(job);
        return 1;
    }
    server->ffmpeg_install_running = true;
    pthread_mutex_unlock(&server->pending_mu);
    pthread_t tid;
    if (pthread_create(&tid, NULL, ffmpeg_install_worker, job) != 0) {
        pthread_mutex_lock(&server->pending_mu);
        server->ffmpeg_install_running = false;
        pthread_mutex_unlock(&server->pending_mu);
        free(job->command); free(job);
        return -1;
    }
    pthread_detach(tid);
    return 0;
}
#endif

// Per-sid "cleared before" cutoff: log_clear(sid) can't compact the ring (its
// slots are shared by every sid, addressed only by position), so a per-stream
// clear instead records a timestamp and log_view hides anything from that sid
// older than it. A full clear (sid NULL/"") still empties the ring outright,
// which also makes every per-sid cutoff moot — cleared there too.
struct rs_log_clear_entry {
    char *sid;
    double cutoff_ms;
    struct rs_log_clear_entry *next;
};

// Caller holds log_mu.
static double log_clear_cutoff(restream_server_t *s, const char *sid) {
    for (rs_log_clear_entry *e = s->log_clears; e; e = e->next)
        if (strcmp(e->sid, sid) == 0) return e->cutoff_ms;
    return 0;
}

// Builds the {entries:[...],availableDates:[]} response, newest→oldest (the
// frontend renders top-to-bottom and expects the newest entry first — see
// loadLogs()/groupLogEntries() in app.js), keeping at most `limit` of the
// newest that match `sid` (NULL/"" = all).
static bool log_entry_visible(restream_server_t *s, const rs_log_entry *e, const char *sid) {
    if (sid && sid[0] && strcmp(sid, e->sid) != 0) return false;
    double cutoff = log_clear_cutoff(s, e->sid);
    return !(cutoff > 0 && e->ts_ms < cutoff);
}

static rs_json *log_entry_json(const rs_log_entry *e) {
    rs_json *o = rs_json_new_obj();
    rs_json_obj_set(o, "timestamp", rs_json_new_num(e->ts_ms));
    rs_json_obj_set_str(o, "level", e->level);
    rs_json_obj_set_str(o, "streamId", e->sid);
    rs_json_obj_set_str(o, "event", e->event);
    if (e->url) rs_json_obj_set_str(o, "url", e->url);
    if (e->message) rs_json_obj_set_str(o, "message", e->message);
    if (e->status) rs_json_obj_set_int(o, "status", e->status);
    if (e->bytes >= 0) rs_json_obj_set_int(o, "bytes", e->bytes);
    return o;
}

// With include_debug the debug ring is merged in by timestamp, so a verbose
// view reads as one timeline rather than two lists.
static rs_json *log_view_ex(restream_server_t *s, const char *sid, int limit, bool include_debug) {
    rs_json *entries = rs_json_new_arr();
    if (limit <= 0) limit = 150;
    if (limit > RS_LOG_CAP + RS_DEBUG_LOG_CAP) limit = RS_LOG_CAP + RS_DEBUG_LOG_CAP;
    int n = 0;
    log_lock(s);
    bool debug_on = debug_active_locked(s);
    size_t debug_count = include_debug && s->debug_ring ? s->debug_count : 0;
    // Walk both rings newest→oldest; each already stores entries that way
    // relative to its head, so taking the newer of the two fronts each step
    // yields the merged newest-first order the panel expects.
    size_t i = 0, j = 0;
    while (n < limit && (i < s->log_count || j < debug_count)) {
        const rs_log_entry *a = i < s->log_count
            ? &s->log_ring[(s->log_head + RS_LOG_CAP - 1 - i) % RS_LOG_CAP] : NULL;
        const rs_log_entry *b = j < debug_count
            ? &s->debug_ring[(s->debug_head + RS_DEBUG_LOG_CAP - 1 - j) % RS_DEBUG_LOG_CAP] : NULL;
        const rs_log_entry *e;
        if (a && (!b || a->ts_ms >= b->ts_ms)) { e = a; i++; }
        else { e = b; j++; }
        if (!log_entry_visible(s, e, sid)) continue;
        rs_json_arr_push(entries, log_entry_json(e));
        n++;
    }
    log_unlock(s);
    rs_json *out = rs_json_new_obj();
    rs_json_obj_set(out, "entries", entries);
    rs_json_obj_set(out, "availableDates", rs_json_new_arr());
    if (include_debug) {
        rs_json *verbose = rs_json_new_obj();
        rs_json_obj_set_bool(verbose, "active", debug_on);
        rs_json_obj_set_bool(verbose, "forced", g_verbose_forced);
        rs_json_obj_set(out, "verbose", verbose);
    }
    return out;
}

static rs_json *log_view(restream_server_t *s, const char *sid, int limit) {
    return log_view_ex(s, sid, limit, false);
}

// sid NULL/"" empties the ring outright. Otherwise (the panel's per-stream
// "Clear" button) the ring itself is untouched — see rs_log_clear_entry above
// — so log_view hides everything from that sid up to now, while new activity
// for it still shows up.
static void log_clear(restream_server_t *s, const char *sid) {
    log_lock(s);
    if (!sid || !sid[0]) {
        for (size_t i = 0; i < s->log_count; i++) {
            size_t idx = (s->log_head + RS_LOG_CAP - 1 - i) % RS_LOG_CAP;
            rs_log_entry *e = &s->log_ring[idx];
            free(e->level); free(e->sid); free(e->event); free(e->message); free(e->url);
            memset(e, 0, sizeof(*e));
        }
        s->log_count = 0; s->log_head = 0;
        for (size_t i = 0; s->debug_ring && i < RS_DEBUG_LOG_CAP; i++) log_entry_dispose(&s->debug_ring[i]);
        s->debug_count = 0; s->debug_head = 0;
        while (s->log_clears) {
            rs_log_clear_entry *next = s->log_clears->next;
            free(s->log_clears->sid);
            free(s->log_clears);
            s->log_clears = next;
        }
    } else {
        rs_log_clear_entry *e = s->log_clears;
        for (; e; e = e->next) if (strcmp(e->sid, sid) == 0) break;
        if (!e) {
            e = (rs_log_clear_entry *)calloc(1, sizeof(*e));
            e->sid = rs_strdup(sid);
            e->next = s->log_clears;
            s->log_clears = e;
        }
        e->cutoff_ms = now_ms();
    }
    log_unlock(s);
}

// --- small response helpers ------------------------------------------------

// All origins may use explicit Basic/Bearer authorization. Ambient cookies
// remain same-origin: wildcard CORS intentionally does not allow credentials.
#define RS_CORS_HEADERS "Access-Control-Allow-Origin: *\r\n" \
    "Access-Control-Expose-Headers: Content-Length, Content-Range, Accept-Ranges, Retry-After, Content-Disposition, Location, X-Accel-Buffering\r\n"
static const char *JSON_HEADERS = RS_CORS_HEADERS "Content-Type: application/json\r\n";

// Security headers for the request currently being handled. Whether HSTS
// belongs on a response depends on how *that* request reached us, and threading
// that through the ~40 reply sites by hand would be forgotten at exactly the one
// that mattered. mongoose runs every connection on a single thread, so a
// request-scoped static is safe: set_request_security() fills it at the top of
// each request and clears it for replies that outlive one (async job results).
static char g_request_security[192] = "";

// A JSON error body the panel's fetch layer reads as `payload.error`.
static void reply_error(struct mg_connection *c, int status, const char *message) {
    if (!c) return; // background actions report through the log
    char headers[320 + sizeof(RS_CORS_HEADERS)];
    snprintf(headers, sizeof(headers), "%s%s", JSON_HEADERS, g_request_security);
    mg_http_reply(c, status, headers, "{\"error\":%m}", MG_ESC(message));
}

// The same, with extra headers — a 429 has to carry Retry-After to be useful.
static void reply_error_headers(struct mg_connection *c, int status, const char *message,
                                const char *extra_headers) {
    char headers[512 + sizeof(RS_CORS_HEADERS)];
    snprintf(headers, sizeof(headers), "%s%s%s", JSON_HEADERS, g_request_security,
             extra_headers ? extra_headers : "");
    mg_http_reply(c, status, headers, "{\"error\":%m}", MG_ESC(message));
}

// --- gzip -------------------------------------------------------------------
//
// The panel's files and its JSON are text that shrinks several times over, and
// on a slow link to the server that is most of the time a page load takes.
// Compression is used only when the build found zlib and the request offered
// gzip. Whether it did is remembered per connection (set for every request in
// ev_handler), because reply_json has no request to look at and some replies
// are sent later, from a finished job. The last byte of c->data is free for
// this: the stream markers live in the first bytes, and mongoose's own use of
// the tail (static file sends) starts only after the request has been read.
#define RS_GZIP_FLAG (MG_DATA_SIZE - 1)
#define RS_GZIP_MIN_BYTES 1024

static bool accepts_gzip(struct mg_http_message *hm) {
#ifdef RS_HAVE_ZLIB
    struct mg_str *ae = mg_http_get_header(hm, "Accept-Encoding");
    if (!ae) return false;
    for (size_t i = 0; i + 4 <= ae->len; i++) {
        if (tolower((unsigned char)ae->buf[i]) != 'g' || tolower((unsigned char)ae->buf[i + 1]) != 'z' ||
            tolower((unsigned char)ae->buf[i + 2]) != 'i' || tolower((unsigned char)ae->buf[i + 3]) != 'p')
            continue;
        // "gzip;q=0" is an explicit refusal.
        size_t j = i + 4;
        while (j < ae->len && ae->buf[j] == ' ') j++;
        if (j < ae->len && ae->buf[j] == ';') {
            j++;
            while (j < ae->len && ae->buf[j] == ' ') j++;
            if (j + 2 <= ae->len && tolower((unsigned char)ae->buf[j]) == 'q' && ae->buf[j + 1] == '=') {
                char num[8] = {0};
                size_t k = 0;
                for (j += 2; j < ae->len && k < sizeof(num) - 1 &&
                             (isdigit((unsigned char)ae->buf[j]) || ae->buf[j] == '.'); j++)
                    num[k++] = ae->buf[j];
                if (atof(num) <= 0.0) return false;
            }
        }
        return true;
    }
    return false;
#else
    (void)hm;
    return false;
#endif
}

#ifdef RS_HAVE_ZLIB
// gzip-compresses `n` bytes. Returns a malloc'd buffer, or NULL on failure.
static unsigned char *gzip_bytes(const void *in, size_t n, int level, size_t *out_len) {
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (n > 0x7fffffffu ||
        deflateInit2(&zs, level, Z_DEFLATED, 15 + 16, 8, Z_DEFAULT_STRATEGY) != Z_OK) return NULL;
    uLong cap = deflateBound(&zs, (uLong)n);
    unsigned char *out = (unsigned char *)malloc((size_t)cap);
    if (!out) { deflateEnd(&zs); return NULL; }
    zs.next_in = (const Bytef *)in;
    zs.avail_in = (uInt)n;
    zs.next_out = out;
    zs.avail_out = (uInt)cap;
    int rc = deflate(&zs, Z_FINISH);
    *out_len = (size_t)zs.total_out;
    deflateEnd(&zs);
    if (rc != Z_STREAM_END) { free(out); return NULL; }
    return out;
}

// Sends a complete 200 response whose body is already gzip.
static void send_gzip(struct mg_connection *c, const char *headers, const unsigned char *gz, size_t len) {
    mg_printf(c, "HTTP/1.1 200 OK\r\n%sContent-Encoding: gzip\r\nVary: Accept-Encoding\r\n"
                 "Content-Length: %lu\r\n\r\n", headers ? headers : "", (unsigned long)len);
    mg_send(c, gz, len);
    c->is_resp = 0;
}
#endif

// Serializes and sends a JSON DOM, then frees it. `extra_headers` may be NULL.
static void reply_json(struct mg_connection *c, int status, rs_json *value,
                       const char *extra_headers) {
    if (!c) { rs_json_free(value); return; }
    char *body = rs_json_serialize(value, false);
    rs_json_free(value);
    if (!body) {
        reply_error(c, 500, "Out of memory building the response.");
        return;
    }
    char headers[640 + sizeof(RS_CORS_HEADERS)];
    snprintf(headers, sizeof(headers), "%sCache-Control: no-store\r\n%s%s",
             JSON_HEADERS, g_request_security, extra_headers ? extra_headers : "");
#ifdef RS_HAVE_ZLIB
    size_t body_len = strlen(body);
    if (status == 200 && c->data[RS_GZIP_FLAG] == 1 && body_len >= RS_GZIP_MIN_BYTES) {
        // A low level: /api/state is rebuilt for every poll, so speed matters
        // more than the last few percent.
        size_t gz_len = 0;
        unsigned char *gz = gzip_bytes(body, body_len, 3, &gz_len);
        if (gz && gz_len < body_len) {
            send_gzip(c, headers, gz, gz_len);
            free(gz);
            rs_free(body);
            return;
        }
        free(gz);
    }
#endif
    mg_http_reply(c, status, headers, "%s", body);
    rs_free(body);
}

static bool method_is(struct mg_http_message *hm, const char *method) {
    return mg_strcmp(hm->method, mg_str(method)) == 0;
}

static char *header_dup(struct mg_http_message *hm, const char *name) {
    struct mg_str *value = mg_http_get_header(hm, name);
    if (!value) return NULL;
    char *out = (char *)malloc(value->len + 1);
    if (!out) return NULL;
    memcpy(out, value->buf, value->len);
    out[value->len] = '\0';
    return out;
}

// --- request context -------------------------------------------------------
//
// Behind a reverse proxy every request arrives from the proxy's address over
// plain HTTP, so taken literally the peer address is useless (one "client" for
// the whole internet) and the connection looks insecure even when the user is
// on HTTPS. The settings key `trustedProxies` names the hops we believe:
// "loopback", "private", "any", or a comma-separated list of addresses and CIDR
// blocks. Empty — the default — means trust nothing and use the peer address,
// which is the right answer for a directly exposed server.

static const char *trusted_proxies(restream_server_t *s) {
    const rs_json *settings = rs_json_obj_get(s->state.root, "settings");
    return rs_json_as_str(rs_json_obj_get(settings, "trustedProxies"), "");
}

// The peer address of the connection itself, ignoring any forwarding header.
static void peer_ip(struct mg_connection *c, char *out, size_t out_cap) {
    mg_snprintf(out, out_cap, "%M", mg_print_ip, &c->rem);
    // mg_print_ip renders a v4-mapped peer as ::ffff:1.2.3.4 on a dual-stack
    // listener; normalise so a "192.168.0.0/16" rule matches it as written.
    if (strncmp(out, "::ffff:", 7) == 0 && strchr(out, '.') != NULL) {
        memmove(out, out + 7, strlen(out + 7) + 1);
    }
}

// The address to attribute this request to: the peer, or what a trusted proxy
// says is behind it. Caller frees.
static char *client_ip(restream_server_t *s, struct mg_connection *c,
                       struct mg_http_message *hm) {
    char peer[64];
    peer_ip(c, peer, sizeof(peer));
    char *xff = header_dup(hm, "X-Forwarded-For");
    char *resolved = rs_client_ip(peer, xff, trusted_proxies(s));
    free(xff);
    return resolved ? resolved : rs_strdup(peer);
}

// True if the user reached us over HTTPS — directly, or through a trusted proxy
// that terminated TLS and said so.
static bool request_is_secure(restream_server_t *s, struct mg_connection *c,
                              struct mg_http_message *hm) {
    char peer[64];
    peer_ip(c, peer, sizeof(peer));
    char *proto = header_dup(hm, "X-Forwarded-Proto");
    bool secure = rs_request_is_secure(peer, proto, trusted_proxies(s), c->is_tls);
    free(proto);
    return secure;
}

// The security headers every panel response carries. HSTS is only meaningful —
// and only safe — on a connection the user actually reached over HTTPS; sending
// it from a plain-HTTP LAN install would pin browsers to a scheme that install
// does not serve.
static void security_headers(restream_server_t *s, struct mg_connection *c,
                             struct mg_http_message *hm, char *out, size_t out_cap) {
    const char *base = "X-Content-Type-Options: nosniff\r\n"
                       "Referrer-Policy: same-origin\r\n";
    if (request_is_secure(s, c, hm)) {
        snprintf(out, out_cap, "%sStrict-Transport-Security: max-age=31536000\r\n", base);
    } else {
        snprintf(out, out_cap, "%s", base);
    }
}

// "remember me", as either shape. The panel posts the string "true" (see
// app.js), but a JSON boolean is the spelling any other client reaches for
// first, and reading only the string meant those callers silently got a
// one-day session where they had asked for thirty.
static bool body_remember(const rs_json *body) {
    const rs_json *v = rs_json_obj_get(body, "remember");
    if (!v) return false;
    if (rs_json_type_of(v) == RS_JSON_BOOL) return rs_json_as_bool(v, false);
    return strcmp(rs_json_as_str(v, ""), "true") == 0;
}

// --- auth helpers ----------------------------------------------------------

// The username of the caller's live session, or NULL. Caller frees.
static rs_json *admin_by_username(rs_state *st, const char *username);

static char *current_user(restream_server_t *s, struct mg_connection *c,
                          struct mg_http_message *hm, int *retry_after) {
    if (retry_after) *retry_after = 0;
    char *authorization = header_dup(hm, "Authorization");
    // ?auth= stands in for the header where a client can't set one (a plain
    // EventSource, a browser address bar). It takes "user:pass" or the same
    // base64 the Basic header carries, and goes through the identical check and
    // throttle. It does end up in URLs, so history and proxy logs see it.
    if (!authorization) {
        char *q = query_var(hm, "auth");
        if (q && q[0]) {
            // Query decoding turns an unescaped base64 '+' into a space.
            if (!strchr(q, ':')) for (char *p = q; *p; p++) if (*p == ' ') *p = '+';
            char *b64 = strchr(q, ':') ? rs_base64_encode((const uint8_t *)q, strlen(q)) : NULL;
            const char *encoded = b64 ? b64 : q;
            size_t len = strlen(encoded) + 7;
            authorization = (char *)malloc(len);
            if (authorization) snprintf(authorization, len, "Basic %s", encoded);
            rs_free(b64);
        }
        free(q);
    }
    if (authorization) {
        char *username = NULL, *password = NULL;
        int parsed = rs_auth_parse_basic(authorization, &username, &password);
        free(authorization);
        if (parsed != 0) return NULL;
        char *ip = client_ip(s, c, hm);
        char identity[320];
        snprintf(identity, sizeof(identity), "%s|%s", username, ip ? ip : "");
        rs_free(ip);
        int delay = rs_auth_throttle_delay(s->auth, identity);
        const rs_json *account = admin_by_username(&s->state, username);
        bool ok = delay == 0 && account && rs_auth_verify_password(password,
            rs_json_obj_str(account, "passwordHash", ""), rs_json_obj_str(account, "salt", ""));
        free(password);
        if (ok) {
            rs_auth_throttle_reset(s->auth, identity);
            return username;
        }
        if (delay == 0) {
            rs_auth_throttle_record_failure(s->auth, identity);
            log_record(s, "__panel__", "error", "loginFailed", NULL, 0, -1,
                       "Invalid HTTP Basic credentials.");
        }
        if (retry_after) *retry_after = delay;
        free(username);
        return NULL;
    }
    char *cookie = header_dup(hm, "Cookie");
    if (!cookie) return NULL;
    char *token = rs_auth_cookie_token(cookie);
    free(cookie);
    if (!token) return NULL;
    char *user = rs_auth_username_for_token(s->auth, token);
    free(token);
    return user;
}

static rs_json *admin_by_username(rs_state *st, const char *username) {
    const rs_json *users = rs_json_obj_get(st->root, "adminUsers");
    for (size_t i = 0; i < rs_json_arr_len(users); i++) {
        const rs_json *u = rs_json_arr_at(users, i);
        if (strcmp(rs_json_as_str(rs_json_obj_get(u, "username"), ""), username) == 0) {
            return (rs_json *)u;
        }
    }
    return NULL;
}

// Pulls a string field out of a JSON request body.
static char *body_str(rs_json *body, const char *key) {
    return rs_strdup(rs_json_as_str(rs_json_obj_get(body, key), ""));
}

// --- route handlers --------------------------------------------------------

static void handle_auth_status(restream_server_t *s, struct mg_connection *c,
                               struct mg_http_message *hm) {
    const rs_json *users = rs_json_obj_get(s->state.root, "adminUsers");
    char *user = current_user(s, c, hm, NULL);
    rs_json *out = rs_json_new_obj();
    rs_json_obj_set(out, "needsSetup", rs_json_new_bool(rs_json_arr_len(users) == 0));
    rs_json_obj_set(out, "authenticated", rs_json_new_bool(user != NULL));
    rs_json_obj_set(out, "username", user ? rs_json_new_str(user) : rs_json_new_null());
    const rs_json *account = user ? admin_by_username(&s->state, user) : NULL;
    rs_json_obj_set_str(out, "role", account ? rs_panel_user_role(account) : "admin");
    free(user);
    reply_json(c, 200, out, NULL);
}

// A unix-seconds timestamp expressed the way state.json records a date:
// seconds since the 2001 reference epoch. Keeps createdAt byte-compatible.
static double apple_epoch_now(void) {
    return (double)time(NULL) - 978307200.0;
}

// Mirrors the live session store into state.json. Called after anything that
// creates or drops a session, so a restart resumes them instead of signing
// everyone out. Only token *hashes* are written — see rs_auth.h.
static void persist_sessions(restream_server_t *s) {
    rs_json_obj_set(s->state.root, "sessions", rs_auth_export_sessions(s->auth));
    rs_state_save(&s->state);
}

// Builds the Set-Cookie (plus security) header block for a successful sign-in.
// Returns false if the session could not be created.
static bool session_headers(restream_server_t *s, struct mg_connection *c,
                            struct mg_http_message *hm, const char *username,
                            bool remember, char *out, size_t out_cap) {
    char *token = rs_auth_create_session(s->auth, username, remember);
    if (!token) return false;
    char *cookie = rs_auth_set_cookie(token, remember, request_is_secure(s, c, hm));
    rs_free(token);
    if (!cookie) return false;
    persist_sessions(s);
    snprintf(out, out_cap, "Set-Cookie: %s\r\n", cookie);
    rs_free(cookie);
    return true;
}

static void handle_auth_setup(restream_server_t *s, struct mg_connection *c,
                              struct mg_http_message *hm) {
    const rs_json *users = rs_json_obj_get(s->state.root, "adminUsers");
    if (rs_json_arr_len(users) > 0) {
        reply_error(c, 400, "An admin account already exists.");
        return;
    }
    rs_json *body = rs_json_parse(hm->body.buf, hm->body.len);
    char *username = body ? body_str(body, "username") : NULL;
    char *password = body ? body_str(body, "password") : NULL;
    bool remember = body && body_remember(body);
    rs_json_free(body);

    // Trim the username before storing or comparing it.
    if (username) {
        char *start = username;
        while (*start == ' ' || *start == '\t') start++;
        size_t len = strlen(start);
        while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t')) len--;
        memmove(username, start, len);
        username[len] = '\0';
    }

    if (!username || !username[0] || !password || strlen(password) < 8) {
        free(username);
        free(password);
        reply_error(c, 400, "Username and an 8+ character password are required.");
        return;
    }

    char *hash = NULL, *salt = NULL;
    if (rs_auth_hash_password(password, &hash, &salt) != 0) {
        free(username); free(password);
        reply_error(c, 500, "Could not hash the password.");
        return;
    }

    // Append the admin, mirroring AdminUser's fields, and persist.
    char id[64];
    uint8_t idbytes[8];
    rs_random_bytes(idbytes, sizeof(idbytes));
    snprintf(id, sizeof(id), "user_%02x%02x%02x%02x%02x%02x%02x%02x",
             idbytes[0], idbytes[1], idbytes[2], idbytes[3],
             idbytes[4], idbytes[5], idbytes[6], idbytes[7]);
    rs_json *admin = rs_json_new_obj();
    rs_json_obj_set(admin, "id", rs_json_new_str(id));
    rs_json_obj_set(admin, "username", rs_json_new_str(username));
    rs_json_obj_set(admin, "passwordHash", rs_json_new_str(hash));
    rs_json_obj_set(admin, "salt", rs_json_new_str(salt));
    rs_json_obj_set(admin, "createdAt", rs_json_new_num(apple_epoch_now()));
    rs_json_arr_push(rs_state_admin_users(&s->state), admin);
    rs_free(hash); rs_free(salt);

    if (rs_state_save(&s->state) != 0) {
        free(username); free(password);
        reply_error(c, 500, "Could not save state.");
        return;
    }

    char extra[768];
    bool ok = session_headers(s, c, hm, username, remember, extra, sizeof(extra));
    free(username); free(password);
    if (!ok) { reply_error(c, 500, "Could not start a session."); return; }
    reply_json(c, 200, rs_json_new_obj(), extra);  // {"ok":true} shape isn't required; UI only checks response.ok
}

static void handle_auth_login(restream_server_t *s, struct mg_connection *c,
                              struct mg_http_message *hm) {
    rs_json *body = rs_json_parse(hm->body.buf, hm->body.len);
    char *username = body ? body_str(body, "username") : NULL;
    char *password = body ? body_str(body, "password") : NULL;
    bool remember = body && body_remember(body);
    rs_json_free(body);

    char *ip = client_ip(s, c, hm);

    // The throttle is keyed on username *and* address, so one attacker cannot
    // lock a real operator out by guessing at their username from elsewhere,
    // and one host cannot spread its guessing across many usernames for free.
    char identity[320];
    snprintf(identity, sizeof(identity), "%s|%s", username ? username : "", ip ? ip : "");
    int wait = rs_auth_throttle_delay(s->auth, identity);
    if (wait > 0) {
        char msg[320];
        snprintf(msg, sizeof(msg), "throttled sign-in for '%s' from %s (%ds remaining)",
                 username ? username : "", ip ? ip : "", wait);
        log_record(s, "__panel__", "error", "loginThrottled", NULL, 0, -1, msg);
        char headers[128];
        snprintf(headers, sizeof(headers), "Retry-After: %d\r\n", wait);
        free(username); free(password); rs_free(ip);
        char body[160];
        snprintf(body, sizeof(body), "Too many failed sign-ins. Try again in %d seconds.", wait);
        reply_error_headers(c, 429, body, headers);
        return;
    }

    rs_json *admin = (username && username[0]) ? admin_by_username(&s->state, username) : NULL;
    bool ok = admin && password &&
              rs_auth_verify_password(password,
                                      rs_json_as_str(rs_json_obj_get(admin, "passwordHash"), ""),
                                      rs_json_as_str(rs_json_obj_get(admin, "salt"), ""));
    if (!ok) {
        int delay = rs_auth_throttle_record_failure(s->auth, identity);
        char msg[320];
        snprintf(msg, sizeof(msg), "failed sign-in for '%s' from %s%s",
                 username ? username : "", ip ? ip : "",
                 delay > 0 ? " (throttled)" : "");
        log_record(s, "__panel__", "error", "loginFailed", NULL, 0, -1, msg);
        free(username); free(password); rs_free(ip);
        reply_error(c, 401, "Invalid username or password.");
        return;
    }
    rs_auth_throttle_reset(s->auth, identity);
    char loginmsg[320];
    snprintf(loginmsg, sizeof(loginmsg), "%s signed in from %s", username, ip ? ip : "");
    log_record(s, "__panel__", "info", "login", NULL, 0, -1, loginmsg);
    rs_free(ip);

    char extra[768];
    bool started = session_headers(s, c, hm, username, remember, extra, sizeof(extra));
    free(username); free(password);
    if (!started) { reply_error(c, 500, "Could not start a session."); return; }
    reply_json(c, 200, rs_json_new_obj(), extra);
}

static void handle_auth_logout(restream_server_t *s, struct mg_connection *c,
                               struct mg_http_message *hm) {
    char *ip = client_ip(s, c, hm);
    log_record(s, "__panel__", "info", "logout", NULL, 0, -1, ip ? ip : "");
    rs_free(ip);
    char *cookie = header_dup(hm, "Cookie");
    if (cookie) {
        char *token = rs_auth_cookie_token(cookie);
        if (token) { rs_auth_end_session(s->auth, token); free(token); }
        free(cookie);
    }
    persist_sessions(s);
    char *clear = rs_auth_clear_cookie(request_is_secure(s, c, hm));
    char extra[512];
    snprintf(extra, sizeof(extra), "Set-Cookie: %s\r\n", clear ? clear : "");
    rs_free(clear);
    reply_json(c, 200, rs_json_new_obj(), extra);
}

// The Host header, for building absolute URLs in the state view. Caller frees.
static char *request_host(struct mg_http_message *hm) {
    char *host = header_dup(hm, "Host");
    return host ? host : rs_strdup("127.0.0.1");
}

// Overlays live network-monitor figures (active clients, in/out byte rate,
// all-time bytes) onto each stream in a freshly-built /api/state view. Kept out
// of rs_panel_view (core, no metrics) — the server owns the monitor.
static void inject_stream_metrics(restream_server_t *s, rs_json *view) {
    rs_json_obj_set(view, "refresh", refresh_view(s));
    rs_json *providers = (rs_json *)rs_json_obj_get(view, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        rs_json *streams = (rs_json *)rs_json_obj_get(rs_json_arr_at(providers, i), "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            rs_json *st = (rs_json *)rs_json_arr_at(streams, j);
            const char *id = rs_json_obj_str(st, "id", "");
            if (!id[0]) continue;
            // An automatic restart (stall, track change, autorestart period)
            // leaves the stream stopped for restartDelaySeconds. Say so, so a
            // stream about to come back does not read as one that was stopped.
            double restart_at = s->provider_timers
                ? rs_json_obj_num(rs_json_obj_get(s->provider_timers, id), "restartAt", 0) : 0;
            if (restart_at > 0 && strcmp(rs_json_obj_str(st, "status", "stopped"), "running") != 0) {
                rs_json_obj_set_str(st, "status", "restarting");
                rs_json_obj_set_int(st, "restartAt", (long long)(restart_at * 1000));
            }
            rs_json_obj_set_int(st, "activeClients", rs_metrics_active_clients(s->metrics, id));
            rs_json *out = rs_json_new_obj();
            rs_json_obj_set_int(out, "bytesPerSecond",
                                (long long)rs_metrics_bytes_per_sec(s->metrics, id));
            rs_json_obj_set_int(out, "allTimeBytes", rs_metrics_total_bytes(s->metrics, id));
            rs_json_obj_set(st, "bandwidth", out);
            // Measured, not assumed. This used to report the served rate as the
            // input rate too, which read as 0 B/s for every running stream
            // nobody was watching — exactly the case where knowing what the
            // engine costs upstream matters most.
            rs_json *in = rs_json_new_obj();
            rs_json_obj_set_int(in, "bytesPerSecond",
                                (long long)rs_metrics_input_bytes_per_sec(s->metrics, id));
            rs_json_obj_set_int(in, "allTimeBytes", rs_metrics_input_total_bytes(s->metrics, id));
            rs_json_obj_set(st, "inputBandwidth", in);
            // Two different measurements under one name, told apart by
            // realtimeSource: the internal engine reports media published per
            // second (about 1.0 when on time), HLS pass-through reports how
            // fast segments download versus their duration (often well above 1).
            double engine_rt = rs_live_realtime(s->live, id);
            double speed = stream_delivery_speed(s, id);
            if (engine_rt >= 0) {
                rs_json_obj_set(st, "realtime", rs_json_new_num(engine_rt));
                rs_json_obj_set_str(st, "realtimeSource", "engine");
            } else if (speed >= 0) {
                rs_json_obj_set(st, "realtime", rs_json_new_num(speed));
                rs_json_obj_set_str(st, "realtimeSource", "download");
            }
        }
    }
}

static void handle_state(restream_server_t *s, struct mg_connection *c, struct mg_http_message *hm) {
    char *host = request_host(hm);
    rs_json *view = rs_panel_view(&s->state, host);
    inject_stream_metrics(s, view);
    reply_json(c, 200, view, NULL);
    free(host);
}

// A matched capture as a fresh NUL-terminated string (mongoose hands them back
// as pointer+length into the request buffer, which is not NUL-terminated).
static char *capture_dup(struct mg_str s) {
    char *out = (char *)malloc(s.len + 1);
    if (!out) return NULL;
    memcpy(out, s.buf, s.len);
    out[s.len] = '\0';
    return out;
}

// Captures the first `*`/`#` segment of a matched URI pattern as a fresh string.
static char *capture(struct mg_http_message *hm, const char *pattern) {
    struct mg_str caps[4];
    if (!mg_match(hm->uri, mg_str(pattern), caps)) return NULL;
    char *out = (char *)malloc(caps[0].len + 1);
    if (!out) return NULL;
    memcpy(out, caps[0].buf, caps[0].len);
    out[caps[0].len] = '\0';
    return out;
}

// Runs a panel mutation, saves, and replies with the fresh state view — the
// shape every provider/stream mutation returns. `rc` is a rs_panel_* return
// value (0 or a negative HTTP status), `err` its message.
static void reply_after_mutation(restream_server_t *s, struct mg_connection *c,
                                 struct mg_http_message *hm, int rc, const char *err) {
    if (rc != 0) { reply_error(c, -rc, err ? err : "Request failed."); return; }
    if (rs_state_save(&s->state) != 0) { reply_error(c, 500, "Could not save state."); return; }
    webhook_rebuild_targets(s);
    handle_state(s, c, hm);
}

// Parses the request body as a JSON object. Returns an empty object for an empty
// body so callers can read optional fields uniformly.
static rs_json *parse_body(struct mg_http_message *hm) {
    if (hm->body.len == 0) return rs_json_new_obj();
    rs_json *body = rs_json_parse(hm->body.buf, hm->body.len);
    return body ? body : rs_json_new_obj();
}

static rs_json *settings_view(restream_server_t *s) {
    const rs_json *settings = rs_json_obj_get(s->state.root, "settings");
    rs_json *out = refresh_view(s);
    // The port actually bound, not the stored preference. Reporting the stored
    // value meant the Settings page showed 8787 (the default nobody had ever
    // changed) while the operator was connected on the real port — the field
    // claimed to describe the running server and described nothing at all.
    // `storedPort` keeps the preference visible for the "takes effect after
    // restart" case, where the two legitimately differ.
    long long stored = (long long)rs_json_as_num(rs_json_obj_get(settings, "port"), 0);
    rs_json_obj_set(out, "port", rs_json_new_int((long long)s->listen_port));
    rs_json_obj_set(out, "storedPort", rs_json_new_int(stored > 0 ? stored : (long long)s->listen_port));
    rs_json_obj_set(out, "bindAddress",
                    rs_json_new_str(rs_json_as_str(rs_json_obj_get(settings, "bindAddress"), "")));
    rs_json_obj_set(out, "trustedProxies",
                    rs_json_new_str(rs_json_as_str(rs_json_obj_get(settings, "trustedProxies"), "")));
    rs_json_obj_set_int(out, "backupHours", backup_setting(s, "backupHours", RS_BACKUP_HOURS_DEFAULT));
    rs_json_obj_set_int(out, "backupKeep", backup_setting(s, "backupKeep", RS_BACKUP_KEEP_DEFAULT));
    rs_json_obj_set_int(out, "lastBackup", s->last_backup_s > 0 ? s->last_backup_s : 0);
    return out;
}

static void handle_settings(restream_server_t *s, struct mg_connection *c) {
    reply_json(c, 200, settings_view(s), NULL);
}

static void handle_settings_update(restream_server_t *s, struct mg_connection *c,
                                   struct mg_http_message *hm) {
    rs_json *body = hm->body.len ? rs_json_parse(hm->body.buf, hm->body.len) : rs_json_new_obj();
    if (!body || rs_json_type_of(body) != RS_JSON_OBJ) {
        rs_json_free(body);
        reply_error(c, 400, "Settings body must be a JSON object.");
        return;
    }
    // Validate everything before modifying the saved or live configuration.
    for (size_t i = 0; i < sizeof(refresh_fields) / sizeof(refresh_fields[0]); i++) {
        const rs_json *value = rs_json_obj_get(body, refresh_fields[i].name);
        if (value && (rs_json_type_of(value) != RS_JSON_NUM ||
                      !valid_refresh_ms(rs_json_as_num(value, -1)))) {
            char message[160];
            snprintf(message, sizeof(message), "%s must be 0 (paused) or an integer from 100 to 3600000 milliseconds.",
                     refresh_fields[i].name);
            rs_json_free(body);
            reply_error(c, 400, message);
            return;
        }
    }
    const rs_json *trusted_input = rs_json_obj_get(body, "trustedProxies");
    char bad[80];
    if (trusted_input && (rs_json_type_of(trusted_input) != RS_JSON_STR ||
        !rs_ip_list_valid(rs_json_as_str(trusted_input, ""), bad, sizeof(bad)))) {
        rs_json_free(body);
        reply_error(c, 400, "trustedProxies must contain addresses, CIDR blocks, loopback, private or any.");
        return;
    }
    static const struct { const char *name; double max; const char *message; } backup_fields[] = {
        {"backupHours", 24 * 365, "backupHours must be 0 (off) or a whole number of hours."},
        {"backupKeep", 10000, "backupKeep must be 0 (keep all) or a whole number of backups."},
    };
    for (size_t i = 0; i < sizeof(backup_fields) / sizeof(backup_fields[0]); i++) {
        const rs_json *value = rs_json_obj_get(body, backup_fields[i].name);
        double v = rs_json_as_num(value, -1);
        if (value && (rs_json_type_of(value) != RS_JSON_NUM || v < 0 || v > backup_fields[i].max ||
                      v != (double)(long long)v)) {
            rs_json_free(body);
            reply_error(c, 400, backup_fields[i].message);
            return;
        }
    }
    rs_json *settings = rs_json_clone(rs_state_settings(&s->state));
    if (!settings) { rs_json_free(body); reply_error(c, 500, "Out of memory."); return; }
    for (size_t i = 0; i < sizeof(backup_fields) / sizeof(backup_fields[0]); i++) {
        const rs_json *value = rs_json_obj_get(body, backup_fields[i].name);
        if (value) rs_json_obj_set_int(settings, backup_fields[i].name, (long long)rs_json_as_num(value, 0));
    }
    for (size_t i = 0; i < sizeof(refresh_fields) / sizeof(refresh_fields[0]); i++) {
        const rs_json *value = rs_json_obj_get(body, refresh_fields[i].name);
        if (value) rs_json_obj_set_int(settings, refresh_fields[i].name, (long long)rs_json_as_num(value, 0));
    }

    double port = rs_json_as_num(rs_json_obj_get(body, "port"), 0);
    if (port > 0 && port <= 65535) rs_json_obj_set_int(settings, "port", (long long)port);

    const rs_json *bind = rs_json_obj_get(body, "bindAddress");
    if (bind && rs_json_type_of(bind) == RS_JSON_STR) {
        const char *trimmed = NULL;
        size_t len = rs_trim(rs_json_as_str(bind, ""), strlen(rs_json_as_str(bind, "")), true, &trimmed);
        char *copy = (char *)malloc(len + 1);
        if (copy) {
            memcpy(copy, trimmed, len);
            copy[len] = '\0';
            rs_json_obj_set_str(settings, "bindAddress", copy);
            free(copy);
        }
    }

    if (trusted_input) rs_json_obj_set_str(settings, "trustedProxies", rs_json_as_str(trusted_input, ""));

    rs_json_free(body);
    // Roll back the live settings too if persistence fails.
    rs_json *previous = rs_json_clone(rs_state_settings(&s->state));
    if (!previous) { rs_json_free(settings); reply_error(c, 500, "Out of memory."); return; }
    rs_json_obj_set(s->state.root, "settings", settings);
    if (rs_state_save(&s->state) != 0) {
        rs_json_obj_set(s->state.root, "settings", previous);
        reply_error(c, 500, "Could not save state.");
        return;
    }
    rs_json_free(previous);
    rs_json *out = settings_view(s);
    rs_json_obj_set_str(out, "note", "Refresh intervals, trusted proxies and backups apply immediately; port and bind address apply after restart.");
    reply_json(c, 200, out, NULL);
}

typedef struct { restream_server_t *server; rs_json *array; } metrics_conn_ctx;

static void append_metrics_connection(void *opaque, const char *stream_id,
                                      const char *identity, const char *client_ip,
                                      const char *user_agent, long long uptime_seconds,
                                      int errors, double bytes_per_second,
                                      int64_t total_bytes) {
    metrics_conn_ctx *ctx = (metrics_conn_ctx *)opaque;
    const char *stream_name = stream_id, *provider_name = "";
    const char *user = "Anonymous", *uid = "";
    const rs_json *providers = rs_json_obj_get(ctx->server->state.root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *provider = rs_json_arr_at(providers, i);
        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const rs_json *stream = rs_json_arr_at(streams, j);
            if (strcmp(rs_json_obj_str(stream, "id", ""), stream_id) == 0) {
                stream_name = rs_json_obj_str(stream, "name", stream_id);
                provider_name = rs_json_obj_str(provider, "name", "");
                i = rs_json_arr_len(providers);
                break;
            }
        }
    }
    const rs_json *keys = rs_json_obj_get(ctx->server->state.root, "apiKeys");
    for (size_t i = 0; i < rs_json_arr_len(keys); i++) {
        const rs_json *key = rs_json_arr_at(keys, i);
        if (strcmp(rs_json_obj_str(key, "key", ""), identity) == 0) {
            user = rs_json_obj_str(key, "label", "API key");
            uid = rs_json_obj_str(key, "id", "");
            break;
        }
    }
    rs_json *o = rs_json_new_obj();
    rs_json_obj_set_str(o, "streamId", stream_id);
    rs_json_obj_set_str(o, "streamName", stream_name);
    rs_json_obj_set_str(o, "providerName", provider_name);
    rs_json_obj_set_str(o, "kind", "playback");
    rs_json_obj_set_str(o, "user", user);
    rs_json_obj_set_str(o, "uid", uid);
    rs_json_obj_set_str(o, "clientIP", client_ip);
    rs_json_obj_set_str(o, "userAgent", user_agent);
    rs_json_obj_set_int(o, "uptimeSeconds", uptime_seconds);
    rs_json_obj_set_int(o, "errors", errors);
    rs_json_obj_set_int(o, "bytesPerSecond", (long long)bytes_per_second);
    rs_json_obj_set_int(o, "allTimeBytes", total_bytes);
    rs_json_arr_push(ctx->array, o);
}

// Builds the metrics payload the SSE stream and the Monitoring view consume.
static rs_json *build_metrics(restream_server_t *s) {
    rs_json *out = rs_json_new_obj();
    rs_json_obj_set(out, "timestamp", rs_json_new_num(now_ms()));
    rs_json_obj_set(out, "refresh", refresh_view(s));
    rs_json *streams = rs_json_new_obj();
    double global_bps = 0; long long global_total = 0; int global_clients = 0;
    double global_in_bps = 0; long long global_in_total = 0;

    // One entry per stream, plus running totals for the global monitor. In (↓)
    // and out (↑) are measured separately: a running engine pulls segments
    // continuously with nobody connected, so the two figures are only ever
    // close when every stream has a viewer.
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *streams_arr = rs_json_obj_get(rs_json_arr_at(providers, i), "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams_arr); j++) {
            const char *id = rs_json_obj_str(rs_json_arr_at(streams_arr, j), "id", "");
            if (!id[0]) continue;
            double bps = rs_metrics_bytes_per_sec(s->metrics, id);
            long long total = rs_metrics_total_bytes(s->metrics, id);
            double in_bps = rs_metrics_input_bytes_per_sec(s->metrics, id);
            long long in_total = rs_metrics_input_total_bytes(s->metrics, id);
            int clients = rs_metrics_active_clients(s->metrics, id);
            rs_json *sm = rs_json_new_obj();
            rs_json_obj_set_int(sm, "bytesPerSecond", (long long)bps);
            rs_json_obj_set_int(sm, "allTimeBytes", total);
            rs_json_obj_set_int(sm, "inputBytesPerSecond", (long long)in_bps);
            rs_json_obj_set_int(sm, "inputAllTimeBytes", in_total);
            rs_json_obj_set_int(sm, "activeClients", clients);
            rs_json_obj_set(streams, id, sm);
            global_bps += bps; global_total += total; global_clients += clients;
            global_in_bps += in_bps; global_in_total += in_total;
        }
    }

    rs_json *global = rs_json_new_obj();
    rs_json_obj_set_int(global, "bytesPerSecond", (long long)global_bps);
    rs_json_obj_set_int(global, "allTimeBytes", global_total);
    rs_json_obj_set_int(global, "activeClients", global_clients);
    rs_json_obj_set(out, "global", global);
    rs_json *ginput = rs_json_new_obj();
    rs_json_obj_set_int(ginput, "bytesPerSecond", (long long)global_in_bps);
    rs_json_obj_set_int(ginput, "allTimeBytes", global_in_total);
    rs_json_obj_set(out, "globalInput", ginput);
    rs_json_obj_set(out, "system", rs_sysstats_snapshot(s->sysstats));
    rs_json_obj_set(out, "streams", streams);
    rs_json *connections = rs_json_new_arr();
    metrics_conn_ctx conn_ctx = {s, connections};
    rs_metrics_each_connection(s->metrics, append_metrics_connection, &conn_ctx);
    rs_json_obj_set(out, "connections", connections);
    return out;
}

static void handle_events(restream_server_t *s, struct mg_connection *c, struct mg_http_message *hm) {
    rs_sse_state sub = {0};
    sub.marker = RS_SSE_MARKER;
    char interval[32];
    int length = mg_http_get_var(&hm->query, "intervalMs", interval, sizeof(interval));
    if (length != -1 && length != -4) {  // absent vs empty/malformed
        char *end = NULL;
        unsigned long value = 0;
        bool digits = length > 0;
        for (int i = 0; i < length; i++)
            if (interval[i] < '0' || interval[i] > '9') digits = false;
        if (digits) { errno = 0; value = strtoul(interval, &end, 10); }
        if (!digits || errno == ERANGE || !end || *end || !valid_refresh_ms((double)value)) {
            reply_error(c, 400, "intervalMs must be 0 (paused) or an integer from 100 to 3600000 milliseconds.");
            return;
        }
        sub.override_interval = true;
        sub.interval_ms = (uint32_t)value;
    }
    // ?format=json: one snapshot as an ordinary JSON reply, for clients that
    // poll (or a link opened in a browser) rather than hold a stream open.
    char format[16];
    if (mg_http_get_var(&hm->query, "format", format, sizeof(format)) > 0 &&
        strcmp(format, "json") == 0) {
        reply_json(c, 200, build_metrics(s), NULL);
        return;
    }
    // Unnamed SSE messages preserve existing EventSource.onmessage clients.
    mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS
                 "Content-Type: text/event-stream\r\n"
                 "Cache-Control: no-cache, no-transform\r\n"
                 "X-Accel-Buffering: no\r\n"
                 "Connection: keep-alive\r\n\r\n"
                 "retry: 3000\n\n");
    sub.last_frame_ms = sub.last_write_ms = mg_millis();
    memcpy(c->data, &sub, sizeof(sub));
    rs_json *metrics = build_metrics(s);
    char *body = rs_json_serialize(metrics, false);
    rs_json_free(metrics);
    if (body) { mg_printf(c, "data: %s\n\n", body); rs_free(body); }
}

// Snapshot delivery is independent of the one-second maintenance timer.
static void broadcast_metrics(void *arg) {
    restream_server_t *s = (restream_server_t *)arg;
    uint64_t now = mg_millis();
    char *body = NULL;
    for (struct mg_connection *c = s->mgr.conns; c; c = c->next) {
        if (c->data[0] != RS_SSE_MARKER || c->is_closing || c->is_draining) continue;
        // A stalled reader must not accumulate an unbounded send buffer.
        if (c->send.len > 1024 * 1024) { c->is_closing = 1; continue; }
        rs_sse_state sub;
        memcpy(&sub, c->data, sizeof(sub));
        uint32_t interval = sub.override_interval ? sub.interval_ms : refresh_ms(s, 0);
        if (interval && now - sub.last_frame_ms >= interval) {
            if (!body) {
                rs_json *metrics = build_metrics(s);
                body = rs_json_serialize(metrics, false);
                rs_json_free(metrics);
            }
            if (body) {
                mg_printf(c, "data: %s\n\n", body);
                sub.last_frame_ms = sub.last_write_ms = now;
            }
        } else if (now - sub.last_write_ms >= 15000) {
            mg_printf(c, ": keepalive\n\n");
            sub.last_write_ms = now;
        }
        memcpy(c->data, &sub, sizeof(sub));
    }
    rs_free(body);
}

// Folds what each live engine has pulled from the origin since the last tick
// into the network monitor, so the panel's inbound figure reflects the engine's
// own downloads and not just what viewers happened to take. Must run on every
// tick, including the ones where nobody is subscribed to the SSE stream: the
// engine's counter is a drain, and skipping ticks would bank a minute of bytes
// and then report them all as one second's worth.
static void collect_ingest(restream_server_t *s) {
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *streams = rs_json_obj_get(rs_json_arr_at(providers, i), "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const char *id = rs_json_obj_str(rs_json_arr_at(streams, j), "id", "");
            if (!id[0]) continue;
            long long bytes = rs_live_drain_ingest(s->live, id);
            if (bytes > 0) rs_metrics_record_input(s->metrics, id, bytes);
        }
    }
}

// Surfaces what the file gate had to do since the last report, once a second
// at most, so a run of busy replies or stalled viewers shows in Logs without a
// line per request.
static void file_gate_report(restream_server_t *s) {
    rs_file_gate_stats st;
    rs_file_gate_get_stats(s->file_gate, &st);
    if (st.rejected > s->file_gate_rejected_logged) {
        log_recordf(s, "__panel__", "warn", "fileQueueFull", NULL, 0, -1,
                    "%llu file request(s) answered 503: %zu/%zu files open, %zu/%zu waiting",
                    (unsigned long long)(st.rejected - s->file_gate_rejected_logged),
                    st.open, st.max_open, st.queued, st.max_queued);
        s->file_gate_rejected_logged = st.rejected;
    }
    if (st.timed_out > s->file_gate_timed_out_logged) {
        log_recordf(s, "__panel__", "warn", "fileOpenTimeout", NULL, 0, -1,
                    "closed %llu connection(s) that held a served file open too long",
                    (unsigned long long)(st.timed_out - s->file_gate_timed_out_logged));
        s->file_gate_timed_out_logged = st.timed_out;
    }
}

static void file_gate_tick(void *arg) {
    rs_file_gate_tick(((restream_server_t *)arg)->file_gate);
}

// --- Proxies for the server view ---------------------------------------------

// Calls fn for each proxy URL a provider or stream names, with who uses it.
static void each_configured_proxy(restream_server_t *s,
                                  void (*fn)(const char *url, const char *used_by, void *ctx), void *ctx) {
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *p = rs_json_arr_at(providers, i);
        const char *pname = rs_json_obj_str(p, "name", "");
        const rs_json *streams = rs_json_obj_get(p, "streams");
        for (size_t j = 0; j <= rs_json_arr_len(streams); j++) {
            // j == 0 is the provider's own list; j > 0 a stream's override.
            const rs_json *st = j ? rs_json_arr_at(streams, j - 1) : NULL;
            char *copy = rs_strdup(rs_json_obj_str(st ? st : p, "proxy", ""));
            char used_by[256];
            if (st) snprintf(used_by, sizeof(used_by), "%s / %s", pname, rs_json_obj_str(st, "name", ""));
            else snprintf(used_by, sizeof(used_by), "%s", pname);
            for (char *line = copy; line && *line;) {
                char *end = line + strcspn(line, "\r\n");
                char *next = *end ? end + 1 : end;
                *end = '\0';
                while (*line == ' ' || *line == '\t') line++;
                while (end > line && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
                if (*line) fn(line, used_by, ctx);
                line = next;
            }
            free(copy);
        }
    }
}

static void queue_proxy_test(const char *url, const char *used_by, void *ctx) {
    (void)used_by; (void)ctx;
    if (g_proxy_test_handler) free(g_proxy_test_handler(url, RS_PROXYTEST_READ));
}

// Groups configured proxies by URL: {url: ["Provider", "Provider / Stream"]}.
static void collect_proxy_user(const char *url, const char *used_by, void *ctx) {
    rs_json *by_url = (rs_json *)ctx;
    rs_json *users = (rs_json *)rs_json_obj_get(by_url, url);
    if (!users) { rs_json_obj_set(by_url, url, rs_json_new_arr()); users = (rs_json *)rs_json_obj_get(by_url, url); }
    for (size_t i = 0; i < rs_json_arr_len(users); i++)
        if (!strcmp(rs_json_as_str(rs_json_arr_at(users, i), ""), used_by)) return;
    rs_json_arr_push(users, rs_json_new_str(used_by));
}

static rs_json *proxy_test_call(const char *proxy, int mode) {
    char *text = g_proxy_test_handler ? g_proxy_test_handler(proxy, mode) : NULL;
    rs_json *out = text ? rs_json_parse(text, strlen(text)) : NULL;
    free(text);
    return out;
}

static const char *selected_video_rep(const rs_json *stream);
static bool stream_wants_drm_discovery(const rs_json *provider, const rs_json *stream);
static int proxy_check_start(restream_server_t *s, const char *proxy_id, const char *stream_id, const char **err);
static rs_json *proxy_checks_for(const char *proxy_id);

// True when one of the newline-separated proxy URLs in `text` is `url`.
static bool proxy_text_has(const char *text, const char *url) {
    char *copy = rs_strdup(text ? text : "");
    bool found = false;
    for (char *line = copy; *line && !found;) {
        char *end = line + strcspn(line, "\r\n");
        char *next = *end ? end + 1 : end;
        *end = '\0';
        while (*line == ' ' || *line == '\t') line++;
        while (end > line && (end[-1] == ' ' || end[-1] == '\t')) *--end = '\0';
        found = *line && !strcmp(line, url);
        line = next;
    }
    free(copy);
    return found;
}

static bool proxy_text_blank(const char *text) {
    return !text || !text[strspn(text, " \t\r\n")];
}

// The streams that go through `url`: their own proxy list when they have one,
// else their provider's. Each carries its video choices so the panel can switch
// quality from the proxy's card. Ids, names and bitrates only; no URLs.
static rs_json *proxy_streams_view(restream_server_t *s, const char *url) {
    rs_json *out = rs_json_new_arr();
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *p = rs_json_arr_at(providers, i);
        const rs_json *streams = rs_json_obj_get(p, "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const rs_json *st = rs_json_arr_at(streams, j);
            const char *own = rs_json_obj_str(st, "proxy", "");
            if (!proxy_text_has(proxy_text_blank(own) ? rs_json_obj_str(p, "proxy", "") : own, url)) continue;
            rs_json *e = rs_json_new_obj();
            rs_json_obj_set_str(e, "id", rs_json_obj_str(st, "id", ""));
            rs_json_obj_set_str(e, "name", rs_json_obj_str(st, "name", ""));
            rs_json_obj_set_str(e, "provider", rs_json_obj_str(p, "name", ""));
            rs_json_obj_set_bool(e, "running", !strcmp(rs_json_obj_str(st, "status", "stopped"), "running"));
            rs_json_obj_set_bool(e, "ownProxy", !proxy_text_blank(own));
            rs_json_obj_set_str(e, "video", selected_video_rep(st));
            rs_json *reps = rs_json_new_arr();
            const rs_json *meta = rs_json_obj_get(st, "representationMeta");
            for (size_t k = 0; meta && k < rs_json_obj_len(meta); k++) {
                const rs_json *m = rs_json_obj_value_at(meta, k);
                if (strcmp(rs_json_obj_str(m, "type", ""), "video") != 0) continue;
                rs_json *r = rs_json_new_obj();
                rs_json_obj_set_str(r, "id", rs_json_obj_key_at(meta, k));
                rs_json_obj_set_int(r, "bandwidth", rs_json_obj_int(m, "bandwidth", 0));
                rs_json_obj_set_int(r, "height", rs_json_obj_int(m, "height", 0));
                rs_json_obj_set_int(r, "width", rs_json_obj_int(m, "width", 0));
                rs_json_arr_push(reps, r);
            }
            rs_json_obj_set(e, "videoReps", reps);
            rs_json_arr_push(out, e);
        }
    }
    return out;
}

// Every proxy a provider or stream uses, plus ones tested by hand, each with
// its latest test result. URLs (and their passwords) never leave the server.
static rs_json *proxies_view(restream_server_t *s) {
    rs_json *by_url = rs_json_new_obj();
    each_configured_proxy(s, collect_proxy_user, by_url);
    rs_json *list = rs_json_new_arr();
    for (size_t i = 0; i < rs_json_obj_len(by_url); i++) {
        rs_json *r = proxy_test_call(rs_json_obj_key_at(by_url, i), RS_PROXYTEST_READ);
        if (!r) continue;
        rs_json_obj_set(r, "usedBy", rs_json_clone(rs_json_obj_value_at(by_url, i)));
        rs_json_obj_set(r, "streams", proxy_streams_view(s, rs_json_obj_key_at(by_url, i)));
        rs_json_arr_push(list, r);
    }
    rs_json *stored = proxy_test_call(NULL, RS_PROXYTEST_LIST);
    for (size_t i = 0; i < rs_json_arr_len(stored); i++) {
        const char *id = rs_json_obj_str(rs_json_arr_at(stored, i), "id", "");
        bool shown = false;
        for (size_t k = 0; k < rs_json_arr_len(list) && !shown; k++)
            shown = !strcmp(rs_json_obj_str(rs_json_arr_at(list, k), "id", ""), id);
        if (shown) continue;
        rs_json *r = rs_json_clone(rs_json_arr_at(stored, i));
        rs_json_obj_set(r, "usedBy", rs_json_new_arr());
        rs_json_obj_set(r, "streams", rs_json_new_arr());
        rs_json_arr_push(list, r);
    }
    rs_json_free(stored);
    for (size_t k = 0; k < rs_json_arr_len(list); k++) {
        rs_json *r = (rs_json *)rs_json_arr_at(list, k);
        rs_json_obj_set(r, "providerChecks", proxy_checks_for(rs_json_obj_str(r, "id", "")));
    }
    rs_json_free(by_url);
    rs_json *out = rs_json_new_obj();
    rs_json_obj_set(out, "proxies", list);
    return out;
}

// A proxy URL typed into the test box: one line, a known scheme (or none,
// which libcurl reads as http), and a port.
static bool proxy_url_ok(const char *url) {
    static const char *const schemes[] = {"http://", "https://", "socks4://", "socks4a://", "socks5://", "socks5h://"};
    size_t len = strlen(url);
    if (!len || len > 1000 || strpbrk(url, "\r\n \t")) return false;
    const char *sep = strstr(url, "://");
    if (sep) {
        bool known = false;
        for (size_t i = 0; i < sizeof(schemes) / sizeof(*schemes) && !known; i++)
            known = strncasecmp(url, schemes[i], strlen(schemes[i])) == 0;
        if (!known) return false;
    }
    const char *host = sep ? sep + 3 : url;
    const char *at = strrchr(host, '@');
    return strchr(at ? at + 1 : host, ':') != NULL;
}

// Maintenance always runs once a second, even with snapshots paused.
static void maintenance_tick(void *arg) {
    restream_server_t *s = (restream_server_t *)arg;
    // A restart asked for from Settings. Deferred to here so the HTTP reply has
    // been flushed — systemd stops this process the moment it accepts.
    if (s->restart_pending) {
        s->restart_pending = false;
        char err[256] = {0};
        if (!g_service_action || g_service_action("restart", 0, NULL, err, sizeof(err)) != 0)
            log_record(s, "__panel__", "error", "serviceRestart", NULL, 0, -1,
                       err[0] ? err : "the restart could not be handed to systemd");
    }
    backup_tick(s);
    speed_prune(s);
    seg_cache_evict(s, false);
    rs_metrics_prune(s->metrics);  // expire stale clients/rate windows every tick
    collect_ingest(s);
    provider_maintenance(s);
    // Join and free any engine that finished winding down since the last tick.
    // Doing it here rather than in the stop handler is what makes Stop return
    // instantly instead of waiting for an in-flight segment download.
    rs_live_reap(s->live);
    tsout_reap(s, false);
    file_gate_report(s);
    // A proxy added to a provider gets measured without anyone opening the
    // server view; the tester ignores proxies it already knows.
    static unsigned proxy_ticks;
    if (++proxy_ticks >= 30) { proxy_ticks = 0; each_configured_proxy(s, queue_proxy_test, NULL); }
    // The day file is buffered; push it out once a second so it is current.
    log_lock(s);
    if (s->log_file) fflush(s->log_file);
    log_unlock(s);
#if defined(__GLIBC__)
    // Segment buffers are allocated and freed on ~100 worker threads, and
    // glibc keeps freed memory inside each thread's arena: production RSS
    // climbed to 8.9 GB while ~1.5 GB was actually held. Hand free pages
    // back to the system once a minute.
    static unsigned trim_ticks;
    if (++trim_ticks >= 60) { trim_ticks = 0; malloc_trim(0); }
#endif
}

// The Logs view. Everything the server does lands in the ring buffer — panel
// access, auth, stream start/stop, and every poll, download, decrypt,
// discontinuity and prune the live engine performs.
//
// ?verbose=1 also returns debug entries, and keeps recording them for another
// RS_DEBUG_LEASE_MS: the panel re-reads Logs every few seconds while its
// Verbose view is open, so debug capture follows that view and stops on its
// own a minute after the last reader leaves.
static void handle_logs(restream_server_t *s, struct mg_connection *c, struct mg_http_message *hm) {
    char sid[160] = {0}, lim[32] = {0}, verbose[8] = {0};
    mg_http_get_var(&hm->query, "streamId", sid, sizeof(sid));
    mg_http_get_var(&hm->query, "limit", lim, sizeof(lim));
    mg_http_get_var(&hm->query, "verbose", verbose, sizeof(verbose));
    bool want_debug = !strcmp(verbose, "1") || !strcmp(verbose, "true");
    if (want_debug) {
        log_lock(s);
        bool was_active = debug_active_locked(s);
        if (s->debug_ring) s->debug_until_ms = now_ms() + RS_DEBUG_LEASE_MS;
        log_unlock(s);
        if (!was_active)
            log_record(s, "__panel__", "info", "verboseLogging", NULL, 0, -1,
                       "verbose logging on: recording debug detail while the Verbose view is open");
    }
    reply_json(c, 200, log_view_ex(s, sid, lim[0] ? atoi(lim) : 150, want_debug), NULL);
}

// Dispatches /api/*. Returns true if it handled the request.
// Finds a provider node by id in the live state (mutable).
static rs_json *find_provider_by_id(rs_state *st, const char *id) {
    rs_json *providers = (rs_json *)rs_json_obj_get(st->root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        rs_json *p = (rs_json *)rs_json_arr_at(providers, i);
        if (strcmp(rs_json_obj_str(p, "id", ""), id) == 0) return p;
    }
    return NULL;
}

// Runs a provider's script for one action (login/pair/channels/keys/custom…)
// on a worker thread, passing the provider config + active account. Always
// replies to `c` itself — either immediately with an error, or (once
// dispatched) asynchronously: see the "async jobs" section below. Its worker
// records stdout/stderr under "script:<providerId>" as each line arrives so
// the panel's script output + Logs tab can follow the run live.
// Builds a readable version of the command for the terminal. Password and
// proxy values are encoded in the real argv, so decode them here to show the
// complete effective values the script receives.
static void script_command_append_token(rs_buf *out, const char *token) {
    const char *shown = token ? token : "";
    bool quote = shown[0] == '\0';
    for (const char *p = shown; *p; p++)
        if (isspace((unsigned char)*p) || *p == '"' || *p == '\\') quote = true;
    if (!quote) { rs_buf_append_str(out, shown); return; }
    rs_buf_append_char(out, '"');
    for (const char *p = shown; *p; p++) {
        if (*p == '"' || *p == '\\') rs_buf_append_char(out, '\\');
        rs_buf_append_char(out, *p);
    }
    rs_buf_append_char(out, '"');
}

static char *script_command_describe(const char *script_path, char **args, int argc) {
    const char *prefix[8];
    size_t nprefix = rs_proc_interpreter_for(script_path, prefix, 8);
    rs_buf out = RS_BUF_INIT;
    for (size_t i = 0; i < nprefix; i++) {
        if (out.len) rs_buf_append_char(&out, ' ');
        script_command_append_token(&out, prefix[i]);
    }
    if (out.len) rs_buf_append_char(&out, ' ');
    script_command_append_token(&out, script_path);
    for (int i = 0; i < argc; i++) {
        const char *arg = args[i] ? args[i] : "";
        const char *eq = strchr(arg, '=');
        bool decode_value = eq && (((size_t)(eq - arg) == 8 && strncmp(arg, "password", 8) == 0) ||
                                   ((size_t)(eq - arg) == 5 && strncmp(arg, "proxy", 5) == 0));
        rs_buf_append_char(&out, ' ');
        if (decode_value) {
            char *decoded = rs_script_decode_value(eq + 1);
            rs_buf_append(&out, arg, (size_t)(eq - arg) + 1);
            script_command_append_token(&out, decoded ? decoded : eq + 1);
            free(decoded);
        } else {
            script_command_append_token(&out, arg);
        }
    }
    return rs_buf_take(&out);
}

// How many arguments one script invocation can carry. The fixed prefix is
// about a dozen; the rest is the stream's scriptParams and, for `cdm`, the DRM
// it scraped out of the manifest.
#define RS_SCRIPT_ARG_CAP 64

// Appends a stream's `scriptParams` ("id=123 streamId=456") as individual
// arguments, stopping at `cap`. rs_script_split_params already returns encoded
// key=value tokens, so they are copied through as they are. Returns the new
// argument count.
static int append_script_params(char **args, int n, int cap, const char *params) {
    rs_strv split = rs_script_split_params(params);
    for (size_t i = 0; i < split.len && n < cap; i++) {
        if (split.items[i]) args[n++] = rs_strdup(split.items[i]);
    }
    rs_strv_dispose(&split);
    return n;
}

// The per-provider directory a script keeps its session and cookies in, created
// on demand. Passed as sessiondir=/cookies= on every invocation.
static void provider_session_paths(const char *pid, char *sessiondir, size_t sd_len,
                                   char *cookies, size_t ck_len) {
    snprintf(sessiondir, sd_len, "runtime/sessions/%s", pid);
    RS_MKDIR("runtime"); RS_MKDIR("runtime/sessions"); RS_MKDIR(sessiondir);
    snprintf(cookies, ck_len, "%s/cookies.txt", sessiondir);
}

// Fills in the argument prefix every invocation of a provider's script carries:
// the session store, the network overrides, and the active account. `action=`
// is not included — the manual route puts it first, the playback pipeline adds
// a different one per step. Returns the new argument count.
// One proxy line as a script's proxy= value: socks5:// / socks4:// become
// socks5h:// / socks4a:// (see proxy_remote_dns in net.c) — a script resolving
// locally hands a v4-only SOCKS proxy an IPv6 address it cannot reach.
static char *script_proxy_value(const char *line) {
    if (!line) return NULL;
    bool plain_socks = strlen(line) > 9 && strncmp(line + 6, "://", 3) == 0 &&
                       (line[5] == '5' || line[5] == '4');
    for (int i = 0; plain_socks && i < 5; i++)
        if (tolower((unsigned char)line[i]) != "socks"[i]) plain_socks = false;
    if (!plain_socks) return rs_strdup(line);
    size_t len = strlen(line);
    char *up = (char *)malloc(len + 2);
    if (!up) return rs_strdup(line);
    memcpy(up, line, 6);
    up[6] = line[5] == '5' ? 'h' : 'a';
    memcpy(up + 7, line + 6, len - 6 + 1);
    return up;
}

// Whether a script run failed because of its proxy rather than the provider:
// the proxy refused the connection, its login (407), or is out of slots.
static bool script_said_proxy_refused(const char *said) {
    if (!said) return false;
    return strstr(said, "ProxyError") || strstr(said, "CONNECT tunnel failed") ||
           strstr(said, "PROXY_MAX_CONNS") || strstr(said, "PROXY_AUTH_FAILED") ||
           strstr(said, "SOCKS") || strstr(said, "resolve proxy") ||
           strstr(said, "Proxy Authentication") || strstr(said, "response 407");
}

// The proxy line each provider's script last got through, by provider id.
// Event-loop only: read when a job is built, written when one finishes, so it
// needs no lock. Kept in memory — it is a hint, not configuration.
static rs_json *g_script_proxy_pref;

static void script_proxy_remember(const char *pid, const char *line) {
    if (!pid || !pid[0] || !line || !line[0]) return;
    if (!g_script_proxy_pref) g_script_proxy_pref = rs_json_new_obj();
    if (g_script_proxy_pref) rs_json_obj_set_str(g_script_proxy_pref, pid, line);
}

// `list` (one proxy per line) with the line this provider's script last got
// through moved to the top. Before, a script always started on the first line,
// so a first proxy that had stopped accepting its login failed every run —
// events stopped loading even though the next proxy worked. Caller frees.
static char *script_proxy_list(const char *list, const char *pid) {
    const char *pref = g_script_proxy_pref ? rs_json_obj_str(g_script_proxy_pref, pid ? pid : "", "") : "";
    rs_buf out = RS_BUF_INIT;
    bool found = false;
    if (pref[0]) {
        for (const char *line = list ? list : ""; *line;) {
            const char *end = line + strcspn(line, "\r\n");
            const char *a = line, *b = end;
            while (a < b && (*a == ' ' || *a == '\t')) a++;
            while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--;
            if ((size_t)(b - a) == strlen(pref) && !strncmp(a, pref, (size_t)(b - a))) found = true;
            line = end;
            while (*line == '\r' || *line == '\n') line++;
        }
    }
    if (found) rs_buf_append_str(&out, pref);
    for (const char *line = list ? list : ""; *line;) {
        const char *end = line + strcspn(line, "\r\n");
        const char *a = line, *b = end;
        while (a < b && (*a == ' ' || *a == '\t')) a++;
        while (b > a && (b[-1] == ' ' || b[-1] == '\t')) b--;
        bool is_pref = found && (size_t)(b - a) == strlen(pref) && !strncmp(a, pref, (size_t)(b - a));
        if (b > a && !is_pref) {
            if (out.len) rs_buf_append_char(&out, '\n');
            for (const char *q = a; q < b; q++) rs_buf_append_char(&out, *q);
        }
        line = end;
        while (*line == '\r' || *line == '\n') line++;
    }
    char *text = rs_buf_take(&out);
    return text ? text : rs_strdup("");
}

static int fill_common_script_args(const rs_json *provider, const rs_json *stream,
                                   char **args, int n, int cap) {
    char sessiondir[512], cookies[640];
    provider_session_paths(rs_json_obj_str(provider, "id", ""),
                           sessiondir, sizeof(sessiondir), cookies, sizeof(cookies));
    if (n < cap) args[n++] = rs_script_arg("sessiondir", sessiondir, false);
    if (n < cap) args[n++] = rs_script_arg("cookies", cookies, false);
    const char *bind = rs_json_obj_str(provider, "scriptBind", "");
    const char *doh = rs_json_obj_str(provider, "scriptDoh", "");
    const char *worker = rs_json_obj_str(provider, "scriptWorker", "");
    if (bind[0] && n < cap) args[n++] = rs_script_arg("bind", bind, false);
    if (doh[0] && n < cap) args[n++] = rs_script_arg("doh", doh, false);
    if (worker[0] && n < cap) args[n++] = rs_script_arg("worker", worker, false);
    // The stream's proxy scope decides whether the script itself goes through
    // the proxy, the same way it decides for the manifest and media fetches.
    char *raw_scope = effective_proxy(provider, stream,
                                      !stream || rs_json_obj_bool(stream, "proxyScript", true));
    char *scoped = script_proxy_list(raw_scope, rs_json_obj_str(provider, "id", ""));
    free(raw_scope);
    char *first = primary_proxy(scoped ? scoped : "");
    char *script_proxy = script_proxy_value(first);
    free(first);
    if (script_proxy && script_proxy[0] && n < cap)
        args[n++] = rs_script_arg("proxy", script_proxy, false);
    free(script_proxy);
    free(scoped);
    const rs_json *accounts = rs_json_obj_get(provider, "scriptAccounts");
    const char *active = rs_json_obj_str(provider, "activeScriptAccountId", "");
    for (size_t i = 0; i < rs_json_arr_len(accounts) && n + 1 < cap; i++) {
        const rs_json *a = rs_json_arr_at(accounts, i);
        if (strcmp(rs_json_obj_str(a, "id", ""), active) != 0) continue;
        const char *u = rs_json_obj_str(a, "username", "");
        const char *p = rs_json_obj_str(a, "password", "");
        if (u[0]) args[n++] = rs_script_arg("user", u, false);
        if (p[0]) args[n++] = rs_script_arg("password", p, false);
        break;
    }
    return n;
}

// This is the C port of PanelServer's script-action runner (ScriptRunner).
static void run_provider_script(restream_server_t *s, struct mg_connection *c,
                                const rs_json *provider, const char *action,
                                const rs_json *request) {
    const char *script = rs_json_obj_str(provider, "scriptPath", "");
    if (!script[0]) { reply_error(c, 400, "No script path set on this provider."); return; }
    const char *pid = rs_json_obj_str(provider, "id", "");
    char sid[192];
    snprintf(sid, sizeof(sid), "script:%s", pid);

    // Heap-allocated (rather than the stack array this used to be) because
    // dispatch_script_action hands it to a worker thread that outlives this
    // call — the stack array would be gone by the time the worker ran.
    char **args = (char **)malloc(RS_SCRIPT_ARG_CAP * sizeof(char *));
    if (!args) { reply_error(c, 500, "Out of memory."); return; }
    if (!strcmp(action, "login") && !reset_idle_provider_session(s, provider)) {
        free(args); reply_error(c, 500, "Could not reset provider session."); return;
    }
    int n = 0;
    args[n++] = rs_script_arg("action", action, false);

    // Stream-level test actions use the same runner as ordinary provider
    // actions, but add the stream context the panel selected. This is also a
    // public API: callers can exercise a hook without driving the browser.
    const char *stream_id = request ? rs_json_obj_str(request, "streamId", "") : "";
    const rs_json *stream = NULL;
    if (stream_id[0]) {
        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t i = 0; i < rs_json_arr_len(streams); i++) {
            const rs_json *candidate = rs_json_arr_at(streams, i);
            if (strcmp(rs_json_obj_str(candidate, "id", ""), stream_id) == 0) {
                stream = candidate;
                break;
            }
        }
        if (!stream) {
            for (int i = 0; i < n; i++) free(args[i]);
            free(args);
            reply_error(c, 404, "Stream not found on this provider.");
            return;
        }
    }
    n = fill_common_script_args(provider, stream, args, n, RS_SCRIPT_ARG_CAP);
    if (stream) {
        // Bounded like every other push in this function — the array is
        // RS_SCRIPT_ARG_CAP wide and fill_common_script_args is free to fill it.
        if (n < RS_SCRIPT_ARG_CAP) args[n++] = rs_script_arg("id", stream_id, false);
        if (n < RS_SCRIPT_ARG_CAP)
            args[n++] = rs_script_arg("url", rs_json_obj_str(stream, "url", ""), false);
        // Every action a stream can run is parameterised by the tokens the
        // channel/event import stored, exactly as the automatic pipeline
        // passes them — otherwise a hook tested from the panel is invoked with
        // different arguments from the one that runs at playback.
        n = append_script_params(args, n, RS_SCRIPT_ARG_CAP, rs_json_obj_str(stream, "scriptParams", ""));
        // A direct API invocation can still exercise cdm with caller-supplied
        // DRM arguments. Always identify the panel's script-owned licence
        // workflow as external, just like the automatic start pipeline does.
        if (strcmp(action, "cdm") == 0 && n < RS_SCRIPT_ARG_CAP)
            args[n++] = rs_script_arg("cdm", "external", false);
        if (strcmp(action, "cdm") == 0 && n < RS_SCRIPT_ARG_CAP)
            args[n++] = rs_script_arg("challenge", "", false);
    }

    // Nothing spawns the script for an action the provider hasn't declared.
    // Refused loudly rather than silently, since this route exists to be
    // clicked: a script asked for an action it doesn't implement just prints a
    // confusing error, and one that does implement it may charge a session
    // against the account for a hook the operator never enabled.
    if (!rs_panel_script_action_allowed(provider, stream, action)) {
        char message[192];
        if (!rs_panel_script_action_wired(action))
            snprintf(message, sizeof(message),
                     "ReStreamAir doesn't invoke the '%s' action yet, so it can't be run.", action);
        else
            snprintf(message, sizeof(message),
                     "This provider's script doesn't declare the '%s' action — "
                     "tick it in Provider settings first.", action);
        for (int i = 0; i < n; i++) free(args[i]);
        free(args);
        reply_error(c, 400, message);
        return;
    }

    log_record(s, sid, "info", "scriptStart", NULL, 0, -1, action);
    char *command = script_command_describe(script, args, n);
    log_record(s, sid, "info", "scriptCommand", NULL, 0, -1,
               command ? command : script);
    free(command);
    char *raw_proxies = effective_proxy(provider, stream,
                                        !stream || rs_json_obj_bool(stream, "proxyScript", true));
    char *proxies = script_proxy_list(raw_proxies, pid);
    free(raw_proxies);
    dispatch_script_action(s, c, sid, action, script, args, n,
                           (double)rs_provider_option_int(provider, "scriptTimeoutSeconds"), proxies);  // always replies
}

// Removes a provider-owned script session recursively without invoking a shell.
// Scripts are allowed to create arbitrary subdirectories in their session
// store, so unlinking only cookies.txt would make the panel's Clear action lie.
static int remove_tree(const char *path) {
#ifdef _WIN32
    struct _stat st;
    if (_stat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (!(st.st_mode & _S_IFDIR)) return remove(path);
    char pattern[768];
    snprintf(pattern, sizeof(pattern), "%s/*", path);
    struct _finddata_t entry;
    intptr_t handle = _findfirst(pattern, &entry);
    if (handle != -1) {
        do {
            if (strcmp(entry.name, ".") == 0 || strcmp(entry.name, "..") == 0) continue;
            char child[768];
            snprintf(child, sizeof(child), "%s/%s", path, entry.name);
            if (remove_tree(child) != 0) { _findclose(handle); return -1; }
        } while (_findnext(handle, &entry) == 0);
        _findclose(handle);
    }
    return _rmdir(path);
#else
    struct stat st;
    if (lstat(path, &st) != 0) return errno == ENOENT ? 0 : -1;
    if (!S_ISDIR(st.st_mode)) return unlink(path);
    DIR *dir = opendir(path);
    if (!dir) return -1;
    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        char child[768];
        if (snprintf(child, sizeof(child), "%s/%s", path, entry->d_name) >= (int)sizeof(child)) {
            closedir(dir);
            errno = ENAMETOOLONG;
            return -1;
        }
        if (remove_tree(child) != 0) { closedir(dir); return -1; }
    }
    closedir(dir);
    return rmdir(path);
#endif
}

static int clear_provider_session(const char *provider_id) {
    char path[640];
    snprintf(path, sizeof(path), "runtime/sessions/%s", provider_id);
    if (remove_tree(path) != 0) return -1;
    // Clean the path advertised by older panel builds as well. It was never
    // used by the C runner, but an operator may have put script state there.
    snprintf(path, sizeof(path), "runtime/scripts/%s", provider_id);
    return remove_tree(path);
}

static bool reset_idle_provider_session(restream_server_t *s, const rs_json *provider) {
    if (!provider || !rs_provider_option_bool(provider, "alwaysResetSession")) return true;
    const rs_json *streams = rs_json_obj_get(provider, "streams");
    for (size_t i = 0; i < rs_json_arr_len(streams); i++)
        if (!strcmp(rs_json_obj_str(rs_json_arr_at(streams, i), "status", ""), "running")) return true;
    if (provider_job_busy(s, provider)) return true;
    const char *id = rs_json_obj_str(provider, "id", "");
    int rc = clear_provider_session(id);
    log_record(s, "__panel__", rc ? "error" : "info", "clearSession", NULL, 0, -1,
               rc ? "provider session reset failed" : "idle provider session reset before login/start");
    return rc == 0;
}

// --- M3U export, provider export/import, EPG --------------------------------

// Quotes cannot appear inside an M3U attribute value without breaking the parse
// for every player. Provider and stream names are free text nobody expected to
// need escaping, so strip rather than try to escape — same rule as
// PanelServer.m3uAttrSafe.
static void m3u_attr_append(rs_buf *out, const char *text) {
    for (const char *p = text ? text : ""; *p; p++) {
        if (*p == '"') continue;
        rs_buf_append_char(out, (*p == '\n' || *p == '\r') ? ' ' : *p);
    }
}

// Case-insensitive ASCII substring test, for the playlist's ?q= filter.
static bool ci_contains(const char *haystack, const char *needle) {
    size_t n = strlen(needle);
    for (const char *h = haystack; *h; h++) {
        size_t i = 0;
        while (i < n && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)needle[i])) i++;
        if (i == n) return true;
    }
    return n == 0;
}

// `only_provider` NULL exports every provider; otherwise just that one.
// `auth_key` is the API key the caller authenticated with, if any: its play
// links then carry that key rather than whichever key happens to be first.
static void serve_m3u_playlist(restream_server_t *s, struct mg_connection *c,
                               struct mg_http_message *hm, const char *only_provider,
                               const char *auth_key) {
    char *key = auth_key && auth_key[0] ? rs_strdup(auth_key) : query_var(hm, "key");
    const rs_json *keys = rs_json_obj_get(s->state.root, "apiKeys");
    if (key && !rs_panel_playback_allowed(&s->state, key)) {
        free(key); reply_error(c, 400, "The selected playback key is invalid, expired or revoked."); return;
    }
    for (size_t i = 0; !key && i < rs_json_arr_len(keys); i++)
        if (rs_panel_key_active(rs_json_arr_at(keys, i)))
            key = rs_strdup(rs_json_obj_str(rs_json_arr_at(keys, i), "key", ""));
    char *encoded_key = key && key[0] ? query_encode(key) : NULL;
    free(key);
    char *host = request_host(hm);
    const char *scheme = request_is_secure(s, c, hm) ? "https://" : "http://";
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    bool found = only_provider == NULL;
    const char *filename = "restreamair-all";

    // Filters, all optional: ?type=event|channel|manual (how the stream was
    // added; "manual" is an empty sourceType), ?running=1, ?q=<name substring,
    // case-insensitive>. ?format=json swaps the M3U for a plain list of
    // {name, url, provider, type, running, start, end}.
    char *type_filter = query_var(hm, "type");
    char *running_filter = query_var(hm, "running");
    char *name_filter = query_var(hm, "q");
    char *format = query_var(hm, "format");
    // ?hls=ts: link internal-engine (DASH) streams to their muxed MPEG-TS HLS
    // (/play/<id>/ts.m3u8) instead of the fMP4 playlist.
    char *hls_variant = query_var(hm, "hls");
    bool ts_hls = hls_variant && strcmp(hls_variant, "ts") == 0;
    free(hls_variant);
    // ?links=name: build play links from each stream's name (its slug, e.g.
    // /direct/wta-china-open-oitavas-de-final.ts) instead of its id. Every
    // playback route accepts either; a name shared by two streams can't
    // identify one, so those keep their id.
    char *links_param = query_var(hm, "links");
    bool links_by_name = links_param && strcmp(links_param, "name") == 0;
    free(links_param);
    bool only_running = running_filter && (strcmp(running_filter, "1") == 0 || strcmp(running_filter, "true") == 0);
    bool as_json = format && strcmp(format, "json") == 0;
    free(running_filter);
    free(format);
    rs_json *list = as_json ? rs_json_new_arr() : NULL;

    rs_buf body = RS_BUF_INIT;
    rs_buf_append_str(&body, "#EXTM3U\n");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *provider = rs_json_arr_at(providers, i);
        if (only_provider && strcmp(rs_json_obj_str(provider, "id", ""), only_provider) != 0) continue;
        found = true;
        const char *provider_name = rs_json_obj_str(provider, "name", "");
        const char *provider_logo = rs_json_obj_str(provider, "logo", "");
        if (only_provider) filename = provider_name;

        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const rs_json *stream = rs_json_arr_at(streams, j);
            const char *id = rs_json_obj_str(stream, "id", "");
            const char *name = rs_json_obj_str(stream, "name", "");
            const char *source_type = rs_json_obj_str(stream, "sourceType", "");
            bool running = strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") == 0;
            if (type_filter && type_filter[0] &&
                strcmp(source_type[0] ? source_type : "manual", type_filter) != 0) continue;
            // An On Demand stream is available whenever someone opens it.
            if (only_running && !running && !rs_json_obj_bool(stream, "onDemand", false)) continue;
            if (name_filter && name_filter[0] && !ci_contains(name, name_filter)) continue;
            bool engine_stream = stream_uses_engine(stream);
            char *slug = rs_panel_slugify(name);
            bool slug_unique = slug && slug[0] && rs_panel_find_stream(&s->state, slug) == stream;
            const char *ref = links_by_name && slug_unique ? slug : id;
            const char *playlist_name = ts_hls && engine_stream ? "ts.m3u8" : "index.m3u8";
            if (list) {
                rs_buf url = RS_BUF_INIT;
                rs_buf_appendf(&url, "%s%s/play/%s/%s", scheme, host, ref, playlist_name);
                if (encoded_key) rs_buf_appendf(&url, "?key=%s", encoded_key);
                char *url_text = rs_buf_take(&url);
                rs_json *item = rs_json_new_obj();
                rs_json_obj_set_str(item, "name", name);
                rs_json_obj_set_str(item, "id", id);
                // The name form every playback route also accepts; null when
                // another stream has the same name.
                if (slug_unique) rs_json_obj_set_str(item, "slug", slug);
                else rs_json_obj_set(item, "slug", rs_json_new_null());
                rs_json_obj_set_str(item, "url", url_text ? url_text : "");
                // Every output this stream offers, not just the one `url`
                // picks: fMP4/HLS for all, and for the internal DASH engine
                // also the muxed MPEG-TS as HLS and as one continuous stream.
                rs_json *urls = rs_json_new_obj();
                static const char *const outputs[][2] = {
                    {"hls", "/play/%s/index.m3u8"}, {"tsHls", "/play/%s/ts.m3u8"}, {"ts", "/direct/%s.ts"}};
                for (size_t o = 0; o < sizeof(outputs) / sizeof(outputs[0]); o++) {
                    if (o > 0 && !engine_stream) break;
                    rs_buf ob = RS_BUF_INIT;
                    rs_buf_appendf(&ob, "%s%s", scheme, host);
                    rs_buf_appendf(&ob, outputs[o][1], ref);
                    if (encoded_key) rs_buf_appendf(&ob, "?key=%s", encoded_key);
                    char *text = rs_buf_take(&ob);
                    rs_json_obj_set_str(urls, outputs[o][0], text ? text : "");
                    rs_free(text);
                }
                rs_json_obj_set(item, "urls", urls);
                rs_json_obj_set_str(item, "provider", provider_name);
                const char *item_logo = rs_json_obj_str(stream, "logo", "");
                rs_json_obj_set_str(item, "logo", item_logo[0] ? item_logo : provider_logo);
                rs_json_obj_set_str(item, "type", source_type[0] ? source_type : "manual");
                rs_json_obj_set(item, "running", rs_json_new_bool(running));
                long long start = (long long)rs_json_obj_num(stream, "scriptStart", 0);
                long long end = (long long)rs_json_obj_num(stream, "scriptEnd", 0);
                if (start) rs_json_obj_set_int(item, "start", start);
                if (end) rs_json_obj_set_int(item, "end", end);
                rs_json_arr_push(list, item);
                rs_free(url_text);
                free(slug);
                continue;
            }
            const char *logo = rs_json_obj_str(stream, "logo", "");
            if (!logo[0]) logo = provider_logo;
            // tvg-id is what binds a guide entry to this channel; without it the
            // EPG a script provider fetches has nothing to attach to.
            const char *tvg_id = rs_json_obj_str(stream, "tvgId", "");
            if (!tvg_id[0]) tvg_id = id;

            rs_buf_append_str(&body, "#EXTINF:-1 tvg-id=\"");
            m3u_attr_append(&body, tvg_id);
            rs_buf_append_str(&body, "\" tvg-name=\"");
            m3u_attr_append(&body, name);
            rs_buf_append_str(&body, "\"");
            if (logo[0]) {
                rs_buf_append_str(&body, " tvg-logo=\"");
                m3u_attr_append(&body, logo);
                rs_buf_append_str(&body, "\"");
            }
            rs_buf_append_str(&body, " group-title=\"");
            m3u_attr_append(&body, provider_name);
            rs_buf_append_str(&body, "\",");
            m3u_attr_append(&body, name);
            rs_buf_append_char(&body, '\n');
            rs_buf_append_str(&body, scheme);
            rs_buf_append_str(&body, host);
            rs_buf_append_str(&body, "/play/");
            rs_buf_append_str(&body, ref);
            rs_buf_append_char(&body, '/');
            rs_buf_append_str(&body, playlist_name);
            if (encoded_key) rs_buf_appendf(&body, "?key=%s", encoded_key);
            rs_buf_append_char(&body, '\n');
            free(slug);
        }
    }
    free(host);
    free(encoded_key);
    free(type_filter);
    free(name_filter);
    if (list) {
        rs_buf_dispose(&body);
        if (!found) { rs_json_free(list); reply_error(c, 404, "Provider not found."); return; }
        reply_json(c, 200, list, NULL);
        return;
    }

    char *text = rs_buf_take(&body);
    if (!found) { rs_free(text); reply_error(c, 404, "Provider not found."); return; }
    if (!text) { reply_error(c, 500, "Out of memory."); return; }

    char *safe = rs_panel_slugify(filename);
    char headers[256 + sizeof(RS_CORS_HEADERS)];
    snprintf(headers, sizeof(headers),
             RS_CORS_HEADERS "Content-Type: audio/x-mpegurl\r\nCache-Control: no-store\r\n"
             "Content-Disposition: attachment; filename=\"%s.m3u8\"\r\n",
             safe && safe[0] ? safe : "playlist");
    mg_http_reply(c, 200, headers, "%s", text);
    rs_free(safe);
    rs_free(text);
}

// Reads a whole file into memory. Returns NULL if it cannot be read.
static uint8_t *read_file(const char *path, size_t *out_len) {
    *out_len = 0;
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size < 0) { fclose(f); return NULL; }
    rewind(f);
    uint8_t *buf = (uint8_t *)malloc((size_t)size + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t read = fread(buf, 1, (size_t)size, f);
    fclose(f);
    buf[read] = 0;
    *out_len = read;
    return buf;
}

// Every saved decryption key, per stream: GET /api/keys/export
// [?provider=<id or name>][&format=txt]. JSON lists provider, stream and its
// KID:KEY pairs plus a de-duplicated `keys` map; txt is "KID:KEY" lines with a
// comment per stream, the format scripts and tools take directly. Admin only:
// these are content keys.
static void serve_keys_export(restream_server_t *s, struct mg_connection *c, struct mg_http_message *hm) {
    char *want = query_var(hm, "provider");
    char *format = query_var(hm, "format");
    bool txt = format && strcmp(format, "txt") == 0;
    rs_json *streams_out = rs_json_new_arr();
    rs_json *all = rs_json_new_obj();
    rs_buf text = RS_BUF_INIT;
    size_t nkeys = 0;
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    for (size_t p = 0; p < rs_json_arr_len(providers); p++) {
        const rs_json *provider = rs_json_arr_at(providers, p);
        const char *pid = rs_json_obj_str(provider, "id", "");
        const char *pname = rs_json_obj_str(provider, "name", "");
        if (want && want[0] && strcmp(want, pid) != 0 && strcmp(want, pname) != 0) continue;
        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t i = 0; i < rs_json_arr_len(streams); i++) {
            const rs_json *stream = rs_json_arr_at(streams, i);
            rs_cenc_keys keys = rs_cenc_parse_keys(rs_json_obj_str(stream, "decryptionKeys", ""));
            if (keys.count == 0) { rs_cenc_keys_free(&keys); continue; }
            rs_json *entry = rs_json_new_obj();
            rs_json_obj_set_str(entry, "provider", pname);
            rs_json_obj_set_str(entry, "stream", rs_json_obj_str(stream, "name", ""));
            rs_json_obj_set_str(entry, "id", rs_json_obj_str(stream, "id", ""));
            rs_json *list = rs_json_new_arr();
            rs_buf_appendf(&text, "# %s / %s (%s)\n", pname, rs_json_obj_str(stream, "name", ""),
                           rs_json_obj_str(stream, "id", ""));
            for (size_t k = 0; k < keys.count; k++) {
                char hex[33];
                for (int b = 0; b < 16; b++) snprintf(hex + b * 2, 3, "%02x", keys.keys[k][b]);
                rs_json *pair = rs_json_new_obj();
                rs_json_obj_set_str(pair, "kid", keys.kids[k]);
                rs_json_obj_set_str(pair, "key", hex);
                rs_json_arr_push(list, pair);
                rs_json_obj_set_str(all, keys.kids[k], hex);
                rs_buf_appendf(&text, "%s:%s\n", keys.kids[k], hex);
                nkeys++;
            }
            rs_json_obj_set(entry, "keys", list);
            rs_json_arr_push(streams_out, entry);
            rs_cenc_keys_free(&keys);
        }
    }
    char *ip = client_ip(s, c, hm);
    log_recordf(s, "__panel__", "info", "keysExport", NULL, 0, -1,
                "%lu saved key(s) exported by %s%s%s", (unsigned long)nkeys, ip,
                want && want[0] ? " for provider " : "", want && want[0] ? want : "");
    rs_free(ip);
    if (txt) {
        char *body = rs_buf_take(&text);
        mg_http_reply(c, 200,
                      "Content-Type: text/plain; charset=utf-8\r\n"
                      "Content-Disposition: attachment; filename=\"restreamair-keys.txt\"\r\n"
                      "Cache-Control: no-store\r\n", "%s", body ? body : "");
        rs_free(body);
        rs_json_free(streams_out);
        rs_json_free(all);
    } else {
        rs_buf_dispose(&text);
        rs_json *doc = rs_json_new_obj();
        rs_json_obj_set(doc, "streams", streams_out);
        rs_json_obj_set(doc, "keys", all);
        reply_json(c, 200, doc, "Content-Disposition: attachment; filename=\"restreamair-keys.json\"\r\nCache-Control: no-store\r\n");
    }
    free(want);
    free(format);
}

static void serve_provider_export(restream_server_t *s, struct mg_connection *c,
                                  const char *provider_id) {
    rs_json *doc = rs_panel_export_provider(&s->state, provider_id);
    if (!doc) { reply_error(c, 404, "Provider not found."); return; }

    // Embed the script itself, so an import on another install is self-contained.
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    const char *script_path = "";
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *p = rs_json_arr_at(providers, i);
        if (strcmp(rs_json_obj_str(p, "id", ""), provider_id) == 0) {
            script_path = rs_json_obj_str(p, "scriptPath", "");
            break;
        }
    }
    if (script_path[0]) {
        size_t len = 0;
        uint8_t *contents = read_file(script_path, &len);
        if (contents) {
            char *encoded = rs_base64_encode(contents, len);
            free(contents);
            if (encoded) {
                const char *slash = strrchr(script_path, '/');
#ifdef _WIN32
                const char *backslash = strrchr(script_path, '\\');
                if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
                rs_json *file = rs_json_new_obj();
                rs_json_obj_set_str(file, "filename", slash ? slash + 1 : script_path);
                rs_json_obj_set_str(file, "contentBase64", encoded);
                rs_json_obj_set(doc, "scriptFile", file);
                rs_free(encoded);
            }
        }
    }

    // The export carries script-account passwords in the clear (the script has
    // to be handed the real thing), so it is as sensitive as state.json — the
    // API gate already keeps it admin-only.
    reply_json(c, 200, doc, "Content-Disposition: attachment; filename=\"provider.restreamair-provider.json\"\r\n");
}

static void handle_provider_import(restream_server_t *s, struct mg_connection *c,
                                   struct mg_http_message *hm) {
    rs_json *doc = parse_body(hm);
    char *written_path = NULL;

    // Write the embedded script under scripts/, never overwriting one already
    // there — an unrelated script of the same name must survive.
    const rs_json *file = rs_json_obj_get(doc, "scriptFile");
    const char *filename = rs_json_obj_str(file, "filename", "");
    const char *encoded = rs_json_obj_str(file, "contentBase64", "");
    if (filename[0] && encoded[0] && !strchr(filename, '/') && !strchr(filename, '\\')) {
        size_t cap = strlen(encoded);
        uint8_t *decoded = (uint8_t *)malloc(cap + 1);
        size_t decoded_len = 0;
        if (decoded && rs_base64_decode(encoded, decoded, cap, &decoded_len) == 0) {
            RS_MKDIR("scripts");
            char candidate[512];
            snprintf(candidate, sizeof(candidate), "scripts/%s", filename);
            for (int attempt = 1; attempt < 100; attempt++) {
                FILE *existing = fopen(candidate, "rb");
                if (!existing) break;
                fclose(existing);
                snprintf(candidate, sizeof(candidate), "scripts/%d-%s", attempt, filename);
            }
            FILE *out = fopen(candidate, "wb");
            if (out) {
                fwrite(decoded, 1, decoded_len, out);
                fclose(out);
#ifndef _WIN32
                chmod(candidate, 0755);  // it has to be executable to be run
#endif
                written_path = rs_strdup(candidate);
            }
        }
        free(decoded);
    }

    const char *err = NULL;
    char *new_id = NULL;
    int rc = rs_panel_import_provider(&s->state, doc, written_path ? written_path : "", &new_id, &err);
    if (rc == 0) {
        log_recordf(s, "__panel__", "info", "providerImport", NULL, 0, -1,
                    "imported \"%s\" as %s",
                    rs_json_obj_str(rs_json_obj_get(doc, "provider"), "name", ""),
                    new_id ? new_id : "?");
    }
    rs_free(new_id);
    rs_free(written_path);
    rs_json_free(doc);
    reply_after_mutation(s, c, hm, rc, err);
}

static void serve_provider_epg(restream_server_t *s, struct mg_connection *c, const char *provider_id) {
    // Stored by the script's `epg` action under the provider's session dir.
    char path[512];
    snprintf(path, sizeof(path), "runtime/sessions/%s/epg.xml", provider_id);
    size_t len = 0;
    uint8_t *data = read_file(path, &len);
    if (!data) {
        reply_error(c, 404, "No EPG stored for this provider yet — run the epg action first.");
        return;
    }
    const char *zone = rs_provider_option_str(find_provider_by_id(&s->state, provider_id), "epgTimezone");
    if (zone[0]) {
        int minutes = 0; char err[256] = {0};
        char *converted = rs_provider_timezone_offset(zone, &minutes) && g_epg_handler
            ? g_epg_handler((const char *)data, len, minutes, err, sizeof(err)) : NULL;
        free(data);
        if (!converted) { reply_error(c, 400, err[0] ? err : "EPG timezone conversion unavailable."); return; }
        data = (uint8_t *)converted; len = strlen(converted);
    }
    // The script may return XMLTV or JSON; sniff it the same way the panel
    // handler does rather than forcing one content type on both.
    const char *type = (len > 0 && data[0] == '<') ? "application/xml; charset=utf-8"
                                                   : "application/json; charset=utf-8";
    mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS "Content-Type: %s\r\nContent-Length: %lu\r\n"
                 "Cache-Control: no-store\r\n\r\n", type, (unsigned long)len);
    mg_send(c, data, len);
    free(data);
}

static bool handle_api(restream_server_t *s, struct mg_connection *c, struct mg_http_message *hm) {
    if (mg_match(hm->uri, mg_str("/api/auth/status"), NULL) && method_is(hm, "GET")) {
        handle_auth_status(s, c, hm); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/auth/setup"), NULL) && method_is(hm, "POST")) {
        handle_auth_setup(s, c, hm); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/auth/login"), NULL) && method_is(hm, "POST")) {
        handle_auth_login(s, c, hm); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/auth/logout"), NULL) && method_is(hm, "POST")) {
        handle_auth_logout(s, c, hm); return true;
    }

    // Everything past here needs a signed-in account.
    int retry_after = 0;
    char *user = current_user(s, c, hm, &retry_after);
    // An API key (Authorization: Bearer <key>, or ?key=) marked for API access
    // reads the playlists and the monitoring stream, and nothing else: not
    // /api/state, which carries provider passwords and every other key, and
    // never a change. Expired keys are refused like unknown ones.
    if (!user && retry_after == 0 && method_is(hm, "GET")) {
        char *provided = playback_key(hm);
        const rs_json *api_key = rs_panel_api_key(&s->state, provided);
        if (api_key) {
            bool all = mg_match(hm->uri, mg_str("/api/playlist.m3u8"), NULL);
            bool one = mg_match(hm->uri, mg_str("/api/providers/*/playlist.m3u8"), NULL);
            bool events = mg_match(hm->uri, mg_str("/api/events"), NULL);
            if (all || one) {
                char *provider_id = one ? capture(hm, "/api/providers/*/playlist.m3u8") : NULL;
                serve_m3u_playlist(s, c, hm, provider_id, provided);
                free(provider_id);
            } else if (events) {
                handle_events(s, c, hm);
            } else {
                reply_error(c, 403, "This API key can read the playlists and /api/events only.");
            }
            free(provided);
            return true;
        }
        free(provided);
    }
    if (!user) {
        if (retry_after > 0) {
            char headers[80];
            snprintf(headers, sizeof(headers), "Retry-After: %d\r\n", retry_after);
            reply_error_headers(c, 429, "Too many failed sign-ins. Retry later.", headers);
        } else reply_error(c, 401, "Not signed in.");
        return true;
    }

    // A viewer may read the panel but not change it. Enforcing on the method
    // rather than on a list of routes means a route added later is read-only
    // for viewers by default, which is the safe direction to fail in.
    const rs_json *account = admin_by_username(&s->state, user);
    bool is_viewer = account && strcmp(rs_panel_user_role(account), "viewer") == 0;
    free(user);
    if (is_viewer && !method_is(hm, "GET")) {
        reply_error(c, 403, "This account is read-only.");
        return true;
    }

    if (mg_match(hm->uri, mg_str("/api/state"), NULL) && method_is(hm, "GET")) {
        handle_state(s, c, hm); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/settings"), NULL) && method_is(hm, "GET")) {
        handle_settings(s, c); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/settings"), NULL) && method_is(hm, "POST")) {
        handle_settings_update(s, c, hm); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/backups"), NULL) && method_is(hm, "GET")) {
        rs_json *out = rs_json_new_obj();
        rs_json_obj_set_str(out, "dir", RS_BACKUP_DIR);
        rs_json_obj_set(out, "backups", rs_state_list_backups(RS_BACKUP_DIR));
        reply_json(c, 200, out, NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/backups"), NULL) && method_is(hm, "POST")) {
        char name[64];
        if (backup_now(s, name, sizeof(name)) != 0) { reply_error(c, 500, "Could not write the backup."); return true; }
        rs_json *out = rs_json_new_obj();
        rs_json_obj_set_str(out, "name", name);
        rs_json_obj_set(out, "backups", rs_state_list_backups(RS_BACKUP_DIR));
        reply_json(c, 200, out, NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/events"), NULL) && method_is(hm, "GET")) {
        handle_events(s, c, hm); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/logs"), NULL) && method_is(hm, "GET")) {
        handle_logs(s, c, hm); return true;
    }
    if (mg_match(hm->uri, mg_str("/api/logs"), NULL) && method_is(hm, "DELETE")) {
        char sid[160] = {0};
        mg_http_get_var(&hm->query, "streamId", sid, sizeof(sid));
        log_clear(s, sid);
        reply_json(c, 200, log_view(s, sid, 150), NULL);
        return true;
    }
    // --- service management ---
    // GET reports what systemd knows; POST restart/install act on it. Both are
    // behind the same admin auth as the rest of /api, and the action names are a
    // fixed pair rather than anything the caller composes.
    if (mg_match(hm->uri, mg_str("/api/service"), NULL) && method_is(hm, "GET")) {
        char *json = g_service_status ? g_service_status() : NULL;
        if (!json) {
            mg_http_reply(c, 200, JSON_HEADERS, "{\"systemdAvailable\":false}");
        } else {
            mg_http_reply(c, 200, JSON_HEADERS, "%s", json);
            rs_free(json);
        }
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/service/restart"), NULL) && method_is(hm, "POST")) {
        if (!g_service_action) {
            reply_error(c, 501, "Service management isn't available in this build.");
            return true;
        }
        char err[256] = {0};
        // Ask first, act on the timer: a successful restart replaces this
        // process, so the reply has to be on its way out before it happens.
        if (g_service_action("restart-check", 0, NULL, err, sizeof(err)) != 0) {
            reply_error(c, 400, err[0] ? err : "cannot restart the service");
            return true;
        }
        s->restart_pending = true;
        log_record(s, "__panel__", "info", "serviceRestart", NULL, 0, -1,
                   "restart requested from Settings — handing over to systemd");
        mg_http_reply(c, 200, JSON_HEADERS, "{\"restarting\":true}");
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/service/install"), NULL) && method_is(hm, "POST")) {
        if (!g_service_action) {
            reply_error(c, 501, "Service management isn't available in this build.");
            return true;
        }
        rs_json *body = parse_body(hm);
        double port = rs_json_as_num(rs_json_obj_get(body, "port"), 0);
        char *bind = body_str(body, "bindAddress");
        rs_json_free(body);
        if (port <= 0 || port > 65535) port = s->listen_port;
        char err[256] = {0};
        int rc = g_service_action("install", (unsigned)port, bind, err, sizeof(err));
        free(bind);
        if (rc != 0) {
            reply_error(c, 400, err[0] ? err : "could not install the service");
            return true;
        }
        log_recordf(s, "__panel__", "info", "serviceInstall", NULL, 0, -1,
                    "systemd unit installed and enabled (port %u)", (unsigned)port);
        mg_http_reply(c, 200, JSON_HEADERS, "{\"installed\":true}");
        return true;
    }

    if (mg_match(hm->uri, mg_str("/api/probe"), NULL) && method_is(hm, "POST")) {
        if (!g_probe_handler) {
            reply_error(c, 501, "Source auto-detect isn't available in this build "
                                "(it needs libcurl and libxml2). Add a representation manually.");
            return true;
        }
        rs_json *body = parse_body(hm);
        char *url = body_str(body, "url");
        char *proxy = body_str(body, "proxy");
        char *headers = body_str(body, "headers");
        bool force_ipv6 = rs_json_obj_bool(body, "forceIpv6", false);
        bool rotate_proxies = rs_json_obj_bool(body, "rotateProxies", false);
        const rs_json *provider = find_provider_by_id(&s->state, rs_json_obj_str(body, "providerId", ""));
        if (provider) {
            if (!rs_json_obj_get(body, "headers")) { free(headers); headers = rs_provider_headers(provider); }
            if (!rs_json_obj_get(body, "proxy")) { free(proxy); proxy = rs_strdup(rs_json_obj_str(provider, "proxy", "")); }
            if (!rs_json_obj_get(body, "forceIpv6")) force_ipv6 = rs_json_obj_bool(provider, "forceIpv6", false);
            if (!rs_json_obj_get(body, "rotateProxies")) rotate_proxies = rs_json_obj_bool(provider, "rotateProxies", false);
        }
        const char *sid = rs_json_obj_str(body, "streamId", "");
        const rs_json *stream = sid[0] ? rs_panel_find_stream(&s->state, sid) : NULL;
        if (sid[0] && !stream) {
            free(url); free(proxy); free(headers); rs_json_free(body);
            reply_error(c, 404, "Stream not found."); return true;
        }
        if (stream) {
            provider = provider_of(&s->state, stream);
            // Editing a different URL is a standalone probe: it must not
            // refresh or overwrite the saved stream's session.
            if (url[0] && strcmp(url, stream_source_target(stream))) stream = NULL;
        }
        if (stream) {
            if (!url[0]) { free(url); url = rs_strdup(stream_source_target(stream)); }
            if (!rs_json_obj_get(body, "headers")) { free(headers); headers = effective_headers(provider, stream, "manifestHeaders"); }
            if (!rs_json_obj_get(body, "proxy")) { free(proxy); proxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyManifest", true)); }
            if (!rs_json_obj_get(body, "forceIpv6")) force_ipv6 = rs_json_obj_bool(provider, "forceIpv6", false);
            if (!rs_json_obj_get(body, "rotateProxies")) rotate_proxies = rs_json_obj_bool(provider, "rotateProxies", false);
        }
        dispatch_probe(s, c, url, proxy, headers, force_ipv6, rotate_proxies, provider,
                       stream, rs_json_obj_get(body, "cdnUrls"));  // copies context, owns strings
        rs_json_free(body);
        return true;
    }

    // --- provider script actions ---
    // POST /api/providers/<id>/script/<action> — run a script action; the panel
    // polls /api/logs?streamId=script:<id> for the output.
    if (method_is(hm, "POST")) {
        struct mg_str caps[2];
        if (mg_match(hm->uri, mg_str("/api/providers/*/script/*"), caps)) {
            char pid[128] = {0}, action[64] = {0};
            snprintf(pid, sizeof(pid), "%.*s", (int)caps[0].len, caps[0].buf);
            snprintf(action, sizeof(action), "%.*s", (int)caps[1].len, caps[1].buf);
            rs_json *provider = find_provider_by_id(&s->state, pid);
            if (!provider) { reply_error(c, 404, "Provider not found."); return true; }

            if (strcmp(action, "clear-session") == 0) {
                char sid[192]; snprintf(sid, sizeof(sid), "script:%s", pid);
                if (clear_provider_session(pid) != 0) {
                    reply_error(c, 500, "Could not clear the provider session store.");
                    return true;
                }
                log_record(s, sid, "info", "clearSession", NULL, 0, -1, "session cleared");
                reply_json(c, 200, log_view(s, sid, 150), NULL);
                return true;
            }

            rs_json *body = parse_body(hm);
            const char *requested_action = action;
            if (strcmp(action, "run") == 0) requested_action = rs_json_obj_str(body, "action", "");
            if (!requested_action[0]) {
                rs_json_free(body);
                reply_error(c, 400, "Missing script action.");
                return true;
            }
            run_provider_script(s, c, provider, requested_action, body);  // always replies
            rs_json_free(body);
            return true;
        }
    }

    // --- every proxy, its measured capacity, and testing new ones ---
    if (mg_match(hm->uri, mg_str("/api/proxies"), NULL) && method_is(hm, "GET")) {
        if (!g_proxy_test_handler) { reply_error(c, 501, "Proxy testing is not available in this build."); return true; }
        reply_json(c, 200, proxies_view(s), NULL);
        return true;
    }
    if ((mg_match(hm->uri, mg_str("/api/proxies/test"), NULL) || mg_match(hm->uri, mg_str("/api/proxies/forget"), NULL))
        && method_is(hm, "POST")) {
        if (!g_proxy_test_handler) { reply_error(c, 501, "Proxy testing is not available in this build."); return true; }
        bool forget = mg_match(hm->uri, mg_str("/api/proxies/forget"), NULL);
        rs_json *body = parse_body(hm);
        char *id = body_str(body, "id");
        char *proxy = body_str(body, "proxy");
        rs_json_free(body);
        rs_json *r = NULL;
        if (id && id[0]) r = proxy_test_call(id, forget ? RS_PROXYTEST_FORGET : RS_PROXYTEST_RETEST);
        else if (!forget && proxy && proxy_url_ok(proxy)) r = proxy_test_call(proxy, RS_PROXYTEST_RETEST);
        else if (!forget) { free(id); free(proxy); reply_error(c, 400, "Expected a proxy like http://user:pass@host:port."); return true; }
        free(id); free(proxy);
        if (!r) { reply_error(c, 404, "Unknown proxy."); return true; }
        reply_json(c, 200, r, NULL);
        return true;
    }

    // POST /api/proxies/check {id, streamId}: does the stream's provider script
    // work through this proxy? Runs in the background; results show up in
    // /api/proxies as each proxy's providerChecks.
    if (mg_match(hm->uri, mg_str("/api/proxies/check"), NULL) && method_is(hm, "POST")) {
        if (!g_proxy_test_handler) { reply_error(c, 501, "Proxy testing is not available in this build."); return true; }
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = proxy_check_start(s, rs_json_obj_str(body, "id", ""), rs_json_obj_str(body, "streamId", ""), &err);
        rs_json_free(body);
        if (rc != 0) { reply_error(c, -rc, err); return true; }
        rs_json *ok = rs_json_new_obj();
        rs_json_obj_set_bool(ok, "started", true);
        reply_json(c, 202, ok, NULL);
        return true;
    }

    // --- live proxy connections and per-stream traffic (read-only) ---
    if (mg_match(hm->uri, mg_str("/api/providers/*/proxies"), NULL) && method_is(hm, "GET")) {
        char *id = capture(hm, "/api/providers/*/proxies");
        const rs_json *provider = find_provider_by_id(&s->state, id);
        free(id);
        if (!provider) { reply_error(c, 404, "Unknown provider."); return true; }
        reply_json(c, 200, proxy_view(provider, rs_json_obj_str(provider, "proxy", "")), NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/streams/*/traffic"), NULL) && method_is(hm, "GET")) {
        char *id = capture(hm, "/api/streams/*/traffic");
        const rs_json *stream = rs_panel_find_stream(&s->state, id);
        free(id);
        const rs_json *provider = stream ? provider_of(&s->state, stream) : NULL;
        if (!stream || !provider) { reply_error(c, 404, "Unknown stream."); return true; }
        char *text = g_stream_traffic_handler ? g_stream_traffic_handler(rs_json_obj_str(stream, "id", "")) : NULL;
        rs_json *out = text ? rs_json_parse(text, strlen(text)) : NULL;
        free(text);
        if (!out) out = rs_json_new_obj();
        // The proxies this stream's segments use, with their connection counts.
        char *list = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyMedia", true));
        rs_json_obj_set(out, "proxyStatus", proxy_view(provider, list));
        free(list);
        rs_json_obj_set_str(out, "name", rs_json_obj_str(stream, "name", ""));
        rs_json_obj_set_str(out, "provider", rs_json_obj_str(provider, "name", ""));
        reply_json(c, 200, out, NULL);
        return true;
    }

    // --- provider webhook test + CRUD ---
    if (mg_match(hm->uri, mg_str("/api/providers/*/webhook/test"), NULL) && method_is(hm, "POST")) {
        char *id = capture(hm, "/api/providers/*/webhook/test");
        bool queued = webhook_enqueue_test(s, id);
        free(id);
        if (!queued) reply_error(c, 400, "Provider has no valid error webhook, or the delivery queue is full.");
        else mg_http_reply(c, 202, RS_CORS_HEADERS "Content-Type: application/json\r\nCache-Control: no-store\r\n",
                           "{\"ok\":true,\"queued\":true}");
        return true;
    }

    // --- provider CRUD ---
    if (mg_match(hm->uri, mg_str("/api/providers"), NULL) && method_is(hm, "POST")) {
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = rs_panel_create_provider(&s->state, body, &err);
        rs_json_free(body);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/providers/*"), NULL) && method_is(hm, "PUT")) {
        char *id = capture(hm, "/api/providers/*");
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = rs_panel_update_provider(&s->state, id, body, &err);
        rs_json_free(body);
        // Running engines took their proxies, headers and limits from the
        // provider when they started; without this a removed proxy kept
        // being used (and its connection slots held) until each stream
        // restarted. They adopt the new settings on their next poll.
        const rs_json *provider = rc == 0 ? find_provider_by_id(&s->state, id) : NULL;
        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t i = 0; i < rs_json_arr_len(streams); i++) {
            const char *sid = rs_json_obj_str(rs_json_arr_at(streams, i), "id", "");
            if (sid[0] && rs_live_is_running(s->live, sid)) live_sync_stream(s, sid);
        }
        free(id);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/providers/*"), NULL) && method_is(hm, "DELETE")) {
        char *id = capture(hm, "/api/providers/*");
        const char *err = NULL;
        int rc = rs_panel_delete_provider(&s->state, id, &err);
        if (rc == 0 && clear_provider_session(id) != 0)
            log_record(s, "__panel__", "error", "sessionCleanup", NULL, 0, -1,
                       "provider deleted, but its script session could not be removed");
        free(id);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }

    // --- M3U export, provider export/import, EPG ---
    if (mg_match(hm->uri, mg_str("/api/playlist.m3u8"), NULL) && method_is(hm, "GET")) {
        serve_m3u_playlist(s, c, hm, NULL, NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/providers/*/playlist.m3u8"), NULL) && method_is(hm, "GET")) {
        char *provider_id = capture(hm, "/api/providers/*/playlist.m3u8");
        serve_m3u_playlist(s, c, hm, provider_id, NULL);
        free(provider_id);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/keys/export"), NULL) && method_is(hm, "GET")) {
        if (is_viewer) { reply_error(c, 403, "Key export requires an admin account."); return true; }
        serve_keys_export(s, c, hm);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/providers/*/export"), NULL) && method_is(hm, "GET")) {
        if (is_viewer) { reply_error(c, 403, "Provider export requires an admin account."); return true; }
        char *provider_id = capture(hm, "/api/providers/*/export");
        serve_provider_export(s, c, provider_id);
        free(provider_id);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/providers/import"), NULL) && method_is(hm, "POST")) {
        handle_provider_import(s, c, hm);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/providers/*/epg"), NULL) && method_is(hm, "GET")) {
        char *provider_id = capture(hm, "/api/providers/*/epg");
        serve_provider_epg(s, c, provider_id);
        free(provider_id);
        return true;
    }

    // --- stream CRUD ---
    if (mg_match(hm->uri, mg_str("/api/providers/*/streams"), NULL) && method_is(hm, "POST")) {
        char *provider_id = capture(hm, "/api/providers/*/streams");
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = rs_panel_create_stream(&s->state, provider_id, body, &err);
        if (rc == 0)
            log_recordf(s, "__panel__", "info", "streamCreate", NULL, 0, -1,
                        "\"%s\" (%s) added to provider %s",
                        rs_json_obj_str(body, "name", ""), rs_json_obj_str(body, "kind", "mpd"),
                        provider_id ? provider_id : "?");
        rs_json_free(body);
        free(provider_id);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }
    // Bulk stop/delete: {"action":"stop"|"delete","ids":[...]}. One save and one
    // state view for the whole batch — doing it per stream rewrote the entire
    // state.json for every id, which is what made "Delete all" crawl through a
    // few hundred imported events. Start stays per stream: a script-driven
    // start replies from a worker and can't be folded into one response.
    if (mg_match(hm->uri, mg_str("/api/streams/bulk"), NULL) && method_is(hm, "POST")) {
        rs_json *body = parse_body(hm);
        const char *action = rs_json_obj_str(body, "action", "");
        bool del = strcmp(action, "delete") == 0;
        bool set = strcmp(action, "set") == 0;
        const rs_json *fields = rs_json_obj_get(body, "fields");
        const char *input_mode = rs_json_obj_str(fields, "inputMode", "");
        long long parallel = rs_json_obj_get(fields, "parallelDownloads")
            ? rs_json_obj_int(fields, "parallelDownloads", 0) : 0;
        const char *video_rep = rs_json_obj_str(fields, "videoRepresentation", "");
        const rs_json *od_field = rs_json_obj_get(fields, "onDemand");
        bool has_od = od_field && rs_json_type_of(od_field) == RS_JSON_BOOL;
        bool on_demand = has_od && rs_json_obj_bool(fields, "onDemand", false);
        if (!del && !set && strcmp(action, "stop") != 0) {
            rs_json_free(body);
            reply_error(c, 400, "action must be \"stop\", \"delete\" or \"set\".");
            return true;
        }
        if (set && !input_mode[0] && !parallel && !video_rep[0] && !has_od) {
            rs_json_free(body);
            reply_error(c, 400, "action \"set\" needs fields.inputMode, fields.parallelDownloads, fields.videoRepresentation or fields.onDemand.");
            return true;
        }
        if (set) {
            // Change one setting on many streams. Running ones are re-synced
            // exactly as a single stream editor save would, so they switch
            // pipelines now rather than on their next restart.
            char *ip = client_ip(s, c, hm);
            const rs_json *ids = rs_json_obj_get(body, "ids");
            size_t n = rs_json_arr_len(ids), done = 0;
            const char *err = NULL;
            for (size_t i = 0; i < n; i++) {
                const char *id = rs_json_as_str(rs_json_arr_at(ids, i), "");
                if (!id[0]) continue;
                int rc = 0;
                if (input_mode[0]) rc = rs_panel_set_stream_input_mode(&s->state, id, input_mode, &err);
                if (rc == 0 && parallel) rc = rs_panel_set_stream_parallel_downloads(&s->state, id, parallel, &err);
                if (rc == 0 && video_rep[0]) rc = rs_panel_set_stream_video_representation(&s->state, id, video_rep, &err);
                if (rc == 0 && has_od) rc = rs_panel_set_stream_on_demand(&s->state, id, on_demand, &err);
                if (rc == -400) break;  // invalid value: same for every stream
                if (rc != 0) continue;
                done++;
                // On Demand alone changes no pipeline setting: nothing to re-sync.
                if (!input_mode[0] && !parallel && !video_rep[0]) continue;
                const rs_json *stream = rs_panel_find_stream(&s->state, id);
                if (stream && strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") == 0) {
                    live_sync_stream(s, id);
                    char pipeline_err[256] = {0};
                    if (pipeline_sync_stream(s, id, pipeline_err, sizeof(pipeline_err)) != 0)
                        log_record(s, id, "error", "ffmpegPipeline", NULL, 0, -1, pipeline_err);
                }
            }
            if (err && done == 0 && n > 0) {
                rs_free(ip); rs_json_free(body);
                reply_error(c, 400, err);
                return true;
            }
            log_recordf(s, "__panel__", "info", "streamUpdate", NULL, 0, -1,
                        "bulk set%s%s%s%s%s on %lu stream(s) by %s (%lu requested)",
                        input_mode[0] ? " input mode " : "", input_mode,
                        parallel ? " + parallel downloads" : "",
                        video_rep[0] ? " + video quality" : "",
                        !has_od ? "" : on_demand ? " + On Demand enabled" : " + On Demand disabled",
                        (unsigned long)done, ip, (unsigned long)n);
            rs_free(ip);
            rs_json_free(body);
            reply_after_mutation(s, c, hm, 0, NULL);
            return true;
        }
        char *ip = client_ip(s, c, hm);
        const rs_json *ids = rs_json_obj_get(body, "ids");
        size_t n = rs_json_arr_len(ids), done = 0;
        for (size_t i = 0; i < n; i++) {
            const char *id = rs_json_as_str(rs_json_arr_at(ids, i), "");
            if (!id[0]) continue;
            const char *err = NULL;
            rs_json_obj_remove(s->provider_timers, id);
            live_stop_stream(s, id);
            pipeline_stop_stream(id);
            if (!del) rs_panel_set_stream_user_stopped(&s->state, id, true);
            int rc = del ? rs_panel_delete_stream(&s->state, id, &err)
                         : rs_panel_set_stream_running(&s->state, id, false, &err);
            if (rc == 0) done++;
        }
        log_recordf(s, "__panel__", "info", del ? "streamDelete" : "streamStop", NULL, 0, -1,
                    "bulk %s of %lu stream(s) by %s (%lu requested)", action,
                    (unsigned long)done, ip, (unsigned long)n);
        rs_free(ip);
        rs_json_free(body);
        reply_after_mutation(s, c, hm, 0, NULL);
        return true;
    }
    // Start/stop. Both are answered immediately: starting only flips the stored
    // status and kicks off the background engine, and stopping only flags it.
    // Neither waits on the network, which is what made these buttons feel dead
    // before — the request used to queue behind whatever manifest or segment
    // fetch the single-threaded event loop happened to be blocked on.
    if (mg_match(hm->uri, mg_str("/api/streams/*/start"), NULL) && method_is(hm, "POST")) {
        char *id = capture(hm, "/api/streams/*/start");
        rs_panel_set_stream_user_stopped(&s->state, id, false);
        // A person pressing Start retries the preferred quality.
        rs_panel_set_stream_key_limited_video(&s->state, id, NULL);
        rs_json_obj_remove(s->provider_timers, id);
        if (!reset_idle_provider_session(s, provider_of(&s->state, rs_panel_find_stream(&s->state, id)))) {
            free(id); reply_error(c, 500, "Could not reset provider session."); return true;
        }
        char *ip = client_ip(s, c, hm);
        const char *err = NULL;
        // A stream whose source URL (or keys) comes from its provider script
        // can't be handed to the engine until those exist, and getting them
        // means running a subprocess and fetching a manifest — so it goes to a
        // worker and replies from there. Everything else starts inline, as it
        // always has.
        if (dispatch_stream_start(s, c, hm, id, ip)) { rs_free(ip); free(id); return true; }
        int rc = rs_panel_set_stream_running(&s->state, id, true, &err);
        char pipeline_err[256] = {0};
        if (rc == 0) {
            int live_rc = live_sync_stream(s, id);
            if (live_rc != 0 ||
                pipeline_sync_stream(s, id, pipeline_err, sizeof(pipeline_err)) != 0) {
                const char *ignored = NULL;
                live_stop_stream(s, id);
                pipeline_stop_stream(id);
                rs_panel_set_stream_running(&s->state, id, false, &ignored);
                err = live_rc != 0 ? "The live engine could not start." : pipeline_err;
                rc = live_rc != 0 ? -500 : -400;
            }
        }
        if (rc == 0) {
            const rs_json *stream = rs_panel_find_stream(&s->state, id);
            const char *name = stream ? rs_json_obj_str(stream, "name", "") : "";
            const char *kind = stream ? rs_json_obj_str(stream, "kind", "mpd") : "mpd";
            const char *mode = stream ? rs_json_obj_str(stream, "inputMode", "internal") : "internal";
            const char *src = stream ? stream_source_target(stream) : "";
            log_recordf(s, id, "info", "streamStart", src, 0, -1,
                        "START requested by %s — \"%s\" (%s, %s mode)", ip, name, kind, mode);
            log_recordf(s, "__panel__", "info", "streamStart", src, 0, -1,
                        "%s (\"%s\") started by %s", id, name, ip);
        } else {
            log_recordf(s, "__panel__", "error", "streamStart", NULL, 0, -1,
                        "START of %s from %s failed: %s", id ? id : "?", ip,
                        err ? err : "unknown error");
        }
        rs_free(ip);
        free(id);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/streams/*/stop"), NULL) && method_is(hm, "POST")) {
        char *id = capture(hm, "/api/streams/*/stop");
        rs_panel_set_stream_user_stopped(&s->state, id, true);  // auto-start leaves it alone
        rs_json_obj_remove(s->provider_timers, id);
        char *ip = client_ip(s, c, hm);
        const char *err = NULL;
        // Flag the engine before the status flip so the log reads in the order
        // things actually happened.
        live_stop_stream(s, id);
        pipeline_stop_stream(id);
        int rc = rs_panel_set_stream_running(&s->state, id, false, &err);
        if (rc == 0) {
            const rs_json *stream = rs_panel_find_stream(&s->state, id);
            const char *name = stream ? rs_json_obj_str(stream, "name", "") : "";
            log_recordf(s, id, "info", "streamStop", NULL, 0, -1,
                        "STOP requested by %s — \"%s\"", ip, name);
            log_recordf(s, "__panel__", "info", "streamStop", NULL, 0, -1,
                        "%s (\"%s\") stopped by %s", id, name, ip);
        } else {
            log_recordf(s, "__panel__", "error", "streamStop", NULL, 0, -1,
                        "STOP of %s from %s failed: %s", id ? id : "?", ip,
                        err ? err : "unknown error");
        }
        rs_free(ip);
        free(id);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/streams/*"), NULL) && method_is(hm, "PUT")) {
        char *id = capture(hm, "/api/streams/*");
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = rs_panel_update_stream(&s->state, id, body, &err);
        rs_json_free(body);
        if (rc == 0 && id) {
            log_record(s, id, "info", "streamUpdate", NULL, 0, -1, "settings saved");
            // A running stream adopts ordinary settings on the next poll. A
            // connection-pool size change performs the controlled restart that
            // is required to replace its pthread pool; a stream switched off
            // simply winds down.
            const rs_json *stream = rs_panel_find_stream(&s->state, id);
            if (stream && strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") == 0) {
                live_sync_stream(s, id);
                char pipeline_err[256] = {0};
                if (pipeline_sync_stream(s, id, pipeline_err, sizeof(pipeline_err)) != 0)
                    log_record(s, id, "error", "ffmpegPipeline", NULL, 0, -1, pipeline_err);
            } else {
                live_stop_stream(s, id);
                pipeline_stop_stream(id);
            }
        }
        free(id);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/streams/*"), NULL) && method_is(hm, "DELETE")) {
        char *id = capture(hm, "/api/streams/*");
        const char *err = NULL;
        // Stop the engine before the stream disappears from state: its config
        // is read from there.
        live_stop_stream(s, id);
        pipeline_stop_stream(id);
        int rc = rs_panel_delete_stream(&s->state, id, &err);
        if (rc == 0 && id)
            log_recordf(s, "__panel__", "info", "streamDelete", NULL, 0, -1, "%s deleted", id);
        free(id);
        reply_after_mutation(s, c, hm, rc, err);
        return true;
    }

    // --- users (own {"users":[...]} response shape) ---
    if (mg_match(hm->uri, mg_str("/api/users"), NULL) && method_is(hm, "GET")) {
        reply_json(c, 200, rs_panel_users_view(&s->state), NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/users"), NULL) && method_is(hm, "POST")) {
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = rs_panel_create_user(&s->state, body, &err);
        rs_json_free(body);
        if (rc != 0) { reply_error(c, -rc, err); return true; }
        if (rs_state_save(&s->state) != 0) { reply_error(c, 500, "Could not save state."); return true; }
        reply_json(c, 200, rs_panel_users_view(&s->state), NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/users/*"), NULL) && method_is(hm, "DELETE")) {
        char *id = capture(hm, "/api/users/*");
        const char *err = NULL;
        int rc = rs_panel_delete_user(&s->state, id, &err);
        free(id);
        if (rc != 0) { reply_error(c, -rc, err); return true; }
        if (rs_state_save(&s->state) != 0) { reply_error(c, 500, "Could not save state."); return true; }
        reply_json(c, 200, rs_panel_users_view(&s->state), NULL);
        return true;
    }

    // --- api keys (own {"keys":[...]} response shape) ---
    if (mg_match(hm->uri, mg_str("/api/keys"), NULL) && method_is(hm, "GET")) {
        reply_json(c, 200, rs_panel_keys_view(&s->state), NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/keys"), NULL) && method_is(hm, "POST")) {
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = rs_panel_create_key(&s->state, body, &err);
        rs_json_free(body);
        if (rc != 0) { reply_error(c, -rc, err); return true; }
        if (rs_state_save(&s->state) != 0) { reply_error(c, 500, "Could not save state."); return true; }
        reply_json(c, 200, rs_panel_keys_view(&s->state), NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/keys/*"), NULL) && method_is(hm, "PUT")) {
        char *id = capture(hm, "/api/keys/*");
        rs_json *body = parse_body(hm);
        const char *err = NULL;
        int rc = rs_panel_update_key(&s->state, id, body, &err);
        rs_json_free(body);
        free(id);
        if (rc != 0) { reply_error(c, -rc, err); return true; }
        if (rs_state_save(&s->state) != 0) { reply_error(c, 500, "Could not save state."); return true; }
        reply_json(c, 200, rs_panel_keys_view(&s->state), NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/keys/*"), NULL) && method_is(hm, "DELETE")) {
        char *id = capture(hm, "/api/keys/*");
        const char *err = NULL;
        int rc = rs_panel_delete_key(&s->state, id, &err);
        free(id);
        if (rc != 0) { reply_error(c, -rc, err); return true; }
        if (rs_state_save(&s->state) != 0) { reply_error(c, 500, "Could not save state."); return true; }
        reply_json(c, 200, rs_panel_keys_view(&s->state), NULL);
        return true;
    }

    if (mg_match(hm->uri, mg_str("/api/logo-lookup"), NULL) && method_is(hm, "GET")) {
        char *name = query_var(hm, "name");
        if (!name || !name[0]) {
            free(name);
            reply_error(c, 400, "Missing ?name= parameter.");
            return true;
        }
        dispatch_logo_lookup(s, c, name);  // always replies, sync or async
        free(name);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/ffmpeg-status"), NULL) && method_is(hm, "GET")) {
        char *path = rs_ffmpeg_resolve();
        char *install = rs_ffmpeg_install_plan();
        rs_json *o = rs_json_new_obj();
        rs_json_obj_set_str(o, "status", path ? "available" : "missing");
        rs_json_obj_set_bool(o, "available", path != NULL);
        // The install runs asynchronously and streams package-manager output
        // into the Logs API; privilege failures are therefore visible rather
        // than leaving the Settings button spinning without an explanation.
        rs_json_obj_set_bool(o, "canAutoInstall", install != NULL);
        rs_json_obj_set_str(o, "installCommand", install ? install : "");
        if (path) rs_json_obj_set_str(o, "path", path);
        // Presence is not capability. A build without libxml2 has no DASH
        // demuxer, so an .mpd source cannot be opened at all — a failure that
        // reads as a broken stream unless the panel names it.
        if (path) {
            rs_ffmpeg_caps caps;
            if (rs_ffmpeg_probe_caps(path, &caps) == 0) {
                rs_json_obj_set_bool(o, "hasDash", caps.has_dash);
                rs_json_obj_set_bool(o, "hasHls", caps.has_hls);
                rs_json_obj_set_bool(o, "hasLibxml2", caps.has_libxml2);
                rs_json_obj_set_bool(o, "hasSrt", caps.has_srt);
                rs_json_obj_set_bool(o, "hasHttps", caps.has_https);
                if (caps.version) rs_json_obj_set_str(o, "version", caps.version);
                rs_ffmpeg_caps_dispose(&caps);
            }
        }
        free(path);
        free(install);
        reply_json(c, 200, o, NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/nm3u8dlre-status"), NULL) && method_is(hm, "GET")) {
        char *path = rs_nm3u8dlre_resolve();
        rs_json *o = rs_json_new_obj();
        rs_json_obj_set_str(o, "status", path ? "available" : "missing");
        if (path) rs_json_obj_set_str(o, "path", path);
        free(path);
        reply_json(c, 200, o, NULL);
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/ffmpeg-install"), NULL) && (method_is(hm, "GET") || method_is(hm, "POST"))) {
        char *cmd_plan = rs_ffmpeg_install_plan();
        if (cmd_plan) {
            if (method_is(hm, "POST")) {
#ifdef _WIN32
                // GET still returns the winget line to run by hand; only
                // installing it for you is what is not offered here.
                free(cmd_plan);
                reply_error(c, 501, "Installing FFmpeg for you isn't supported on Windows — "
                                    "run the command this endpoint returns instead.");
#else
                int started = start_ffmpeg_install(s, cmd_plan);
                if (started == 1) reply_error(c, 409, "An FFmpeg install is already running.");
                else if (started != 0) reply_error(c, 500, "Could not start the FFmpeg installer.");
                else { rs_json *o = rs_json_new_obj(); rs_json_obj_set_bool(o, "started", true); reply_json(c, 202, o, NULL); }
#endif
                return true;
            }
            rs_json *o = rs_json_new_obj();
            rs_json_obj_set_str(o, "command", cmd_plan);
            reply_json(c, 200, o, NULL);
            free(cmd_plan);
        } else {
            reply_error(c, 501, "Automatic install not supported on this platform.");
        }
        return true;
    }
    if (mg_match(hm->uri, mg_str("/api/nm3u8dlre-install"), NULL) && (method_is(hm, "GET") || method_is(hm, "POST"))) {
        char *cmd_plan = rs_nm3u8dlre_install_plan();
        if (cmd_plan) {
            rs_json *o = rs_json_new_obj();
            rs_json_obj_set_str(o, "command", cmd_plan);
            reply_json(c, 200, o, NULL);
            free(cmd_plan);
        } else {
            reply_error(c, 501, "Automatic install not supported on this platform.");
        }
        return true;
    }

    return false;
}

// The origin URL a stream redirects to (its primary source; the CDN-rotation
// the resident ffmpeg does lives in the worker layer, not here).
static const char *stream_source_target(const rs_json *stream) {
    return rs_json_obj_str(stream, "url", "");
}

// Extracts the playback key from ?key= or an Authorization: Bearer header.
static char *playback_key(struct mg_http_message *hm) {
    char buf[256];
    if (mg_http_get_var(&hm->query, "key", buf, sizeof(buf)) > 0) return rs_strdup(buf);
    char *auth = header_dup(hm, "Authorization");
    if (auth && strncmp(auth, "Bearer ", 7) == 0) {
        char *token = rs_strdup(auth + 7);
        free(auth);
        return token;
    }
    free(auth);
    return NULL;
}

static bool is_pipeline_feed(restream_server_t *s, struct mg_connection *c, const char *key) {
    if (!key || !s->pipeline_feed_key[0] || strcmp(key, s->pipeline_feed_key)) return false;
    char peer[80], local[80];
    peer_ip(c, peer, sizeof(peer));
    mg_snprintf(local, sizeof(local), "%M", mg_print_ip, &c->loc);
    return rs_ip_matches(peer, "loopback") || rs_ip_matches(peer, local);
}

static bool pipeline_feed_active(restream_server_t *s, const char *stream_id) {
    const rs_json *stream = rs_panel_find_stream(&s->state, stream_id);
    return stream && !strcmp(rs_json_obj_str(stream, "status", ""), "running") &&
        !strcmp(rs_json_obj_str(stream, "inputMode", ""), "hlsBuffered") &&
        rs_json_obj_num(rs_json_obj_get(s->provider_timers, stream_id), "bufferedViewerAt", 0) > 0;
}

// Reads a query variable into a fresh string sized to the query (a proxied
// segment URL can be long). NULL when absent.
static char *query_var(struct mg_http_message *hm, const char *name) {
    if (hm->query.len == 0) return NULL;
    char *buf = (char *)malloc(hm->query.len + 1);
    if (!buf) return NULL;
    int n = mg_http_get_var(&hm->query, name, buf, hm->query.len + 1);
    if (n <= 0) { free(buf); return NULL; }
    return buf;
}

// Percent-encodes for embedding a URL inside a query value, so its own
// '?'/'&'/'=' can't corrupt the /proxy or ?variant= query. Everything outside
// the RFC 3986 unreserved set is escaped.
static char *query_encode(const char *s) {
    static const char hex[] = "0123456789ABCDEF";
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
            out[o++] = hex[c & 0xf];
        }
    }
    out[o] = '\0';
    return out;
}

// --- Xtream Codes-compatible live-TV API ----------------------------------
//
// Xtream Codes is a de-facto client protocol rather than a versioned standard;
// live-TV clients consistently use this small common subset. Reuse playback
// keys as accounts: `label` is the username and `key` is the password.

static uint32_t xc_numeric_id(const char *text) {
    uint32_t hash = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)(text ? text : ""); *p; p++) {
        hash ^= *p;
        hash *= 16777619u;
    }
    hash &= 0x7fffffffu;
    return hash ? hash : 1u;
}

static const rs_json *xc_account(const rs_state *st, const char *username,
                                 const char *password) {
    if (!username || !password || !username[0] || !password[0]) return NULL;
    const rs_json *keys = rs_json_obj_get(st->root, "apiKeys");
    for (size_t i = 0; i < rs_json_arr_len(keys); i++) {
        const rs_json *key = rs_json_arr_at(keys, i);
        if (strcmp(rs_json_obj_str(key, "label", ""), username) == 0 &&
            strcmp(rs_json_obj_str(key, "key", ""), password) == 0)
            return rs_panel_key_active(key) ? key : NULL;
    }
    return NULL;
}

static const rs_json *xc_stream_by_id(const rs_state *st, uint32_t wanted) {
    const rs_json *providers = rs_json_obj_get(st->root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *streams = rs_json_obj_get(rs_json_arr_at(providers, i), "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const rs_json *stream = rs_json_arr_at(streams, j);
            if (xc_numeric_id(rs_json_obj_str(stream, "id", "")) == wanted) return stream;
        }
    }
    return NULL;
}

static char *xc_decode_capture(struct mg_str value) {
    char *out = (char *)malloc(value.len + 1);
    if (!out) return NULL;
    int n = mg_url_decode(value.buf, value.len, out, value.len + 1, 0);
    if (n < 0) { free(out); return NULL; }
    out[n] = '\0';
    return out;
}

static void xc_reply_auth_failed(struct mg_connection *c) {
    rs_json *root = rs_json_new_obj();
    rs_json *user = rs_json_new_obj();
    rs_json_obj_set_int(user, "auth", 0);
    rs_json_obj_set_str(user, "status", "Disabled");
    rs_json_obj_set(root, "user_info", user);
    reply_json(c, 200, root, NULL);
}

static rs_json *xc_categories(const rs_state *st) {
    rs_json *out = rs_json_new_arr();
    const rs_json *providers = rs_json_obj_get(st->root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *provider = rs_json_arr_at(providers, i);
        char id[24];
        snprintf(id, sizeof(id), "%u", xc_numeric_id(rs_json_obj_str(provider, "id", "")));
        rs_json *row = rs_json_new_obj();
        rs_json_obj_set_str(row, "category_id", id);
        rs_json_obj_set_str(row, "category_name", rs_json_obj_str(provider, "name", ""));
        rs_json_obj_set_int(row, "parent_id", 0);
        rs_json_arr_push(out, row);
    }
    return out;
}

static rs_json *xc_live_streams(const rs_state *st, const char *category_filter) {
    rs_json *out = rs_json_new_arr();
    const rs_json *providers = rs_json_obj_get(st->root, "providers");
    long long num = 1;
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *provider = rs_json_arr_at(providers, i);
        char category_id[24];
        snprintf(category_id, sizeof(category_id), "%u",
                 xc_numeric_id(rs_json_obj_str(provider, "id", "")));
        // Several clients explicitly send category_id=0 to mean "all".
        if (category_filter && category_filter[0] && strcmp(category_filter, "0") != 0 &&
            strcmp(category_filter, category_id) != 0) continue;
        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++, num++) {
            const rs_json *stream = rs_json_arr_at(streams, j);
            rs_json *row = rs_json_new_obj();
            rs_json_obj_set_int(row, "num", num);
            rs_json_obj_set_str(row, "name", rs_json_obj_str(stream, "name", ""));
            rs_json_obj_set_str(row, "stream_type", "live");
            rs_json_obj_set_int(row, "stream_id",
                                (long long)xc_numeric_id(rs_json_obj_str(stream, "id", "")));
            const char *icon = rs_json_obj_str(stream, "logo", "");
            if (!icon[0]) icon = rs_json_obj_str(provider, "logo", "");
            rs_json_obj_set_str(row, "stream_icon", icon);
            const char *epg = rs_json_obj_str(stream, "tvgId", "");
            if (!epg[0]) epg = rs_json_obj_str(stream, "id", "");
            rs_json_obj_set_str(row, "epg_channel_id", epg);
            rs_json_obj_set_str(row, "added", "0");
            rs_json_obj_set_str(row, "category_id", category_id);
            rs_json_obj_set_str(row, "custom_sid", "");
            rs_json_obj_set_int(row, "tv_archive", 0);
            rs_json_obj_set_str(row, "direct_source", "");
            rs_json_obj_set_int(row, "tv_archive_duration", 0);
            rs_json_arr_push(out, row);
        }
    }
    return out;
}

static void xc_reply_player_api(restream_server_t *s, struct mg_connection *c,
                                struct mg_http_message *hm,
                                const char *username, const char *password) {
    if (!xc_account(&s->state, username, password)) { xc_reply_auth_failed(c); return; }
    char *action = query_var(hm, "action");
    if (action && strcmp(action, "get_live_categories") == 0) {
        reply_json(c, 200, xc_categories(&s->state), NULL);
    } else if (action && strcmp(action, "get_live_streams") == 0) {
        char *category = query_var(hm, "category_id");
        reply_json(c, 200, xc_live_streams(&s->state, category), NULL);
        free(category);
    } else if (action && (strcmp(action, "get_vod_categories") == 0 ||
                          strcmp(action, "get_vod_streams") == 0 ||
                          strcmp(action, "get_series_categories") == 0 ||
                          strcmp(action, "get_series") == 0)) {
        reply_json(c, 200, rs_json_new_arr(), NULL);
    } else if (action && (strcmp(action, "get_short_epg") == 0 ||
                          strcmp(action, "get_simple_data_table") == 0)) {
        rs_json *epg = rs_json_new_obj();
        rs_json_obj_set(epg, "epg_listings", rs_json_new_arr());
        reply_json(c, 200, epg, NULL);
    } else if (action && action[0]) {
        reply_json(c, 200, rs_json_new_arr(), NULL);
    } else {
        time_t now = time(NULL);
        rs_json *root = rs_json_new_obj();
        rs_json *user = rs_json_new_obj();
        rs_json_obj_set_str(user, "username", username);
        rs_json_obj_set_str(user, "password", password);
        rs_json_obj_set_str(user, "message", "ReStreamAir live TV");
        rs_json_obj_set_int(user, "auth", 1);
        rs_json_obj_set_str(user, "status", "Active");
        rs_json_obj_set(user, "exp_date", rs_json_new_null());
        rs_json_obj_set_str(user, "is_trial", "0");
        rs_json_obj_set_str(user, "active_cons", "0");
        rs_json_obj_set_str(user, "created_at", "0");
        rs_json_obj_set_str(user, "max_connections", "0");
        rs_json *formats = rs_json_new_arr();
        rs_json_arr_push(formats, rs_json_new_str("m3u8"));
        rs_json_arr_push(formats, rs_json_new_str("ts"));
        rs_json_obj_set(user, "allowed_output_formats", formats);
        rs_json_obj_set(root, "user_info", user);

        char *host = request_host(hm);
        char *hostname = rs_strdup(host);
        const char *port = request_is_secure(s, c, hm) ? "443" : "80";
        char *port_in_host = NULL;
        if (hostname && hostname[0] == '[') {
            char *bracket = strchr(hostname, ']');
            if (bracket && bracket[1] == ':' && bracket[2]) {
                port_in_host = bracket + 2;
                bracket[1] = '\0';
            }
        } else if (hostname) {
            char *colon = strrchr(hostname, ':');
            if (colon && colon[1]) { *colon = '\0'; port_in_host = colon + 1; }
        }
        if (port_in_host) port = port_in_host;
        char time_now[32] = "";
        struct tm *utc = gmtime(&now);
        if (utc) strftime(time_now, sizeof(time_now), "%Y-%m-%d %H:%M:%S", utc);
        rs_json *server = rs_json_new_obj();
        rs_json_obj_set_str(server, "url", hostname ? hostname : host);
        rs_json_obj_set_str(server, "port", port);
        rs_json_obj_set_str(server, "https_port", "443");
        rs_json_obj_set_str(server, "rtmp_port", "");
        rs_json_obj_set_str(server, "server_protocol", request_is_secure(s, c, hm) ? "https" : "http");
        rs_json_obj_set_str(server, "timezone", "UTC");
        rs_json_obj_set_int(server, "timestamp_now", (long long)now);
        rs_json_obj_set_str(server, "time_now", time_now);
        rs_json_obj_set(root, "server_info", server);
        reply_json(c, 200, root, NULL);
        free(hostname);
        free(host);
    }
    free(action);
}

static void xc_xml_append(rs_buf *out, const char *text) {
    for (const unsigned char *p = (const unsigned char *)(text ? text : ""); *p; p++) {
        if (*p == '&') rs_buf_append_str(out, "&amp;");
        else if (*p == '<') rs_buf_append_str(out, "&lt;");
        else if (*p == '>') rs_buf_append_str(out, "&gt;");
        else if (*p == '\"') rs_buf_append_str(out, "&quot;");
        else if (*p == '\'') rs_buf_append_str(out, "&apos;");
        else rs_buf_append_char(out, (char)*p);
    }
}

static void xc_reply_xmltv(restream_server_t *s, struct mg_connection *c) {
    rs_buf body = RS_BUF_INIT;
    rs_buf_append_str(&body, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                            "<tv generator-info-name=\"ReStreamAir\">\n");
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *streams = rs_json_obj_get(rs_json_arr_at(providers, i), "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const rs_json *stream = rs_json_arr_at(streams, j);
            const char *id = rs_json_obj_str(stream, "tvgId", "");
            if (!id[0]) id = rs_json_obj_str(stream, "id", "");
            rs_buf_append_str(&body, "  <channel id=\""); xc_xml_append(&body, id);
            rs_buf_append_str(&body, "\"><display-name>");
            xc_xml_append(&body, rs_json_obj_str(stream, "name", ""));
            rs_buf_append_str(&body, "</display-name>");
            const char *logo = rs_json_obj_str(stream, "logo", "");
            if (logo[0]) { rs_buf_append_str(&body, "<icon src=\""); xc_xml_append(&body, logo); rs_buf_append_str(&body, "\"/>"); }
            rs_buf_append_str(&body, "</channel>\n");
        }
    }
    rs_buf_append_str(&body, "</tv>\n");
    char *text = rs_buf_take(&body);
    if (!text) { reply_error(c, 500, "Out of memory building XMLTV."); return; }
    mg_http_reply(c, 200, RS_CORS_HEADERS "Content-Type: application/xml; charset=utf-8\r\nCache-Control: no-store\r\n", "%s", text);
    rs_free(text);
}

static bool handle_xtream(restream_server_t *s, struct mg_connection *c,
                          struct mg_http_message *hm) {
    bool player = mg_match(hm->uri, mg_str("/player_api.php"), NULL);
    bool get = mg_match(hm->uri, mg_str("/get.php"), NULL);
    bool xmltv = mg_match(hm->uri, mg_str("/xmltv.php"), NULL);
    bool live = mg_match(hm->uri, mg_str("/live/#"), NULL);
    if (!player && !get && !xmltv && !live) return false;
    if (!method_is(hm, "GET")) { reply_error(c, 405, "GET required."); return true; }

    if (live) {
        struct mg_str caps[4];
        if (!mg_match(hm->uri, mg_str("/live/*/*/*"), caps)) {
            reply_error(c, 404, "Invalid live stream path."); return true;
        }
        char *username = xc_decode_capture(caps[0]);
        char *password = xc_decode_capture(caps[1]);
        char *filename = xc_decode_capture(caps[2]);
        char *dot = filename ? strrchr(filename, '.') : NULL;
        if (dot) *dot = '\0';
        char *end = NULL;
        unsigned long parsed = filename ? strtoul(filename, &end, 10) : 0;
        const rs_json *stream = (end && *end == '\0' && parsed <= 0x7ffffffful)
                              ? xc_stream_by_id(&s->state, (uint32_t)parsed) : NULL;
        if (!xc_account(&s->state, username, password) || !stream) {
            free(username); free(password); free(filename);
            reply_error(c, 401, "Invalid Xtream credentials or stream."); return true;
        }
        char *encoded_key = query_encode(password);
        char location[1024];
        snprintf(location, sizeof(location), "/play/%s/index.m3u8?key=%s",
                 rs_json_obj_str(stream, "id", ""), encoded_key ? encoded_key : "");
        free(encoded_key); free(username); free(password); free(filename);
        mg_printf(c, "HTTP/1.1 302 Found\r\n" RS_CORS_HEADERS "Location: %s\r\nCache-Control: no-store\r\nContent-Length: 0\r\n\r\n", location);
        c->is_resp = 0;
        return true;
    }

    char *username = query_var(hm, "username");
    char *password = query_var(hm, "password");
    if (player) {
        xc_reply_player_api(s, c, hm, username, password);
    } else if (!xc_account(&s->state, username, password)) {
        xc_reply_auth_failed(c);
    } else if (xmltv) {
        xc_reply_xmltv(s, c);
    } else {
        char *host = request_host(hm);
        char *eu = query_encode(username), *ep = query_encode(password);
        char *output = query_var(hm, "output");
        const char *ext = output && (strcmp(output, "ts") == 0 || strcmp(output, "mpegts") == 0)
                        ? "ts" : "m3u8";
        const char *scheme = request_is_secure(s, c, hm) ? "https" : "http";
        rs_buf body = RS_BUF_INIT;
        rs_buf_append_str(&body, "#EXTM3U\n");
        const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
        for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
            const rs_json *provider = rs_json_arr_at(providers, i);
            const rs_json *streams = rs_json_obj_get(provider, "streams");
            for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
                const rs_json *stream = rs_json_arr_at(streams, j);
                const char *name = rs_json_obj_str(stream, "name", "");
                const char *tvg = rs_json_obj_str(stream, "tvgId", "");
                if (!tvg[0]) tvg = rs_json_obj_str(stream, "id", "");
                rs_buf_append_str(&body, "#EXTINF:-1 tvg-id=\""); m3u_attr_append(&body, tvg);
                rs_buf_append_str(&body, "\" tvg-name=\""); m3u_attr_append(&body, name);
                const char *logo = rs_json_obj_str(stream, "logo", "");
                if (!logo[0]) logo = rs_json_obj_str(provider, "logo", "");
                if (logo[0]) {
                    rs_buf_append_str(&body, "\" tvg-logo=\"");
                    m3u_attr_append(&body, logo);
                }
                rs_buf_append_str(&body, "\" group-title=\"");
                m3u_attr_append(&body, rs_json_obj_str(provider, "name", ""));
                rs_buf_append_str(&body, "\","); m3u_attr_append(&body, name);
                rs_buf_append_char(&body, '\n');
                rs_buf_appendf(&body, "%s://%s/live/%s/%s/%u.%s\n", scheme, host,
                               eu ? eu : "", ep ? ep : "",
                               xc_numeric_id(rs_json_obj_str(stream, "id", "")), ext);
            }
        }
        char *text = rs_buf_take(&body);
        if (!text) reply_error(c, 500, "Out of memory building playlist.");
        else {
            mg_http_reply(c, 200, RS_CORS_HEADERS "Content-Type: audio/x-mpegurl\r\nCache-Control: no-store\r\n", "%s", text);
            rs_free(text);
        }
        free(output); free(eu); free(ep); free(host);
    }
    free(username); free(password);
    return true;
}

// Content-Type for a proxied item, preferring the upstream value and falling
// back to the URL's extension.
static const char *content_type_from_ext(const char *url) {
    const char *q = strchr(url, '?');
    size_t path_len = q ? (size_t)(q - url) : strlen(url);
    const char *dot = NULL;
    for (size_t i = 0; i < path_len; i++) {
        if (url[i] == '/') dot = NULL;
        else if (url[i] == '.') dot = url + i;
    }
    if (!dot) return "application/octet-stream";
    const char *ext = dot + 1;
    size_t elen = path_len - (size_t)(ext - url);
    struct { const char *ext; const char *type; } map[] = {
        {"ts", "video/mp2t"}, {"m4s", "video/mp4"}, {"mp4", "video/mp4"}, {"m4v", "video/mp4"},
        {"m4a", "audio/mp4"}, {"aac", "audio/aac"}, {"mp3", "audio/mpeg"}, {"vtt", "text/vtt"},
        {"webvtt", "text/vtt"}, {"m3u8", "application/vnd.apple.mpegurl"},
    };
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        if (strlen(map[i].ext) == elen && strncmp(ext, map[i].ext, elen) == 0) return map[i].type;
    }
    return "application/octet-stream";
}

// Finds the provider object that owns `stream`.
static const rs_json *provider_of(rs_state *st, const rs_json *stream) {
    const rs_json *providers = rs_json_obj_get(st->root, "providers");
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *p = rs_json_arr_at(providers, i);
        const rs_json *streams = rs_json_obj_get(p, "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            if (rs_json_arr_at(streams, j) == stream) return p;
        }
    }
    return NULL;
}

// Effective proxy for a fetch: the stream's override, else the provider's, or
// empty when the per-category toggle is off. Caller frees.
// {"limit": n|null, "proxies": [...]} for one proxy list of a provider.
static rs_json *proxy_view(const rs_json *provider, const char *list) {
    int limit = (int)rs_provider_option_int(provider, "proxyConnectionLimit");
    char *text = g_proxy_stats_handler ? g_proxy_stats_handler(list, limit) : NULL;
    rs_json *proxies = text ? rs_json_parse(text, strlen(text)) : NULL;
    free(text);
    rs_json *out = rs_json_new_obj();
    if (limit > 0) rs_json_obj_set_int(out, "limit", limit);
    else rs_json_obj_set(out, "limit", rs_json_new_null());
    rs_json_obj_set(out, "proxies", proxies ? proxies : rs_json_new_arr());
    return out;
}

static char *effective_proxy(const rs_json *provider, const rs_json *stream, bool category_on) {
    if (!category_on) return rs_strdup("");
    const char *sp = rs_json_obj_str(stream, "proxy", "");
    if (sp[0]) return rs_strdup(sp);
    return rs_strdup(rs_json_obj_str(provider, "proxy", ""));
}

// FFmpeg is one long-lived process and cannot switch proxy environment values
// between requests. Give it the first configured entry; the in-process and
// external per-request downloaders receive the full fallback list.
static char *primary_proxy(const char *list) {
    if (!list) return rs_strdup("");
    while (*list == ' ' || *list == '\t' || *list == '\r' || *list == '\n') list++;
    const char *end = list;
    while (*end && *end != '\r' && *end != '\n') end++;
    while (end > list && (end[-1] == ' ' || end[-1] == '\t')) end--;
    size_t len = (size_t)(end - list);
    char *out = (char *)malloc(len + 1);
    if (!out) return NULL;
    memcpy(out, list, len);
    out[len] = '\0';
    return out;
}

// Provider generic headers plus the stream's category headers, newline-joined.
static char *effective_headers(const rs_json *provider, const rs_json *stream, const char *stream_field) {
    char *generic = rs_provider_headers(provider);
    if (!generic) return NULL;
    const char *specific = rs_json_obj_str(stream, stream_field, "");
    size_t need = strlen(generic) + strlen(specific) + 2;
    char *out = (char *)malloc(need);
    if (!out) { free(generic); return NULL; }
    out[0] = '\0';
    if (generic[0]) { strcat(out, generic); }
    if (specific[0]) { if (out[0]) strcat(out, "\n"); strcat(out, specific); }
    free(generic);
    return out;
}

// A stream whose licence only covers a lower quality plays that quality: the
// key step stores the rule ("height=540") on the stream as keyLimitedVideo and
// it overrides the provider's Default video for that stream until a manual
// Start, which clears it and tries the preferred quality again.
static void stream_apply_key_limited_video(const rs_json *stream, rs_source_policy *policy) {
    const char *limited = rs_json_obj_str(stream, "keyLimitedVideo", "");
    if (limited[0]) snprintf(policy->video_filter, sizeof(policy->video_filter), "%s", limited);
}

// The video rendition the panel has selected, to pin the engine to.
//
// The panel writes the checkbox selection to `representations` (an array that
// holds the chosen video AND audio ids); `representation` is the older single
// field. panel.c already documents the precedence — "representations if any,
// else the single representation field" — and the whole panel view is built on
// it, but the live-engine config read only the singular field. So every stream
// started with rep "auto" no matter what was ticked, and auto-select takes the
// *highest* bitrate video in the ladder. Selecting 720p silently got you 1080p
// at 4.5 Mbps, which is also why bandwidth demand never matched the config.
//
// The array is not ordered video-first (GLOBO BH stores ["stream_07",
// "stream_04"] — audio, then video), so the entry has to be identified by its
// type from representationMeta rather than by position. Returning "" leaves the
// engine on auto, which is the right fallback when nothing is typed: the engine
// picks the audio rendition itself either way (see the director's `pinned`).
static const char *selected_video_rep(const rs_json *stream) {
    const rs_json *reps = rs_json_obj_get(stream, "representations");
    size_t n = rs_json_arr_len(reps);
    const rs_json *meta = rs_json_obj_get(stream, "representationMeta");
    for (size_t i = 0; i < n; i++) {
        const char *id = rs_json_as_str(rs_json_arr_at(reps, i), "");
        if (!id[0]) continue;
        const rs_json *m = meta ? rs_json_obj_get(meta, id) : NULL;
        const char *type = m ? rs_json_obj_str(m, "type", "") : "";
        if (strcmp(type, "video") == 0) return id;
    }
    // No typing available (an older stream, or a probe that never ran): a
    // single entry is unambiguous enough to honour, more than one is not.
    if (n == 1) {
        const char *only = rs_json_as_str(rs_json_arr_at(reps, 0), "");
        if (only[0] && !meta) return only;
    }
    return rs_json_obj_str(stream, "representation", "");
}

// The provider's chosen download tool ("native", i.e. in-process libcurl, by
// default) and its extra params. Applied to this provider's manifest/segment
// fetches; see rs_fetch_url.
static const char *effective_downloader(const rs_json *provider, const rs_json *stream) {
    const char *sd = rs_json_obj_str(stream, "downloader", "");
    if (sd[0]) return sd;
    const char *d = rs_json_obj_str(provider, "downloader", "");
    return d[0] ? d : "native";
}
static const char *effective_downloader_params(const rs_json *provider, const rs_json *stream) {
    const char *sd = rs_json_obj_str(stream, "downloader", "");
    if (sd[0]) return rs_json_obj_str(stream, "downloaderParams", "");
    return rs_json_obj_str(provider, "downloaderParams", "");
}

// The rewrite transforms need the stream id to build restream/variant paths.
// Picks a filename with an extension ffmpeg's HLS demuxer will accept
// (keys/maps aside, it validates the segment URL's extension). Keeps the source
// URL's media extension, else a sane default (some origins disguise TS as PDF).
static void proxy_filename(const char *abs_uri, rs_m3u8_line_kind kind, char *out, size_t outlen) {
    if (kind == RS_M3U8_LINE_KEY) { snprintf(out, outlen, "key.key"); return; }
    if (kind == RS_M3U8_LINE_MAP) { snprintf(out, outlen, "init.mp4"); return; }
    const char *q = strchr(abs_uri, '?');
    size_t plen = q ? (size_t)(q - abs_uri) : strlen(abs_uri);
    const char *dot = NULL;
    for (size_t i = 0; i < plen; i++) {
        if (abs_uri[i] == '/') dot = NULL;
        else if (abs_uri[i] == '.') dot = abs_uri + i;
    }
    if (dot) {
        size_t elen = plen - (size_t)(dot + 1 - abs_uri);
        static const char *allowed[] = {"ts", "m2ts", "m4s", "mp4", "m4a", "aac", "mp3", "ac3", "ec3", "vtt", "webvtt"};
        bool ok = false;
        for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++)
            if (elen == strlen(allowed[i]) && !strncmp(dot + 1, allowed[i], elen)) ok = true;
        if (ok) { snprintf(out, outlen, "seg.%.*s", (int)elen, dot + 1); return; }
    }
    snprintf(out, outlen, "seg.ts");
}

typedef struct {
    const char *stream_id;
    const char *playback_key;
    bool decrypt_cenc;
    const char *cenc_kid;
    const char *cdn_root;
} playlist_route_ctx;

static char *playlist_cdn_hint(char *url, const playlist_route_ctx *ctx) {
    if (!url || !ctx->cdn_root || !ctx->cdn_root[0]) return url;
    char *encoded = query_encode(ctx->cdn_root);
    if (!encoded) { free(url); return NULL; }
    rs_buf out = RS_BUF_INIT;
    rs_buf_appendf(&out, "%s&cdn=%s", url, encoded);
    free(url); free(encoded);
    return rs_buf_take(&out);
}

static bool span_contains(const char *span, size_t len, const char *needle) {
    size_t n = strlen(needle);
    for (size_t i = 0; n <= len && i <= len - n; i++)
        if (memcmp(span + i, needle, n) == 0) return true;
    return false;
}

// Appends &d=<EXTINF seconds> to every rewritten segment link, so the fetch
// that serves it can be measured against how much playback it buys. Returns a
// new string (rs_free), or NULL on allocation failure.
static char *playlist_tag_durations(const char *playlist) {
    rs_buf out = RS_BUF_INIT;
    char duration[32] = "";
    const char *p = playlist;
    while (*p) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        size_t text_len = len > 0 && p[len - 1] == '\r' ? len - 1 : len;
        if (text_len > 8 && strncmp(p, "#EXTINF:", 8) == 0) {
            size_t n = 0;
            const char *v = p + 8;
            while (n < sizeof(duration) - 1 && n < text_len - 8 &&
                   ((v[n] >= '0' && v[n] <= '9') || v[n] == '.')) { duration[n] = v[n]; n++; }
            duration[n] = '\0';
            rs_buf_append(&out, p, len);
        } else if (duration[0] && strncmp(p, "/restream/", 10) == 0 &&
                   span_contains(p, text_len, "kind=segment")) {
            rs_buf_append(&out, p, text_len);
            rs_buf_appendf(&out, "&d=%s", duration);
            if (text_len < len) rs_buf_append_char(&out, '\r');
            duration[0] = '\0';
        } else {
            rs_buf_append(&out, p, len);
        }
        if (!end) break;
        rs_buf_append_char(&out, '\n');
        p = end + 1;
    }
    return rs_buf_take(&out);
}

static char *media_transform(void *ud, const char *abs_uri, rs_m3u8_line_kind kind, int64_t seq) {
    const playlist_route_ctx *ctx = (const playlist_route_ctx *)ud;
    const char *stream_id = ctx->stream_id;
    const char *kindstr = kind == RS_M3U8_LINE_KEY ? "key" : (kind == RS_M3U8_LINE_MAP ? "map" : "segment");
    char fname[16];
    proxy_filename(abs_uri, kind, fname, sizeof(fname));
    char *enc = query_encode(abs_uri);
    char *key = (ctx->playback_key && ctx->playback_key[0]) ? query_encode(ctx->playback_key) : NULL;
    char *kid = (ctx->cenc_kid && ctx->cenc_kid[0]) ? query_encode(ctx->cenc_kid) : NULL;
    if (!enc) { free(key); free(kid); return NULL; }
    size_t need = strlen(stream_id) + strlen(enc) + strlen(fname)
                + (key ? strlen(key) : 0) + (kid ? strlen(kid) : 0) + 128;
    char *out = (char *)malloc(need);
    if (out) {
        snprintf(out, need, "/restream/%s/%s?u=%s&kind=%s", stream_id, fname, enc, kindstr);
        if (seq >= 0) snprintf(out + strlen(out), need - strlen(out), "&seq=%lld", (long long)seq);
        // Widevine/PlayReady HLS still carries ordinary CENC-encrypted fMP4.
        // Route maps and media fragments through apply_cenc; key lines are
        // removed by the playlist rewriter when this flag is set.
        if (ctx->decrypt_cenc && kind != RS_M3U8_LINE_KEY)
            snprintf(out + strlen(out), need - strlen(out), "&dec=1");
        if (ctx->decrypt_cenc && kid && kind != RS_M3U8_LINE_KEY)
            snprintf(out + strlen(out), need - strlen(out), "&kid=%s", kid);
        if (key) snprintf(out + strlen(out), need - strlen(out), "&key=%s", key);
    }
    free(enc);
    free(key);
    free(kid);
    return playlist_cdn_hint(out, ctx);
}

static char *master_transform(void *ud, const char *abs_uri) {
    const playlist_route_ctx *ctx = (const playlist_route_ctx *)ud;
    const char *stream_id = ctx->stream_id;
    char *enc = query_encode(abs_uri);
    char *key = (ctx->playback_key && ctx->playback_key[0]) ? query_encode(ctx->playback_key) : NULL;
    if (!enc) { free(key); return NULL; }
    size_t need = strlen(stream_id) + strlen(enc) + (key ? strlen(key) : 0) + 64;
    char *out = (char *)malloc(need);
    if (out) snprintf(out, need, "/play/%s/index.m3u8?variant=%s%s%s", stream_id, enc,
                      key ? "&key=" : "", key ? key : "");
    free(enc);
    free(key);
    return playlist_cdn_hint(out, ctx);
}

// The DASH engine renders request-independent playlists in the background.
// Playback authentication is request-specific, so add the accepted credential
// to every protected child URL as the playlist leaves the server.
static char *playlist_with_playback_key(const char *playlist, const char *playback_key_value) {
    if (!playlist) return NULL;
    if (!playback_key_value || !playback_key_value[0]) return rs_strdup(playlist);
    char *key = query_encode(playback_key_value);
    if (!key) return NULL;

    rs_buf out = RS_BUF_INIT;
    const char *p = playlist;
    while (*p) {
        bool local = strncmp(p, "/play/", 6) == 0 || strncmp(p, "/restream/", 10) == 0;
        if (!local) {
            rs_buf_append_char(&out, *p++);
            continue;
        }
        const char *end = p;
        while (*end && *end != '"' && *end != '\r' && *end != '\n') end++;
        rs_buf_append(&out, p, (size_t)(end - p));
        rs_buf_append_str(&out, memchr(p, '?', (size_t)(end - p)) ? "&key=" : "?key=");
        rs_buf_append_str(&out, key);
        p = end;
    }
    free(key);
    return rs_buf_take(&out);
}

static void send_redirect(struct mg_connection *c, const char *location) {
    mg_printf(c, "HTTP/1.1 302 Found\r\n" RS_CORS_HEADERS "Location: %s\r\nCache-Control: no-store\r\n"
                 "Content-Length: 0\r\n\r\n", location);
    // mg_http_reply clears this itself; a raw mg_printf response has to do it
    // by hand or mongoose leaves the connection marked mid-response forever —
    // see the identical fix on the two mg_send() sites below for what that
    // does to a client that reuses the connection for its next request.
    c->is_resp = 0;
}

// --- async jobs --------------------------------------------------------------
//
// Five routes used to call blocking work — libcurl fetches, a libxml2 probe, or
// a spawned script with up to a 30s timeout — inline, in this thread: the
// single mongoose poll loop that every connection, every stream and the panel
// API all depend on. Any one of them stalling froze the entire server for as
// long as it took: HLS-passthrough playlist/segment fetches, `/api/probe`
// (source auto-detect), `/api/logo-lookup`, and provider script actions.
// serve_dash_master's comment further below documents and fixes the identical
// failure for DASH by never fetching inline there; this generalises the same
// fix to the rest.
//
// The blocking call — and, once it returns, any CPU-only post-processing
// (playlist rewriting, ClearKey CENC, HLS AES-128 decrypt, script log lines) —
// runs on a detached worker thread. struct mg_connection is not thread-safe,
// so the worker never touches `c`; mg_wakeup() is mongoose's documented
// thread-safe way back into the poll loop, which is the only thing allowed to
// build and send the reply.
struct rs_stream_start;
static void stream_start_free(struct rs_stream_start *st);

typedef enum {
    RS_PENDING_PLAYLIST,
    RS_PENDING_ITEM,
    RS_PENDING_LOGO,
    RS_PENDING_PROBE,
    RS_PENDING_SCRIPT,
    RS_PENDING_STREAM_START,
    RS_PENDING_BUFFER,
    RS_PENDING_KEY_ROTATION,  // a running stream's cdm action for a new KID
    RS_PENDING_MANIFEST_REFRESH,  // a running stream's manifest action after its source failed
} rs_pending_kind;

struct rs_pending_job {
    struct rs_pending_job *next;  // server->pending_head intrusive list
    restream_server_t *server;
    unsigned long conn_id;
    rs_pending_kind kind;
    bool cancelled;  // connection closed while the job was in flight; guarded by server->pending_mu
    bool done;       // worker finished; guarded by server->pending_mu

    // Request, copied up front: hm/stream (and the POST body) are only valid
    // for this one mongoose event, and a stream/provider JSON node can be
    // edited or deleted by another request while this job is in flight.
    char *stream_id;               // PLAYLIST/ITEM: stream id. SCRIPT: "script:<providerId>", also the log key.
    char *url;                     // PLAYLIST/ITEM: fetch URL. PROBE: source URL. LOGO: channel name to look up.
    char *proxy;                   // PLAYLIST/ITEM/PROBE
    char *headers;                 // PLAYLIST/ITEM/PROBE
    char *media_proxy;             // PLAYLIST only: init-segment fallback
    char *media_headers;           // PLAYLIST only: init-segment fallback
    char *range;                   // ITEM only
    char *downloader;               // PLAYLIST/ITEM only
    char *downloader_params;       // PLAYLIST/ITEM only
    bool force_ipv6;               // PLAYLIST/ITEM/PROBE
    bool rotate_proxies;           // PLAYLIST/ITEM/PROBE
    bool decrypt, is_map, is_key;  // ITEM only
    char *decryption_keys;         // PLAYLIST/ITEM, "KID:KEY[,KID:KEY...]"
    char *cenc_kid;                // PLAYLIST/ITEM: KID selected by playlist/init
    char *hls_key, *hls_iv;        // ITEM only
    int seq;                       // ITEM only, for HLS AES-128 IV derivation
    char *user_agent;              // ITEM only, for the metrics/log line
    char *playback_key_str;        // ITEM only, ditto
    char *client_ip;               // ITEM only — resolved at dispatch, since the
                                   // request (and any X-Forwarded-For) is gone
                                   // by the time the worker reports back
    rs_source_policy source_policy;
    // Manifest/probe recovery snapshots. Workers never read the state DOM.
    char *source_base;
    char *source_status;
    char *source_relative;  // empty = root; NULL = unrelated absolute variant
    rs_json *source_roots;
    rs_json *source_headers;
    char *source_generic_headers, *source_default_headers, *source_default_media_headers;
    char *source_header_root;
    unsigned long long source_token;
    bool recovery_attempted;
    char *script_path;             // SCRIPT only
    char *script_action;           // SCRIPT only, e.g. "login" / "channels"
    char **script_args;            // SCRIPT only, each rs_script_arg-owned
    double script_timeout;
    int script_argc;               // SCRIPT only
    char *script_proxies;          // SCRIPT only: the proxy list to fall over through, preferred first
    char *script_proxy_used;       // SCRIPT only: the line the run got through (worker writes)

    // Result, filled by pending_job_worker.
    int rc;
    long status;
    char *body;              // ITEM/PLAYLIST: fetched bytes. PROBE: result JSON. LOGO: looked-up URL, or NULL.
    size_t body_len;
    char *content_type;
    char *content_range;
    char *script_stdout, *script_stderr;  // SCRIPT only
    rs_buf script_stdout_line, script_stderr_line;  // SCRIPT: partial live lines
    // SCRIPT channels/events only: stdout parsed into the import document, and
    // the channel-name -> logo-URL map resolved alongside it. Both are built on
    // the worker (parsing is CPU, logo lookups are network) so the poll thread
    // only has to fold them into the state.
    rs_json *script_import, *script_logos;
    struct rs_stream_start *start;  // STREAM_START only
    struct rs_pending_job *fetch_next;  // server->fetch_head queue (pooled PLAYLIST/ITEM)
    double media_seconds;  // ITEM: the segment's EXTINF duration (?d=), 0 when unknown
    double fetch_seconds;  // ITEM: wall-clock time the upstream fetch took
    char *shared_key;      // ITEM: set on the one shared upstream fetch for a cached segment
    bool from_cache;       // ITEM: result copied from the shared fetch; upstream already counted
    char err[256];
};

static void pending_job_free(rs_pending_job *pf) {
    if (!pf) return;
    free(pf->stream_id); free(pf->url); free(pf->proxy); free(pf->headers);
    free(pf->media_proxy); free(pf->media_headers);
    free(pf->range); free(pf->downloader); free(pf->downloader_params);
    free(pf->decryption_keys); free(pf->cenc_kid); free(pf->hls_key); free(pf->hls_iv);
    free(pf->user_agent); free(pf->playback_key_str); free(pf->client_ip); free(pf->shared_key);
    free(pf->source_base); free(pf->source_status); free(pf->source_relative);
    rs_json_free(pf->source_roots);
    rs_json_free(pf->source_headers);
    free(pf->source_generic_headers); free(pf->source_default_headers);
    free(pf->source_default_media_headers); free(pf->source_header_root);
    free(pf->script_path);
    free(pf->script_action);
    rs_json_free(pf->script_import);
    rs_json_free(pf->script_logos);
    stream_start_free(pf->start);
    for (int i = 0; i < pf->script_argc; i++) free(pf->script_args[i]);
    free(pf->script_args);
    free(pf->script_proxies);
    free(pf->script_proxy_used);
    free(pf->body); free(pf->content_type); free(pf->content_range);
    free(pf->script_stdout); free(pf->script_stderr);
    rs_buf_dispose(&pf->script_stdout_line);
    rs_buf_dispose(&pf->script_stderr_line);
    free(pf);
}

static bool pending_job_unlink_locked(restream_server_t *server, rs_pending_job *pf) {
    rs_pending_job **link = &server->pending_head;
    while (*link && *link != pf) link = &(*link)->next;
    if (*link != pf) return false;
    *link = pf->next;
    pf->next = NULL;
    return true;
}

static bool pending_job_is_source_recovery(const rs_pending_job *pf) {
    return (pf->kind == RS_PENDING_PLAYLIST || pf->kind == RS_PENDING_PROBE)
        && pf->recovery_attempted && pf->start;
}

static void pending_job_free_list(rs_pending_job *head) {
    while (head) {
        rs_pending_job *next = head->next;
        head->next = NULL;
        pending_job_free(head);
        head = next;
    }
}

static void script_log_pending_line(rs_pending_job *pf, bool is_stderr) {
    rs_buf *pending = is_stderr ? &pf->script_stderr_line : &pf->script_stdout_line;
    if (!pending->len) return;
    char *line = rs_buf_take(pending);
    if (!line) return;
    log_record(pf->server, pf->stream_id, is_stderr ? "error" : "info",
               is_stderr ? "scriptError" : "scriptOutput", NULL, 0, -1, line);
    free(line);
}

// rs_proc drains arbitrary chunks. Turn them into complete log records here so
// the browser's one-second poll sees output while the script is still running,
// with the same line boundaries a real terminal shows.
static void script_output_chunk(void *ctx, bool is_stderr, const char *bytes, size_t len) {
    rs_pending_job *pf = (rs_pending_job *)ctx;
    rs_buf *pending = is_stderr ? &pf->script_stderr_line : &pf->script_stdout_line;
    for (size_t i = 0; i < len; i++) {
        if (bytes[i] == '\n' || bytes[i] == '\r') script_log_pending_line(pf, is_stderr);
        else rs_buf_append_char(pending, bytes[i]);
    }
}

// Only the catalogue actions turn stdout into streams; every other action's
// output is transcript-only.
static bool script_action_imports(const char *action) {
    return action && (strcmp(action, "channels") == 0 || strcmp(action, "events") == 0);
}

// Parses a script's stdout. A well-behaved script prints nothing but one JSON
// document (SCRIPTING.md puts progress on stderr), but legacy scripts commonly
// print API response objects and status lines before their final result. Walk
// every balanced top-level object and keep the last valid one; taking the span
// from the first `{` to the last `}` would combine several documents into
// invalid JSON and silently lose the Channels/Events result at the end.
static rs_json *parse_script_document(const char *stdout_text) {
    if (!stdout_text || !stdout_text[0]) return NULL;
    rs_json *doc = rs_json_parse(stdout_text, strlen(stdout_text));
    if (doc) {
        if (rs_json_type_of(doc) == RS_JSON_OBJ) return doc;
        rs_json_free(doc);
    }

    rs_json *last = NULL;
    const char *start = NULL;
    int depth = 0;
    bool in_string = false;
    bool escaped = false;
    for (const char *p = stdout_text; *p; p++) {
        char ch = *p;
        if (in_string) {
            if (escaped) escaped = false;
            else if (ch == '\\') escaped = true;
            else if (ch == '"') in_string = false;
            continue;
        }
        if (ch == '"' && depth > 0) { in_string = true; continue; }
        if (ch == '{') {
            if (depth == 0) start = p;
            depth++;
        } else if (ch == '}' && depth > 0) {
            depth--;
            if (depth == 0 && start) {
                rs_json *candidate = rs_json_parse(start, (size_t)(p - start) + 1);
                if (candidate && rs_json_type_of(candidate) == RS_JSON_OBJ) {
                    rs_json_free(last);
                    last = candidate;
                } else {
                    rs_json_free(candidate);
                }
                start = NULL;
            }
        }
    }
    return last;
}

// How long one import may spend asking the logo service about names it has
// never seen, and how often it says so while it does.
#define RS_IMPORT_LOGO_BUDGET_MS   20000.0
#define RS_IMPORT_LOGO_PROGRESS_MS  5000.0

// Resolves a logo for every distinct entry name in the parsed document, so the
// poll thread can fill in the imported streams without making network calls of
// its own. Each miss is an HTTP lookup, so this runs here on the worker and
// under logo_mu — the cache is a plain JSON tree with no locking of its own,
// exactly as the RS_PENDING_LOGO case above explains. Returns an object of
// name -> URL holding only the names that resolved, or NULL when none did.
//
// A catalogue import is the one caller that hands this hundreds of names at
// once, and it used to do the worst possible thing with them: one blocking
// round trip per name, the whole cache file rewritten after each one, and not a
// single line logged. An 899-channel import spent 2m48s here — all of it after
// the script had already exited and printed its last byte, so the panel's
// still-open POST looked for three minutes like a script that would not
// finish. Three things bound it now:
//
//   - the cache file is written once for the run, not once per name;
//   - only names the cache has never decided on cost a round trip, so a
//     re-import of a catalogue already resolved is pure memory;
//   - those round trips stop after RS_IMPORT_LOGO_BUDGET_MS. Names past the
//     budget are simply not looked up — and, not having been looked up, are
//     not remembered as misses either, so the next import continues where this
//     one stopped rather than repeating it.
//
// Progress is logged under the script's own stream id, which is what the
// panel's script terminal is already polling, so the wait is visible while it
// happens instead of only in hindsight.
static rs_json *resolve_import_logos(restream_server_t *server, rs_pending_job *pf) {
    const rs_json *list = rs_json_obj_get(pf->script_import,
                                          strcmp(pf->script_action, "events") == 0 ? "Events" : "Channels");
    if (!list || rs_json_type_of(list) != RS_JSON_ARR) return NULL;
    rs_json *logos = rs_json_new_obj();
    size_t resolved = 0, fetched = 0, deferred = 0;
    double started = now_ms();
    double next_progress = started + RS_IMPORT_LOGO_PROGRESS_MS;
    pthread_mutex_lock(&server->logo_mu);
    if (!server->logo_cache) server->logo_cache = rs_logo_cache_create("logos.json");
    rs_logo_cache_begin_batch(server->logo_cache);
    for (size_t i = 0; i < rs_json_arr_len(list); i++) {
        const rs_json *entry = rs_json_arr_at(list, i);
        const rs_json *raw = rs_json_obj_get(entry, "Name");
        if (!raw) raw = rs_json_obj_get(entry, "name");
        const char *value = rs_json_as_str(raw, "");
        // Trimmed, because that is the key the import stores the stream under.
        char *name = rs_trim_dup(value, strlen(value), true);
        if (!name || !name[0] || rs_json_obj_get(logos, name)) { free(name); continue; }
        // A cached name — hit or remembered miss — is free, so the budget only
        // ever holds back the names that would actually go to the network.
        bool cached = rs_logo_cache_has(server->logo_cache, name);
        if (!cached && now_ms() - started >= RS_IMPORT_LOGO_BUDGET_MS) {
            deferred++;
            free(name);
            continue;
        }
        char *url = rs_logo_lookup(server->logo_cache, name, logo_fetch_wrapper, NULL);
        if (!cached) fetched++;
        if (url && url[0]) { rs_json_obj_set_str(logos, name, url); resolved++; }
        free(url);
        free(name);
        if (!cached && now_ms() >= next_progress) {
            log_recordf(server, pf->stream_id, "info", "scriptImport", NULL, 0, -1,
                        "resolving logos: %zu looked up, %zu found, %.0fs of %.0fs budget used",
                        fetched, resolved, (now_ms() - started) / 1000.0,
                        RS_IMPORT_LOGO_BUDGET_MS / 1000.0);
            next_progress = now_ms() + RS_IMPORT_LOGO_PROGRESS_MS;
        }
    }
    rs_logo_cache_end_batch(server->logo_cache);
    pthread_mutex_unlock(&server->logo_mu);
    if (deferred)
        log_recordf(server, pf->stream_id, "info", "scriptImport", NULL, 0, -1,
                    "resolved %zu logos in %.0fs; %zu name%s left for the next import "
                    "(logo lookups are capped at %.0fs per import)",
                    resolved, (now_ms() - started) / 1000.0, deferred,
                    deferred == 1 ? "" : "s", RS_IMPORT_LOGO_BUDGET_MS / 1000.0);
    else if (fetched)
        log_recordf(server, pf->stream_id, "info", "scriptImport", NULL, 0, -1,
                    "resolved %zu logos in %.0fs (%zu looked up)",
                    resolved, (now_ms() - started) / 1000.0, fetched);
    return logos;
}

// Small local helpers the pipeline below needs: a bounded strdup, a list
// joiner, and the same http(s)-only check the panel validates URLs with.
static char *dup_n(const char *s, size_t n) {
    char *out = (char *)malloc(n + 1);
    if (!out) return NULL;
    memcpy(out, s, n);
    out[n] = '\0';
    return out;
}

static char *join_list(char **items, size_t count, const char *sep) {
    rs_buf b = RS_BUF_INIT;
    for (size_t i = 0; i < count; i++) {
        if (i) rs_buf_append_str(&b, sep);
        rs_buf_append_str(&b, items[i]);
    }
    char *out = rs_buf_take(&b);
    return out ? out : rs_strdup("");
}

static bool url_is_http(const char *s) {
    return s && (strncmp(s, "http://", 7) == 0 || strncmp(s, "https://", 8) == 0);
}

// --- script-driven stream start ---------------------------------------------
//
// An imported channel has no source URL of its own: the script mints one per
// session, so "Start" has to ask for it before there is anything to poll. The
// old start route only flipped the stored status and called the engine, which
// meant every session-manifest stream failed with "no source URL" — the two
// script actions the panel advertises for exactly this, `manifest` and `cdm`,
// were never invoked by anything.
//
// The sequence is: `manifest` for a fresh URL (+ CDN mirrors, per-category
// headers, heartbeat cadence), then the manifest is fetched and scraped for
// DRM, then `cdm` turns that into clear keys. All of it is network and
// subprocess work, so it runs on a pending job's worker; the poll thread only
// folds the result into the state and starts the engine.

typedef struct rs_stream_start {
    // Snapshotted on the poll thread — the state DOM can change under us.
    char *script_path;
    char **args;  // common prefix, no action= (each rs_script_arg-owned)
    int argc;
    char *kind, *url, *proxy, *media_proxy, *headers, *media_fetch_headers, *provider_headers;
    char *downloader, *dl_params, *rep, *host;
    char *default_cdn;
    rs_source_policy source_policy;
    bool force_ipv6, rotate_proxies;
    bool want_manifest, want_cdm, want_pssh_hook, want_initparse;
    bool reuse_manifest;  // try the stream's saved session URL before running `manifest`
    char script_tail[200];  // last line a failed action printed (stderr, else stdout), for the error
    char *cdm_mode, *cdm_type, *cached_keys;
    char *required_kid;  // KID the engine found the media encrypted under (wrongKeys)
    char *script_proxies;  // the script's whole proxy list, for falling over (see stream_start_run)
    char *proxy_used;      // the line the script last got through, remembered for the provider
    char *key_limited_video;  // video rule chosen because the licence lacked the preferred quality's key
    double script_timeout;
    unsigned long long token;
    int url_arg;  // index of the url= argument, rewritten once the manifest refreshes it

    // Result, filled by the worker.
    bool manifest_applied;
    char *manifest_url;
    rs_json *cdn_urls, *cdn_headers;
    char *manifest_headers, *media_headers;
    int heartbeat_seconds;
    char *keys;
    char err[256];  // non-empty aborts the start
} rs_stream_start;

static void stream_start_free(struct rs_stream_start *st) {
    if (!st) return;
    free(st->script_path); free(st->default_cdn);
    for (int i = 0; i < st->argc; i++) free(st->args[i]);
    free(st->args);
    free(st->kind); free(st->url); free(st->proxy); free(st->media_proxy); free(st->headers);
    free(st->media_fetch_headers); free(st->provider_headers);
    free(st->downloader); free(st->dl_params); free(st->rep); free(st->host);
    free(st->cdm_mode); free(st->cdm_type); free(st->cached_keys); free(st->required_kid); free(st->script_proxies); free(st->proxy_used); free(st->key_limited_video);
    free(st->manifest_url); free(st->manifest_headers); free(st->media_headers);
    free(st->keys);
    rs_json_free(st->cdn_urls);
    rs_json_free(st->cdn_headers);
    free(st);
}

// {"Authorization": "Bearer x"} -> "Authorization: Bearer x", one per line, in
// the order the script wrote them. Non-string values are skipped rather than
// stringified: a header whose value isn't text is a script bug, and inventing
// "true" for it would send a wrong header rather than none.
static char *header_object_to_text(const rs_json *obj) {
    rs_buf out = RS_BUF_INIT;
    if (obj && rs_json_type_of(obj) == RS_JSON_OBJ) {
        for (size_t i = 0; i < rs_json_obj_len(obj); i++) {
            const char *key = rs_json_obj_key_at(obj, i);
            const rs_json *value = rs_json_obj_value_at(obj, i);
            if (!key || !key[0] || rs_json_type_of(value) != RS_JSON_STR) continue;
            if (out.len) rs_buf_append_char(&out, '\n');
            rs_buf_append_str(&out, key);
            rs_buf_append_str(&out, ": ");
            rs_buf_append_str(&out, rs_json_as_str(value, ""));
        }
    }
    char *text = rs_buf_take(&out);
    return text ? text : rs_strdup("");
}

// Scripts spell the Headers block's keys inconsistently ("manifest" vs
// "Manifest"), so accept either.
static const rs_json *header_block(const rs_json *headers, const char *lower, const char *upper) {
    const rs_json *v = rs_json_obj_get(headers, lower);
    return v ? v : rs_json_obj_get(headers, upper);
}

static char *join_header_text(const char *generic, const char *specific) {
    generic = generic ? generic : "";
    specific = specific ? specific : "";
    size_t need = strlen(generic) + strlen(specific) + 2;
    char *out = (char *)malloc(need);
    if (!out) return NULL;
    out[0] = '\0';
    if (generic[0]) strcat(out, generic);
    if (specific[0]) {
        if (out[0]) strcat(out, "\n");
        strcat(out, specific);
    }
    return out;
}

// Runs one action of the stream's script: `action=` first, then the common
// prefix, then whatever this action adds. Returns the exit code, with stdout in
// *out (caller frees) — never NULL on success.
typedef struct {
    restream_server_t *server;
    const char *sid;
    rs_buf stdout_line;
    rs_buf stderr_line;
} stream_start_log_ctx;

static void stream_start_flush_line(stream_start_log_ctx *ctx, bool is_stderr) {
    rs_buf *pending = is_stderr ? &ctx->stderr_line : &ctx->stdout_line;
    if (!pending->len) return;
    char *line = rs_buf_take(pending);
    if (!line) return;
    log_record(ctx->server, ctx->sid, is_stderr ? "error" : "info",
               is_stderr ? "scriptError" : "scriptOutput", NULL, 0, -1, line);
    free(line);
}

// Automatic manifest/pssh/initparse/cdm runs use the same live, line-oriented
// terminal feed as manually launched provider actions. Keeping this callback
// active while the child runs is what makes a traceback visible before exit.
static void stream_start_output_chunk(void *value, bool is_stderr,
                                      const char *bytes, size_t len) {
    stream_start_log_ctx *ctx = (stream_start_log_ctx *)value;
    rs_buf *pending = is_stderr ? &ctx->stderr_line : &ctx->stdout_line;
    for (size_t i = 0; i < len; i++) {
        if (bytes[i] == '\n' || bytes[i] == '\r')
            stream_start_flush_line(ctx, is_stderr);
        else
            rs_buf_append_char(pending, bytes[i]);
    }
}

static int stream_start_run(restream_server_t *server, const char *sid,
                            rs_stream_start *st, const char *action,
                            char *const *extra, int extra_n, double timeout, char **out) {
    timeout = st->script_timeout;
    const char **argv = (const char **)calloc((size_t)st->argc + (size_t)extra_n + 2, sizeof(char *));
    if (!argv) return -1;
    int n = 0;
    char *action_arg = rs_script_arg("action", action, false);
    argv[n++] = action_arg;
    for (int i = 0; i < st->argc; i++) argv[n++] = st->args[i];
    for (int i = 0; i < extra_n; i++) argv[n++] = extra[i];
    log_record(server, sid, "info", "scriptStart", NULL, 0, -1, action);
    char *command = script_command_describe(st->script_path, (char **)argv, n);
    log_record(server, sid, "info", "scriptCommand", NULL, 0, -1,
               command ? command : st->script_path);
    free(command);
    char *err_text = NULL;
    stream_start_log_ctx log_ctx = {server, sid, RS_BUF_INIT, RS_BUF_INIT};
    int rc = rs_script_run_stream(st->script_path, argv, n, timeout, out, &err_text,
                                  stream_start_output_chunk, &log_ctx);
    stream_start_flush_line(&log_ctx, false);
    stream_start_flush_line(&log_ctx, true);
    // The script is handed one proxy (the first line) while the engine
    // rotates across the whole list. When that proxy refuses — a plan's
    // connection cap (429 PROXY_MAX_CONNS), a dead tunnel — rerun the action
    // through the next line instead of failing the start while other proxies
    // have room. The one that worked stays in the args for later actions.
    int proxy_arg = -1;
    for (int i = 0; i < st->argc; i++)
        if (st->args[i] && strncmp(st->args[i], "proxy=", 6) == 0) { proxy_arg = i; break; }
    char *lines[16];
    size_t nlines = 0;
    char *list = st->script_proxies ? rs_strdup(st->script_proxies) : NULL;
    for (char *tok = list; tok && *tok && nlines < 16;) {
        char *end = tok;
        while (*end && *end != '\r' && *end != '\n') end++;
        char *rest = *end ? end + 1 : end;
        *end = '\0';
        while (*tok == ' ' || *tok == '\t') tok++;
        size_t len = strlen(tok);
        while (len && (tok[len - 1] == ' ' || tok[len - 1] == '\t')) tok[--len] = '\0';
        if (*tok) lines[nlines++] = tok;
        tok = rest;
    }
    size_t current = 0;
    for (size_t next = 1; proxy_arg >= 0 && next < nlines; next++) {
        const char *said = err_text && err_text[0] ? err_text : (out && *out ? *out : "");
        if (!script_said_proxy_refused(said)) break;
        // A script can catch the proxy error and still exit 0 with nothing
        // useful (the Disney+ script does: 429, then UnboundLocalError, exit
        // 0, no keys). Judge by what the action was asked to produce.
        const char *stdout_text = out && *out ? *out : "";
        bool produced = rc == 0;
        if (produced && strcmp(action, "cdm") == 0) {
            produced = false;
            for (const char *q = stdout_text; *q && !produced; q++) {
                size_t h = 0;
                while (isxdigit((unsigned char)q[h])) h++;
                if (h >= 32 && q[h] == ':' ) {
                    size_t k = 0;
                    while (isxdigit((unsigned char)q[h + 1 + k])) k++;
                    produced = k >= 32;
                }
                if (h) q += h - 1;
            }
            if (!produced && strstr(stdout_text, "\"key\"")) produced = true;  // JSON keys reply
        } else if (produced && strcmp(action, "manifest") == 0) {
            produced = strstr(stdout_text, "anifestUrl") != NULL;
        }
        if (produced) break;
        char *value = script_proxy_value(lines[next]);
        if (!value) break;
        const char *at = strrchr(value, '@');
        log_recordf(server, sid, "info", "scriptProxy", NULL, 0, -1,
                    "%s failed through its proxy — retrying through %s", action, at ? at + 1 : value);
        char *arg = rs_script_arg("proxy", value, false);
        free(value);
        if (!arg) break;
        free(st->args[proxy_arg]);
        st->args[proxy_arg] = arg;
        argv[1 + proxy_arg] = arg;
        current = next;
        if (out && *out) { rs_free(*out); *out = NULL; }
        rs_free(err_text); err_text = NULL;
        rc = rs_script_run_stream(st->script_path, argv, n, timeout, out, &err_text,
                                  stream_start_output_chunk, &log_ctx);
        stream_start_flush_line(&log_ctx, false);
        stream_start_flush_line(&log_ctx, true);
    }
    if (rc == 0 && proxy_arg >= 0 && current < nlines) {
        free(st->proxy_used);
        st->proxy_used = rs_strdup(lines[current]);
    }
    free(list);
    rs_buf_dispose(&log_ctx.stdout_line);
    rs_buf_dispose(&log_ctx.stderr_line);
    log_record(server, sid, rc == 0 ? "info" : "error", "scriptEnd", NULL, rc, -1,
               rc == 0 ? "ok" : "script exited non-zero");
    if (rc != 0) webhook_script_failure(server, sid, action, rc, err_text, out ? *out : NULL);
    // What the script said last before failing — usually the provider's own
    // refusal — so the stream's error can say why, not just "exited 1".
    st->script_tail[0] = '\0';
    for (int pass = 0; rc != 0 && pass < 2 && !st->script_tail[0]; pass++) {
        const char *text = pass == 0 ? err_text : (out ? *out : NULL);
        if (!text) continue;
        const char *end = text + strlen(text);
        while (end > text && (end[-1] == '\n' || end[-1] == '\r' || end[-1] == ' ')) end--;
        const char *start = end;
        while (start > text && start[-1] != '\n' && start[-1] != '\r') start--;
        size_t n = (size_t)(end - start);
        if (n >= sizeof(st->script_tail)) n = sizeof(st->script_tail) - 1;
        memcpy(st->script_tail, start, n);
        st->script_tail[n] = '\0';
    }
    rs_free(err_text);
    free(action_arg);
    free(argv);
    return rc;
}

// Parses the `manifest` action's reply (SCRIPTING.md: ManifestUrl, Cdn,
// Headers, Heartbeat) into the job's result fields. Tolerates a script that
// logs a line to stdout before the JSON. Returns false with st->err set.
static bool stream_start_parse_manifest(rs_stream_start *st, const char *stdout_text) {
    rs_json *doc = parse_script_document(stdout_text);
    const char *url = doc ? rs_json_obj_str(doc, "ManifestUrl", "") : "";
    if (!url[0] && doc) url = rs_json_obj_str(doc, "manifestUrl", "");

    // Some provider scripts deliberately leave the primary ManifestUrl blank
    // and return only their ordered Cdn list. The first usable mirror is the
    // primary in that shape; rejecting the whole successful response kept the
    // stream stopped and prevented the following CDM action from ever running.
    const rs_json *cdn = doc ? rs_json_obj_get(doc, "Cdn") : NULL;
    if (!cdn && doc) cdn = rs_json_obj_get(doc, "cdn");
    if (st->default_cdn && st->default_cdn[0]) {
        const char *chosen = NULL;
        for (size_t i = 0; i < rs_json_arr_len(cdn); i++) {
            const rs_json *entry = rs_json_arr_at(cdn, i);
            const char *name = rs_json_obj_str(entry, "Name", rs_json_obj_str(entry, "name", ""));
            if (strcmp(name, st->default_cdn)) continue;
            const char *mirror = rs_json_obj_str(entry, "ManifestUrl", rs_json_obj_str(entry, "manifestUrl", ""));
            if (url_is_http(mirror)) { chosen = mirror; break; }
        }
        if (!chosen) {
            snprintf(st->err, sizeof(st->err), "Configured default CDN was not returned by the manifest script.");
            rs_json_free(doc); return false;
        }
        url = chosen;
    }
    if (!url_is_http(url)) {
        for (size_t i = 0; i < rs_json_arr_len(cdn); i++) {
            const rs_json *entry = rs_json_arr_at(cdn, i);
            const char *mirror = rs_json_obj_str(entry, "ManifestUrl", "");
            if (!mirror[0]) mirror = rs_json_obj_str(entry, "manifestUrl", "");
            if (url_is_http(mirror)) { url = mirror; break; }
        }
    }
    if (!url_is_http(url)) {
        snprintf(st->err, sizeof(st->err),
                 "The manifest action returned no usable ManifestUrl.");
        rs_json_free(doc);
        return false;
    }
    free(st->manifest_url);
    st->manifest_url = rs_strdup(url);

    rs_json_free(st->cdn_urls);
    st->cdn_urls = rs_json_new_arr();
    for (size_t i = 0; i < rs_json_arr_len(cdn); i++) {
        const rs_json *entry = rs_json_arr_at(cdn, i);
        const char *mirror = rs_json_obj_str(entry, "ManifestUrl", "");
        if (!mirror[0]) mirror = rs_json_obj_str(entry, "manifestUrl", "");
        if (url_is_http(mirror) && strcmp(mirror, url) != 0)
            rs_json_arr_push(st->cdn_urls, rs_json_new_str(mirror));
    }

    const rs_json *headers = rs_json_obj_get(doc, "Headers");
    if (!headers) headers = rs_json_obj_get(doc, "headers");
    free(st->manifest_headers);
    free(st->media_headers);
    st->manifest_headers = header_object_to_text(header_block(headers, "manifest", "Manifest"));
    st->media_headers = header_object_to_text(header_block(headers, "media", "Media"));
    // A CDN may require a different Referer/Origin from the primary. Preserve
    // those headers with its URL instead of discarding them during import.
    rs_json_free(st->cdn_headers);
    st->cdn_headers = rs_json_new_obj();
    for (size_t i = 0; i < rs_json_arr_len(cdn); i++) {
        const rs_json *entry = rs_json_arr_at(cdn, i);
        const char *mirror = rs_json_obj_str(entry, "ManifestUrl", rs_json_obj_str(entry, "manifestUrl", ""));
        const rs_json *h = header_block(entry, "headers", "Headers");
        if (!url_is_http(mirror) || !h) continue;
        char *mh = header_object_to_text(header_block(h, "manifest", "Manifest"));
        char *dh = header_object_to_text(header_block(h, "media", "Media"));
        if (!strcmp(mirror, url)) {
            if (mh[0]) { free(st->manifest_headers); st->manifest_headers = rs_strdup(mh); }
            if (dh[0]) { free(st->media_headers); st->media_headers = rs_strdup(dh); }
        } else {
            rs_json *value = rs_json_new_obj();
            if (mh[0]) rs_json_obj_set_str(value, "manifestHeaders", mh);
            if (dh[0]) rs_json_obj_set_str(value, "mediaHeaders", dh);
            rs_json_obj_set(st->cdn_headers, mirror, value);
        }
        free(mh); free(dh);
    }
    // The DRM scrape happens immediately after this function. Use the fresh
    // session headers for that fetch rather than the stale headers snapshotted
    // before action=manifest ran.
    if (st->manifest_headers[0]) {
        free(st->headers);
        st->headers = join_header_text(st->provider_headers, st->manifest_headers);
    }
    if (st->media_headers[0]) {
        free(st->media_fetch_headers);
        st->media_fetch_headers = join_header_text(st->provider_headers, st->media_headers);
    }

    // Imported entries have no URL at import time, so their default kind is
    // MPD. Correct it from the session URL before parsing DRM and before the
    // state is handed to the playback engine.
    if (strstr(url, ".m3u8")) {
        free(st->kind);
        st->kind = rs_strdup("m3u8");
    } else if (strstr(url, ".mpd")) {
        free(st->kind);
        st->kind = rs_strdup("mpd");
    }

    const rs_json *hb = rs_json_obj_get(doc, "Heartbeat");
    if (!hb) hb = rs_json_obj_get(doc, "heartbeat");
    long long period_ms = rs_json_obj_int(hb, "PeriodMs", rs_json_obj_int(hb, "periodMs", 0));
    st->heartbeat_seconds = period_ms > 0 ? (int)(period_ms / 1000 > 0 ? period_ms / 1000 : 1) : 0;

    rs_json_free(doc);
    return true;
}

// Fetches a URL with the stream's manifest-category settings. Returns the body
// (caller frees) or NULL.
static char *stream_start_fetch_headers(rs_stream_start *st, const char *url,
                                        const char *proxy, const char *headers,
                                        size_t *out_len) {
    if (!g_fetch_handler || !url || !url[0]) return NULL;
    char *body = NULL;
    size_t len = 0;
    long status = 0;
    char err[128] = {0};
    int rc = g_fetch_handler(url, proxy, headers, NULL, st->downloader, st->dl_params,
                             st->force_ipv6 ? 1 : 0, st->rotate_proxies ? 1 : 0,
                             &body, &len, &status, NULL, NULL, NULL, err, sizeof(err), 20000, NULL, NULL, &st->source_policy);
    if (rc != 0 || status < 200 || status >= 300 || !body) { free(body); return NULL; }
    if (out_len) *out_len = len;
    return body;
}

static char *stream_start_fetch(rs_stream_start *st, const char *url, size_t *out_len) {
    return stream_start_fetch_headers(st, url, st->proxy, st->headers, out_len);
}

// A session manifest may be an HLS master playlist; encryption tags live in
// its media playlists, not necessarily in the master. Return the first video
// variant so the DRM pass can inspect the document that carries EXT-X-KEY.
static char *hls_first_variant_url(const char *manifest_url, const char *text) {
    bool next_uri = false;
    for (const char *p = text; p && *p;) {
        const char *end = strchr(p, '\n');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char *line = rs_trim_dup(p, len, true);
        if (line && line[0]) {
            if (next_uri && line[0] != '#') {
                char *url = rs_url_resolve(manifest_url, line);
                free(line);
                return url;
            }
            next_uri = strncmp(line, "#EXT-X-STREAM-INF:", 18) == 0;
        }
        free(line);
        if (!end) break;
        p = end + 1;
    }
    return NULL;
}

// How many of a live playlist's newest segments the engine starts on: its
// first read takes a short run-up at the live edge (rep_window_want).
#define RS_HLS_EDGE_SEGMENTS 8

// The init segments (EXT-X-MAP) the newest `newest` segments of a media
// playlist use, oldest first, resolved against `manifest_url`. Returns how
// many were written to `out` (caller frees each).
//
// The newest, not the first: a live playlist lists every MAP still in its
// window, and at a key rotation that is two — the outgoing one first. Disney+
// rotates the key with the MAP (map96 → map97), so reading the first MAP
// licensed the key the window was leaving, and the engine, which starts at the
// live edge, found its video under a KID it had no key for. Around the
// rotation the edge itself can span both, which is why this can return two.
static size_t hls_edge_init_urls(const char *manifest_url, const char *text, size_t newest,
                                 char **out, size_t cap) {
    if (!text || !cap || !newest) return 0;
    const char *ring_map[RS_HLS_EDGE_SEGMENTS];
    size_t ring_len[RS_HLS_EDGE_SEGMENTS];
    if (newest > RS_HLS_EDGE_SEGMENTS) newest = RS_HLS_EDGE_SEGMENTS;
    size_t seen = 0;
    const char *map = NULL;
    size_t map_len = 0;
    for (const char *line = text; line && *line;) {
        const char *eol = line + strcspn(line, "\r\n");
        if (!strncmp(line, "#EXT-X-MAP:", 11)) {
            const char *uri = strstr(line, "URI=\"");
            const char *start = uri && uri < eol ? uri + 5 : NULL;
            const char *end = start ? memchr(start, '"', (size_t)(eol - start)) : NULL;
            if (end && end > start) { map = start; map_len = (size_t)(end - start); }
        } else if (eol > line && line[0] != '#' && map) {
            // A segment URI: remember which MAP it is under.
            ring_map[seen % newest] = map;
            ring_len[seen % newest] = map_len;
            seen++;
        }
        line = eol;
        while (*line == '\r' || *line == '\n') line++;
    }
    if (seen == 0) {
        // A playlist with a MAP but no segments yet still names its init.
        if (!map) return 0;
        ring_map[0] = map; ring_len[0] = map_len; seen = 1; newest = 1;
    }
    size_t count = seen < newest ? seen : newest;
    size_t first = seen < newest ? 0 : seen % newest;
    size_t n = 0;
    for (size_t i = 0; i < count && n < cap; i++) {
        size_t k = (first + i) % newest;
        bool dup = false;
        for (size_t j = 0; j < i && !dup; j++) {
            size_t q = (first + j) % newest;
            dup = ring_len[q] == ring_len[k] && !memcmp(ring_map[q], ring_map[k], ring_len[k]);
        }
        if (dup) continue;
        char *ref = dup_n(ring_map[k], ring_len[k]);
        char *resolved = ref ? rs_url_resolve(manifest_url, ref) : NULL;
        free(ref);
        if (resolved) out[n++] = resolved;
    }
    return n;
}

// The init segment the newest segment uses — the one playback starts with.
static char *hls_init_url(const char *manifest_url, const char *manifest_text) {
    char *urls[RS_HLS_EDGE_SEGMENTS];
    size_t n = hls_edge_init_urls(manifest_url, manifest_text, RS_HLS_EDGE_SEGMENTS, urls,
                                  RS_HLS_EDGE_SEGMENTS);
    if (n == 0) return NULL;
    for (size_t i = 0; i + 1 < n; i++) free(urls[i]);
    return urls[n - 1];
}

// The third place PSSH can live. A manifest that advertises only a bare
// default_KID (or nothing at all) may still ship real `pssh` boxes in the
// initialization segment, so when the manifest scrape came up without one, go
// and look there before falling back to synthesising a box from the KIDs.
static uint8_t *stream_start_fetch_init(rs_stream_start *st, const char *manifest_url,
                                        const char *manifest_text, size_t *out_len) {
    char *init_url = NULL;
    if (strcmp(st->kind, "m3u8") == 0) {
        init_url = hls_init_url(manifest_url, manifest_text);
    } else if (g_dash_handler) {
        // The describe handler resolves the initialization template for one
        // representation; when the stream has no rendition picked yet, its
        // default video rendition is the one playback would use anyway.
        char derr[256] = {0};
        const char *rep = st->rep;
        char *chosen = NULL;
        if (!rep[0]) {
            char *desc = g_dash_handler(manifest_url, st->proxy, st->headers, st->downloader,
                                        st->dl_params, st->force_ipv6 ? 1 : 0,
                                        st->rotate_proxies ? 1 : 0, NULL, 0, NULL, 0,
                                        derr, sizeof(derr), &st->source_policy);
            if (desc) {
                rs_json *doc = rs_json_parse(desc, strlen(desc));
                chosen = rs_strdup(rs_json_obj_str(rs_json_obj_get(doc, "video"), "id", ""));
                rs_json_free(doc);
                rs_free(desc);
            }
            rep = chosen ? chosen : "";
        }
        if (rep[0]) {
            char *desc = g_dash_handler(manifest_url, st->proxy, st->headers, st->downloader,
                                        st->dl_params, st->force_ipv6 ? 1 : 0,
                                        st->rotate_proxies ? 1 : 0, rep, 0, NULL, 0,
                                        derr, sizeof(derr), &st->source_policy);
            if (desc) {
                rs_json *doc = rs_json_parse(desc, strlen(desc));
                const char *found = rs_json_obj_str(rs_json_obj_get(doc, "plan"), "initUrl", "");
                if (found[0]) init_url = rs_strdup(found);
                rs_json_free(doc);
                rs_free(desc);
            }
        }
        free(chosen);
    }
    if (!init_url) return NULL;
    size_t len = 0;
    char *body = stream_start_fetch_headers(st, init_url, st->media_proxy,
                                            st->media_fetch_headers, &len);
    free(init_url);
    if (!body) return NULL;
    if (out_len) *out_len = len;
    return (uint8_t *)body;
}

static bool stream_start_kid_equal(const char *left, const char *right) {
    char a[33], b[33];
    size_t an = 0, bn = 0;
    for (const char *p = left ? left : ""; *p; p++) {
        if (*p == '-' || *p == '{' || *p == '}' || isspace((unsigned char)*p)) continue;
        if (!isxdigit((unsigned char)*p) || an >= 32) return false;
        a[an++] = (char)tolower((unsigned char)*p);
    }
    for (const char *p = right ? right : ""; *p; p++) {
        if (*p == '-' || *p == '{' || *p == '}' || isspace((unsigned char)*p)) continue;
        if (!isxdigit((unsigned char)*p) || bn >= 32) return false;
        b[bn++] = (char)tolower((unsigned char)*p);
    }
    return an == 32 && bn == 32 && memcmp(a, b, 32) == 0;
}

// Cached clear keys are reusable only when the complete discovery pass found
// at least one KID and every one of those KIDs is represented. A PSSH/key URI
// without an identifiable KID still goes to CDM: guessing that an old key fits
// a new session would produce encrypted garbage with no useful error.
static bool stream_start_cached_keys_cover(const char *cached,
                                           const rs_drm_challenge *ch) {
    if (!cached || !cached[0] || !ch || ch->kids_count == 0) return false;
    rs_cenc_keys keys = rs_cenc_parse_keys(cached);
    bool covered = keys.count > 0;
    for (size_t i = 0; covered && i < ch->kids_count; i++) {
        bool found = false;
        for (size_t k = 0; k < keys.count; k++) {
            if (stream_start_kid_equal(ch->kids[i], keys.kids[k])) {
                found = true;
                break;
            }
        }
        if (!found) covered = false;
    }
    rs_cenc_keys_free(&keys);
    return covered;
}

static void stream_start_add_kid_text(rs_drm_challenge *ch, const char *text) {
    const char *p = text ? text : "";
    while (*p) {
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char *value = rs_trim_dup(p, len, true);
        if (value && value[0]) rs_cdm_challenge_add_kid(ch, value);
        free(value);
        if (!end) break;
        p = end + 1;
    }
}

static void stream_start_add_pssh_text(rs_drm_challenge *ch, const char *text) {
    const char *p = text ? text : "";
    while (*p) {
        const char *end = strchr(p, ',');
        size_t len = end ? (size_t)(end - p) : strlen(p);
        char *value = rs_trim_dup(p, len, true);
        if (value && rs_cdm_is_pssh_box(value)) rs_cdm_challenge_add_pssh(ch, value);
        free(value);
        if (!end) break;
        p = end + 1;
    }
}

static void stream_start_add_initparse_field(rs_drm_challenge *ch,
                                             const rs_json *doc,
                                             const char *name, bool pssh) {
    const rs_json *value = doc ? rs_json_obj_get(doc, name) : NULL;
    if (!value) return;
    if (rs_json_type_of(value) == RS_JSON_STR) {
        const char *text = rs_json_as_str(value, "");
        if (pssh) {
            stream_start_add_pssh_text(ch, text);
        } else {
            stream_start_add_kid_text(ch, text);
        }
        return;
    }
    if (rs_json_type_of(value) != RS_JSON_ARR) return;
    for (size_t i = 0; i < rs_json_arr_len(value); i++) {
        const char *text = rs_json_as_str(rs_json_arr_at(value, i), "");
        if (pssh) {
            stream_start_add_pssh_text(ch, text);
        } else {
            stream_start_add_kid_text(ch, text);
        }
    }
}

// How one key-resolution attempt ended (see stream_start_resolve_all_keys).
enum {
    RS_KEYS_OK = 0,           // keys acquired, or cached keys already cover every KID
    RS_KEYS_NOT_NEEDED = 1,   // the source carries no DRM
    RS_KEYS_NO_MANIFEST = -1, // this URL could not be fetched; nothing was licensed
    RS_KEYS_CDM_FAILED = -2,  // DRM found, but the cdm action gave no usable keys
};
#define RS_DRM_WIDEVINE 1u
#define RS_DRM_PLAYREADY 2u

static bool stream_start_is_hls(const rs_stream_start *st) {
    return st->kind && strcmp(st->kind, "m3u8") == 0;
}

// The licence came back without the preferred quality's key (Disney+ issues an
// L3 device only the lower-quality key on many events). Walk the master's video
// heights from the top, read each candidate's init KID, and return the rule for
// the best one the returned keys unlock ("height=540"), or NULL.
static char *stream_start_step_down(restream_server_t *server, const char *sid, rs_stream_start *st,
                                    const char *master_url, const char *pairs) {
    size_t mlen = 0;
    char *master = stream_start_fetch(st, master_url, &mlen);
    if (!master || !strstr(master, "#EXT-X-STREAM-INF:")) { free(master); return NULL; }
    long heights[32];
    size_t nh = 0;
    for (const char *p = strstr(master, "#EXT-X-STREAM-INF:"); p && nh < 32;
         p = strstr(p + 1, "#EXT-X-STREAM-INF:")) {
        const char *eol = strchr(p, '\n');
        const char *res = strstr(p, "RESOLUTION=");
        if (!res || (eol && res > eol)) continue;
        const char *x = strchr(res, 'x');
        if (!x || (eol && x > eol)) continue;
        long h = strtol(x + 1, NULL, 10);
        bool seen = h <= 0;
        for (size_t i = 0; i < nh && !seen; i++) seen = heights[i] == h;
        if (!seen) heights[nh++] = h;
    }
    // Highest first.
    for (size_t i = 0; i < nh; i++)
        for (size_t j = i + 1; j < nh; j++)
            if (heights[j] > heights[i]) { long t = heights[i]; heights[i] = heights[j]; heights[j] = t; }
    rs_cenc_keys keys = rs_cenc_parse_keys(pairs);
    char *rule = NULL;
    for (size_t i = 0; i < nh && !rule; i++) {
        char filter[32];
        snprintf(filter, sizeof(filter), "height=%ld", heights[i]);
        rs_hls_pick pick;
        if (rs_hls_pick_renditions(master, master_url, filter, st->source_policy.audio_filter, &pick) != 0)
            continue;
        // A check that could not be made (a proxy at its connection cap, a
        // timeout) is not "no key": retry it, and if it still fails skip this
        // quality rather than settle for a lower one on missing evidence.
        char *variant = NULL;
        uint8_t *init = NULL;
        size_t ilen = 0;
        for (int attempt = 0; attempt < 3 && !init; attempt++) {
            size_t vlen = 0;
            free(variant);
            variant = pick.video_uri ? stream_start_fetch(st, pick.video_uri, &vlen) : NULL;
            init = variant ? stream_start_fetch_init(st, pick.video_uri, variant, &ilen) : NULL;
        }
        rs_drm_challenge c;
        memset(&c, 0, sizeof(c));
        if (init) rs_cdm_challenge_add_from_init(&c, init, ilen);
        if (!init)
            log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                        "could not read the %ldp init segment to check its KID — skipping that quality",
                        heights[i]);
        bool covered = c.kids_count > 0;
        for (size_t k = 0; k < c.kids_count && covered; k++) {
            bool found = false;
            for (size_t q = 0; q < keys.count && !found; q++)
                found = stream_start_kid_equal(c.kids[k], keys.kids[q]);
            covered = found;
        }
        if (covered) {
            // The preferred rule already selects this quality: nothing to store.
            const char *preferred = st->source_policy.video_filter;
            bool same = strcmp(preferred, filter) == 0;
            rule = same ? rs_strdup("") : rs_strdup(filter);
            if (same)
                log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                            "the returned key (KID %s) unlocks the preferred %ldp — playing it", c.kids[0], heights[i]);
            else
            log_recordf(server, sid, "error", "cdm", NULL, 0, -1,
                        "the licence did not include the preferred quality's key — playing %ldp, "
                        "the best quality the returned key (KID %s) unlocks; press Start to retry the preferred quality",
                        heights[i], c.kids[0]);
        }
        rs_drm_challenge_free(&c);
        free(init);
        free(variant);
        rs_hls_pick_dispose(&pick);
    }
    rs_cenc_keys_free(&keys);
    free(master);
    return rule;
}

// Asks the script for clear keys: scrape the manifest for every scrap of DRM
// it advertises, give the `pssh` hook first refusal on the box, then run `cdm`
// as `cdm_type`. `*systems` reports which DRM systems the manifest carried a
// PSSH for, so the caller can retry as the other one.
static int stream_start_resolve_keys(restream_server_t *server, const char *sid,
                                     rs_stream_start *st, const char *manifest_url,
                                     const char *cdm_type, unsigned *systems) {
    *systems = 0;
    size_t text_len = 0;
    char *text = stream_start_fetch(st, manifest_url, &text_len);
    if (!text) {
        log_record(server, sid, "warn", "cdm", manifest_url, 0, -1,
                   "could not fetch the manifest to check it for DRM");
        return RS_KEYS_NO_MANIFEST;
    }
    log_recordf(server, sid, "debug", "cdm", manifest_url, 0, (long long)text_len,
                "fetched the manifest for DRM discovery (%lu bytes)", (unsigned long)text_len);

    rs_drm_challenge ch;
    memset(&ch, 0, sizeof(ch));
    // Trust the fetched document over the imported stream's initial kind. A
    // script-only stream has no URL when it is imported and therefore cannot
    // know whether manifest will return DASH or HLS yet.
    const unsigned char *document = (const unsigned char *)text;
    if (document && text_len >= 3
        && document[0] == 0xef && document[1] == 0xbb && document[2] == 0xbf)
        document += 3;
    while (document && *document && isspace(*document)) document++;
    bool content_is_hls = document && strncmp((const char *)document, "#EXTM3U", 7) == 0;
    bool content_is_mpd = document && strstr((const char *)document, "<MPD") != NULL;
    bool manifest_is_hls = text && (content_is_hls
                                    || (!content_is_mpd && strcmp(st->kind, "m3u8") == 0));
    if (text && manifest_is_hls && strcmp(st->kind, "m3u8") != 0) {
        free(st->kind);
        st->kind = rs_strdup("m3u8");
    } else if (text && content_is_mpd && strcmp(st->kind, "mpd") != 0) {
        free(st->kind);
        st->kind = rs_strdup("mpd");
    }
    if (text)
        ch = manifest_is_hls ? rs_cdm_challenge_from_hls(text)
                             : rs_cdm_challenge_from_mpd(text);

    char *variant_url = NULL;
    if (manifest_is_hls && text && (ch.pssh_all_count == 0 || ch.kids_count == 0)
        && strstr(text, "#EXT-X-STREAM-INF:")) {
        // Inspect the variant the engine will actually play, not the first
        // one listed: some services (Disney+) key each quality separately, so
        // the first (lower) variant's KID says nothing about the 720p one, the
        // cached-key check passed on the wrong KID, and the engine decrypted
        // 720p with a key that does not belong to it (a gray picture).
        rs_hls_pick pick;
        char *audio_url = NULL;
        if (rs_hls_pick_renditions(text, manifest_url, st->source_policy.video_filter,
                                   st->source_policy.audio_filter, &pick) == 0) {
            variant_url = pick.video_uri; pick.video_uri = NULL;
            audio_url = pick.audio_uri; pick.audio_uri = NULL;
            rs_hls_pick_dispose(&pick);
        }
        if (!variant_url) variant_url = hls_first_variant_url(manifest_url, text);
        size_t variant_len = 0;
        char *variant = variant_url ? stream_start_fetch(st, variant_url, &variant_len) : NULL;
        if (variant) {
            rs_drm_challenge media = rs_cdm_challenge_from_hls(variant);
            // Session keys and media keys can be split across the two files.
            // Preserve every field from the master, including key URIs, rather
            // than replacing it with only what the first variant advertised.
            rs_cdm_challenge_merge(&media, &ch);
            rs_drm_challenge_free(&ch);
            ch = media;
            // A separate audio playlist can carry its own KID.
            size_t audio_len = 0;
            char *audio = audio_url ? stream_start_fetch(st, audio_url, &audio_len) : NULL;
            if (audio) {
                rs_drm_challenge a = rs_cdm_challenge_from_hls(audio);
                rs_cdm_challenge_merge(&ch, &a);
                rs_drm_challenge_free(&a);
                free(audio);
            }
            free(text);
            text = variant;
            text_len = variant_len;
            log_record(server, sid, "info", "cdm", variant_url, 0, -1,
                       "HLS master lacks complete DRM data — inspecting the media playlist the engine will play");
        } else {
            free(variant_url);
            variant_url = NULL;
        }
        free(audio_url);
    }
    const char *drm_manifest_url = variant_url ? variant_url : manifest_url;

    // PSSH, in the three places it can be: the manifest above, the init
    // segment, or — for a source that only ever names a KID — built from that.
    // The init is always read when there is one: its tenc names the KID the
    // media is really encrypted with, and a playlist can advertise another
    // (Disney+ has served a 720p variant whose playlist named the KID of a
    // different key) — trusting the playlist kept a stale cached key that
    // decrypted the video into garbage.
    // The KID the media is encrypted under when the playlist named another one;
    // the licence request is then built for it (see below).
#define RS_CDM_MAX_KIDS_FOR_PSSH 64
    char *init_only_kid = NULL;
    // Mid-rotation, the segments the engine starts on can sit under the
    // outgoing MAP before the newest one: license those too, so the first
    // segments do not fail on a key the start never asked for.
    if (text && strcmp(st->kind, "m3u8") == 0) {
        char *edge[RS_HLS_EDGE_SEGMENTS];
        size_t edge_n = hls_edge_init_urls(drm_manifest_url, text, RS_HLS_EDGE_SEGMENTS, edge,
                                           RS_HLS_EDGE_SEGMENTS);
        for (size_t e = 0; e + 1 < edge_n; e++) {
            size_t older_len = 0;
            char *older = stream_start_fetch_headers(st, edge[e], st->media_proxy,
                                                     st->media_fetch_headers, &older_len);
            if (older) {
                size_t kids_before = ch.kids_count;
                rs_cdm_challenge_add_from_init(&ch, (const uint8_t *)older, older_len);
                if (ch.kids_count > kids_before)
                    log_record(server, sid, "info", "cdm", edge[e], 0, -1,
                               "the playlist is mid key rotation — the live edge also uses this "
                               "init segment, so its KID is licensed too");
                free(older);
            }
        }
        for (size_t e = 0; e < edge_n; e++) free(edge[e]);
    }
    if (text) {
        size_t init_len = 0;
        uint8_t *init = stream_start_fetch_init(st, drm_manifest_url, text, &init_len);
        if (!init)
            log_record(server, sid, "warn", "cdm", drm_manifest_url, 0, -1,
                       "could not fetch the init segment — trusting the playlist's KIDs");
        if (init) {
            size_t before = ch.pssh_all_count, kids_before = ch.kids_count;
            rs_drm_challenge from_init;
            memset(&from_init, 0, sizeof(from_init));
            rs_cdm_challenge_add_from_init(&from_init, init, init_len);
            for (size_t k = 0; k < from_init.kids_count && kids_before > 0 && !init_only_kid; k++) {
                bool named = false;
                for (size_t j = 0; j < kids_before; j++)
                    if (stream_start_kid_equal(from_init.kids[k], ch.kids[j])) { named = true; break; }
                if (!named) init_only_kid = rs_strdup(from_init.kids[k]);
            }
            rs_drm_challenge_free(&from_init);
            rs_cdm_challenge_add_from_init(&ch, init, init_len);
            if (init_only_kid)
                log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                            "the init segment is encrypted under KID %s, which the playlist did not name — "
                            "requesting the licence for it", init_only_kid);
            if (ch.pssh_all_count > before)
                log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                            "no PSSH in the manifest — found %lu box(es) in the init segment",
                            (unsigned long)(ch.pssh_all_count - before));
            // `initparse` hook: some DRM only lives in the init segment, and a
            // script may recognise a layout this parser doesn't.
            if (st->want_initparse) {
                char *encoded = rs_base64_encode(init, init_len);
                char *extra[2];
                int extra_n = 0;
                extra[extra_n++] = rs_script_arg("url", manifest_url, false);
                extra[extra_n++] = rs_script_arg("init", encoded ? encoded : "", false);
                char *out = NULL;
                if (stream_start_run(server, sid, st, "initparse", extra, extra_n, 30.0, &out) == 0) {
                    rs_json *doc = parse_script_document(out);
                    static const char *const kid_keys[] = {"Kid", "kid", "Kids", "kids"};
                    static const char *const box_keys[] = {"Pssh", "pssh", "PsshAll", "psshAll",
                                                            "PsshWidevine", "psshWidevine",
                                                            "PsshPlayReady", "psshPlayReady"};
                    for (size_t k = 0; k < sizeof(kid_keys) / sizeof(kid_keys[0]); k++)
                        stream_start_add_initparse_field(&ch, doc, kid_keys[k], false);
                    for (size_t k = 0; k < sizeof(box_keys) / sizeof(box_keys[0]); k++)
                        stream_start_add_initparse_field(&ch, doc, box_keys[k], true);
                    rs_json_free(doc);
                }
                rs_free(out);
                for (int i = 0; i < extra_n; i++) free(extra[i]);
                rs_free(encoded);
            }
            free(init);
        }
    }
    // The engine's own verdict outranks anything parsed here: it read the
    // init it actually plays and found no key for this KID. The init fetched
    // above can differ from it (a playlist served per request), so without
    // this the step kept judging the stale key "covered" and never licensed.
    if (st->required_kid && st->required_kid[0] && ch.kids_count > 0) {
        bool named = false;
        for (size_t i = 0; i < ch.kids_count && !named; i++)
            named = stream_start_kid_equal(ch.kids[i], st->required_kid);
        if (!named) {
            rs_cdm_challenge_add_kid(&ch, st->required_kid);
            log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                        "the engine found the video encrypted under KID %s — requesting the licence for it",
                        st->required_kid);
        }
        if (!init_only_kid) init_only_kid = rs_strdup(st->required_kid);
    }
    if (rs_cdm_challenge_synthesize_pssh(&ch))
        log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                    "no PSSH advertised — built a Widevine box from the %lu KID(s) found",
                    (unsigned long)ch.kids_count);

    if (rs_drm_challenge_is_empty(&ch)) {
        // A clear source: nothing for the CDM to do, so play it as it is.
        log_record(server, sid, "info", "cdm", manifest_url, 0, -1,
                   "no DRM in the manifest, media playlist or init segment — playing without the CDM");
        rs_drm_challenge_free(&ch);
        free(text);
        free(variant_url);
        free(init_only_kid);
        return RS_KEYS_NOT_NEEDED;
    } else {
        char *kid_list = ch.kids_count ? join_list(ch.kids, ch.kids_count, ", ") : NULL;
        log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                    "parsed DRM from the source — KID(s) [%s], %lu PSSH box(es), %lu key URI(s)",
                    kid_list ? kid_list : "", (unsigned long)ch.pssh_all_count,
                    (unsigned long)ch.key_uris_count);
        free(kid_list);
        for (size_t i = 0; i < ch.pssh_all_count; i++)
            log_recordf(server, sid, "debug", "cdm", NULL, 0, -1, "PSSH box %lu/%lu%s: %s",
                        (unsigned long)(i + 1), (unsigned long)ch.pssh_all_count,
                        ch.pssh_all[i] == ch.pssh_widevine ? " (Widevine)"
                        : ch.pssh_all[i] == ch.pssh_playready ? " (PlayReady)" : "",
                        ch.pssh_all[i]);
        for (size_t i = 0; i < ch.key_uris_count; i++)
            log_record(server, sid, "debug", "cdm", ch.key_uris[i], 0, -1, "key URI advertised by the source");
    }

    // This check deliberately happens after manifest, HLS variant and init
    // parsing. Sources that advertise no DRM in the playlist but put their
    // tenc/PSSH in the init segment therefore participate in the same cache
    // decision. Only unchanged, fully covered KIDs skip the licence exchange.
    if (stream_start_cached_keys_cover(st->cached_keys, &ch)) {
        st->keys = rs_strdup(st->cached_keys);
        log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                    "reusing cached clear keys — all %lu discovered KID(s) are already covered",
                    (unsigned long)ch.kids_count);
        rs_drm_challenge_free(&ch);
        free(text);
        free(variant_url);
        free(init_only_kid);
        return RS_KEYS_OK;
    }
    if (ch.pssh_widevine) *systems |= RS_DRM_WIDEVINE;
    if (ch.pssh_playready) *systems |= RS_DRM_PLAYREADY;

    // `pssh` hook: the script gets first refusal on the box we extracted and may
    // hand back a different one to license against. Only a real `pssh` box is
    // accepted — a script that prints a traceback, or echoes the argument back
    // still wrapped in the protocol's b64: encoding, must not become the box we
    // ask for keys with.
    const char *selected_pssh = NULL;
    if (strcasecmp(cdm_type, "widevine") == 0 && ch.pssh_widevine)
        selected_pssh = ch.pssh_widevine;
    else if (strcasecmp(cdm_type, "playready") == 0 && ch.pssh_playready)
        selected_pssh = ch.pssh_playready;
    else if (ch.pssh_all_count)
        selected_pssh = ch.pssh_all[0];
    char *license_pssh = selected_pssh ? rs_strdup(selected_pssh) : NULL;
    // The advertised box names the playlist's KID, and a licence server answers
    // only for the KIDs it is asked about — Disney+ returned just the playlist
    // KID's key while the 720p video used another. Ask for the media's own KID
    // first, followed by every other one discovered.
    if (init_only_kid && strcasecmp(cdm_type, "playready") != 0) {
        char *ordered[RS_CDM_MAX_KIDS_FOR_PSSH];
        size_t n = 0;
        ordered[n++] = init_only_kid;
        for (size_t i = 0; i < ch.kids_count && n < RS_CDM_MAX_KIDS_FOR_PSSH; i++)
            if (!stream_start_kid_equal(ch.kids[i], init_only_kid)) ordered[n++] = ch.kids[i];
        char *built = rs_cdm_pssh_from_kids(ordered, n);
        if (built) {
            free(license_pssh);
            license_pssh = rs_strdup(built);
            rs_free(built);
            selected_pssh = NULL;
        }
    }
    bool selected_widevine = selected_pssh && selected_pssh == ch.pssh_widevine;
    bool selected_playready = selected_pssh && selected_pssh == ch.pssh_playready;
    if (st->want_pssh_hook && license_pssh) {
        char *extra[2];
        int extra_n = 0;
        extra[extra_n++] = rs_script_arg("pssh", license_pssh, false);
        extra[extra_n++] = rs_script_arg("url", manifest_url, false);
        char *out = NULL;
        if (stream_start_run(server, sid, st, "pssh", extra, extra_n, 30.0, &out) == 0 && out) {
            rs_json *doc = parse_script_document(out);
            const char *replacement = doc ? rs_json_obj_str(doc, "ProcessedPssh", "") : NULL;
            char *trimmed = replacement && replacement[0]
                ? rs_strdup(replacement) : rs_trim_dup(out, strlen(out), true);
            if (trimmed && strcmp(trimmed, license_pssh) != 0 && rs_cdm_is_pssh_box(trimmed)) {
                rs_cdm_challenge_add_pssh(&ch, trimmed);
                // Keep the system-specific argument aligned with the generic
                // pssh= argument. Many scripts prefer psshWidevine= or
                // psshPlayReady=; leaving the original there would silently
                // bypass the hook they just enabled.
                if (selected_widevine) {
                    free(ch.pssh_widevine);
                    ch.pssh_widevine = rs_strdup(trimmed);
                } else if (selected_playready) {
                    free(ch.pssh_playready);
                    ch.pssh_playready = rs_strdup(trimmed);
                }
                free(license_pssh);
                license_pssh = trimmed;
                trimmed = NULL;
                log_record(server, sid, "info", "cdm", NULL, 0, -1,
                           "the pssh action returned a different box — licensing against that one");
            } else if (trimmed && trimmed[0] && strcmp(trimmed, license_pssh) != 0) {
                log_record(server, sid, "warn", "cdm", NULL, 0, -1,
                           "the pssh action returned something that isn't a PSSH box — ignoring it");
            }
            free(trimmed);
            rs_json_free(doc);
        }
        rs_free(out);
        for (int i = 0; i < extra_n; i++) free(extra[i]);
    }

    // The script owns the licence exchange — we don't run a CDM, we just hand
    // over everything the source advertised and take back clear keys.
    char *extra[10];
    int extra_n = 0;
    extra[extra_n++] = rs_script_arg("cdm", st->cdm_mode[0] ? st->cdm_mode : "external", false);
    extra[extra_n++] = rs_script_arg("challenge", "", false);
    if (cdm_type[0]) extra[extra_n++] = rs_script_arg("cdmType", cdm_type, false);
    if (init_only_kid) {
        // The media's own KID alone: scripts commonly build a fallback PSSH
        // from `kid` with UUID(kid), which a comma-separated list breaks.
        extra[extra_n++] = rs_script_arg("kid", init_only_kid, false);
    } else if (ch.kids_count) {
        char *j = join_list(ch.kids, ch.kids_count, ",");
        extra[extra_n++] = rs_script_arg("kid", j, false);
        free(j);
    }
    if (license_pssh) extra[extra_n++] = rs_script_arg("pssh", license_pssh, false);
    if (ch.pssh_all_count) {
        char *j = join_list(ch.pssh_all, ch.pssh_all_count, ",");
        extra[extra_n++] = rs_script_arg("psshAll", j, false);
        free(j);
    }
    if (ch.pssh_widevine) extra[extra_n++] = rs_script_arg("psshWidevine", ch.pssh_widevine, false);
    if (ch.pssh_playready) extra[extra_n++] = rs_script_arg("psshPlayReady", ch.pssh_playready, false);
    // The KIDs still missing a key, the media's own first: a KID whose key is
    // already saved needs no licence. (Replaces keyUri=, which repeated the
    // PSSH boxes as long data: URIs and named no KID directly.)
    if (ch.kids_count || init_only_kid) {
        rs_cenc_keys have = rs_cenc_parse_keys(st->cached_keys ? st->cached_keys : "");
        char *ordered[RS_CDM_MAX_KIDS_FOR_PSSH];
        size_t n = 0;
        if (init_only_kid) ordered[n++] = init_only_kid;
        for (size_t i = 0; i < ch.kids_count && n < RS_CDM_MAX_KIDS_FOR_PSSH; i++) {
            if (init_only_kid && stream_start_kid_equal(ch.kids[i], init_only_kid)) continue;
            bool saved = false;
            for (size_t k = 0; k < have.count && !saved; k++)
                saved = stream_start_kid_equal(ch.kids[i], have.kids[k]);
            if (!saved) ordered[n++] = ch.kids[i];
        }
        rs_cenc_keys_free(&have);
        char *j = n ? join_list(ordered, n, ",") : NULL;
        if (j && j[0]) extra[extra_n++] = rs_script_arg("kids", j, false);
        free(j);
    }

    char *out = NULL;
    int rc = stream_start_run(server, sid, st, "cdm", extra, extra_n, 60.0, &out);
    for (int i = 0; i < extra_n; i++) free(extra[i]);
    int result = RS_KEYS_CDM_FAILED;
    if (rc != 0) {
        log_recordf(server, sid, "error", "cdm", manifest_url, rc, -1,
                    "the cdm action (%s) exited non-zero", cdm_type[0] ? cdm_type : "default");
        snprintf(st->err, sizeof(st->err), "The cdm action exited %d without usable keys%s%s", rc,
                 st->script_tail[0] ? ": " : ".", st->script_tail);
    } else {
        char *pairs = rs_cdm_parse_key_output(out);
        // The keys that matter are the ones for the media we will play. A
        // playlist can name other KIDs too (another quality's): when the
        // returned keys include the video's own KID, that is a usable start,
        // not a failure — refusing it is what sent Disney+ events through
        // hundreds of needless step-downs.
        bool video_covered = false;
        if (pairs && pairs[0] && init_only_kid) {
            rs_cenc_keys got = rs_cenc_parse_keys(pairs);
            for (size_t i = 0; i < got.count && !video_covered; i++)
                video_covered = stream_start_kid_equal(got.kids[i], init_only_kid);
            rs_cenc_keys_free(&got);
        }
        char *step_rule = NULL;
        if (!video_covered && pairs && pairs[0] && ch.kids_count > 0 && !stream_start_cached_keys_cover(pairs, &ch) &&
            stream_start_is_hls(st))
            step_rule = stream_start_step_down(server, sid, st, manifest_url, pairs);
        if (step_rule) {
            result = RS_KEYS_OK;
            free(st->keys);
            st->keys = pairs;
            free(st->key_limited_video);
            st->key_limited_video = step_rule;
        } else if (!video_covered && pairs && pairs[0] && ch.kids_count > 0
            && !stream_start_cached_keys_cover(pairs, &ch)) {
            rs_cenc_keys returned = rs_cenc_parse_keys(pairs);
            log_recordf(server, sid, "error", "cdm", NULL, 0, -1,
                        "the cdm action returned %lu usable key(s), but they do not cover all %lu discovered KID(s)",
                        (unsigned long)returned.count, (unsigned long)ch.kids_count);
            rs_cenc_keys_free(&returned);
            free(pairs);
            snprintf(st->err, sizeof(st->err),
                     "The cdm action did not return a key for every discovered KID.");
        } else if (pairs && pairs[0]) {
            result = RS_KEYS_OK;
            free(st->keys);
            st->keys = pairs;
            size_t count = 1;
            for (const char *p = pairs; *p; p++) if (*p == '\n') count++;
            log_recordf(server, sid, "info", "cdm", NULL, 0, -1,
                        "acquired %lu clear key(s) from the script", (unsigned long)count);
            // Which KIDs came back, never the key values themselves.
            rs_cenc_keys returned = rs_cenc_parse_keys(pairs);
            for (size_t i = 0; i < returned.count; i++)
                log_recordf(server, sid, "debug", "cdm", NULL, 0, -1, "key %lu: KID %s (key value masked)",
                            (unsigned long)(i + 1), returned.kids[i]);
            rs_cenc_keys_free(&returned);
        } else {
            free(pairs);
            log_record(server, sid, "error", "cdm", NULL, 0, -1,
                       "the cdm action returned no usable KID:KEY pairs");
            snprintf(st->err, sizeof(st->err),
                     "The cdm action returned no usable KID:KEY pairs.");
        }
    }
    rs_free(out);
    free(license_pssh);
    rs_drm_challenge_free(&ch);
    free(text);
    free(variant_url);
    free(init_only_kid);
    return result;
}

// Keys for a protected start, trying every route before giving up: the session
// URL and then each CDN mirror the manifest named, and for each, the configured
// CDM type followed by any other DRM system that manifest carries a PSSH for.
// The first attempt that yields keys (or shows there is no DRM) wins. Only when
// a cdm action actually failed and nothing worked is the start refused; if no
// manifest could be fetched at all, the start goes ahead on the stored keys and
// the engine reports the fetch failure, as before.
static void stream_start_resolve_all_keys(restream_server_t *server, const char *sid,
                                          rs_stream_start *st, const char *source) {
    const char *urls[64];
    size_t nurls = 0;
    urls[nurls++] = source;
    for (size_t i = 0; i < rs_json_arr_len(st->cdn_urls) && nurls < 64; i++) {
        const char *mirror = rs_json_as_str(rs_json_arr_at(st->cdn_urls, i), "");
        bool seen = !mirror[0];
        for (size_t j = 0; j < nurls && !seen; j++) seen = strcmp(urls[j], mirror) == 0;
        if (!seen) urls[nurls++] = mirror;
    }
    static const char *const alternatives[] = {"widevine", "playready"};
    static const unsigned alt_bits[] = {RS_DRM_WIDEVINE, RS_DRM_PLAYREADY};
    int attempts = 0;
    bool cdm_failed = false;
    char last_err[sizeof(st->err)] = "";
    for (size_t u = 0; u < nurls; u++) {
        if (u > 0)
            log_recordf(server, sid, "info", "cdnFallback", urls[u], 0, -1,
                        "no keys yet — trying CDN %lu of %lu for DRM", (unsigned long)(u + 1),
                        (unsigned long)nurls);
        unsigned systems = 0;
        st->err[0] = '\0';
        int r = stream_start_resolve_keys(server, sid, st, urls[u], st->cdm_type, &systems);
        if (r >= 0) { st->err[0] = '\0'; return; }
        if (r == RS_KEYS_NO_MANIFEST) continue;
        attempts++;
        cdm_failed = true;
        snprintf(last_err, sizeof(last_err), "%s", st->err);
        for (size_t a = 0; a < 2; a++) {
            if (!(systems & alt_bits[a]) || strcasecmp(st->cdm_type, alternatives[a]) == 0) continue;
            log_recordf(server, sid, "info", "cdm", urls[u], 0, -1,
                        "retrying the cdm action as %s", alternatives[a]);
            st->err[0] = '\0';
            r = stream_start_resolve_keys(server, sid, st, urls[u], alternatives[a], &systems);
            if (r >= 0) { st->err[0] = '\0'; return; }
            if (r != RS_KEYS_NO_MANIFEST) attempts++;
            if (st->err[0]) snprintf(last_err, sizeof(last_err), "%s", st->err);
        }
    }
    if (!cdm_failed) {
        st->err[0] = '\0';
        log_record(server, sid, "warn", "cdm", source, 0, -1,
                   "no manifest could be fetched to check for DRM — starting with the stored keys");
        return;
    }
    log_recordf(server, sid, "error", "cdm", NULL, 0, -1,
                "no usable keys after %d cdm attempt(s) across %lu CDN(s) — the protected stream will remain stopped",
                attempts, (unsigned long)nurls);
    snprintf(st->err, sizeof(st->err), "No usable keys after %d cdm attempt(s) across %lu CDN(s): %s",
             attempts, (unsigned long)nurls, last_err[0] ? last_err : "the cdm action failed");
}

static void stream_start_worker(restream_server_t *server, const char *sid, rs_stream_start *st) {
    const char *source = st->url;
    // A session URL from an earlier start may still be good — signed manifest
    // URLs often live for hours. If it still answers with a manifest, use it
    // and skip the `manifest` action: a faster start and one less request to
    // the provider. Only when it fails is a new session fetched.
    if (st->want_manifest && st->reuse_manifest && url_is_http(st->url)) {
        size_t len = 0;
        char *doc = stream_start_fetch(st, st->url, &len);
        bool usable = doc && (strstr(doc, "#EXTM3U") || strstr(doc, "<MPD"));
        free(doc);
        if (usable) {
            st->want_manifest = false;
            log_record(server, sid, "info", "scriptManifest", st->url, 0, -1,
                       "the saved session manifest still answers — reusing it, manifest action skipped");
        } else {
            log_record(server, sid, "info", "scriptManifest", st->url, 0, -1,
                       "the saved session manifest no longer answers — running the manifest action");
        }
    }
    if (st->want_manifest) {
        char *out = NULL;
        int rc = stream_start_run(server, sid, st, "manifest", NULL, 0, 45.0, &out);
        if (rc != 0) {
            snprintf(st->err, sizeof(st->err),
                     "The manifest action exited %d — no source URL for this session%s%s", rc,
                     st->script_tail[0] ? ": " : ".", st->script_tail);
        } else if (stream_start_parse_manifest(st, out)) {
            st->manifest_applied = true;
            source = st->manifest_url;
            // Later steps must see the URL this session actually plays, not the
            // expired one the stream was stored with.
            if (st->url_arg >= 0 && st->url_arg < st->argc) {
                free(st->args[st->url_arg]);
                st->args[st->url_arg] = rs_script_arg("url", st->manifest_url, false);
            }
            log_recordf(server, sid, "info", "scriptManifest", st->manifest_url, 0, -1,
                        "session manifest: fresh source (%lu CDN mirror(s)%s)",
                        (unsigned long)rs_json_arr_len(st->cdn_urls),
                        st->heartbeat_seconds ? ", heartbeat requested" : "");
        }
        rs_free(out);
        if (st->err[0]) {
            log_record(server, sid, "error", "scriptManifest", NULL, 0, -1, st->err);
            return;
        }
    }
    if (st->want_cdm && source && source[0]) stream_start_resolve_all_keys(server, sid, st, source);
}

static rs_stream_start *stream_start_snapshot(const rs_json *provider, const rs_json *stream,
                                              bool want_manifest, bool want_cdm) {
    const char *stream_id = rs_json_obj_str(stream, "id", "");
    const char *script = rs_panel_effective_script_path(provider, stream);
    rs_stream_start *st = (rs_stream_start *)calloc(1, sizeof(*st));
    char **args = (char **)calloc(RS_SCRIPT_ARG_CAP, sizeof(char *));
    if (!st || !args) { free(st); free(args); return NULL; }

    int n = fill_common_script_args(provider, stream, args, 0, RS_SCRIPT_ARG_CAP);
    if (n < RS_SCRIPT_ARG_CAP) args[n++] = rs_script_arg("id", stream_id, false);
    int url_arg = -1;
    if (n < RS_SCRIPT_ARG_CAP) {
        url_arg = n;
        args[n++] = rs_script_arg("url", rs_json_obj_str(stream, "url", ""), false);
    }
    n = append_script_params(args, n, RS_SCRIPT_ARG_CAP, rs_json_obj_str(stream, "scriptParams", ""));

    rs_provider_source_policy(provider, &st->source_policy);
    stream_apply_key_limited_video(stream, &st->source_policy);
    st->script_timeout = (double)rs_provider_option_int(provider, "scriptTimeoutSeconds");
    st->url_arg = url_arg;
    st->script_path = rs_strdup(script);
    st->default_cdn = rs_strdup(rs_provider_option_str(provider, "defaultCdn"));
    st->args = args;
    st->argc = n;
    st->kind = rs_strdup(rs_json_obj_str(stream, "kind", "mpd"));
    st->url = rs_strdup(rs_json_obj_str(stream, "url", ""));
    st->proxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyManifest", true));
    char *raw_proxies = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyScript", true));
    st->script_proxies = script_proxy_list(raw_proxies, rs_json_obj_str(provider, "id", ""));
    free(raw_proxies);
    st->media_proxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyMedia", true));
    st->headers = effective_headers(provider, stream, "manifestHeaders");
    st->media_fetch_headers = effective_headers(provider, stream, "mediaHeaders");
    st->provider_headers = rs_provider_headers(provider);
    st->downloader = rs_strdup(effective_downloader(provider, stream));
    st->dl_params = rs_strdup(effective_downloader_params(provider, stream));
    st->rep = rs_strdup(selected_video_rep(stream));
    if (st->rep[0]) st->source_policy.video_filter[0] = 0;
    st->host = rs_strdup("");
    st->force_ipv6 = rs_json_obj_bool(provider, "forceIpv6", false);
    st->rotate_proxies = rs_json_obj_bool(provider, "rotateProxies", false);
    st->want_manifest = want_manifest;
    st->reuse_manifest = !rs_provider_option_bool(provider, "alwaysRefreshManifest");
    // The mirrors the last session manifest saved, so a start that reuses that
    // session still has them for the key retries; a fresh manifest replaces them.
    const rs_json *saved_mirrors = rs_json_obj_get(stream, "cdnUrls");
    if (saved_mirrors && rs_json_type_of(saved_mirrors) == RS_JSON_ARR) {
        rs_json_free(st->cdn_urls);
        st->cdn_urls = rs_json_clone(saved_mirrors);
    }
    st->want_cdm = want_cdm;
    st->want_pssh_hook = rs_panel_script_action_allowed(provider, stream, "pssh");
    st->want_initparse = rs_panel_script_action_allowed(provider, stream, "initparse");
    st->cdm_mode = rs_strdup(rs_json_obj_str(stream, "cdmMode", "external"));
    st->cdm_type = rs_strdup(rs_json_obj_str(stream, "cdmType", ""));
    st->cached_keys = rs_strdup(rs_json_obj_str(stream, "decryptionKeys", ""));
    st->required_kid = rs_strdup(rs_json_obj_str(stream, "requiredKid", ""));

    return st;
}

// --- Provider checks: does a provider's script work through one proxy? ---
//
// A dry run of the stream's own start (manifest action, manifest fetch, cdm
// action) with one proxy forced for the script, the manifest and the media,
// and no stored keys, so the cdm action must license through it. Nothing it
// learns is saved to the stream. Results are kept in memory by proxy id and
// provider id; the run is logged under "proxycheck:<proxy id>".

static rs_json *g_proxy_checks;  // {proxyId: {providerId: result}}
static pthread_mutex_t g_proxy_checks_mu = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    restream_server_t *server;
    rs_stream_start *st;
    char *proxy_id, *provider_id, *sid;
    rs_json *result;  // the running entry; filled in, then stored
} proxy_check_job;

static void proxy_check_store(const char *proxy_id, const char *provider_id, rs_json *result) {
    pthread_mutex_lock(&g_proxy_checks_mu);
    if (!g_proxy_checks) g_proxy_checks = rs_json_new_obj();
    if (!rs_json_obj_get(g_proxy_checks, proxy_id)) rs_json_obj_set(g_proxy_checks, proxy_id, rs_json_new_obj());
    rs_json_obj_set((rs_json *)rs_json_obj_get(g_proxy_checks, proxy_id), provider_id, result);
    pthread_mutex_unlock(&g_proxy_checks_mu);
}

// Every check of one proxy, as an array. Caller frees.
static rs_json *proxy_checks_for(const char *proxy_id) {
    rs_json *out = rs_json_new_arr();
    pthread_mutex_lock(&g_proxy_checks_mu);
    const rs_json *by_provider = g_proxy_checks ? rs_json_obj_get(g_proxy_checks, proxy_id) : NULL;
    for (size_t i = 0; by_provider && i < rs_json_obj_len(by_provider); i++)
        rs_json_arr_push(out, rs_json_clone(rs_json_obj_value_at(by_provider, i)));
    pthread_mutex_unlock(&g_proxy_checks_mu);
    return out;
}

static void proxy_check_step(rs_json *steps, const char *name, const char *state, const char *detail) {
    rs_json *step = rs_json_new_obj();
    rs_json_obj_set_str(step, "name", name);
    rs_json_obj_set_str(step, "state", state);  // ok | failed | skipped
    rs_json_obj_set_str(step, "detail", detail);
    rs_json_arr_push(steps, step);
}

static void *proxy_check_worker(void *arg) {
    proxy_check_job *job = (proxy_check_job *)arg;
    rs_stream_start *st = job->st;
    rs_json *steps = rs_json_new_arr();
    char detail[320];
    bool ok = true;
    const char *source = st->url;
    bool want_cdm = st->want_cdm;
    log_record(job->server, job->sid, "info", "proxyCheck", NULL, 0, -1,
               rs_json_obj_str(job->result, "stream", ""));

    if (st->want_manifest) {
        st->want_cdm = false;  // the worker runs only the manifest action here
        stream_start_worker(job->server, job->sid, st);
        if (st->err[0]) {
            proxy_check_step(steps, "Script", "failed", st->err);
            ok = false;
        } else {
            if (st->manifest_applied) source = st->manifest_url;
            proxy_check_step(steps, "Script", "ok", "the manifest action returned a session URL");
        }
    } else {
        proxy_check_step(steps, "Script", "skipped", st->script_path[0]
            ? "this stream does not get its URL from the manifest action"
            : "this provider has no script");
    }

    if (ok) {
        size_t len = 0;
        char *doc = source && source[0] ? stream_start_fetch(st, source, &len) : NULL;
        const char *kind = !doc ? NULL : strstr(doc, "<MPD") ? "MPD" : strstr(doc, "#EXTM3U") ? "HLS playlist" : NULL;
        if (!source || !source[0]) snprintf(detail, sizeof(detail), "the stream has no source URL");
        else if (!doc) snprintf(detail, sizeof(detail), "could not fetch the manifest through this proxy (refused, blocked or timed out)");
        else if (!kind) snprintf(detail, sizeof(detail), "it answered, but not with a manifest (%lu bytes)", (unsigned long)len);
        else snprintf(detail, sizeof(detail), "%s fetched, %lu bytes", kind, (unsigned long)len);
        ok = kind != NULL;
        proxy_check_step(steps, "Manifest", ok ? "ok" : "failed", detail);
        free(doc);
    } else {
        proxy_check_step(steps, "Manifest", "skipped", "needs the script's session URL first");
    }

    if (ok && want_cdm) {
        st->want_cdm = true;
        stream_start_resolve_all_keys(job->server, job->sid, st, source);
        int pairs = 0;
        for (const char *k = st->keys ? st->keys : ""; *k; k++) pairs += *k == ':';
        if (st->err[0]) { proxy_check_step(steps, "Keys", "failed", st->err); ok = false; }
        else if (pairs) {
            snprintf(detail, sizeof(detail), "the cdm action returned %d key(s) for the manifest's KIDs", pairs);
            proxy_check_step(steps, "Keys", "ok", detail);
        } else proxy_check_step(steps, "Keys", "skipped", "no DRM found in the manifest, so no keys are needed");
    } else {
        proxy_check_step(steps, "Keys", "skipped", !ok ? "needs the manifest first"
            : "this provider's script has no cdm action");
    }

    rs_json_obj_set_str(job->result, "state", ok ? "ok" : "failed");
    rs_json_obj_set_int(job->result, "checkedAt", (long long)time(NULL));
    rs_json_obj_set(job->result, "steps", steps);
    log_record(job->server, job->sid, ok ? "info" : "error", "proxyCheck", NULL, 0, -1,
               ok ? "the provider works through this proxy" : "the provider does not work through this proxy");
    proxy_check_store(job->proxy_id, job->provider_id, job->result);
    stream_start_free(st);
    free(job->proxy_id); free(job->provider_id); free(job->sid); free(job);
    return NULL;
}

// Starts a check of `stream_id`'s provider through the proxy with `proxy_id`.
// Returns 0, or a negative HTTP status with *err set.
static int proxy_check_start(restream_server_t *s, const char *proxy_id, const char *stream_id, const char **err) {
    rs_json *found = proxy_test_call(proxy_id, RS_PROXYTEST_URL);
    char *url = rs_strdup(rs_json_obj_str(found, "url", ""));
    rs_json_free(found);
    const rs_json *stream = rs_panel_find_stream(&s->state, stream_id);
    const rs_json *provider = stream ? provider_of(&s->state, stream) : NULL;
    if (!url[0]) { free(url); *err = "Unknown proxy."; return -404; }
    if (!provider) { free(url); *err = "Stream not found."; return -404; }
    const char *pid = rs_json_obj_str(provider, "id", "");
    pthread_mutex_lock(&g_proxy_checks_mu);
    const rs_json *prev = g_proxy_checks ? rs_json_obj_get(rs_json_obj_get(g_proxy_checks, proxy_id), pid) : NULL;
    bool busy = prev && !strcmp(rs_json_obj_str(prev, "state", ""), "running");
    pthread_mutex_unlock(&g_proxy_checks_mu);
    if (busy) { free(url); *err = "This provider is already being checked through this proxy."; return -409; }

    rs_json *pc = rs_json_clone(provider), *sc = rs_json_clone(stream);
    rs_json_obj_set_str(pc, "proxy", url);
    rs_json_obj_set_str(sc, "proxy", url);
    rs_json_obj_set_bool(sc, "proxyScript", true);
    rs_json_obj_set_bool(sc, "proxyManifest", true);
    rs_json_obj_set_bool(sc, "proxyMedia", true);
    rs_json_obj_set_str(sc, "decryptionKeys", "");
    rs_json_obj_set_str(sc, "requiredKid", "");
    free(url);
    bool want_manifest = rs_json_obj_bool(sc, "sessionManifest", false)
        && rs_panel_script_action_allowed(pc, sc, "manifest");
    rs_stream_start *st = stream_start_snapshot(pc, sc, want_manifest, stream_wants_drm_discovery(pc, sc));
    rs_json_free(pc);
    rs_json_free(sc);
    proxy_check_job *job = (proxy_check_job *)calloc(1, sizeof(*job));
    if (!st || !job) { stream_start_free(st); free(job); *err = "Out of memory."; return -500; }
    st->reuse_manifest = false;  // the check is whether a new session works through it
    st->rotate_proxies = false;
    job->server = s;
    job->st = st;
    job->proxy_id = rs_strdup(proxy_id);
    job->provider_id = rs_strdup(pid);
    char sid[64];
    snprintf(sid, sizeof(sid), "proxycheck:%s", proxy_id);
    job->sid = rs_strdup(sid);
    job->result = rs_json_new_obj();
    rs_json_obj_set_str(job->result, "providerId", pid);
    rs_json_obj_set_str(job->result, "provider", rs_json_obj_str(provider, "name", ""));
    rs_json_obj_set_str(job->result, "streamId", stream_id);
    rs_json_obj_set_str(job->result, "stream", rs_json_obj_str(stream, "name", ""));
    rs_json_obj_set_str(job->result, "state", "running");
    rs_json_obj_set_int(job->result, "startedAt", (long long)time(NULL));
    proxy_check_store(proxy_id, pid, rs_json_clone(job->result));
    pthread_t tid;
    if (pthread_create(&tid, NULL, proxy_check_worker, job) != 0) {
        rs_json_obj_set_str(job->result, "state", "failed");
        proxy_check_store(proxy_id, pid, job->result);
        stream_start_free(st);
        free(job->proxy_id); free(job->provider_id); free(job->sid); free(job);
        *err = "Could not start the check.";
        return -500;
    }
    pthread_detach(tid);
    return 0;
}

// Preserve CDN order and skip duplicate/invalid entries. A variant is rebased
// only when its path is relative to a known manifest directory; an unrelated
// absolute URL cannot safely be mapped to a different rendition.
static void source_add(rs_json *roots, const char *url) {
    if (!url_is_http(url)) return;
    for (size_t i = 0; i < rs_json_arr_len(roots); i++)
        if (!strcmp(url, rs_json_as_str(rs_json_arr_at(roots, i), ""))) return;
    rs_json_arr_push(roots, rs_json_new_str(url));
}

static rs_json *source_roots(const char *primary, const rs_json *mirrors) {
    rs_json *roots = rs_json_new_arr();
    source_add(roots, primary);
    for (size_t i = 0; i < rs_json_arr_len(mirrors); i++)
        source_add(roots, rs_json_as_str(rs_json_arr_at(mirrors, i), ""));
    return roots;
}

static void pending_source_context(restream_server_t *server, rs_pending_job *pf,
                                    const rs_json *stream, const rs_json *mirrors,
                                    bool variant) {
    const char *base = stream ? stream_source_target(stream) : pf->url;
    pf->source_base = rs_strdup(base);
    pf->source_status = rs_strdup(rs_json_obj_str(stream, "status", "stopped"));
    pf->source_roots = source_roots(base, mirrors ? mirrors : rs_json_obj_get(stream, "cdnUrls"));
    const rs_json *cdn_headers = rs_json_obj_get(stream, "cdnHeaders");
    pf->source_headers = cdn_headers ? rs_json_clone(cdn_headers) : rs_json_new_obj();
    pf->source_generic_headers = rs_provider_headers(provider_of(&server->state, stream));
    pf->source_default_headers = rs_strdup(pf->headers ? pf->headers : "");
    pf->source_default_media_headers = rs_strdup(pf->media_headers ? pf->media_headers : "");
    pf->source_token = (unsigned long long)rs_json_obj_int(
        rs_json_obj_get(server->provider_timers, pf->stream_id), "startToken", 0);
    if (!variant) pf->source_relative = rs_strdup("");
    else for (size_t i = 0; i < rs_json_arr_len(pf->source_roots); i++) {
        const char *root = rs_json_as_str(rs_json_arr_at(pf->source_roots, i), "");
        if (!strcmp(root, pf->url)) {
            pf->source_relative = rs_strdup(""); pf->source_header_root = rs_strdup(root); break;
        }
        char *dir = rs_url_resolve(root, ".");
        if (dir && !strncmp(pf->url, dir, strlen(dir))) {
            pf->source_relative = rs_strdup(pf->url + strlen(dir));
            pf->source_header_root = rs_strdup(root);
            free(dir); break;
        }
        free(dir);
    }
}

static void pending_source_clear_result(rs_pending_job *pf) {
    free(pf->body); pf->body = NULL; pf->body_len = 0;
    free(pf->content_type); pf->content_type = NULL;
    free(pf->content_range); pf->content_range = NULL;
    pf->status = 0; pf->err[0] = 0; pf->rc = -1;
}

static bool pending_source_try(rs_pending_job *pf, const char *url, const char *root) {
    pending_source_clear_result(pf);
    char *header_root = rs_strdup(root ? root : "");
    free(pf->source_header_root); pf->source_header_root = header_root;
    const rs_json *h = rs_json_obj_get(pf->source_headers, header_root);
    const char *mh = rs_json_obj_str(h, "manifestHeaders", NULL);
    const char *dh = rs_json_obj_str(h, "mediaHeaders", NULL);
    free(pf->headers);
    pf->headers = mh ? join_header_text(pf->source_generic_headers, mh) : rs_strdup(pf->source_default_headers);
    free(pf->media_headers);
    pf->media_headers = dh ? join_header_text(pf->source_generic_headers, dh) : rs_strdup(pf->source_default_media_headers);
    char *target = rs_strdup(url);
    free(pf->url); pf->url = target;
    if (pf->kind == RS_PENDING_PROBE) {
        pf->body = g_probe_handler(pf->url, pf->proxy, pf->headers,
                                   pf->force_ipv6, pf->rotate_proxies,
                                   pf->err, sizeof(pf->err), &pf->source_policy);
        pf->rc = pf->body ? 0 : -1;
    } else {
        char *effective = NULL;
        pf->rc = g_fetch_handler(pf->url, pf->proxy, pf->headers, pf->range,
                                 pf->downloader, pf->downloader_params,
                                 pf->force_ipv6, pf->rotate_proxies,
                                 &pf->body, &pf->body_len, &pf->status,
                                 &pf->content_type, &pf->content_range, &effective,
                                 pf->err, sizeof(pf->err), 30000, NULL, NULL, &pf->source_policy);
        if (!pf->rc && effective && effective[0]) { free(pf->url); pf->url = effective; }
        else free(effective);
        if (!pf->rc && (!pf->body || !strstr(pf->body, "#EXTM3U"))) {
            pf->rc = -1;
            snprintf(pf->err, sizeof(pf->err), "Source did not return an HLS playlist.");
        }
    }
    if (pf->rc && pf->stream_id)
        log_record(pf->server, pf->stream_id, "error", "manifestFetch", pf->url,
                   pf->status, -1, pf->err[0] ? pf->err : "Manifest fetch failed.");
    return pf->rc == 0;
}

static void pending_source_fetch(rs_pending_job *pf) {
    if (pf->start) {
        // This second worker round is dispatched only after every old CDN
        // failed and the poll thread claimed the stream's refresh cooldown.
        stream_start_worker(pf->server, pf->stream_id, pf->start);
        if (pf->start->err[0]) {
            pending_source_clear_result(pf);
            snprintf(pf->err, sizeof(pf->err), "%s", pf->start->err);
            return;
        }
        rs_json_free(pf->source_roots);
        pf->source_roots = source_roots(pf->start->manifest_url, pf->start->cdn_urls);
        rs_json_free(pf->source_headers); pf->source_headers = rs_json_clone(pf->start->cdn_headers);
        free(pf->source_default_headers); pf->source_default_headers = rs_strdup(pf->start->headers);
        free(pf->source_default_media_headers); pf->source_default_media_headers = rs_strdup(pf->start->media_fetch_headers);
        if (pf->start->keys && pf->start->keys[0]) {
            free(pf->decryption_keys); pf->decryption_keys = rs_strdup(pf->start->keys);
        }
    }
    // Start with the requested variant, which may have come from a mirror or
    // redirect. Subsequent candidates keep the same relative rendition path.
    char *requested = rs_strdup(pf->url);
    if (!pf->start && pending_source_try(pf, requested,
            pf->source_header_root ? pf->source_header_root : pf->source_base)) { free(requested); return; }
    if (pf->source_relative) for (size_t i = 0; i < rs_json_arr_len(pf->source_roots); i++) {
        const char *root = rs_json_as_str(rs_json_arr_at(pf->source_roots, i), "");
        char *url = pf->source_relative[0] ? rs_url_resolve(root, pf->source_relative) : rs_strdup(root);
        if (!url || (!pf->start && !strcmp(url, requested))) { free(url); continue; }
        if (pf->stream_id)
            log_recordf(pf->server, pf->stream_id, "info", "cdnFallback", url, 0, -1,
                        "trying %smanifest source %zu of %zu", pf->start ? "refreshed " : "",
                        i + 1, rs_json_arr_len(pf->source_roots));
        bool ok = pending_source_try(pf, url, root);
        free(url);
        if (ok) break;
    }
    free(requested);
}

static void *pending_job_worker(void *arg) {
    rs_pending_job *pf = (rs_pending_job *)arg;
    restream_server_t *server = pf->server;
    restream_log_set_stream(pf->stream_id);

    switch (pf->kind) {
    case RS_PENDING_BUFFER: {
        // Keep the initial player request open while FFmpeg warms up. VLC and
        // ffplay can stop on an immediate 503 instead of retrying the playlist.
        uint64_t deadline = mg_millis() + 20000;
        while (mg_millis() < deadline) {
            pthread_mutex_lock(&server->pending_mu);
            bool cancelled = pf->cancelled;
            pthread_mutex_unlock(&server->pending_mu);
            if (cancelled) break;
            pf->body = (char *)read_file(pf->url, &pf->body_len);
            if (!pf->body && pf->source_base) {
                pf->body = (char *)read_file(pf->source_base, &pf->body_len);
                if (pf->body) { free(pf->url); pf->url = rs_strdup(pf->source_base); }
            }
            if (pf->body) break;
            rs_proc_sleep_ms(50);
        }
        break;
    }
    case RS_PENDING_PLAYLIST:
    case RS_PENDING_ITEM: {
        if (pf->kind == RS_PENDING_PLAYLIST) pending_source_fetch(pf);
        else {
            char *effective = NULL;
            double fetch_started = now_ms();
            pf->rc = g_fetch_handler(pf->url, pf->proxy, pf->headers, pf->range,
                                     pf->downloader, pf->downloader_params,
                                     pf->force_ipv6, pf->rotate_proxies,
                                     &pf->body, &pf->body_len, &pf->status,
                                     &pf->content_type, &pf->content_range, &effective,
                                     pf->err, sizeof(pf->err), 30000, NULL, NULL, &pf->source_policy);
            pf->fetch_seconds = (now_ms() - fetch_started) / 1000.0;
            if (pf->rc == 0 && effective && effective[0]) { free(pf->url); pf->url = effective; }
            else free(effective);
        }
        if (pf->kind == RS_PENDING_PLAYLIST && pf->rc == 0 && pf->body
            && pf->decryption_keys && pf->decryption_keys[0]
            && !rs_m3u8_is_master(pf->body)) {
            rs_drm_challenge playlist_drm = rs_cdm_challenge_from_hls(pf->body);
            if (playlist_drm.kids_count == 0) {
                char *init_url = hls_init_url(pf->url, pf->body);
                if (init_url) {
                    char *init_body = NULL;
                    size_t init_len = 0;
                    long init_status = 0;
                    char init_err[128] = {0};
                    int init_rc = g_fetch_handler(init_url, pf->media_proxy, pf->media_headers,
                                                  NULL, pf->downloader, pf->downloader_params,
                                                  pf->force_ipv6, pf->rotate_proxies,
                                                  &init_body, &init_len, &init_status,
                                                  NULL, NULL, NULL, init_err, sizeof(init_err),
                                                  20000, NULL, NULL, &pf->source_policy);
                    if (init_rc == 0 && init_status >= 200 && init_status < 300 && init_body) {
                        rs_cdm_challenge_add_from_init(&playlist_drm,
                                                       (const uint8_t *)init_body, init_len);
                        if (playlist_drm.kids_count == 1) {
                            pf->cenc_kid = rs_strdup(playlist_drm.kids[0]);
                            log_recordf(server, pf->stream_id, "info", "cdm", init_url,
                                        init_status, (long long)init_len,
                                        "selected HLS KID %s from the init segment",
                                        playlist_drm.kids[0]);
                        }
                    }
                    free(init_body);
                    free(init_url);
                }
            }
            rs_drm_challenge_free(&playlist_drm);
        }
        break;
    }
    case RS_PENDING_LOGO:
        // The cache itself isn't thread-safe (a plain cJSON tree, no locking —
        // see logo.c), and lazily creates server->logo_cache on first use, so
        // the whole lookup — cache hit or fetch-then-cache-write miss — runs
        // under logo_mu. That only serialises concurrent logo lookups against
        // each other; the poll thread is still free the whole time.
        pthread_mutex_lock(&server->logo_mu);
        if (!server->logo_cache) server->logo_cache = rs_logo_cache_create("logos.json");
        pf->body = rs_logo_lookup(server->logo_cache, pf->url, logo_fetch_wrapper, NULL);
        pthread_mutex_unlock(&server->logo_mu);
        pf->rc = pf->body ? 0 : -1;
        break;
    case RS_PENDING_PROBE:
        pending_source_fetch(pf);
        break;
    case RS_PENDING_SCRIPT: {
        // Every proxy line in turn while the run fails because of its proxy —
        // a refused login (407), a full plan, a dead tunnel — the same rule a
        // stream start's script steps follow. Without it a provider whose
        // first proxy stopped working could not load events at all, even
        // with a working proxy right behind it.
        char *lines[16];
        size_t nlines = 0;
        char *list = pf->script_proxies ? rs_strdup(pf->script_proxies) : NULL;
        for (char *tok = list; tok && *tok && nlines < 16;) {
            char *end = tok + strcspn(tok, "\r\n");
            char *rest = *end ? end + 1 : end;
            *end = '\0';
            if (*tok) lines[nlines++] = tok;
            tok = rest;
        }
        int proxy_arg = -1;
        for (int i = 0; i < pf->script_argc; i++)
            if (pf->script_args[i] && !strncmp(pf->script_args[i], "proxy=", 6)) { proxy_arg = i; break; }
        size_t current = 0;
        for (;;) {
            pf->rc = rs_script_run_stream(pf->script_path, (const char **)pf->script_args, pf->script_argc,
                                          pf->script_timeout, &pf->script_stdout, &pf->script_stderr,
                                          script_output_chunk, pf);
            script_log_pending_line(pf, false);
            script_log_pending_line(pf, true);
            bool imports = script_action_imports(pf->script_action);
            if (pf->rc == 0 && imports) {
                pf->script_import = parse_script_document(pf->script_stdout);
                if (pf->script_import) pf->script_logos = resolve_import_logos(server, pf);
            }
            // A script can catch the proxy error and still exit 0 with
            // nothing to import; judge an import by its document.
            bool produced = pf->rc == 0 && (!imports || pf->script_import);
            const char *said = pf->script_stderr && pf->script_stderr[0] ? pf->script_stderr : pf->script_stdout;
            if (produced || proxy_arg < 0 || current + 1 >= nlines || !script_said_proxy_refused(said)) break;
            current++;
            char *value = script_proxy_value(lines[current]);
            char *arg = value ? rs_script_arg("proxy", value, false) : NULL;
            if (!arg) { free(value); break; }
            const char *at = strrchr(value, '@');
            log_recordf(server, pf->stream_id, "info", "scriptProxy", NULL, 0, -1,
                        "%s failed through its proxy — retrying through %s",
                        pf->script_action ? pf->script_action : "script", at ? at + 1 : value);
            free(value);
            free(pf->script_args[proxy_arg]);
            pf->script_args[proxy_arg] = arg;
            if (pf->script_stdout) { rs_free(pf->script_stdout); pf->script_stdout = NULL; }
            if (pf->script_stderr) { rs_free(pf->script_stderr); pf->script_stderr = NULL; }
            if (pf->script_import) { rs_json_free(pf->script_import); pf->script_import = NULL; }
            if (pf->script_logos) { rs_json_free(pf->script_logos); pf->script_logos = NULL; }
        }
        if (pf->rc == 0 && proxy_arg >= 0 && current < nlines) pf->script_proxy_used = rs_strdup(lines[current]);
        free(list);
        break;
    }
    case RS_PENDING_STREAM_START:
        stream_start_worker(server, pf->stream_id, pf->start);
        break;
    case RS_PENDING_KEY_ROTATION:
        // Only the key step: the session manifest is the running one.
        stream_start_resolve_all_keys(server, pf->stream_id, pf->start, pf->start->url);
        break;
    case RS_PENDING_MANIFEST_REFRESH:
        // Only the manifest step, always run: the saved URL is the one that
        // just failed, so probing it again would only cost a round trip.
        stream_start_worker(server, pf->stream_id, pf->start);
        break;
    }

    pthread_mutex_lock(&server->pending_mu);
    pf->done = true;

    // Keep pf linked until the poll thread consumes it. Session recovery must
    // survive a lost client so its fresh URLs can still be saved. Other jobs
    // without a reply destination can be dropped. The lock deliberately
    // covers mg_wakeup(): MG_EV_CLOSE and shutdown cannot free pf while the
    // worker is still handing its pointer to mongoose.
    bool drop = pf->cancelled;
    if (!drop && pf->conn_id && !mg_wakeup(&server->mgr, pf->conn_id, &pf, sizeof(pf))) {
        if (pending_job_is_source_recovery(pf)) pf->conn_id = 0;
        else drop = true;
    }
    if (server->pending_workers > 0) server->pending_workers--;
    if (drop) pending_job_unlink_locked(server, pf);
    pthread_cond_broadcast(&server->pending_cv);
    pthread_mutex_unlock(&server->pending_mu);

    if (drop) {
        pending_job_free(pf);
    }
    return NULL;
}

// One persistent pass-through worker: runs queued jobs through the ordinary
// pending_job_worker (which does all of a job's accounting and hand-back) on
// this same thread, so its libcurl handle — and the proxy/origin connections
// it holds open — survive from one request to the next.
static void *fetch_pool_thread(void *arg) {
    restream_server_t *server = (restream_server_t *)arg;
    for (;;) {
        pthread_mutex_lock(&server->fetch_mu);
        server->fetch_idle++;
        while (!server->fetch_head && !server->fetch_stop)
            pthread_cond_wait(&server->fetch_cv, &server->fetch_mu);
        server->fetch_idle--;
        rs_pending_job *pf = server->fetch_head;
        if (!pf) { pthread_mutex_unlock(&server->fetch_mu); break; }  // stopping, queue drained
        server->fetch_head = pf->fetch_next;
        if (!server->fetch_head) server->fetch_tail = NULL;
        server->fetch_queued--;
        pthread_mutex_unlock(&server->fetch_mu);
        pf->fetch_next = NULL;
        pending_job_worker(pf);
    }
    return NULL;
}

// Queues `pf` for a pooled worker when one is free or can be started. Returns
// false when all RS_FETCH_POOL threads are busy: the caller then spawns a
// one-off thread as before, so a burst never waits behind slow fetches — it
// just loses connection reuse for the overflow.
static bool fetch_pool_take(restream_server_t *server, rs_pending_job *pf) {
    pthread_mutex_lock(&server->fetch_mu);
    bool ok = false;
    if (!server->fetch_stop) {
        if (server->fetch_idle > server->fetch_queued) {
            ok = true;
        } else if (server->fetch_threads_n < RS_FETCH_POOL &&
                   pthread_create(&server->fetch_threads[server->fetch_threads_n], NULL,
                                  fetch_pool_thread, server) == 0) {
            server->fetch_threads_n++;
            ok = true;
        }
    }
    if (ok) {
        pf->fetch_next = NULL;
        if (server->fetch_tail) server->fetch_tail->fetch_next = pf;
        else server->fetch_head = pf;
        server->fetch_tail = pf;
        server->fetch_queued++;
        pthread_cond_signal(&server->fetch_cv);
    }
    pthread_mutex_unlock(&server->fetch_mu);
    return ok;
}

static void fetch_pool_stop(restream_server_t *server) {
    pthread_mutex_lock(&server->fetch_mu);
    server->fetch_stop = true;
    pthread_cond_broadcast(&server->fetch_cv);
    pthread_mutex_unlock(&server->fetch_mu);
    for (int i = 0; i < server->fetch_threads_n; i++) pthread_join(server->fetch_threads[i], NULL);
    server->fetch_threads_n = 0;
}

// Hands `pf` off to a worker thread. On success pf stays in pending_head until
// the event loop builds the reply, the client closes, or shutdown drops it. On
// failure the caller must free it. Fills pf->server/conn_id, so callers only
// need everything else set.
static bool pending_job_dispatch(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf) {
    // Without a working wakeup pipe a worker could still fetch, but could never
    // hand the result back — the connection would hang forever instead of
    // erroring. Fail the dispatch up front so callers reply with a clean 500.
    if (!server->wakeup_ok) return false;
    pf->server = server;
    pf->conn_id = c ? c->id : 0;
    pthread_mutex_lock(&server->pending_mu);
    pf->next = server->pending_head;
    pf->cancelled = false;
    pf->done = false;
    server->pending_head = pf;
    server->pending_workers++;
    pthread_mutex_unlock(&server->pending_mu);

    if ((pf->kind == RS_PENDING_PLAYLIST || pf->kind == RS_PENDING_ITEM) && fetch_pool_take(server, pf))
        return true;
    pthread_t tid;
    if (pthread_create(&tid, NULL, pending_job_worker, pf) != 0) {
        pthread_mutex_lock(&server->pending_mu);
        pending_job_unlink_locked(server, pf);
        if (server->pending_workers > 0) server->pending_workers--;
        pthread_cond_broadcast(&server->pending_cv);
        pthread_mutex_unlock(&server->pending_mu);
        return false;
    }
    pthread_detach(tid);
    return true;
}

// Looks up a channel logo — see the "async jobs" section above and
// pending_job_finish_logo. Always replies to `c`.
static void dispatch_logo_lookup(restream_server_t *server, struct mg_connection *c, const char *name) {
    rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
    if (!pf) { reply_error(c, 500, "Out of memory."); return; }
    pf->kind = RS_PENDING_LOGO;
    pf->url = rs_strdup(name);  // reused as the lookup key — see the struct's field comments
    if (!pending_job_dispatch(server, c, pf)) {
        pending_job_free(pf);
        reply_error(c, 500, "Could not start the logo lookup.");
    }
}

// Source auto-detect — see the "async jobs" section above and
// pending_job_finish_probe. Takes ownership of url/proxy/headers. Always
// replies to `c`.
static void dispatch_probe(restream_server_t *server, struct mg_connection *c,
                           char *url, char *proxy, char *headers,
                           bool force_ipv6, bool rotate_proxies, const rs_json *provider,
                           const rs_json *stream, const rs_json *mirrors) {
    rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
    if (!pf) {
        free(url); free(proxy); free(headers);
        reply_error(c, 500, "Out of memory.");
        return;
    }
    pf->kind = RS_PENDING_PROBE;
    if (stream) pf->stream_id = rs_strdup(rs_json_obj_str(stream, "id", ""));
    rs_provider_source_policy(provider, &pf->source_policy);
    pf->url = url;
    pf->proxy = proxy;
    pf->headers = headers;  // pf owns all three now
    pf->force_ipv6 = force_ipv6;
    pf->rotate_proxies = rotate_proxies;
    pending_source_context(server, pf, stream, mirrors, false);
    if (!pending_job_dispatch(server, c, pf)) {
        pending_job_free(pf);
        reply_error(c, 500, "Could not start the probe.");
    }
}

// Runs a provider script action — see the "async jobs" section above and
// pending_job_finish_script. Takes ownership of args (each element and the
// array itself). Always replies to `c`.
static void dispatch_script_action(restream_server_t *server, struct mg_connection *c,
                                   const char *sid, const char *action, const char *script_path,
                                   char **args, int argc, double timeout, char *proxies) {
    rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
    if (!pf) {
        for (int i = 0; i < argc; i++) free(args[i]);
        free(args);
        free(proxies);
        reply_error(c, 500, "Out of memory.");
        return;
    }
    pf->kind = RS_PENDING_SCRIPT;
    pf->stream_id = rs_strdup(sid);
    pf->script_action = rs_strdup(action);
    pf->script_path = rs_strdup(script_path);
    pf->script_args = args;  // pf owns it now
    pf->script_argc = argc;
    pf->script_proxies = proxies;  // and this
    pf->script_timeout = timeout;
    if (!pending_job_dispatch(server, c, pf)) {
        pending_job_free(pf);
        reply_error(c, 500, "Could not start the script.");
    }
}

static void pending_job_cancel(restream_server_t *s, unsigned long conn_id) {
    rs_pending_job *to_free = NULL;
    pthread_mutex_lock(&s->pending_mu);
    rs_pending_job **link = &s->pending_head;
    while (*link) {
        rs_pending_job *pf = *link;
        if (pf->conn_id != conn_id) {
            link = &pf->next;
            continue;
        }
        if (pending_job_is_source_recovery(pf)) {
            // A player may time out before the script/fresh fetch completes.
            // Detach the reply, retaining the job for provider_maintenance to
            // apply on the poll thread with the usual stale-state checks.
            pf->conn_id = 0;
            link = &pf->next;
            continue;
        }
        pf->cancelled = true;
        if (pf->done) {
            *link = pf->next;
            pf->next = to_free;
            to_free = pf;
            continue;
        }
        link = &pf->next;
    }
    if (to_free) pthread_cond_broadcast(&s->pending_cv);
    pthread_mutex_unlock(&s->pending_mu);
    pending_job_free_list(to_free);
}

// Blocks until every worker has made its final access to server/mgr, then drops
// any completions the event loop did not consume. Bounded by libcurl's own
// connect/transfer timeouts (net.c) or the script runner's 30s timeout
// (script.c), so this cannot hang forever even against an origin or script that
// never returns. Must run before mg_mgr_free and before pending_mu/pending_cv
// are destroyed.
static void pending_job_wait_idle(restream_server_t *s) {
    rs_pending_job *to_free = NULL;
    pthread_mutex_lock(&s->pending_mu);
    for (rs_pending_job *pf = s->pending_head; pf; pf = pf->next) pf->cancelled = true;
    while (s->pending_workers != 0 || s->ffmpeg_install_running)
        pthread_cond_wait(&s->pending_cv, &s->pending_mu);
    to_free = s->pending_head;
    s->pending_head = NULL;
    pthread_mutex_unlock(&s->pending_mu);
    pending_job_free_list(to_free);
}

static void pending_job_finish_playlist(struct mg_connection *c, rs_pending_job *pf) {
    if (pf->rc != 0) {
        reply_error(c, 502, pf->err[0] ? pf->err : "Could not fetch the playlist.");
        return;
    }
    bool has_clear_keys = pf->decryption_keys && pf->decryption_keys[0] != '\0';
    rs_drm_challenge drm = {0};
    if (has_clear_keys) drm = rs_cdm_challenge_from_hls(pf->body);
    const char *playlist_kid = drm.kids_count ? drm.kids[0] : pf->cenc_kid;
    bool advertises_cenc = playlist_kid || drm.pssh_all_count > 0
        || drm.pssh_widevine || drm.pssh_playready
        || strstr(pf->body, "urn:uuid:edef8ba9-79d6-4ace-a3c8-27dcd51d21ed")
        || strstr(pf->body, "urn:uuid:9a04f079-9840-4286-ab92-e65be0885f95")
        || strstr(pf->body, "METHOD=SAMPLE-AES-CTR");
    bool decrypts_cenc = has_clear_keys && advertises_cenc;
    playlist_route_ctx ctx = {pf->stream_id, pf->playback_key_str, decrypts_cenc, playlist_kid,
        rs_json_obj_get(pf->source_headers, pf->source_header_root) ? pf->source_header_root : NULL};
    bool server_decrypts_hls = decrypts_cenc || (pf->hls_key && pf->hls_key[0] != '\0');
    char *rewritten;
    if (rs_m3u8_is_master(pf->body)) {
        // The provider's "Default video" rules cap which variants a player may
        // pick (height<=720 and the like); with no rule this is a no-op.
        char *limited = rs_m3u8_filter_master_video(pf->body, pf->source_policy.video_filter,
                                                    pf->source_policy.single_video);
        rewritten = rs_m3u8_rewrite_master(limited ? limited : pf->body, pf->url, server_decrypts_hls,
                                           master_transform, &ctx);
        rs_free(limited);
    } else {
        // With a configured clear key the server decrypts each segment. Strip
        // EXT-X-KEY so the player does not decrypt the clear bytes a second
        // time; drop_key also passes the media sequence used as the implicit IV.
        rewritten = rs_m3u8_rewrite(pf->body, pf->url, server_decrypts_hls,
                                    media_transform, &ctx);
        if (rewritten) {
            char *annotated = playlist_tag_durations(rewritten);
            if (annotated) { rs_free(rewritten); rewritten = annotated; }
        }
    }
    rs_drm_challenge_free(&drm);
    if (!rewritten) { reply_error(c, 500, "Out of memory rewriting the playlist."); return; }
    mg_http_reply(c, 200, RS_CORS_HEADERS "Content-Type: application/vnd.apple.mpegurl; charset=utf-8\r\n"
                          "Cache-Control: no-store\r\n", "%s", rewritten);
    rs_free(rewritten);
}

// --- shared pass-through segments ---------------------------------------------
//
// Every viewer of a pass-through stream used to fetch every segment itself, so
// ten viewers cost ten upstream downloads of the same bytes through the proxy.
// Now the first request for a segment starts one fetch; requests for it while
// that fetch runs wait on it; requests after it completes are answered from
// memory. Only the raw upstream bytes are shared — each viewer's reply is still
// built (decrypted, counted, logged) by pending_job_finish_item as before.
//
// Bounded: an entry is dropped RS_SEG_CACHE_TTL seconds after its fetch
// completes, and completed entries are evicted oldest-first past
// RS_SEG_CACHE_MAX_BYTES. In-flight entries hold no body. Everything is freed
// at shutdown. Poll thread only — no locking.

#define RS_SEG_CACHE_TTL 60.0
#define RS_SEG_CACHE_MAX_BYTES ((size_t)256 * 1024 * 1024)

typedef struct rs_seg_entry {
    struct rs_seg_entry *next;  // newest first
    char *key;
    bool done;
    double done_at;             // seconds, now_ms()/1000
    char *body;
    size_t body_len;
    long status;
    char *content_type;
    char *url;                  // effective upstream URL
    rs_pending_job *waiters;    // linked through fetch_next
} rs_seg_entry;

static void seg_entry_free(restream_server_t *server, rs_seg_entry *e) {
    if (e->done) server->seg_cache_bytes -= e->body_len;
    while (e->waiters) {
        rs_pending_job *w = e->waiters;
        e->waiters = w->fetch_next;
        pending_job_free(w);
    }
    free(e->key); free(e->body); free(e->content_type); free(e->url);
    free(e);
}

static rs_seg_entry *seg_cache_find(restream_server_t *server, const char *key) {
    for (rs_seg_entry *e = server->seg_cache; e; e = e->next)
        if (strcmp(e->key, key) == 0) return e;
    return NULL;
}

static void seg_cache_unlink(restream_server_t *server, rs_seg_entry *target) {
    for (rs_seg_entry **link = &server->seg_cache; *link; link = &(*link)->next)
        if (*link == target) { *link = target->next; return; }
}

// Expired entries always go; then the oldest completed ones until the cache is
// back under its byte cap. `everything` empties it (shutdown).
static void seg_cache_evict(restream_server_t *server, bool everything) {
    double now = now_ms() / 1000.0;
    for (rs_seg_entry **link = &server->seg_cache; *link;) {
        rs_seg_entry *e = *link;
        if (everything || (e->done && now - e->done_at > RS_SEG_CACHE_TTL)) {
            *link = e->next;
            seg_entry_free(server, e);
        } else link = &e->next;
    }
    while (server->seg_cache_bytes > RS_SEG_CACHE_MAX_BYTES) {
        rs_seg_entry *oldest = NULL;
        for (rs_seg_entry *e = server->seg_cache; e; e = e->next)
            if (e->done) oldest = e;  // list is newest first: the last done one is oldest
        if (!oldest) break;
        seg_cache_unlink(server, oldest);
        seg_entry_free(server, oldest);
    }
}

// A viewer connection still worth answering (not already closing).
static struct mg_connection *open_conn_by_id(restream_server_t *server, unsigned long id) {
    for (struct mg_connection *c = server->mgr.conns; c; c = c->next)
        if (c->id == id && !c->is_closing) return c;
    return NULL;
}

// Gives a viewer's job the shared result, as if its own fetch had returned it.
static bool seg_result_into(rs_pending_job *w, const rs_seg_entry *e) {
    char *body = (char *)malloc(e->body_len ? e->body_len : 1);
    if (!body) return false;
    if (e->body_len) memcpy(body, e->body, e->body_len);
    free(w->body); w->body = body; w->body_len = e->body_len;
    free(w->content_type); w->content_type = e->content_type ? rs_strdup(e->content_type) : NULL;
    if (e->url) { free(w->url); w->url = rs_strdup(e->url); }
    w->status = e->status;
    w->rc = 0;
    w->from_cache = true;
    return true;
}

static void seg_cache_finish_waiter(restream_server_t *server, rs_pending_job *w) {
    struct mg_connection *c = open_conn_by_id(server, w->conn_id);
    if (c) pending_job_finish_item(server, c, w);
    pending_job_free(w);
}

// Answers `pf` from the cache, queues it behind an in-flight fetch, or starts
// that fetch. Returns false only when the shared fetch could not be started;
// the caller then fetches for this viewer alone, exactly as before.
static bool seg_cache_serve(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf) {
    if (!server->c || !server->wakeup_ok) return false;
    rs_buf kb = RS_BUF_INIT;
    rs_buf_appendf(&kb, "%s\n%d%d\n%s", pf->stream_id, pf->is_map, pf->is_key, pf->url);
    char *key = rs_buf_take(&kb);
    if (!key) return false;
    seg_cache_evict(server, false);
    pf->server = server;
    pf->conn_id = c->id;

    rs_seg_entry *e = seg_cache_find(server, key);
    if (e && e->done) {
        free(key);
        if (!seg_result_into(pf, e)) return false;
        pending_job_finish_item(server, c, pf);
        pending_job_free(pf);
        return true;
    }
    if (e) {
        free(key);
        pf->fetch_next = e->waiters;  // order doesn't matter: all are answered together
        e->waiters = pf;
        return true;
    }

    rs_pending_job *fetch = (rs_pending_job *)calloc(1, sizeof(*fetch));
    e = (rs_seg_entry *)calloc(1, sizeof(*e));
    if (!fetch || !e) { free(fetch); free(e); free(key); return false; }
    fetch->kind = RS_PENDING_ITEM;
    fetch->stream_id = rs_strdup(pf->stream_id);
    fetch->url = rs_strdup(pf->url);
    fetch->proxy = pf->proxy ? rs_strdup(pf->proxy) : NULL;
    fetch->headers = pf->headers ? rs_strdup(pf->headers) : NULL;
    fetch->downloader = pf->downloader ? rs_strdup(pf->downloader) : NULL;
    fetch->downloader_params = pf->downloader_params ? rs_strdup(pf->downloader_params) : NULL;
    fetch->force_ipv6 = pf->force_ipv6;
    fetch->rotate_proxies = pf->rotate_proxies;
    fetch->source_policy = pf->source_policy;
    fetch->is_map = pf->is_map;
    fetch->is_key = pf->is_key;
    fetch->media_seconds = pf->media_seconds;
    fetch->shared_key = rs_strdup(key);
    e->key = key;
    e->waiters = pf;
    pf->fetch_next = NULL;
    e->next = server->seg_cache;
    server->seg_cache = e;
    if (!fetch->stream_id || !fetch->url || !fetch->shared_key ||
        !pending_job_dispatch(server, server->c, fetch)) {
        e->waiters = NULL;  // pf goes back to the caller
        seg_cache_unlink(server, e);
        seg_entry_free(server, e);
        pending_job_free(fetch);
        return false;
    }
    return true;
}

// The shared fetch finished (poll thread): keep the bytes and answer everyone
// waiting. A failed fetch is not cached — each waiter gets the error, and the
// next request for that segment tries again.
static void seg_cache_complete(restream_server_t *server, rs_pending_job *fetch) {
    rs_seg_entry *e = seg_cache_find(server, fetch->shared_key);
    if (!e) return;  // cannot happen: in-flight entries are never evicted
    bool ok = fetch->rc == 0 && fetch->body && (fetch->status == 0 || (fetch->status >= 200 && fetch->status < 300));
    rs_pending_job *waiters = e->waiters;
    e->waiters = NULL;
    if (ok) {
        // Counted once, here — not once per viewer — and before the fields
        // below move out of `fetch`.
        rs_metrics_record_input(server->metrics, fetch->stream_id, (long long)fetch->body_len);
        record_delivery_speed(server, fetch);
        e->done = true;
        e->done_at = now_ms() / 1000.0;
        e->body = fetch->body; fetch->body = NULL;
        e->body_len = fetch->body_len;
        e->content_type = fetch->content_type; fetch->content_type = NULL;
        e->url = fetch->url; fetch->url = NULL;
        e->status = fetch->status;
        server->seg_cache_bytes += e->body_len;
    } else {
        log_record(server, fetch->stream_id, "error", fetch->is_map ? "downloadInit" : "downloadSegment",
                   fetch->url, 0, -1, fetch->err[0] ? fetch->err : "fetch failed");
        seg_cache_unlink(server, e);
    }
    while (waiters) {
        rs_pending_job *w = waiters;
        waiters = w->fetch_next;
        w->fetch_next = NULL;
        if (!ok || !seg_result_into(w, e)) {
            struct mg_connection *c = open_conn_by_id(server, w->conn_id);
            if (c) reply_error(c, 502, fetch->err[0] ? fetch->err : "Segment fetch failed.");
            pending_job_free(w);
            continue;
        }
        seg_cache_finish_waiter(server, w);
    }
    if (!ok) seg_entry_free(server, e);
    else seg_cache_evict(server, false);
}

// Folds one fetched segment into its rendition's delivery speed: seconds of
// media per second spent fetching it. Keyed by the segment's upstream
// directory, because audio and video arrive from different playlists and the
// player stalls on whichever is slower — averaging them would hide it.
static void record_delivery_speed(restream_server_t *server, const rs_pending_job *pf) {
    if (pf->media_seconds <= 0 || pf->fetch_seconds <= 0 || pf->is_map || pf->is_key) return;
    if (!server->speed && !(server->speed = rs_json_new_obj())) return;
    rs_json *per_stream = (rs_json *)rs_json_obj_get(server->speed, pf->stream_id);
    if (!per_stream) {
        rs_json_obj_set(server->speed, pf->stream_id, rs_json_new_obj());
        per_stream = (rs_json *)rs_json_obj_get(server->speed, pf->stream_id);
        if (!per_stream) return;
    }
    char dir[512];
    const char *q = strchr(pf->url, '?');
    size_t len = q ? (size_t)(q - pf->url) : strlen(pf->url);
    while (len > 0 && pf->url[len - 1] != '/') len--;
    snprintf(dir, sizeof(dir), "%.*s", (int)(len < sizeof(dir) - 1 ? len : sizeof(dir) - 1), pf->url);
    double sample = pf->media_seconds / pf->fetch_seconds;
    const rs_json *prev = rs_json_obj_get(per_stream, dir);
    double r = prev ? 0.7 * rs_json_obj_num(prev, "r", sample) + 0.3 * sample : sample;
    rs_json *entry = rs_json_new_obj();
    rs_json_obj_set(entry, "r", rs_json_new_num(r));
    rs_json_obj_set_int(entry, "t", (long long)time(NULL));
    rs_json_obj_set(per_stream, dir, entry);
}

// Drops renditions not fetched for a minute, and streams left with none. The
// keys are upstream directories, and token-in-path CDNs (Disney's dvt2=…~hmac=…)
// mint a new one every session, so without this the map only ever grows.
static void speed_prune(restream_server_t *server) {
    static long long next = 0;
    long long now = (long long)time(NULL);
    if (now < next || !server->speed) return;
    next = now + 60;
    rs_json *fresh = rs_json_new_obj();
    if (!fresh) return;
    for (size_t i = 0; i < rs_json_obj_len(server->speed); i++) {
        const rs_json *per_stream = rs_json_obj_value_at(server->speed, i);
        rs_json *kept = NULL;
        for (size_t j = 0; j < rs_json_obj_len(per_stream); j++) {
            const rs_json *entry = rs_json_obj_value_at(per_stream, j);
            if (now - (long long)rs_json_obj_num(entry, "t", 0) > 60) continue;
            if (!kept && !(kept = rs_json_new_obj())) break;
            rs_json_obj_set(kept, rs_json_obj_key_at(per_stream, j), rs_json_clone(entry));
        }
        if (kept) rs_json_obj_set(fresh, rs_json_obj_key_at(server->speed, i), kept);
    }
    rs_json_free(server->speed);
    server->speed = fresh;
}

// The slowest rendition fetched in the last 30 seconds, or a negative value
// when nothing was fetched recently (no viewer, or not a pass-through stream).
static double stream_delivery_speed(restream_server_t *server, const char *stream_id) {
    const rs_json *per_stream = rs_json_obj_get(server->speed, stream_id);
    long long now = (long long)time(NULL);
    double slowest = -1;
    for (size_t i = 0; i < rs_json_obj_len(per_stream); i++) {
        const rs_json *entry = rs_json_obj_value_at(per_stream, i);
        if (now - (long long)rs_json_obj_num(entry, "t", 0) > 30) continue;
        double r = rs_json_obj_num(entry, "r", -1);
        if (r >= 0 && (slowest < 0 || r < slowest)) slowest = r;
    }
    return slowest;
}

static void pending_job_finish_item(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf) {
    if (pf->rc != 0) {
        log_record(server, pf->stream_id, "error", pf->is_map ? "downloadInit" : "downloadSegment",
                   pf->url, 0, -1, pf->err[0] ? pf->err : "fetch failed");
        reply_error(c, 502, pf->err[0] ? pf->err : "Segment fetch failed.");
        return;
    }

    uint8_t *body = (uint8_t *)pf->body;
    size_t body_len = pf->body_len;
    long status = pf->status;
    // What came off the wire, before decryption changes the length. This is the
    // proxy path's contribution to the inbound figure; the live engine reports
    // its own downloads through rs_live_drain_ingest.
    if (!pf->from_cache) {
        rs_metrics_record_input(server->metrics, pf->stream_id, (long long)pf->body_len);
        record_delivery_speed(server, pf);
    }

    size_t wrapper_len = 0;  // bytes of fake image header removed from the front
    if (pf->decrypt) {
        size_t new_len = 0;
        bool transformed = false;
        body = apply_cenc(pf->decryption_keys, pf->cenc_kid,
                          pf->is_map, body, body_len, &new_len, &transformed);
        if (!transformed) {
            if (pf->cenc_kid && pf->cenc_kid[0])
                log_recordf(server, pf->stream_id, "error", "decryptSegment",
                            pf->url, 0, -1,
                            "no usable clear key matches HLS KID %s", pf->cenc_kid);
            else
                log_record(server, pf->stream_id, "error", "decryptSegment",
                           pf->url, 0, -1,
                           "could not select a unique clear key for this encrypted HLS item");
            free(body);
            pf->body = NULL;
            reply_error(c, 502, "CENC decryption could not select the required clear key.");
            return;
        }
        body_len = new_len;
        status = 0; free(pf->content_range); pf->content_range = NULL;  // decrypted body is a fresh whole object
    }

    if (pf->hls_key && pf->hls_key[0] != '\0' && !pf->is_key) {
        uint8_t *dec_out = NULL;
        size_t dec_len = 0;
        // An image wrapper in front of the ciphertext (see rs_mpegts.h) has to
        // come off before decryption: it isn't part of the CBC stream.
        size_t skip = rs_png_file_len(body, body_len);
        if (skip >= body_len || (body_len - skip) % 16 != 0) skip = 0;
        wrapper_len = skip;
        if (rs_hls_decrypt(body + skip, body_len - skip, pf->hls_key, pf->hls_iv ? pf->hls_iv : "", pf->seq, &dec_out, &dec_len) == 0 && dec_out) {
            free(body);
            body = dec_out;
            body_len = dec_len;
            status = 0; free(pf->content_range); pf->content_range = NULL;
        } else {
            log_record(server, pf->stream_id, "error", "decryptSegment", pf->url, 0, -1, "HLS decryption failed");
            // The rewritten playlist no longer carries EXT-X-KEY, so returning
            // the still-encrypted body as 200 would feed guaranteed garbage to
            // the player. Fail this request explicitly instead.
            free(body);
            pf->body = NULL;
            reply_error(c, 502, "HLS segment decryption failed.");
            return;
        }
    }

    // MPEG-TS disguised as an image: drop the fake header so every player gets
    // a segment that starts on a TS packet. A ranged reply is a slice of the
    // upstream object and is left exactly as it came.
    if (!pf->is_key && !pf->is_map && status != 206) {
        // An image with nothing behind it is the CDN's placeholder for a
        // segment it hasn't published yet; a player can retry a 404, but it
        // cannot do anything with a picture.
        if (body_len && rs_png_file_len(body, body_len) == body_len) {
            log_record(server, pf->stream_id, "warn", "downloadSegment", pf->url, status, (long long)body_len,
                       "the CDN answered with a placeholder image instead of media");
            free(body);
            pf->body = NULL;
            reply_error(c, 404, "The source has not published this segment yet.");
            return;
        }
        size_t off = rs_ts_image_wrapper_len(body, body_len);
        if (off) {
            memmove(body, body + off, body_len - off);
            body_len -= off;
            wrapper_len += off;
        }
    }

    // Network monitor: attribute the served bytes to this stream + client, and
    // log the fetch so the stream's Logs tab shows download activity.
    const char *peer = pf->client_ip ? pf->client_ip : "";
    const char *identity = (pf->playback_key_str && pf->playback_key_str[0]) ? pf->playback_key_str : peer;
    if (!pf->playback_key_str || strcmp(pf->playback_key_str, server->pipeline_feed_key))
        rs_metrics_record(server->metrics, pf->stream_id, identity, peer,
                          pf->user_agent ? pf->user_agent : "", (int)body_len);
    if (wrapper_len)
        log_recordf(server, pf->stream_id, "info", "serveSegment", pf->url, status, (long long)body_len,
                    "fetched for %s (removed a %lu-byte image header in front of the MPEG-TS)",
                    peer, (unsigned long)wrapper_len);
    else
        log_recordf(server, pf->stream_id, "info", pf->is_map ? "serveInit" : "serveSegment",
                    pf->url, status, (long long)body_len, "fetched for %s", peer);

    const char *type = (pf->content_type && pf->content_type[0]) ? pf->content_type : content_type_from_ext(pf->url);
    // The upstream called it image/png; what is being sent now is not.
    if (wrapper_len) type = "video/mp2t";
    // Relay the upstream's 206 + Content-Range so the player's byte-range
    // request is answered as a partial response, not a 200 of the wrong length.
    if (status == 206 && pf->content_range && pf->content_range[0]) {
        mg_printf(c, "HTTP/1.1 206 Partial Content\r\n" RS_CORS_HEADERS "Content-Type: %s\r\nContent-Range: %s\r\n"
                     "Content-Length: %lu\r\nAccept-Ranges: bytes\r\nCache-Control: no-store\r\n"
                     "\r\n",
                  type, pf->content_range, (unsigned long)body_len);
    } else {
        mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS "Content-Type: %s\r\nContent-Length: %lu\r\n"
                     "Accept-Ranges: bytes\r\nCache-Control: no-store\r\n"
                     "\r\n",
                  type, (unsigned long)body_len);
    }
    mg_send(c, body, body_len);
    // mg_http_reply resets this when it's done; mg_send on its own does not,
    // so mongoose still considered this connection "generating a response"
    // once the handler returned. A client that reuses the connection — every
    // real HLS player does, for every segment after the first — then sent its
    // next request into a connection mongoose would never read from again:
    // no error, no response, just a hang that looked identical to a network
    // stall no matter how the player or the origin fetch was tuned.
    c->is_resp = 0;
    // CENC/HLS decrypt free pf->body and hand back a distinct allocation, so
    // `body` may not be pf->body any more — free whichever one we ended up
    // with here, and null pf->body so pending_job_free doesn't double-free it.
    free(body);
    pf->body = NULL;
}

static void pending_job_finish_logo(struct mg_connection *c, rs_pending_job *pf) {
    if (!pf->body) { reply_error(c, 404, "Logo not found."); return; }
    rs_json *o = rs_json_new_obj();
    rs_json_obj_set_str(o, "url", pf->body);
    reply_json(c, 200, o, NULL);
}

static void pending_job_finish_probe(struct mg_connection *c, rs_pending_job *pf) {
    if (!pf->body) { reply_error(c, 400, pf->err[0] ? pf->err : "Could not probe the source."); return; }
    char headers_out[128 + sizeof(RS_CORS_HEADERS)];
    snprintf(headers_out, sizeof(headers_out), "%sCache-Control: no-store\r\n", JSON_HEADERS);
    rs_json *result = rs_json_parse(pf->body, strlen(pf->body));
    if (result) {
        rs_json_obj_set_str(result, "sourceUrl", pf->url);
        if (pf->start && pf->start->manifest_applied) {
            const rs_json *stream = rs_panel_find_stream(&pf->server->state, pf->stream_id);
            rs_json *session = rs_json_new_obj();
            static const char *fields[] = {"url", "cdnUrls", "cdnHeaders", "manifestHeaders", "mediaHeaders", "heartbeatSeconds"};
            for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
                const rs_json *value = rs_json_obj_get(stream, fields[i]);
                if (value) rs_json_obj_set(session, fields[i], rs_json_clone(value));
            }
            rs_json_obj_set(result, "session", session);
        }
        char *json = rs_json_serialize(result, false);
        mg_http_reply(c, 200, headers_out, "%s", json ? json : pf->body);
        free(json); rs_json_free(result);
    } else mg_http_reply(c, 200, headers_out, "%s", pf->body);
}

// Completes the live transcript with the exit status, persists state (a script
// action can change provider fields, e.g. session cookies), then answers with
// the log tail. stdout/stderr lines were already recorded by the worker.
static void pending_job_finish_script(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf) {
    log_record(server, pf->stream_id, pf->rc == 0 ? "info" : "error", "scriptEnd", NULL, pf->rc, -1,
               pf->rc == 0 ? "ok" : "script exited non-zero");
    if (pf->script_proxy_used && pf->stream_id && !strncmp(pf->stream_id, "script:", 7))
        script_proxy_remember(pf->stream_id + 7, pf->script_proxy_used);
    if (pf->rc != 0)
        webhook_script_failure(server, pf->stream_id, pf->script_action, pf->rc,
                               pf->script_stderr, pf->script_stdout);
    // A catalogue action's whole point is the streams it produces, so fold the
    // document the worker parsed into the provider before the save below. The
    // state DOM is only ever touched from this thread; the worker did the
    // parsing and the logo lookups so nothing here blocks the poll loop.
    if (script_action_imports(pf->script_action) && pf->rc == 0) {
        const char *provider_id = strchr(pf->stream_id, ':');
        provider_id = provider_id ? provider_id + 1 : pf->stream_id;
        rs_json *before = rs_json_clone(rs_json_obj_get(find_provider_by_id(&server->state, provider_id), "streams"));
        int count = 0;
        const char *err = NULL;
        if (!pf->script_import) {
            log_record(server, pf->stream_id, "error", "scriptImport", NULL, 0, -1,
                       "the script exited 0 but printed no JSON document to import");
        } else if (rs_panel_import_script_entries(&server->state, provider_id, pf->script_action,
                                                  pf->script_import, pf->script_logos, &count, &err) != 0) {
            log_record(server, pf->stream_id, "error", "scriptImport", NULL, 0, -1,
                       err ? err : "the import failed");
        } else {
            log_recordf(server, pf->stream_id, "info", "scriptImport", NULL, 0, -1,
                        "imported %d %s", count, pf->script_action);
        }
        for (size_t i = 0; i < rs_json_arr_len(before); i++) {
            const char *id = rs_json_obj_str(rs_json_arr_at(before, i), "id", "");
            if (!rs_panel_find_stream(&server->state, id)) {
                live_stop_stream(server, id);
                pipeline_stop_stream(id);
                bool was_event = !strcmp(pf->script_action, "events");
                log_record(server, id, "info", was_event ? "eventRemoved" : "channelRemoved", NULL, 0, -1,
                           was_event ? "event absent from latest provider import"
                                     : "channel absent from latest provider import");
            }
        }
        rs_json_free(before);
        webhook_rebuild_targets(server);
    }
    // A script action can change provider state (session cookies etc.) even on
    // a nonzero exit, so persist regardless. A nonzero exit is reported through
    // the log, not as an HTTP error — matches the original synchronous handler,
    // and the panel surfaces it via the script output/Logs tab either way.
    rs_state_save(&server->state);
    if (!c) return;
    rs_json *result = log_view(server, pf->stream_id, 150);
    rs_buf output = RS_BUF_INIT;
    if (pf->script_stdout && pf->script_stdout[0]) rs_buf_append_str(&output, pf->script_stdout);
    if (pf->script_stderr && pf->script_stderr[0]) {
        if (output.len) rs_buf_append_char(&output, '\n');
        rs_buf_append_str(&output, pf->script_stderr);
    }
    char *combined = rs_buf_take(&output);
    rs_json_obj_set_str(result, "output", combined ? combined : "");
    rs_json_obj_set_int(result, "exitCode", pf->rc);
    free(combined);
    reply_json(c, 200, result, NULL);
}

// Folds the pipeline's results into the state, then does what the plain start
// route does: flip the stream to running and hand it to the engine. This is the
// only point where any of it touches the state DOM.
static void pending_job_finish_stream_start(restream_server_t *server, struct mg_connection *c,
                                            rs_pending_job *pf) {
    rs_stream_start *st = pf->start;
    if ((unsigned long long)rs_json_obj_int(rs_json_obj_get(server->provider_timers, pf->stream_id), "startToken", 0) != st->token ||
        !rs_panel_find_stream(&server->state, pf->stream_id)) {
        reply_error(c, 409, "This start was superseded by a stop, deletion or newer start."); return;
    }
    const char *ignored = NULL;
    if (st->err[0]) {
        // The manifest step may have succeeded before a later step (keys)
        // failed. Its fresh URL and CDN list are still the right ones, so keep
        // them on the stream — the panel shows them, and the next start and
        // any manual retry begin from the current session, not a stale one.
        if (st->manifest_applied) {
            const char *apply_err = NULL;
            rs_panel_apply_session_manifest(&server->state, pf->stream_id, st->manifest_url,
                                            st->cdn_urls, st->cdn_headers, st->manifest_headers,
                                            st->media_headers, st->heartbeat_seconds, &apply_err);
        }
        // A session URL we could not refresh is fatal: there is nothing to
        // poll, and starting anyway would just restart-loop against a dead URL.
        rs_panel_set_stream_running(&server->state, pf->stream_id, false, &ignored);
        // Keep the reason on the stream: a start nobody watched (auto-start,
        // a restart timer) has no alert to show it in.
        rs_panel_set_stream_error(&server->state, pf->stream_id, st->err);
        rs_state_save(&server->state);
        if (st->manifest_applied && rs_state_save(&server->state) != 0)
            log_record(server, "__panel__", "error", "streamStart", NULL, 0, -1,
                       "could not save the session manifest of a failed start");
        log_recordf(server, "__panel__", "error", "streamStart", NULL, 0, -1,
                    "START of %s from %s failed: %s", pf->stream_id,
                    pf->client_ip ? pf->client_ip : "?", st->err);
        reply_error(c, 502, st->err);
        return;
    }

    const char *err = NULL;
    if (st->proxy_used) {
        const rs_json *started = rs_panel_find_stream(&server->state, pf->stream_id);
        const rs_json *owner = started ? provider_of(&server->state, started) : NULL;
        if (owner) script_proxy_remember(rs_json_obj_str(owner, "id", ""), st->proxy_used);
    }
    if (st->manifest_applied)
        rs_panel_apply_session_manifest(&server->state, pf->stream_id, st->manifest_url,
                                        st->cdn_urls, st->cdn_headers, st->manifest_headers, st->media_headers,
                                        st->heartbeat_seconds, &err);
    if (st->keys && st->keys[0])
        rs_panel_set_stream_keys(&server->state, pf->stream_id, st->keys, &err);
    if (st->key_limited_video) {
        rs_panel_set_stream_key_limited_video(&server->state, pf->stream_id, st->key_limited_video);
        rs_panel_set_stream_required_kid(&server->state, pf->stream_id, NULL);
    }

    int rc = rs_panel_set_stream_running(&server->state, pf->stream_id, true, &err);
    char pipeline_err[256] = {0};
    if (rc == 0) {
        int live_rc = live_sync_stream(server, pf->stream_id);
        if (live_rc != 0 ||
            pipeline_sync_stream(server, pf->stream_id, pipeline_err, sizeof(pipeline_err)) != 0) {
            live_stop_stream(server, pf->stream_id);
            pipeline_stop_stream(pf->stream_id);
            rs_panel_set_stream_running(&server->state, pf->stream_id, false, &ignored);
            err = live_rc != 0 ? "The live engine could not start." : pipeline_err;
            rc = live_rc != 0 ? -500 : -400;
        }
    }
    if (rc == 0) {
        const rs_json *stream = rs_panel_find_stream(&server->state, pf->stream_id);
        const char *name = stream ? rs_json_obj_str(stream, "name", "") : "";
        const char *kind = stream ? rs_json_obj_str(stream, "kind", "mpd") : "mpd";
        const char *src = stream ? stream_source_target(stream) : "";
        log_recordf(server, pf->stream_id, "info", "streamStart", src, 0, -1,
                    "START requested by %s — \"%s\" (%s, script-driven)",
                    pf->client_ip ? pf->client_ip : "?", name, kind);
        log_recordf(server, "__panel__", "info", "streamStart", src, 0, -1,
                    "%s (\"%s\") started by %s", pf->stream_id, name,
                    pf->client_ip ? pf->client_ip : "?");
    } else {
        log_recordf(server, "__panel__", "error", "streamStart", NULL, 0, -1,
                    "START of %s from %s failed: %s", pf->stream_id,
                    pf->client_ip ? pf->client_ip : "?", err ? err : "unknown error");
        reply_error(c, -rc, err ? err : "Request failed.");
        return;
    }

    if (rs_state_save(&server->state) != 0) { reply_error(c, 500, "Could not save state."); return; }
    webhook_rebuild_targets(server);
    rs_json *view = rs_panel_view(&server->state, st->host ? st->host : "");
    inject_stream_metrics(server, view);
    reply_json(c, 200, view, NULL);
}

// DRM is detected, not configured: whenever the stream's script declares a
// `cdm` action, every start fetches the (fresh) manifest and inspects it, its
// first media playlist and its init segment. DRM found → stored keys are
// reused if they cover every KID, otherwise `cdm` runs; no DRM → it plays as
// is. Manifests rotate URLs and KIDs, so this runs on every start. The legacy
// per-stream `useCdm` flag is no longer needed for this.
static bool stream_wants_drm_discovery(const rs_json *provider, const rs_json *stream) {
    return rs_panel_script_action_allowed(provider, stream, "cdm") &&
           rs_panel_effective_script_path(provider, stream)[0];
}

// Builds the job for a script-driven start and hands it to a worker. Returns
// true when it has taken the reply over; false means this stream needs nothing
// from its script and the plain synchronous start should run instead.
static bool dispatch_stream_start(restream_server_t *s, struct mg_connection *c,
                                  struct mg_http_message *hm, const char *stream_id,
                                  const char *ip) {
    const rs_json *stream = rs_panel_find_stream(&s->state, stream_id);
    if (!stream) return false;
    const rs_json *provider = provider_of(&s->state, stream);
    if (!provider) return false;

    bool want_manifest = rs_json_obj_bool(stream, "sessionManifest", false)
        && rs_panel_script_action_allowed(provider, stream, "manifest");
    bool want_cdm = stream_wants_drm_discovery(provider, stream);
    if (!want_manifest && !want_cdm) return false;

    const char *script = rs_panel_effective_script_path(provider, stream);
    if (!script[0]) {
        const char *ignored = NULL;
        rs_panel_set_stream_running(&s->state, stream_id, false, &ignored);
        reply_error(c, 400,
                    "This stream is set to get its source (or keys) from a script, but neither it "
                    "nor its provider has a script path set.");
        return true;
    }

    rs_stream_start *st = stream_start_snapshot(provider, stream, want_manifest, want_cdm);
    rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
    if (!st || !pf) { stream_start_free(st); free(pf); return false; }
    st->token = ++s->next_start_token;
    rs_json_obj_set_int(provider_timer(s, stream_id), "startToken", (long long)st->token);
    free(st->host);
    st->host = hm ? request_host(hm) : rs_strdup("");

    pf->kind = RS_PENDING_STREAM_START;
    pf->stream_id = rs_strdup(stream_id);
    pf->client_ip = rs_strdup(ip ? ip : "");
    pf->start = st;

    const char *start_plan = want_manifest && want_cdm
        ? "start: session manifest (saved one if it still answers), then checking it for DRM (CDM only for DRM whose KIDs the stored keys do not cover)"
        : (want_manifest ? "start: session manifest (saved one if it still answers)"
                         : "start: checking the manifest for DRM (CDM only for DRM whose KIDs the stored keys do not cover)");
    log_record(s, stream_id, "info", "scriptManifest", NULL, 0, -1, start_plan);
    if (!pending_job_dispatch(s, c, pf)) {
        pending_job_free(pf);
        return false;
    }
    return true;
}

// Called on the poll thread between worker rounds. Session state is applied
// here, never by a worker, and only while the request still describes the
// same stream generation. Recovery does not start or stop a stream.
static bool pending_source_finish(restream_server_t *server, struct mg_connection *c,
                                   rs_pending_job *pf) {
    if ((pf->kind != RS_PENDING_PLAYLIST && pf->kind != RS_PENDING_PROBE) || !pf->stream_id)
        return false;
    const rs_json *stream = rs_panel_find_stream(&server->state, pf->stream_id);
    unsigned long long token = (unsigned long long)rs_json_obj_int(
        rs_json_obj_get(server->provider_timers, pf->stream_id), "startToken", 0);
    if (!stream || token != pf->source_token || strcmp(stream_source_target(stream), pf->source_base) ||
        strcmp(rs_json_obj_str(stream, "status", "stopped"), pf->source_status)) {
        pending_source_clear_result(pf);
        snprintf(pf->err, sizeof(pf->err), "Stream changed during the request; retry with its current source.");
        return false;
    }
    if (pf->start && pf->start->manifest_applied && !pf->start->err[0]) {
        const char *err = NULL;
        rs_panel_apply_session_manifest(&server->state, pf->stream_id, pf->start->manifest_url,
            pf->start->cdn_urls, pf->start->cdn_headers, pf->start->manifest_headers, pf->start->media_headers,
            pf->start->heartbeat_seconds, &err);
        if (pf->start->keys && pf->start->keys[0])
            rs_panel_set_stream_keys(&server->state, pf->stream_id, pf->start->keys, &err);
        if (rs_state_save(&server->state) != 0)
            log_record(server, pf->stream_id, "error", "manifestRefresh", NULL, 0, -1,
                       "Refreshed session is in memory but could not be saved.");
        else
            log_record(server, pf->stream_id, "info", "manifestRefresh", pf->start->manifest_url, 0, -1,
                       "Refreshed session saved; subsequent requests will use the new sources.");
    }
    if (!pf->rc || pf->recovery_attempted || !pf->source_relative) return false;
    pf->recovery_attempted = true;
    const rs_json *provider = provider_of(&server->state, stream);
    if (!rs_json_obj_bool(stream, "sessionManifest", false) ||
        !rs_panel_script_action_allowed(provider, stream, "manifest") ||
        !rs_panel_effective_script_path(provider, stream)[0]) return false;
    rs_json *timer = provider_timer(server, pf->stream_id);
    double now = now_ms();
    if (provider_job_busy(server, provider) ||
        now - rs_json_obj_num(timer, "manifestRefreshAt", 0) < 60000.0) {
        log_record(server, pf->stream_id, "info", "manifestRefresh", NULL, 0, -1,
                   "All manifest sources failed; refresh is busy or in its 60-second cooldown.");
        return false;
    }
    pf->start = stream_start_snapshot(provider, stream, true,
        pf->kind == RS_PENDING_PLAYLIST && stream_wants_drm_discovery(provider, stream));
    if (!pf->start) return false;
    // Every saved source just failed, so asking the saved session URL again
    // before running `manifest` can only cost the origin one more refused request.
    pf->start->reuse_manifest = false;
    rs_json_obj_set(timer, "manifestRefreshAt", rs_json_new_num(now));
    log_record(server, pf->stream_id, "info", "manifestRefresh", NULL, 0, -1,
               "All manifest sources failed; running manifest and retrying the fresh CDN list.");
    if (pending_job_dispatch(server, c, pf)) return true;
    snprintf(pf->err, sizeof(pf->err), "Could not dispatch manifest recovery.");
    return false;
}

static void pending_job_finish(restream_server_t *server, struct mg_connection *c, struct mg_str *data) {
    if (!data || data->len != sizeof(rs_pending_job *)) return;
    rs_pending_job *pf;
    memcpy(&pf, data->buf, sizeof(pf));

    bool found = false, consume = false;
    pthread_mutex_lock(&server->pending_mu);
    if (pending_job_unlink_locked(server, pf)) {
        found = true;
        consume = !pf->cancelled;
        pthread_cond_broadcast(&server->pending_cv);
    }
    pthread_mutex_unlock(&server->pending_mu);
    if (!consume) {
        if (found) pending_job_free(pf);
        return;
    }

    // The shared fetch for a cached segment arrives on the listening
    // connection, which has nothing to reply to: hand it to every viewer
    // waiting on that segment instead.
    if (pf->shared_key) {
        seg_cache_complete(server, pf);
        pending_job_free(pf);
        return;
    }
    if (pending_source_finish(server, c, pf)) return;
    switch (pf->kind) {
    case RS_PENDING_PLAYLIST: pending_job_finish_playlist(c, pf); break;
    case RS_PENDING_ITEM: pending_job_finish_item(server, c, pf); break;
    case RS_PENDING_LOGO: pending_job_finish_logo(c, pf); break;
    case RS_PENDING_PROBE: pending_job_finish_probe(c, pf); break;
    case RS_PENDING_SCRIPT: pending_job_finish_script(server, c, pf); break;
    case RS_PENDING_STREAM_START: pending_job_finish_stream_start(server, c, pf); break;
    case RS_PENDING_BUFFER: pending_job_finish_buffer(server, c, pf); break;
    case RS_PENDING_KEY_ROTATION: break;  // no connection; finished on the poll loop
    case RS_PENDING_MANIFEST_REFRESH: break;  // ditto
    }
    pending_job_free(pf);
}

// Serves an HLS passthrough playlist: fetch the remote playlist (the configured
// URL, or a ?variant= link from an already-rewritten master), rewrite every URI
// to loop back through this server, and return it. The fetch runs on a worker
// thread — see the "async HLS-passthrough fetch" section above.
static void serve_hls_playlist(restream_server_t *server, struct mg_connection *c,
                               struct mg_http_message *hm, const rs_json *stream) {
    const char *stream_id = rs_json_obj_str(stream, "id", "");
    const rs_json *provider = provider_of(&server->state, stream);

    char *variant = query_var(hm, "variant");
    // Same rule as the ?u= target in serve_restream_item: this comes from the
    // player, not from the master playlist we rewrote, so it cannot be trusted
    // to name an origin we chose.
    if (variant && !url_is_http(variant)) {
        free(variant);
        reply_error(c, 400, "Variant target must be an http or https URL.");
        return;
    }
    const char *manifest_url = variant ? variant : stream_source_target(stream);
    if (!manifest_url[0]) { free(variant); reply_error(c, 400, "Stream has no source URL."); return; }

    rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
    if (!pf) { free(variant); reply_error(c, 500, "Out of memory."); return; }
    pf->kind = RS_PENDING_PLAYLIST;
    pf->stream_id = rs_strdup(stream_id);
    pf->url = rs_strdup(manifest_url);
    pf->proxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyManifest", true));
    rs_provider_source_policy(provider, &pf->source_policy);
    pf->headers = effective_headers(provider, stream, "manifestHeaders");
    pf->media_proxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyMedia", true));
    pf->media_headers = effective_headers(provider, stream, "mediaHeaders");
    pf->downloader = rs_strdup(effective_downloader(provider, stream));
    pf->downloader_params = rs_strdup(effective_downloader_params(provider, stream));
    pf->force_ipv6 = provider && rs_json_obj_bool(provider, "forceIpv6", false);
    pf->rotate_proxies = provider && rs_json_obj_bool(provider, "rotateProxies", false);
    pf->decryption_keys = rs_strdup(rs_json_obj_str(stream, "decryptionKeys", ""));
    pf->hls_key = rs_strdup(rs_json_obj_str(stream, "hlsKey", ""));
    pf->playback_key_str = playback_key(hm);
    // The Buffered HLS feed: FFmpeg maps only the first video and audio unless
    // the stream has renditions ticked, yet its HLS demuxer probes every variant
    // the master lists before it starts — through a distant proxy that alone
    // can outlast the buffer's warm-up. Hand it the one variant it will use.
    if (is_pipeline_feed(server, c, pf->playback_key_str) &&
        rs_json_arr_len(rs_json_obj_get(stream, "representations")) == 0)
        pf->source_policy.single_video = 1;
    pending_source_context(server, pf, stream, NULL, variant != NULL);
    char *cdn_hint = query_var(hm, "cdn");
    if (cdn_hint && rs_json_obj_get(pf->source_headers, cdn_hint)) {
        free(pf->source_header_root); pf->source_header_root = cdn_hint;
    } else free(cdn_hint);
    free(variant);

    if (!pending_job_dispatch(server, c, pf)) {
        pending_job_free(pf);
        reply_error(c, 500, "Could not start the playlist fetch.");
    }
}

// How each KID's track is encrypted (scheme, IV size, pattern), learned when
// its init passes through apply_cenc: a media segment says none of it. Until
// the init has been seen, segments decrypt as 'cenc' with 8-byte IVs.
#define RS_CENC_TRACK_CACHE 64
static struct { char kid[33]; rs_cenc_track enc; } g_cenc_tracks[RS_CENC_TRACK_CACHE];
static size_t g_cenc_tracks_n, g_cenc_tracks_next;
static pthread_mutex_t g_cenc_tracks_mu = PTHREAD_MUTEX_INITIALIZER;

// -reconnect_on_network_error arrived in ffmpeg 4.4; older builds (Ubuntu
// 20.04 ships 4.2) exit on it. Asked once per binary path, then cached.
static pthread_mutex_t g_ffmpeg_ver_mu = PTHREAD_MUTEX_INITIALIZER;
static char *g_ffmpeg_ver_path;
static bool g_ffmpeg_ver_new;

static bool ffmpeg_has_network_error_reconnect(const char *path) {
    if (!path) return true;
    pthread_mutex_lock(&g_ffmpeg_ver_mu);
    bool cached = g_ffmpeg_ver_path && strcmp(g_ffmpeg_ver_path, path) == 0;
    bool answer = g_ffmpeg_ver_new;
    pthread_mutex_unlock(&g_ffmpeg_ver_mu);
    if (cached) return answer;
    answer = rs_ffmpeg_binary_at_least(path, 4, 4);
    pthread_mutex_lock(&g_ffmpeg_ver_mu);
    rs_free(g_ffmpeg_ver_path);
    g_ffmpeg_ver_path = rs_strdup(path);
    g_ffmpeg_ver_new = answer;
    pthread_mutex_unlock(&g_ffmpeg_ver_mu);
    return answer;
}

static void cenc_track_remember(const char *kid, const rs_cenc_track *enc) {
    pthread_mutex_lock(&g_cenc_tracks_mu);
    size_t slot = g_cenc_tracks_n;
    for (size_t i = 0; i < g_cenc_tracks_n; i++)
        if (stream_start_kid_equal(g_cenc_tracks[i].kid, kid)) slot = i;
    if (slot == g_cenc_tracks_n) {
        if (g_cenc_tracks_n < RS_CENC_TRACK_CACHE) g_cenc_tracks_n++;
        else { slot = g_cenc_tracks_next; g_cenc_tracks_next = (g_cenc_tracks_next + 1) % RS_CENC_TRACK_CACHE; }
    }
    snprintf(g_cenc_tracks[slot].kid, sizeof(g_cenc_tracks[slot].kid), "%s", kid);
    g_cenc_tracks[slot].enc = *enc;
    pthread_mutex_unlock(&g_cenc_tracks_mu);
}

static rs_cenc_track cenc_track_for(const char *kid) {
    rs_cenc_track enc;
    memset(&enc, 0, sizeof(enc));
    pthread_mutex_lock(&g_cenc_tracks_mu);
    for (size_t i = 0; kid && kid[0] && i < g_cenc_tracks_n; i++)
        if (stream_start_kid_equal(g_cenc_tracks[i].kid, kid)) { enc = g_cenc_tracks[i].enc; break; }
    pthread_mutex_unlock(&g_cenc_tracks_mu);
    return enc;
}

// Applies ClearKey CENC to a fetched DASH/HLS item in place: patches the init
// segment (kind=map) or decrypts a media segment (any CENC scheme) using the stream's
// configured KID:KEY. No-op (returns the input) when no key is set. Takes the
// raw "KID:KEY" string rather than the stream object itself so it can run on
// pending_job_worker's copy after the stream JSON may have changed underneath.
static uint8_t *apply_cenc(const char *decryption_keys, const char *selected_kid,
                           bool is_map, uint8_t *body, size_t body_len,
                           size_t *out_len, bool *transformed) {
    *out_len = body_len;
    if (transformed) *transformed = false;
    rs_cenc_keys keys = rs_cenc_parse_keys(decryption_keys ? decryption_keys : "");
    uint8_t *out = NULL;
    if (is_map) {
        // The init needs patching to a clear codec even before any key exists.
        char *kid = NULL;
        rs_cenc_track enc;
        out = rs_cenc_patch_init_track(body, body_len, out_len, &kid, &enc);
        if (kid) cenc_track_remember(kid, &enc);
        rs_free(kid);
    } else if (keys.count > 0) {
        size_t selected = keys.count == 1 && (!selected_kid || !selected_kid[0])
                            ? 0 : keys.count;
        if (selected_kid && selected_kid[0]) {
            for (size_t i = 0; i < keys.count; i++) {
                if (stream_start_kid_equal(keys.kids[i], selected_kid)) {
                    selected = i;
                    break;
                }
            }
        }
        if (selected < keys.count) {
            rs_cenc_track enc = cenc_track_for(selected_kid && selected_kid[0] ? selected_kid : keys.kids[selected]);
            out = rs_cenc_decrypt_segment_track(body, body_len, out_len, keys.keys[selected], &enc);
        }
    }
    rs_cenc_keys_free(&keys);
    if (out) {
        if (transformed) *transformed = true;
        free(body);
        return out;
    }
    *out_len = body_len;
    return body;
}

// Restreams one segment/key/init.
//
// For a DASH stream (live=1) this only ever hands back what the live engine
// already downloaded and decrypted — a memcpy, never a network request. The
// inline fetch below is for the HLS passthrough path, which has no engine
// behind it.
static void serve_restream_item(restream_server_t *server, struct mg_connection *c,
                                struct mg_http_message *hm, const char *stream_id,
                                const char *fname) {
    const rs_json *stream = rs_panel_find_stream(&server->state, stream_id);
    if (!stream) { reply_error(c, 404, "Stream not found."); return; }
    const char *st_val = rs_json_obj_str(stream, "status", "stopped");
    if (strcmp(st_val, "running") != 0 && !rs_json_obj_bool(stream, "directSource", false)) {
        reply_error(c, 404, "Stream is stopped.");
        return;
    }

    // Live-engine URL: "<repIndex>_<sequence>.m4s" or "<repIndex>_init.mp4".
    // The bytes were downloaded and decrypted by the background worker before
    // this segment was ever advertised, so answering costs a memcpy and the
    // request never touches the network. The URL deliberately carries no
    // upstream address — see the playlist renderer in live.c.
    // Parsed by hand rather than with sscanf: sscanf returns the number of
    // *assignments* it made, not whether the whole format matched, so
    // sscanf("0_4.m4s", "%d_init", &i) returns 1 — %d assigned, then the
    // literal "init" failed — and every segment was mistaken for the init
    // segment. Players got a valid fMP4 header with no samples on every
    // request and reported "Found no media in fragment".
    int rep_index = -1;
    long long want_seq = -1;
    bool live_init = false, live_seg = false;
    if (fname && fname[0] >= '0' && fname[0] <= '9') {
        char *after_idx = NULL;
        long idx = strtol(fname, &after_idx, 10);
        // rs_live_take_indexed bounds the index against the stream's actual
        // representation count; this only rejects obvious nonsense.
        if (after_idx != fname && *after_idx == '_' && idx >= 0 && idx < 64) {
            const char *rest = after_idx + 1;
            if (strncmp(rest, "init", 4) == 0) {
                rep_index = (int)idx;
                live_init = true;
            } else {
                char *after_seq = NULL;
                long long seq = strtoll(rest, &after_seq, 10);
                if (after_seq != rest) {
                    rep_index = (int)idx;
                    want_seq = seq;
                    live_seg = true;
                }
            }
        }
    }
    if (live_init || live_seg) {
        size_t clen = 0;
        uint8_t *cached = rs_live_take_indexed(server->live, stream_id, rep_index,
                                               want_seq, live_init, &clen);
        char *cip = client_ip(server, c, hm);
        if (cached) {
            char *cua = header_dup(hm, "User-Agent");
            char *ckey = playback_key(hm);
            rs_metrics_record(server->metrics, stream_id, (ckey && ckey[0]) ? ckey : cip,
                              cip, cua ? cua : "", (int)clen);
            log_recordf(server, stream_id, "info", live_init ? "serveInit" : "serveSegment",
                        NULL, 200, (long long)clen, "rep %d %s to %s",
                        rep_index, fname, cip);
            free(cua); free(ckey);
            // A subtitle rendition's segments are WebVTT documents, not fMP4 —
            // the live engine converted them on the way in. Serving them as
            // video/mp4 makes a browser refuse to parse the track.
            const char *fext = strrchr(fname, '.');
            const char *ctype = (fext && strcmp(fext, ".vtt") == 0)
                                    ? "text/vtt; charset=utf-8" : "video/mp4";
            mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS "Content-Type: %s\r\nContent-Length: %lu\r\n"
                         "Accept-Ranges: bytes\r\nCache-Control: no-store\r\n"
                         "\r\n", ctype, (unsigned long)clen);
            mg_send(c, cached, clen);
            // Without this, mongoose leaves the connection marked as still
            // generating a response (mg_http_reply would have cleared it) and
            // never reads the next request off it — invisible on a one-shot
            // curl, which opens a fresh connection every time, but every real
            // HLS client keeps the connection alive across segment requests
            // and would silently hang on the second one, forever, with zero
            // bytes and no error on either side.
            c->is_resp = 0;
            rs_free(cached);
            rs_free(cip);
            return;
        }
        // The player asked for something that has aged out of the queue, so it
        // has fallen behind the advertised window. 404 immediately and let it
        // reseek to the live edge — that is the recovery it is built for, and
        // there is nothing to fetch inline because the origin URL is long gone.
        log_recordf(server, stream_id, "error",
                    live_init ? "cacheMissInit" : "cacheMissSegment", NULL, 404, -1,
                    "rep %d %s outside the live window — 404 so %s reseeks "
                    "(raise keepSegments if this repeats)", rep_index, fname, cip);
        mg_http_reply(c, 404, RS_CORS_HEADERS "Content-Type: text/plain\r\nCache-Control: no-store\r\n"
                              "",
                      "Segment is outside the live window.\n");
        rs_free(cip);
        return;
    }

    // Everything below is the HLS passthrough path, which has no engine behind
    // it and still resolves ?u= per request. The fetch (and any CENC/HLS
    // decrypt) runs on a worker thread — see the "async HLS-passthrough fetch"
    // section above serve_hls_playlist — instead of blocking this, the single
    // mongoose poll loop every other connection also depends on.
    char *url = query_var(hm, "u");
    if (!url) { reply_error(c, 400, "Missing ?u= target."); return; }
    // ?u= is attacker-controlled: it arrives from the player, not from the
    // playlist we rewrote, and playback is unauthenticated until an API key
    // exists. Without this the route is an open proxy — the server fetches
    // whatever it is pointed at, from inside the network it runs in, carrying
    // this stream's proxy and headers, and hands the body (or, for a refusal,
    // the body snippet in the error text) straight back to the caller.
    // Restricting the scheme here is one half; rs_fetch_url pins libcurl to
    // HTTP(S) for the redirect chain, which this cannot see.
    if (!url_is_http(url)) {
        free(url);
        reply_error(c, 400, "Segment target must be an http or https URL.");
        return;
    }
    const rs_json *provider = provider_of(&server->state, stream);

    char *dec = query_var(hm, "dec");
    char *kid = query_var(hm, "kid");
    char *kindq = query_var(hm, "kind");
    bool decrypt = dec && dec[0] == '1';
    bool is_map = kindq && strcmp(kindq, "map") == 0;
    bool is_key = kindq && strcmp(kindq, "key") == 0;
    free(dec); free(kindq);

    rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
    if (!pf) { free(url); free(kid); reply_error(c, 500, "Out of memory."); return; }
    pf->kind = RS_PENDING_ITEM;
    pf->stream_id = rs_strdup(stream_id);
    pf->url = url;  // pf owns it now
    pf->decrypt = decrypt;
    pf->is_map = is_map;
    pf->is_key = is_key;
    // Forward the player's Range so byte-range segments and seeking fetch only
    // the requested slice — but never for a to-be-decrypted item: CENC needs the
    // whole segment, so a ranged fetch would corrupt it.
    pf->range = decrypt ? NULL : header_dup(hm, "Range");
    // "bytes=0-" asks for the whole object (ffmpeg sends it on every request),
    // so treat it as no range at all: answered with a plain 200, which HTTP
    // allows, and shareable through the segment cache like any other.
    if (pf->range) {
        const char *r = pf->range;
        while (*r == ' ') r++;
        if (mg_casecmp(r, "bytes=0-") == 0) { free(pf->range); pf->range = NULL; }
    }
    pf->proxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyMedia", true));
    rs_provider_source_policy(provider, &pf->source_policy);
    pf->headers = effective_headers(provider, stream, is_key ? "hlsKeyHeaders" : "mediaHeaders");
    char *cdn_hint = query_var(hm, "cdn");
    const rs_json *cdn = rs_json_obj_get(rs_json_obj_get(stream, "cdnHeaders"), cdn_hint ? cdn_hint : "");
    const char *cdn_media = rs_json_obj_str(cdn, "mediaHeaders", NULL);
    if (cdn_media && (!is_key || !rs_json_obj_str(stream, "hlsKeyHeaders", "")[0])) {
        char *generic = rs_provider_headers(provider);
        free(pf->headers); pf->headers = join_header_text(generic, cdn_media);
        free(generic);
    }
    free(cdn_hint);
    pf->downloader = rs_strdup(effective_downloader(provider, stream));
    pf->downloader_params = rs_strdup(effective_downloader_params(provider, stream));
    pf->force_ipv6 = provider && rs_json_obj_bool(provider, "forceIpv6", false);
    pf->rotate_proxies = provider && rs_json_obj_bool(provider, "rotateProxies", false);
    pf->decryption_keys = rs_strdup(rs_json_obj_str(stream, "decryptionKeys", ""));
    pf->cenc_kid = kid;
    pf->hls_key = rs_strdup(rs_json_obj_str(stream, "hlsKey", ""));
    pf->hls_iv = rs_strdup(rs_json_obj_str(stream, "hlsIV", ""));
    char *seq_str = query_var(hm, "seq");
    pf->seq = seq_str ? atoi(seq_str) : 0;
    free(seq_str);
    char *dur_str = query_var(hm, "d");
    pf->media_seconds = dur_str ? atof(dur_str) : 0;
    if (!(pf->media_seconds > 0 && pf->media_seconds < 120)) pf->media_seconds = 0;
    free(dur_str);
    pf->user_agent = header_dup(hm, "User-Agent");
    pf->client_ip = client_ip(server, c, hm);
    pf->playback_key_str = playback_key(hm);

    // Whole-object requests share one upstream fetch per segment across every
    // viewer. A ranged request asks for its own slice, so it goes on its own.
    if (!pf->range && seg_cache_serve(server, c, pf)) return;
    if (!pending_job_dispatch(server, c, pf)) {
        pending_job_free(pf);
        reply_error(c, 502, "Segment fetch failed.");
    }
}

// --- resident ffmpeg pipeline control ---------------------------------------

static bool stream_needs_pipeline(const rs_json *stream) {
    if (!stream || rs_json_obj_bool(stream, "directSource", false)) return false;
    const char *input = rs_json_obj_str(stream, "inputMode", "internal");
    const char *output = rs_json_obj_str(stream, "outputMode", "hls");
    if (stream_uses_engine(stream) && stream_engine_owns_output(stream)) return false;
    if (!strcmp(input, "engine")) return strcmp(output, "hls") != 0;
    return strcmp(input, "internal") != 0 || strcmp(output, "hls") != 0;
}

static void pipeline_stop_stream(const char *stream_id) {
    if (g_pipeline_stop && stream_id && stream_id[0]) g_pipeline_stop(stream_id);
}

// Builds the command from stored stream/provider settings and hands it to the
// app-owned supervisor. A pipe input is a producer argv (no implicit shell)
// whose stdout the supervisor connects to ffmpeg's pipe:0 input.
static int pipeline_sync_stream(restream_server_t *s, const char *stream_id,
                                char *errbuf, size_t errbuf_len) {
    if (!s || !stream_id || !stream_id[0]) return -1;
    const rs_json *stream = rs_panel_find_stream(&s->state, stream_id);
    if (!stream) return -1;
    bool running = strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") == 0;
    if (!running || !stream_needs_pipeline(stream)) {
        rs_json_obj_remove(provider_timer(s, stream_id), "bufferedViewerAt");
        pipeline_stop_stream(stream_id);
        return 0;
    }

    const char *input = rs_json_obj_str(stream, "inputMode", "internal");
    const char *output = rs_json_obj_str(stream, "outputMode", "hls");
    if (!strcmp(output, "customPipe")) {
        snprintf(errbuf, errbuf_len, "Custom TS pipe output requires an internal-engine source "
                                    "(DASH internal input or HLS engine input).");
        return -1;
    }
    bool buffered = strcmp(input, "hlsBuffered") == 0;
    if (buffered && (strcmp(rs_json_obj_str(stream, "kind", ""), "m3u8") || strcmp(output, "hls"))) {
        snprintf(errbuf, errbuf_len, "Buffered HLS requires an HLS source and HLS output.");
        return -1;
    }
    if (strcmp(input, "nm3u8dlre") == 0) {
        snprintf(errbuf, errbuf_len, "N_m3u8DL-RE process supervision is not wired yet.");
        return -1;
    }
    if (!g_pipeline_start) {
        snprintf(errbuf, errbuf_len, "This build has no FFmpeg process supervisor.");
        return -1;
    }
    if ((strcmp(output, "udpSrt") == 0 || strcmp(output, "custom") == 0) &&
        !rs_json_obj_str(stream, "outputTarget", "")[0]) {
        snprintf(errbuf, errbuf_len, "The selected output mode requires an output target.");
        return -1;
    }
    if (strcmp(input, "pipe") == 0 && !rs_json_obj_str(stream, "pipeCommand", "")[0] &&
        !rs_provider_option_str(provider_of(&s->state, stream), "pipeCommand")[0]) {
        snprintf(errbuf, errbuf_len, "Program pipe command is required.");
        return -1;
    }

    char *ffmpeg = rs_ffmpeg_resolve();
    if (!ffmpeg) {
        snprintf(errbuf, errbuf_len, "FFmpeg is not installed. Install the full development build in Settings.");
        return -1;
    }

    if (buffered && rs_json_obj_num(rs_json_obj_get(s->provider_timers, stream_id), "bufferedViewerAt", 0) <= 0) {
        free(ffmpeg);
        pipeline_stop_stream(stream_id);
        return 0;  // armed; the first viewer starts the shared downloader
    }
    if (buffered && !s->pipeline_feed_key[0]) {
        uint8_t bytes[32];
        if (rs_random_bytes(bytes, sizeof(bytes)) != 0) {
            free(ffmpeg);
            snprintf(errbuf, errbuf_len, "Could not create the internal HLS feed credential.");
            return -1;
        }
        for (size_t i = 0; i < sizeof(bytes); i++)
            snprintf(s->pipeline_feed_key + i * 2, 3, "%02x", bytes[i]);
    }
    RS_MKDIR("runtime");
    RS_MKDIR("runtime/ffmpeg");
    char out_dir[512], playlist[560];
    snprintf(out_dir, sizeof(out_dir), "runtime/ffmpeg/%s", stream_id);
    RS_MKDIR(out_dir);
    snprintf(playlist, sizeof(playlist), "%s/live.m3u8", out_dir);

    const rs_json *selected = rs_json_obj_get(stream, "representations");
    const rs_json *meta = rs_json_obj_get(stream, "representationMeta");
    const rs_json *rep_order = rs_json_obj_get(stream, "representationOrder");
    size_t rep_count = rs_json_arr_len(selected);
    const char **rep_ids = rep_count ? (const char **)calloc(rep_count, sizeof(*rep_ids)) : NULL;
    const char **type_ids = rep_count ? (const char **)calloc(rep_count, sizeof(*type_ids)) : NULL;
    const char **type_values = rep_count ? (const char **)calloc(rep_count, sizeof(*type_values)) : NULL;
    size_t *input_indices = rep_count ? (size_t *)calloc(rep_count, sizeof(*input_indices)) : NULL;
    size_t used = 0, videos = 0, audios = 0;
    bool muxed_audio = false;
    for (size_t i = 0; i < rep_count && rep_ids && type_ids && type_values && input_indices; i++) {
        const char *id = rs_json_as_str(rs_json_arr_at(selected, i), "");
        if (!id[0]) continue;
        const rs_json *m = meta ? rs_json_obj_get(meta, id) : NULL;
        const char *type = m ? rs_json_obj_str(m, "type", "video") : "video";
        rep_ids[used] = type_ids[used] = id;
        type_values[used] = type;
        size_t ordinal = 0;
        bool found_in_order = false;
        for (size_t j = 0; j < rs_json_arr_len(rep_order); j++) {
            const char *ordered_id = rs_json_as_str(rs_json_arr_at(rep_order, j), "");
            const rs_json *ordered_meta = meta ? rs_json_obj_get(meta, ordered_id) : NULL;
            const char *ordered_type = ordered_meta
                ? rs_json_obj_str(ordered_meta, "type", "video") : "video";
            if (strcmp(ordered_type, type) != 0) continue;
            if (strcmp(ordered_id, id) == 0) { found_in_order = true; break; }
            ordinal++;
        }
        if (!found_in_order) {
            ordinal = 0;
            for (size_t j = 0; j < used; j++)
                if (strcmp(type_values[j], type) == 0) ordinal++;
        }
        input_indices[used] = ordinal;
        if (strcmp(type, "audio") != 0) {
            videos++;
            const char *codecs = rs_json_obj_str(m, "codecs", "");
            if (strstr(codecs, "mp4a") || strstr(codecs, "ac-3") || strstr(codecs, "ec-3") || strstr(codecs, "opus")) muxed_audio = true;
        } else audios++;
        used++;
    }
    if (strcmp(input, "ffmpegMultiTsHls") == 0 && videos > 1) {
        for (size_t i = 0; i < videos; i++) {
            char variant[560];
            snprintf(variant, sizeof(variant), "%s/%lu", out_dir, (unsigned long)i);
            RS_MKDIR(variant);
        }
    }

    if (buffered && (videos > 1 || audios > 1)) {
        for (size_t i = 0; i < videos; i++) {
            char variant[560]; snprintf(variant, sizeof(variant), "%s/video_%zu", out_dir, i); RS_MKDIR(variant);
        }
        size_t tracks = audios ? audios : (muxed_audio ? 1 : 0);
        for (size_t i = 0; i < tracks; i++) {
            char variant[560]; snprintf(variant, sizeof(variant), "%s/audio_%zu", out_dir, i); RS_MKDIR(variant);
        }
    }

    const rs_json *provider = provider_of(&s->state, stream);
    char *proxy_list = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyManifest", true));
    char *proxy = primary_proxy(proxy_list);
    free(proxy_list);
    char *headers = effective_headers(provider, stream, "manifestHeaders");
    rs_ffargs_inputs in;
    memset(&in, 0, sizeof(in));
    char feed_url[640];
    snprintf(feed_url, sizeof(feed_url), "%s/play/%s/index.m3u8?key=%s",
             s->pipeline_feed_origin, stream_id, s->pipeline_feed_key);
    in.source_url = buffered ? feed_url : stream_source_target(stream);
    in.kind = rs_json_obj_str(stream, "kind", "mpd");
    in.input_mode = input;
    in.output_mode = output;
    in.output_target = rs_json_obj_str(stream, "outputTarget", "");
    in.decryption_keys = buffered ? "" : rs_json_obj_str(stream, "decryptionKeys", "");
    in.headers = buffered ? "" : headers;
    in.proxy = buffered ? "" : proxy;
    in.segment_url_params = !buffered && provider ? rs_json_obj_str(provider, "segmentUrlParams", "") : "";
    in.representation_ids = rep_ids;
    in.representation_input_indices = input_indices;
    in.representation_id_count = used;
    in.rep_type_ids = type_ids;
    in.rep_type_values = type_values;
    in.rep_type_count = used;
    in.temp_dir = out_dir;
    in.output_playlist = playlist;
    in.playlist_segments = rs_provider_playlist_segments(provider, stream);
    in.segment_seconds = rs_provider_segment_seconds(provider, stream);
    in.http_timeout_seconds = (int)rs_provider_option_int(provider, "httpGetTimeoutSeconds");
    if (buffered && in.http_timeout_seconds < 120) in.http_timeout_seconds = 120;
    in.no_reconnect = rs_provider_option_bool(provider, "noRestartOnError");
    in.no_network_error_reconnect = !ffmpeg_has_network_error_reconnect(ffmpeg);
    in.report_progress = true;
    in.muxed_audio = muxed_audio;
    in.copy_subtitles = rs_json_obj_bool(stream, "copySubtitles", false);

    rs_ffargs_command cmd;
    memset(&cmd, 0, sizeof(cmd));
    char **producer = NULL;
    size_t producer_count = 0;
    int rc = rs_ffargs_build(&in, &cmd);
    if (rc == 0 && strcmp(input, "pipe") == 0)
        rc = rs_ffargs_tokenize(rs_json_obj_str(stream, "pipeCommand", "")[0]
                                ? rs_json_obj_str(stream, "pipeCommand", "")
                                : rs_provider_option_str(provider, "pipeCommand"),
                                &producer, &producer_count);
    if (rc == 0 && strcmp(input, "pipe") == 0 && producer_count == 0) rc = -1;

    const char **argv = NULL;
    if (rc == 0) {
        argv = (const char **)calloc(cmd.argc + 2, sizeof(*argv));
        if (!argv) rc = -1;
    }
    if (rc == 0) {
        argv[0] = ffmpeg;
        for (size_t i = 0; i < cmd.argc; i++) argv[i + 1] = cmd.argv[i];
        rs_source_policy policy; rs_provider_source_policy(provider, &policy);
        rc = g_pipeline_start(stream_id, argv, (const char *const *)producer,
                              (const char *const *)cmd.env_keys,
                              (const char *const *)cmd.env_values, cmd.env_count, &policy);
        // A failed initial spawn remains registered for supervised retry.
        if (rc != 0 && g_pipeline_running && g_pipeline_running(stream_id)) rc = 0;
    }
    if (rc != 0) snprintf(errbuf, errbuf_len, "Could not build or start the FFmpeg pipeline. Check its command and Logs.");
    else log_record(s, stream_id, "info", "ffmpegPipeline", in.source_url, 0, -1,
                    strcmp(input, "pipe") == 0 ? "program pipe connected to FFmpeg" : "FFmpeg pipeline started");

    free(argv);
    rs_free_strv(producer, producer_count);
    rs_ffargs_command_dispose(&cmd);
    free(proxy); free(headers); free(rep_ids); free(type_ids); free(type_values); free(input_indices); free(ffmpeg);
    return rc;
}

// --- the live DASH engine's control plane -----------------------------------
//
// Everything DASH is produced by a background engine (rs_live) rather than by
// the request handler. The handlers below only start/stop engines and hand out
// what the engine has already built, so no playback route ever waits on the
// origin — which is what kept the panel's Start/Stop buttons unresponsive, the
// whole server being single-threaded.

// Brings the live engine for `stream_id` in line with the stored config:
// starts it if the stream is a running internal-mode MPD, and otherwise leaves
// it alone. Safe (and cheap) to call repeatedly — ordinary settings are picked
// up on the next poll. A changed connection-pool size performs a controlled
// engine restart because an existing pthread pool cannot resize in place.
static int live_sync_stream(restream_server_t *s, const char *stream_id) {
    if (!s || !s->live || !stream_id || !stream_id[0]) return -1;
    const rs_json *stream = rs_panel_find_stream(&s->state, stream_id);
    if (!stream) return -1;
    bool eligible = !rs_json_obj_bool(stream, "directSource", false)
        && stream_uses_engine(stream)
        && stream_engine_owns_output(stream)
        && strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") == 0;
    if (!eligible) {
        // Editing a running stream to another pipeline must not leave the old
        // MPD engine downloading invisibly under the previous configuration.
        ts_output_stop_stream(s, stream_id);
        if (rs_live_is_running(s->live, stream_id)) rs_live_stop(s->live, stream_id);
        return 0;
    }

    const char *src = stream_source_target(stream);
    if (!src[0]) {
        log_record(s, stream_id, "error", "liveStart", NULL, 0, -1,
                   "stream has no source URL — nothing to poll");
        return -1;
    }

    const rs_json *provider = provider_of(&s->state, stream);
    bool fallback = rs_json_obj_bool(rs_json_obj_get(s->provider_timers, stream_id), "fallback", false);
    if (fallback) src = rs_provider_option_str(provider, "offAirFallbackUrl");
    char *mproxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyManifest", true));
    char *dproxy = effective_proxy(provider, stream, rs_json_obj_bool(stream, "proxyMedia", true));
    char *mheaders = effective_headers(provider, stream, "manifestHeaders");
    char *dheaders = effective_headers(provider, stream, "mediaHeaders");

    // CDN mirrors, in configured order. The panel has always collected these and
    // promised failover; the engine now actually rotates through them.
    const rs_json *mirrors = rs_json_obj_get(stream, "cdnUrls");
    size_t mirror_count = rs_json_arr_len(mirrors);
    const char **mirror_urls = NULL;
    size_t mirror_used = 0;
    if (mirror_count) {
        mirror_urls = (const char **)calloc(mirror_count, sizeof(char *));
        for (size_t i = 0; mirror_urls && i < mirror_count; i++) {
            const char *u = rs_json_as_str(rs_json_arr_at(mirrors, i), "");
            if (u && u[0]) mirror_urls[mirror_used++] = u;
        }
    }

    rs_live_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    rs_provider_source_policy(provider, &cfg.source_policy);
    stream_apply_key_limited_video(stream, &cfg.source_policy);
    cfg.mpd_url = src;
    cfg.cdn_urls = mirror_urls;
    cfg.cdn_url_count = mirror_used;
    cfg.representation = selected_video_rep(stream);
    const rs_json *selected_reps = rs_json_obj_get(stream, "representations");
    const rs_json *rep_meta = rs_json_obj_get(stream, "representationMeta");
    size_t selected_count = rs_json_arr_len(selected_reps);
    rs_live_representation *live_reps = selected_count
        ? (rs_live_representation *)calloc(selected_count, sizeof(*live_reps)) : NULL;
    size_t live_rep_count = 0;
    for (size_t i = 0; live_reps && i < selected_count; i++) {
        const char *id = rs_json_as_str(rs_json_arr_at(selected_reps, i), "");
        const rs_json *meta = rs_json_obj_get(rep_meta, id);
        if (!id[0] || !meta) continue;
        rs_live_representation *dst = &live_reps[live_rep_count++];
        dst->id = id;
        dst->type = rs_json_obj_str(meta, "type", "video");
        dst->codecs = rs_json_obj_str(meta, "codecs", "");
        dst->language = rs_json_obj_str(meta, "language", "");
        dst->bandwidth = rs_json_obj_int(meta, "bandwidth", 0);
        dst->width = (int)rs_json_obj_int(meta, "width", 0);
        dst->height = (int)rs_json_obj_int(meta, "height", 0);
    }
    cfg.representations = live_reps;
    cfg.representation_count = live_rep_count;
    if (cfg.representation && cfg.representation[0]) cfg.source_policy.video_filter[0] = 0;
    for (size_t i = 0; i < live_rep_count; i++) {
        if (!strcmp(live_reps[i].type, "audio")) {
            // Ask for the saved language, so the manifest's own audio pick is
            // the right track even after the CDN renumbers its renditions
            // (the director then follows it instead of the stale id).
            const char *lang = live_reps[i].language;
            if (lang && lang[0] && !strpbrk(lang, ", "))
                snprintf(cfg.source_policy.audio_filter, sizeof(cfg.source_policy.audio_filter), "lang=%s,best", lang);
            else cfg.source_policy.audio_filter[0] = 0;
        }
        else cfg.source_policy.video_filter[0] = 0;
    }
    cfg.manifest_proxy = mproxy;
    cfg.media_proxy = dproxy;
    cfg.manifest_headers = mheaders;
    cfg.media_headers = dheaders;
    cfg.downloader = effective_downloader(provider, stream);
    cfg.dl_params = effective_downloader_params(provider, stream);
    cfg.force_ipv6 = provider && rs_json_obj_bool(provider, "forceIpv6", false);
    cfg.rotate_proxies = provider && rs_json_obj_bool(provider, "rotateProxies", false);
    cfg.decryption_keys = rs_json_obj_str(stream, "decryptionKeys", "");
    // inheritUrlParams wins: some CDNs sign a token only onto the manifest's
    // redirect target, so a segmentUrlParams typed ahead of time from the
    // configured source URL would always be empty for them (see
    // rs_dash_describe). Provider-level only — no per-stream override, same as
    // the panel's effective segment URL params.
    cfg.inherit_url_params = provider ? rs_json_obj_bool(provider, "inheritUrlParams", false) : false;
    cfg.segment_url_params = (!cfg.inherit_url_params && provider) ? rs_json_obj_str(provider, "segmentUrlParams", "") : "";
    // Per-stream, off by default: some CDNs cap concurrent sessions per signed
    // token low enough that the director's own periodic re-poll (a 3rd fetch
    // alongside the video and audio workers) trips it by itself. See rs_live.h.
    cfg.reduced_manifest_polling = rs_json_obj_bool(stream, "reducedManifestPolling", false);
    cfg.playlist_segments = rs_provider_playlist_segments(provider, stream);
    cfg.hls_segment_seconds = rs_provider_segment_seconds(provider, stream);
    cfg.keep_segments = (int)rs_json_obj_int(stream, "keepSegments", 10);
    cfg.download_ahead = (int)rs_json_obj_int(stream, "downloadAhead", 20);
    cfg.parallel_downloads = (int)rs_json_obj_int(stream, "parallelDownloads", 6);
    cfg.fixed_downloads = rs_provider_option_bool(provider, "fixedParallelDownloads") ? 1 : 0;
    cfg.prioritize_oldest = rs_json_obj_bool(stream, "prioritizeOldest", false) ? 1 : 0;
    cfg.playback_delay_seconds = (int)rs_json_obj_int(stream, "playbackDelaySeconds", 0);
    if (rs_provider_option_int(provider, "playbackDelaySeconds") > 0)
        cfg.playback_delay_seconds = (int)rs_provider_option_int(provider, "playbackDelaySeconds");
    cfg.dont_wait_for_full_playlist = rs_provider_option_bool(provider, "dontWaitForFullPlaylist");
    cfg.audio_delay_ms = (int)rs_json_obj_int(stream, "audioDelayMs", 0);
    cfg.poll_interval = rs_json_obj_num(stream, "pollInterval", 0);

    bool already = rs_live_is_running(s->live, stream_id);
    if (fallback) {
        cfg.manifest_headers = cfg.media_headers = "";
        cfg.manifest_proxy = cfg.media_proxy = "";
        cfg.decryption_keys = "";
        cfg.segment_url_params = ""; cfg.inherit_url_params = 0;
        cfg.source_policy.use_cookies = 0;
        cfg.source_policy.video_filter[0] = cfg.source_policy.audio_filter[0] = 0;
        cfg.source_policy.use_dash_delay = 0;
        cfg.cdn_url_count = 0;
        cfg.representation = ""; cfg.representation_count = 0;
    }
    int rc = rs_live_start(s->live, stream_id, &cfg);
    free(live_reps);
    if (rc == 0) {
        char out_err[256] = {0};
        if (ts_output_sync_stream(s, stream_id, out_err, sizeof(out_err)) != 0) {
            log_record(s, stream_id, "error", "tsOutput", NULL, 0, -1,
                       out_err[0] ? out_err : "could not start the native TS output");
            rc = -1;
        }
    }
    if (rc != 0) {
        log_record(s, stream_id, "error", "liveStart", src, 0, -1,
                   "could not start the live DASH engine");
    } else if (!already) {
        log_recordf(s, stream_id, "info", "liveStart", src, 0, -1,
                    "engine starting: window %d, HLS segment %ds, ahead %d, keep %d, delay %ds, "
                    "audio offset %dms, keys %s, rep %s, %lu CDN mirror%s",
                    cfg.playlist_segments, cfg.hls_segment_seconds,
                    cfg.download_ahead, cfg.keep_segments,
                    cfg.playback_delay_seconds, cfg.audio_delay_ms,
                    cfg.decryption_keys[0] ? "set" : "none",
                    cfg.representation[0] ? cfg.representation : "auto",
                    (unsigned long)cfg.cdn_url_count,
                    cfg.cdn_url_count == 1 ? "" : "s");
    } else {
        log_record(s, stream_id, "info", "liveConfig", src, 0, -1,
                   "settings applied — polling options update on the next poll; "
                   "a changed connection count restarts the worker pool");
    }

    free(mproxy); free(dproxy); free(mheaders); free(dheaders);
    free((void *)mirror_urls);  // the strings belong to the state DOM
    return rc;
}

static void live_stop_stream(restream_server_t *s, const char *stream_id) {
    if (!s || !stream_id) return;
    ts_output_stop_stream(s, stream_id);
    if (!s->live || !rs_live_is_running(s->live, stream_id)) return;
    char *status = rs_live_status_line(s->live, stream_id);
    log_record(s, stream_id, "info", "liveStop", NULL, 0, -1,
               status ? status : "engine stopping");
    rs_free(status);
    rs_live_stop(s->live, stream_id);
}

// Starts engines for every stream that state.json says is already running, so a
// server restart resumes the streams instead of waiting for someone to click
// Start again.
static void live_sync_all(restream_server_t *s) {
    if (!s) return;
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    int started = 0, deferred = 0;
    for (size_t i = 0; i < rs_json_arr_len(providers); i++) {
        const rs_json *provider = rs_json_arr_at(providers, i);
        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const rs_json *st = rs_json_arr_at(streams, j);
            const char *id = rs_json_obj_str(st, "id", "");
            if (!id[0]) continue;
            if (strcmp(rs_json_obj_str(st, "status", "stopped"), "running") != 0) continue;
            // A stream whose source only ever comes from its `manifest` action
            // has nothing saved to resume from. Starting the engine on it would
            // leave it "running" with nothing to poll, for good; hand it to
            // the restart timer instead, whose start runs the script.
            if (!stream_source_target(st)[0] && rs_json_obj_bool(st, "sessionManifest", false) &&
                rs_panel_script_action_allowed(provider, st, "manifest") &&
                rs_panel_effective_script_path(provider, st)[0]) {
                const char *ignored = NULL;
                rs_json_obj_set(provider_timer(s, id), "restartAt", rs_json_new_num(1));  // due on the next tick
                log_record(s, id, "info", "serverStart", NULL, 0, -1,
                           "was running before the restart with no saved source; starting it through the manifest action");
                rs_panel_set_stream_running(&s->state, id, false, &ignored);
                rs_panel_set_stream_restart_pending(&s->state, id, true);
                deferred++;
                continue;
            }
            live_sync_stream(s, id);
            char pipeline_err[256] = {0};
            int prc = pipeline_sync_stream(s, id, pipeline_err, sizeof(pipeline_err));
            if (prc != 0)
                log_record(s, id, "error", "ffmpegPipeline", NULL, 0, -1, pipeline_err);
            if ((s->live && rs_live_is_running(s->live, id)) ||
                (g_pipeline_running && g_pipeline_running(id))) started++;
        }
    }
    if (started > 0)
        log_recordf(s, "__panel__", "info", "serverStart", NULL, 0, -1,
                    "resuming %d stream%s that were running before the restart",
                    started, started == 1 ? "" : "s");
    if (deferred > 0) rs_state_save(&s->state);
}

// "KID:KEY" pairs of `old` plus every pair of `add` whose KID it lacks, one
// per line. Caller frees.
static char *keys_merge(const char *old, const char *add) {
    rs_cenc_keys have = rs_cenc_parse_keys(old ? old : "");
    rs_cenc_keys more = rs_cenc_parse_keys(add ? add : "");
    rs_buf out = RS_BUF_INIT;
    for (size_t i = 0; i < have.count + more.count; i++) {
        bool from_add = i >= have.count;
        const char *kid = from_add ? more.kids[i - have.count] : have.kids[i];
        const uint8_t *key = from_add ? more.keys[i - have.count] : have.keys[i];
        bool dup = false;
        for (size_t j = 0; j < have.count && from_add && !dup; j++) dup = !strcmp(have.kids[j], kid);
        for (size_t j = have.count; j < i && !dup; j++) dup = !strcmp(more.kids[j - have.count], kid);
        if (dup || !kid) continue;
        char hex[33];
        for (int b = 0; b < 16; b++) snprintf(hex + b * 2, 3, "%02x", key[b]);
        if (out.len) rs_buf_append_char(&out, '\n');
        rs_buf_append_str(&out, kid);
        rs_buf_append_char(&out, ':');
        rs_buf_append_str(&out, hex);
    }
    rs_cenc_keys_free(&have);
    rs_cenc_keys_free(&more);
    char *text = rs_buf_take(&out);
    return text ? text : rs_strdup("");
}

// A running stream's cdm job came back: hand the keys to its engine (which
// releases the segments waiting on them) and keep them on the stream, so a
// restart starts with them.
static void pending_job_finish_key_rotation(restream_server_t *s, rs_pending_job *pf) {
    rs_stream_start *st = pf->start;
    const rs_json *stream = rs_panel_find_stream(&s->state, pf->stream_id);
    if (!stream || !rs_live_is_running(s->live, pf->stream_id)) return;
    const char *kid = st->required_kid ? st->required_kid : "";
    if (st->err[0] || !st->keys || !st->keys[0]) {
        log_recordf(s, pf->stream_id, "error", "keyRotation", NULL, 0, -1,
                    "could not license KID %s while running: %s — the stream keeps waiting, "
                    "and restarts if no key arrives", kid,
                    st->err[0] ? st->err : "the cdm action returned no keys");
        return;
    }
    int added = rs_live_add_keys(s->live, pf->stream_id, st->keys);
    char *merged = keys_merge(rs_json_obj_str(stream, "decryptionKeys", ""), st->keys);
    const char *err = NULL;
    if (rs_panel_set_stream_keys(&s->state, pf->stream_id, merged, &err) == 0 && rs_state_save(&s->state) != 0)
        log_record(s, pf->stream_id, "error", "keyRotation", NULL, 0, -1, "could not save the new keys");
    free(merged);
    log_recordf(s, pf->stream_id, "info", "keyRotation", NULL, 0, -1,
                "licensed KID %s without restarting the stream (%d new key%s)", kid, added,
                added == 1 ? "" : "s");
}

// A running stream's manifest refresh came back. On success the engine gets the
// new session URL (and headers, mirrors) through the ordinary config re-apply,
// then resumes polling with its buffered segments intact, so viewers keep
// playing. On failure nothing changes here: the engine stays parked, and the
// supervisor's next tick sees the refresh was already tried and restarts the
// stream the usual way.
static void pending_job_finish_manifest_refresh(restream_server_t *s, rs_pending_job *pf) {
    rs_stream_start *st = pf->start;
    const rs_json *stream = rs_panel_find_stream(&s->state, pf->stream_id);
    if (!stream || !rs_live_is_running(s->live, pf->stream_id)) return;
    if (st->err[0] || !st->manifest_applied) {
        log_recordf(s, pf->stream_id, "error", "manifestRefresh", NULL, 0, -1,
                    "could not refresh the session while running: %s — restarting instead",
                    st->err[0] ? st->err : "the manifest action returned no URL");
        return;
    }
    const char *err = NULL;
    if (rs_panel_apply_session_manifest(&s->state, pf->stream_id, st->manifest_url, st->cdn_urls,
                                        st->cdn_headers, st->manifest_headers, st->media_headers,
                                        st->heartbeat_seconds, &err) != 0) {
        log_recordf(s, pf->stream_id, "error", "manifestRefresh", NULL, 0, -1,
                    "could not store the refreshed session: %s — restarting instead", err ? err : "?");
        return;
    }
    if (rs_state_save(&s->state) != 0)
        log_record(s, pf->stream_id, "error", "manifestRefresh", NULL, 0, -1,
                   "could not save the refreshed session URL");
    if (st->proxy_used) {
        const rs_json *owner = provider_of(&s->state, stream);
        if (owner) script_proxy_remember(rs_json_obj_str(owner, "id", ""), st->proxy_used);
    }
    if (live_sync_stream(s, pf->stream_id) != 0 || !rs_live_resume(s->live, pf->stream_id)) {
        log_record(s, pf->stream_id, "error", "manifestRefresh", NULL, 0, -1,
                   "the engine did not take the refreshed session — restarting instead");
        return;
    }
    log_record(s, pf->stream_id, "info", "manifestRefresh", st->manifest_url, 0, -1,
               "session refreshed without restarting the stream");
}

// The engine gave up on a running stream's manifest. For a session-manifest
// stream that is usually an expired signed URL (403 after a few minutes), and
// stopping, waiting restartDelaySeconds and starting cold cost viewers tens of
// seconds of black screen. Run the manifest action in the background instead
// and hand the engine the new URL. Returns true when a refresh is in flight,
// so the caller holds off restarting. One attempt per minute per stream: a
// refresh that does not help falls through to the ordinary restart.
static bool manifest_refresh_try(restream_server_t *s, const rs_json *provider, const rs_json *stream,
                                 rs_json *stimer, double now) {
    const char *id = rs_json_obj_str(stream, "id", "");
    bool busy = false;
    pthread_mutex_lock(&s->pending_mu);
    for (rs_pending_job *pf = s->pending_head; pf && !busy; pf = pf->next)
        busy = !pf->cancelled && pf->stream_id && !strcmp(pf->stream_id, id) &&
               pf->kind == RS_PENDING_MANIFEST_REFRESH;
    pthread_mutex_unlock(&s->pending_mu);
    if (busy) return true;
    if (!rs_json_obj_bool(stream, "sessionManifest", false) ||
        !rs_panel_script_action_allowed(provider, stream, "manifest") ||
        !rs_panel_effective_script_path(provider, stream)[0]) return false;
    if (now - rs_json_obj_num(stimer, "manifestRefreshAt", 0) < 60) return false;
    rs_stream_start *st = stream_start_snapshot(provider, stream, true, false);
    rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
    if (!st || !pf) { stream_start_free(st); free(pf); return false; }
    st->reuse_manifest = false;
    pf->kind = RS_PENDING_MANIFEST_REFRESH;
    pf->stream_id = rs_strdup(id);
    pf->client_ip = rs_strdup("manifest refresh");
    pf->start = st;
    rs_json_obj_set(stimer, "manifestRefreshAt", rs_json_new_num(now));
    if (!pending_job_dispatch(s, NULL, pf)) { pending_job_free(pf); return false; }
    log_record(s, id, "info", "manifestRefresh", NULL, 0, -1,
               "source stopped answering — fetching a new session from the script while the stream keeps playing");
    return true;
}

// Turns the engine's queued key requests into cdm jobs: one per stream at a
// time, through the same key step a start uses, with the KID the engine
// needs. A stream without a cdm action cannot be helped here; the engine
// times out and the restart path takes over.
static void key_requests_dispatch(restream_server_t *s) {
    struct { char sid[160]; char kid[33]; } reqs[32];
    size_t n = 0;
    pthread_mutex_lock(&s->key_req_mu);
    n = s->key_req_n;
    memcpy(reqs, s->key_req, n * sizeof(reqs[0]));
    s->key_req_n = 0;
    pthread_mutex_unlock(&s->key_req_mu);
    for (size_t i = 0; i < n; i++) {
        const rs_json *stream = rs_panel_find_stream(&s->state, reqs[i].sid);
        const rs_json *provider = stream ? provider_of(&s->state, stream) : NULL;
        if (!stream || !provider || !rs_live_is_running(s->live, reqs[i].sid)) continue;
        bool busy = false;
        pthread_mutex_lock(&s->pending_mu);
        for (rs_pending_job *pf = s->pending_head; pf && !busy; pf = pf->next)
            busy = !pf->cancelled && pf->stream_id && !strcmp(pf->stream_id, reqs[i].sid) &&
                   (pf->kind == RS_PENDING_KEY_ROTATION || pf->kind == RS_PENDING_STREAM_START ||
                    pf->kind == RS_PENDING_MANIFEST_REFRESH);
        pthread_mutex_unlock(&s->pending_mu);
        if (busy) continue;  // the engine asks again in 20 s if it still needs it
        if (!stream_wants_drm_discovery(provider, stream)) {
            log_recordf(s, reqs[i].sid, "error", "keyRotation", NULL, 0, -1,
                        "the source moved to KID %s, but this stream has no cdm action to license it",
                        reqs[i].kid);
            continue;
        }
        rs_stream_start *st = stream_start_snapshot(provider, stream, false, true);
        rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
        if (!st || !pf) { stream_start_free(st); free(pf); continue; }
        free(st->required_kid);
        st->required_kid = rs_strdup(reqs[i].kid);
        pf->kind = RS_PENDING_KEY_ROTATION;
        pf->stream_id = rs_strdup(reqs[i].sid);
        pf->client_ip = rs_strdup("key rotation");
        pf->start = st;
        log_recordf(s, reqs[i].sid, "info", "keyRotation", NULL, 0, -1,
                    "licensing KID %s for the running stream", reqs[i].kid);
        if (!pending_job_dispatch(s, NULL, pf)) pending_job_free(pf);
    }
}

// The event loop owns timers and consumes detached script results. A browser
// connection is optional: closing Settings does not cancel scheduled work.
static bool provider_job_busy(restream_server_t *s, const rs_json *provider) {
    const char *pid = rs_json_obj_str(provider, "id", "");
    bool busy = false;
    pthread_mutex_lock(&s->pending_mu);
    for (rs_pending_job *pf = s->pending_head; pf && !busy; pf = pf->next) {
        if (pf->cancelled || !pf->stream_id) continue;
        if (pf->kind == RS_PENDING_SCRIPT)
            busy = !strncmp(pf->stream_id, "script:", 7) && !strcmp(pf->stream_id + 7, pid);
        if (pf->kind == RS_PENDING_STREAM_START || pf->start) {
            const rs_json *streams = rs_json_obj_get(provider, "streams");
            for (size_t i = 0; i < rs_json_arr_len(streams) && !busy; i++)
                busy = !strcmp(rs_json_obj_str(rs_json_arr_at(streams, i), "id", ""), pf->stream_id);
        }
    }
    pthread_mutex_unlock(&s->pending_mu);
    return busy;
}

static rs_json *provider_timer(restream_server_t *s, const char *id) {
    if (!s->provider_timers) s->provider_timers = rs_json_new_obj();
    rs_json *timer = (rs_json *)rs_json_obj_get(s->provider_timers, id);
    if (!timer) {
        rs_json_obj_set(s->provider_timers, id, rs_json_new_obj());
        timer = (rs_json *)rs_json_obj_get(s->provider_timers, id);
    }
    return timer;
}

static bool provider_timer_due(rs_json *timer, const char *name, long long period, double now) {
    char pkey[96]; snprintf(pkey, sizeof(pkey), "%sPeriod", name);
    double deadline = rs_json_obj_num(timer, name, 0);
    if (period <= 0) { rs_json_obj_remove(timer, name); rs_json_obj_remove(timer, pkey); return false; }
    if (deadline <= 0 || rs_json_obj_int(timer, pkey, 0) != period) {
        rs_json_obj_set_int(timer, pkey, period);
        rs_json_obj_set(timer, name, rs_json_new_num(now + (double)period));
        return false;
    }
    if (now < deadline) return false;
    rs_json_obj_set(timer, name, rs_json_new_num(now + (double)period));
    return true;
}

static bool scheduled_stream_eligible(const rs_json *stream, double now) {
    if (!rs_json_obj_bool(stream, "autostart", false) ||
        !strcmp(rs_json_obj_str(stream, "status", "stopped"), "running")) return false;
    double start = rs_json_obj_num(stream, "scriptStart", 0), end = rs_json_obj_num(stream, "scriptEnd", 0);
    return (start <= 0 || start <= now) && (end <= 0 || end > now);
}

static void scheduled_stream_start(restream_server_t *s, const char *id, const char *reason) {
    // Two schedulers (provider restart timer, auto-start events) can reach the
    // same stream; whichever comes second finds it running and leaves it be.
    const rs_json *current = rs_panel_find_stream(&s->state, id);
    if (current && !strcmp(rs_json_obj_str(current, "status", "stopped"), "running")) return;
    if (!reset_idle_provider_session(s, provider_of(&s->state, rs_panel_find_stream(&s->state, id)))) return;
    if (dispatch_stream_start(s, NULL, NULL, id, "scheduler")) return;
    const char *err = NULL;
    char pipeline_err[256] = {0};
    int rc = rs_panel_set_stream_running(&s->state, id, true, &err);
    if (rc == 0 && (live_sync_stream(s, id) != 0 ||
                   pipeline_sync_stream(s, id, pipeline_err, sizeof(pipeline_err)) != 0)) {
        live_stop_stream(s, id); pipeline_stop_stream(id);
        rs_panel_set_stream_running(&s->state, id, false, &err);
        rc = -1; err = pipeline_err[0] ? pipeline_err : "Could not start scheduled stream.";
    }
    if (rc != 0) rs_panel_set_stream_error(&s->state, id, err);
    log_record(s, id, rc == 0 ? "info" : "error", "scheduledStart", NULL, 0, -1, rc == 0 ? reason : err);
    rs_state_save(&s->state);
}

// Takes a backup now. The saved file is what gets copied, so this reflects the
// last successful save, which every panel mutation makes before replying.
static int backup_now(restream_server_t *s, char *name, size_t name_cap) {
    int keep = (int)backup_setting(s, "backupKeep", RS_BACKUP_KEEP_DEFAULT);
    if (rs_state_backup(&s->state, RS_BACKUP_DIR, keep, name, name_cap) != 0) {
        log_record(s, "__panel__", "error", "stateBackup", NULL, 0, -1,
                   "could not write a backup of state.json into " RS_BACKUP_DIR "/");
        return -1;
    }
    s->last_backup_s = (long long)time(NULL);
    log_recordf(s, "__panel__", "info", "stateBackup", NULL, 0, -1,
                "state.json backed up to " RS_BACKUP_DIR "/%s", name);
    return 0;
}

// Once a minute is plenty for an interval measured in hours. The newest file
// on disk seeds the clock, so a restart doesn't take an extra backup.
static void backup_tick(restream_server_t *s) {
    static long long next_check = 0;
    long long now = (long long)time(NULL);
    if (now < next_check) return;
    next_check = now + 60;
    long long hours = backup_setting(s, "backupHours", RS_BACKUP_HOURS_DEFAULT);
    if (hours <= 0) return;
    if (s->last_backup_s < 0) s->last_backup_s = rs_state_last_backup_time(RS_BACKUP_DIR);
    if (now - s->last_backup_s < hours * 3600) return;
    char name[64];
    if (backup_now(s, name, sizeof(name)) != 0) s->last_backup_s = now;  // retry next interval, not every minute
}

static void provider_maintenance(restream_server_t *s) {
    // Unlink finished background work under the lifecycle lock, then apply its
    // results without the lock. Workers never touch the state DOM.
    rs_pending_job *completed = NULL;
    pthread_mutex_lock(&s->pending_mu);
    rs_pending_job **link = &s->pending_head;
    while (*link) {
        rs_pending_job *pf = *link;
        if (pf->conn_id == 0 && pf->done) { *link = pf->next; pf->next = completed; completed = pf; }
        else link = &pf->next;
    }
    pthread_mutex_unlock(&s->pending_mu);
    while (completed) {
        rs_pending_job *pf = completed; completed = pf->next;
        if (!pf->cancelled) {
            if (pf->kind == RS_PENDING_SCRIPT) pending_job_finish_script(s, NULL, pf);
            if (pf->kind == RS_PENDING_STREAM_START) pending_job_finish_stream_start(s, NULL, pf);
            if (pf->kind == RS_PENDING_KEY_ROTATION) pending_job_finish_key_rotation(s, pf);
            if (pf->kind == RS_PENDING_MANIFEST_REFRESH) pending_job_finish_manifest_refresh(s, pf);
            if (pending_job_is_source_recovery(pf)) pending_source_finish(s, NULL, pf);
        }
        pending_job_free(pf);
    }
    key_requests_dispatch(s);

    double now = now_ms() / 1000.0;
    const rs_json *providers = rs_json_obj_get(s->state.root, "providers");
    bool changed = false;
    for (size_t p = 0; p < rs_json_arr_len(providers); p++) {
        rs_json *provider = (rs_json *)rs_json_arr_at(providers, p);
        const char *pid = rs_json_obj_str(provider, "id", "");
        rs_json *timer = provider_timer(s, pid);
        if (rs_provider_option_bool(provider, "autoRemoveFinishedEvents")) {
            const rs_json *streams = rs_json_obj_get(provider, "streams");
            for (size_t j = rs_json_arr_len(streams); j > 0; j--) {
                const rs_json *stream = rs_json_arr_at(streams, j - 1);
                double end = rs_json_obj_num(stream, "scriptEnd", 0);
                if (strcmp(rs_json_obj_str(stream, "sourceType", ""), "event") || end <= 0 || end > now) continue;
                char *id = rs_strdup(rs_json_obj_str(stream, "id", ""));
                live_stop_stream(s, id); pipeline_stop_stream(id);
                const char *err = NULL;
                rs_panel_delete_stream(&s->state, id, &err);
                log_record(s, id, "info", "eventRemoved", NULL, 0, -1, "event reached its scheduled end");
                rs_json_obj_remove(s->provider_timers, id);
                free(id); changed = true;
                streams = rs_json_obj_get(provider, "streams");
            }
        }
        long long refresh = rs_provider_option_bool(provider, "autoRefreshEvents") &&
            rs_panel_script_action_allowed(provider, NULL, "events") && rs_json_obj_str(provider, "scriptPath", "")[0]
            ? rs_provider_option_int(provider, "eventsRefreshSeconds") : 0;
        if (!provider_job_busy(s, provider) && provider_timer_due(timer, "events", refresh, now))
            run_provider_script(s, NULL, provider, "events", NULL);

        const rs_json *streams = rs_json_obj_get(provider, "streams");
        for (size_t j = 0; j < rs_json_arr_len(streams); j++) {
            const rs_json *stream = rs_json_arr_at(streams, j);
            const char *id = rs_json_obj_str(stream, "id", "");
            rs_json *stimer = provider_timer(s, id);
            bool running = !strcmp(rs_json_obj_str(stream, "status", "stopped"), "running");
            // On Demand: stop once nobody has requested or been served anything
            // for RS_OD_IDLE_S. A stream started from the panel gets the same
            // grace from the moment it is first seen running.
            if (running && rs_json_obj_bool(stream, "onDemand", false) &&
                !rs_json_obj_bool(stream, "directSource", false)) {
                double seen = rs_json_obj_num(stimer, "onDemandSeenAt", 0);
                if (seen <= 0) {
                    rs_json_obj_set(stimer, "onDemandSeenAt", rs_json_new_num(now));
                } else if (now - seen >= RS_OD_IDLE_S && rs_metrics_active_clients(s->metrics, id) == 0) {
                    char *sid = rs_strdup(id);
                    rs_json_obj_remove(s->provider_timers, sid);  // drops stimer too
                    live_stop_stream(s, sid);
                    pipeline_stop_stream(sid);
                    const char *err = NULL;
                    rs_panel_set_stream_running(&s->state, sid, false, &err);
                    log_recordf(s, sid, "info", "onDemandStop", NULL, 0, -1,
                                "On Demand: no viewers for %.0f seconds; stream stopped", RS_OD_IDLE_S);
                    free(sid);
                    changed = true;
                    continue;
                }
            }
            double viewer_at = rs_json_obj_num(stimer, "bufferedViewerAt", 0);
            if (viewer_at > 0 && (!running || now - viewer_at >= 30.0)) {
                rs_json_obj_remove(stimer, "bufferedViewerAt");
                pipeline_stop_stream(id);
                log_record(s, id, "info", "hlsBufferIdle", NULL, 0, -1,
                           "No HLS viewer requests for 30 seconds; downloader stopped.");
            }
            if (!running && g_pipeline_running && g_pipeline_running(id)) pipeline_stop_stream(id);
            int condition = running ? rs_live_condition(s->live, id) : 0;
            double healthy_since = rs_json_obj_num(stimer, "healthySince", 0);
            if (!running || condition) rs_json_obj_remove(stimer, "healthySince");
            else if (healthy_since <= 0) rs_json_obj_set(stimer, "healthySince", rs_json_new_num(now));
            else if (now - healthy_since >= 10) rs_json_obj_remove(stimer, "failures");
            bool fallback_active = rs_json_obj_bool(stimer, "fallback", false);
            if (running && (condition == 1 || condition == 2) && !fallback_active &&
                rs_provider_option_bool(provider, "offAirFallback") &&
                rs_provider_option_str(provider, "offAirFallbackUrl")[0]) {
                live_stop_stream(s, id);
                rs_json_obj_set_bool(stimer, "fallback", true);
                live_sync_stream(s, id);
                log_record(s, id, "info", "offAirFallback", NULL, 0, -1, "primary unavailable; switched to the provider fallback MPD");
                condition = 0;
            }
            bool restart = condition == 1 ? !rs_provider_option_bool(provider, "noRestartOnError") :
                           condition == 2 ? rs_provider_option_bool(provider, "restartFinishedBroadcast") : condition == 3;
            if (fallback_active && condition) restart = true;
            // Errors on a session-manifest stream get a refresh in place first.
            if (condition == 1 && !fallback_active && manifest_refresh_try(s, provider, stream, stimer, now))
                condition = 0;
            if (condition && (restart || condition == 1)) {
                // Read the engine's last error before stopping it frees it.
                char engine_err[256] = "";
                rs_live_last_error(s->live, id, engine_err, sizeof(engine_err));
                // "Upstream returned HTTP 403. - <html>…": keep the status, not
                // the error page the origin sent with it.
                char *page = strstr(engine_err, ". - ");
                if (page) page[1] = '\0';
                live_stop_stream(s, id); pipeline_stop_stream(id);
                const char *err = NULL;
                rs_panel_set_stream_running(&s->state, id, false, &err);
                // Say why on the stream: a stop nobody clicked is otherwise
                // indistinguishable from a manual one.
                char why[400];
                if (condition == 2)
                    snprintf(why, sizeof(why), "Stopped: the source ended the broadcast (its playlist finished)%s",
                             restart ? "; restarting" : ". Restart finished broadcast is off.");
                else if (condition == 3)
                    snprintf(why, sizeof(why), "Restarting: the source changed its tracks.");
                else if (strncmp(engine_err, "Wrong decryption keys", 21) == 0) {
                    snprintf(why, sizeof(why), "Stopped: %s%s", engine_err,
                             restart ? " — restarting to fetch new keys" : "");
                    // Hand the KID to the next start so its key step licenses it.
                    const char *at = strstr(engine_err, "under KID ");
                    if (at && strlen(at + 10) >= 32) {
                        char kid[33];
                        memcpy(kid, at + 10, 32); kid[32] = '\0';
                        rs_panel_set_stream_required_kid(&s->state, id, kid);
                    }
                }
                else
                    snprintf(why, sizeof(why), "Stopped: the source stopped delivering media%s%s%s",
                             engine_err[0] ? " (" : "", engine_err, engine_err[0] ? ")" : "");
                rs_panel_set_stream_error(&s->state, id, why);
                running = false; changed = true;
                double delay = (double)rs_provider_option_int(provider, "restartDelaySeconds");
                if (condition == 1 && rs_provider_option_bool(provider, "coolDownAutoRestart")) {
                    int failures = (int)rs_json_obj_int(stimer, "failures", 0) + 1;
                    rs_json_obj_set_int(stimer, "failures", failures < 20 ? failures : 20);
                    if (delay < 1) delay = 1;
                    double cap = delay > 300 ? delay : 300;
                    for (int k = 1; k < failures && delay < cap; k++) delay *= 2;
                    if (delay > cap) delay = cap;
                }
                if (restart) {
                    rs_json_obj_set(stimer, "restartAt", rs_json_new_num(now + delay));
                    rs_panel_set_stream_restart_pending(&s->state, id, true);
                }
                log_record(s, id, condition == 1 ? "error" : "info", "providerRestart", NULL, 0, -1,
                    restart ? "pipeline restart scheduled by provider policy" : "pipeline stopped; no restart on error is enabled");
            }
            // The timer lives in memory; restartPending is its saved twin. A
            // restart, deploy or reboot inside restartDelaySeconds used to
            // leave the stream stopped for good.
            if (!running && rs_json_obj_bool(stream, "restartPending", false) &&
                rs_json_obj_num(stimer, "restartAt", 0) <= 0) {
                rs_json_obj_set(stimer, "restartAt",
                                rs_json_new_num(now + (double)rs_provider_option_int(provider, "restartDelaySeconds")));
                log_record(s, id, "info", "providerRestart", NULL, 0, -1,
                           "restart scheduled before the server restarted; restarting");
            }
            double restart_at = rs_json_obj_num(stimer, "restartAt", 0);
            if (restart_at > 0 && restart_at <= now && !provider_job_busy(s, provider)) {
                rs_json_obj_remove(stimer, "restartAt");
                rs_panel_set_stream_restart_pending(&s->state, id, false);
                changed = true;
                scheduled_stream_start(s, id, "provider restart timer");
            } else if (provider_timer_due(stimer, "restart", running ? rs_provider_option_int(provider, "autoRestartPeriodSeconds") : 0, now)) {
                live_stop_stream(s, id); pipeline_stop_stream(id);
                const char *err = NULL;
                rs_panel_set_stream_running(&s->state, id, false, &err);
                rs_json_obj_set(stimer, "restartAt", rs_json_new_num(now + (double)rs_provider_option_int(provider, "restartDelaySeconds")));
                rs_panel_set_stream_restart_pending(&s->state, id, true);
                rs_json_obj_remove(stimer, "fallback");
                log_record(s, id, "info", "scheduledRestart", NULL, 0, -1, "provider autorestart period elapsed");
                changed = true;
            }
        }
        // Auto-start events: each event is started once when its Start time
        // arrives. One start per tick (each runs the provider's scripts), and
        // never past Max streams concurrency — checked here, before any script
        // runs, since the cap is otherwise only enforced once a start finishes.
        // Any event inside its window that is not running gets (re)started —
        // whether it never started, or a revoked session / failing source /
        // failed restart stopped it — except one a person stopped with the
        // Stop button (`stoppedByUser`, cleared by a manual start).
        if (rs_provider_option_bool(provider, "autoStartEvents") && !provider_job_busy(s, provider)) {
            size_t n = rs_json_arr_len(streams);
            long long limit = rs_provider_option_int(provider, "maxStreamsConcurrency");
            long long active = 0;
            for (size_t j = 0; j < n; j++) {
                const rs_json *stream = rs_json_arr_at(streams, j);
                if (strcmp(rs_json_obj_str(stream, "status", "stopped"), "running")) continue;
                active++;
                // Running again: a later failure starts its back-off afresh.
                rs_json_obj_remove(provider_timer(s, rs_json_obj_str(stream, "id", "")), "autoStartTries");
            }
            for (size_t j = 0; j < n && (limit <= 0 || active < limit); j++) {
                rs_json *stream = (rs_json *)rs_json_arr_at(streams, j);
                if (strcmp(rs_json_obj_str(stream, "sourceType", ""), "event") ||
                    rs_json_obj_bool(stream, "stoppedByUser", false) ||
                    !strcmp(rs_json_obj_str(stream, "status", "stopped"), "running")) continue;
                double start = rs_json_obj_num(stream, "scriptStart", 0), end = rs_json_obj_num(stream, "scriptEnd", 0);
                if (start > now || (end > 0 && end <= now)) continue;
                const char *id = rs_json_obj_str(stream, "id", "");
                rs_json *stimer = provider_timer(s, id);
                if (rs_json_obj_num(stimer, "autoStartNext", 0) > now) continue;
                // Keep trying for as long as the event's window is open — a
                // provider slot frees up, or the programme actually goes live —
                // backing off so a refused event isn't hammered: Restart delay
                // (at least 30 s), doubling per attempt, at most 10 minutes.
                long long tries = rs_json_obj_int(stimer, "autoStartTries", 0);
                double retry = (double)rs_provider_option_int(provider, "restartDelaySeconds");
                if (retry < 30) retry = 30;
                for (long long k = 0; k < tries && retry < 600; k++) retry *= 2;
                if (retry > 600) retry = 600;
                rs_json_obj_set_int(stimer, "autoStartTries", tries + 1);
                rs_json_obj_set(stimer, "autoStartNext", rs_json_new_num(now + retry));
                char *sid = rs_strdup(id);
                scheduled_stream_start(s, sid, tries ? "auto-start events: retrying the start" : "auto-start events: its start time has arrived");
                free(sid);
                break;
            }
        }
        static const char *options[] = {"sequentialAutostartPeriodSeconds", "randomAutostartPeriodSeconds"};
        for (size_t mode = 0; mode < 2; mode++) {
            if (provider_job_busy(s, provider) || !provider_timer_due(timer, options[mode], rs_provider_option_int(provider, options[mode]), now)) continue;
            size_t n = rs_json_arr_len(streams), chosen = n, eligible = 0;
            size_t cursor = n ? (size_t)rs_json_obj_int(timer, "cursor", 0) % n : 0;
            for (size_t j = 0; j < n; j++) {
                size_t index = mode ? j : (cursor + j) % n;
                if (!scheduled_stream_eligible(rs_json_arr_at(streams, index), now)) continue;
                if (!mode) { chosen = index; break; }
                if ((size_t)rand() % ++eligible == 0) chosen = index;
            }
            if (chosen < n) {
                const char *id = rs_json_obj_str(rs_json_arr_at(streams, chosen), "id", "");
                scheduled_stream_start(s, id, mode ? "random provider autostart" : "sequential provider autostart");
                rs_json_obj_set_int(timer, "cursor", (long long)(chosen + 1));
            }
        }
    }
    // Discard timers for deleted providers/streams to keep memory bounded.
    for (size_t i = rs_json_obj_len(s->provider_timers); i > 0; i--) {
        const char *id = rs_json_obj_key_at(s->provider_timers, i - 1);
        if (!find_provider_by_id(&s->state, id) && !rs_panel_find_stream(&s->state, id))
            rs_json_obj_remove(s->provider_timers, id);
    }
    if (changed) { rs_state_save(&s->state); webhook_rebuild_targets(s); }
}

// Serves the DASH master playlist. The engine renders it in the background and
// only publishes it once every rendition it points at can actually answer, so
// a player never gets a master whose variant playlists 404.
static void serve_dash_master(restream_server_t *server, struct mg_connection *c,
                              struct mg_http_message *hm, const rs_json *stream) {
    const char *stream_id = rs_json_obj_str(stream, "id", "");
    if (!server->live) {
        reply_error(c, 501, "DASH playback needs the fetch and MPD handlers, which this "
                            "build does not register. Use an HLS (.m3u8) source.");
        return;
    }

    // Normally a no-op: the engine was started when the stream was started.
    // It matters when a stream was started before this code was deployed, or
    // when the engine was reaped after an earlier stop.
    live_sync_stream(server, stream_id);

    char *master = rs_live_master_playlist(server->live, stream_id);
    if (!master) {
        // Answer immediately; never wait for the engine here.
        //
        // This used to block the event loop for up to six seconds on a cold
        // start. mongoose is single-threaded, so that is not a wait on *this*
        // stream — it is the entire server stopped, every other stream's
        // playlist reloads and segment reads included. A stream whose origin
        // never answers (geo-blocked, dead URL) is never ready, so every
        // request for it stalled everything for the full timeout, and healthy
        // streams showed up in players as playlist and segment timeouts.
        //
        // 503 + Retry-After is what a warming stream should say anyway: every
        // player retries a manifest, so a cold start costs one retry instead
        // of a server-wide freeze.
        log_record(server, stream_id, "info", "masterCold", NULL, 0, -1,
                   "engine still warming up — 503 so the player retries");
    }
    if (!master) {
        char *status = rs_live_status_line(server->live, stream_id);
        log_record(server, stream_id, "error", "master", NULL, 503, -1,
                   status ? status : "engine not ready yet");
        rs_free(status);
        mg_http_reply(c, 503, RS_CORS_HEADERS "Content-Type: text/plain\r\nRetry-After: 2\r\n"
                              "Cache-Control: no-store\r\n",
                      "The stream is still starting up. Retry shortly.\n");
        return;
    }

    char *key = playback_key(hm);
    char *routed = playlist_with_playback_key(master, key);
    free(key);
    rs_free(master);
    if (!routed) { reply_error(c, 500, "Out of memory rewriting the master playlist."); return; }
    log_record(server, stream_id, "info", "master", NULL, 200,
               (long long)strlen(routed), "master playlist served");
    mg_http_reply(c, 200, RS_CORS_HEADERS "Content-Type: application/vnd.apple.mpegurl; charset=utf-8\r\n"
                          "Cache-Control: no-store\r\n",
                  "%s", routed);
    rs_free(routed);
}

// Serves one representation's media playlist. This is the hot path — a live
// player reloads it every target-duration seconds — so it does nothing but copy
// the string the representation's worker already rendered.
static void serve_dash_media(restream_server_t *server, struct mg_connection *c,
                             struct mg_http_message *hm, const rs_json *stream, const char *rep) {
    const char *stream_id = rs_json_obj_str(stream, "id", "");
    if (!server->live) {
        reply_error(c, 501, "DASH playback needs the fetch and MPD handlers, which this "
                            "build does not register. Use an HLS (.m3u8) source.");
        return;
    }

    char *playlist = rs_live_media_playlist(server->live, stream_id, rep);
    if (!playlist) {
        char *status = rs_live_status_line(server->live, stream_id);
        log_recordf(server, stream_id, "error", "playlist", NULL, 503, -1,
                    "%s: no window yet (%s)", rep, status ? status : "engine not running");
        rs_free(status);
        mg_http_reply(c, 503, RS_CORS_HEADERS "Content-Type: text/plain\r\nRetry-After: 1\r\n"
                              "Cache-Control: no-store\r\n",
                      "The stream is still starting up. Retry shortly.\n");
        return;
    }

    char *key = playback_key(hm);
    char *routed = playlist_with_playback_key(playlist, key);
    free(key);
    rs_free(playlist);
    if (!routed) { reply_error(c, 500, "Out of memory rewriting the media playlist."); return; }
    log_recordf(server, stream_id, "info", "playlist", NULL, 200, (long long)strlen(routed),
                "%s: media playlist served", rep);
    mg_http_reply(c, 200, RS_CORS_HEADERS "Content-Type: application/vnd.apple.mpegurl; charset=utf-8\r\n"
                          "Cache-Control: no-store\r\n",
                  "%s", routed);
    rs_free(routed);
}

// --- direct links -----------------------------------------------------------
//
// Two shapes of "no playlist, one connection, bytes keep coming":
//
//   /direct/<id>[/<rep>]     one rendition as a fragmented-MP4 byte tail
//   /direct/<id>[/<rep>].ts  video and audio muxed together as MPEG-TS
//
// Both exist because HLS costs a round trip per segment per rendition plus a
// playlist reload to learn the segment even exists. A direct link pays that
// once, at connect. The fMP4 tail is the cheaper of the two (the bytes are
// already in the engine's queue, so serving is a memcpy) but carries one
// rendition, so a player gets either picture or sound. The .ts variant runs
// both renditions through rs_mpegts and hands over a single conventional
// stream, which is what a player pointed at a raw URL actually expects.
//
// Neither is served from a worker thread: the pump runs on the event loop's own
// timer, and every byte it moves is already in memory.

#define RS_DIRECT_MARKER 'D'   // fMP4 byte-tail viewer
#define RS_TSMUX_MARKER  'T'   // muxed MPEG-TS viewer

// How often the pump moves new segments to viewers. Segments arrive every few
// seconds, so this only bounds the added latency, not the throughput.
#define RS_DIRECT_PUMP_MS 500

// Per-viewer socket buffer ceiling. A viewer whose link is slower than the
// stream's bitrate would otherwise grow mongoose's send buffer until the
// process runs out of memory. At the cap the pump stops feeding it: an fMP4
// tail is dropped (its stream can't survive a hole), while a TS viewer is
// re-seated at the live edge on the next tick, which is exactly the resync a
// TS decoder is built for.
#define RS_DIRECT_SEND_CAP (8u * 1024u * 1024u)

// Segments handed to one viewer (or one mux) per tick. A viewer that just
// connected catches up over a few ticks instead of memcpying the whole window
// into the send buffer at once.
#define RS_DIRECT_BURST 2

// How far back from the live edge a new viewer starts. The engine holds
// keepSegments (typically 10-60) of history, and starting at the oldest of them
// would hand someone who just connected a minute of stale media to play through
// before reaching live. With no configured buffer, two segments are enough to
// open on a keyframe; with one, its requested duration becomes the preroll.
#define RS_DIRECT_PREROLL 2

// The sequence a viewer should start after. -1 ("everything held") when the
// queue is still empty.
static long long direct_start_seq(const rs_live_rep_desc *rep, int buffer_seconds) {
    if (!rep->held) return -1;
    double duration = rep->segment_duration > 0.01 ? rep->segment_duration : 2.0;
    long long buffered = buffer_seconds > 0
                             ? (long long)((double)buffer_seconds / duration + 0.999) : 0;
    if (buffered < RS_DIRECT_PREROLL) buffered = RS_DIRECT_PREROLL;
    long long start = rep->newest_seq - buffered;
    if (start < rep->oldest_seq) start = rep->oldest_seq;
    return start - 1;  // take_after is exclusive
}

// One fMP4 byte-tail viewer.
typedef struct rs_direct_client {
    struct rs_direct_client *next;
    unsigned long conn_id;
    char *stream_id;
    int rep_index;
    bool sent_init;
    long long last_seq;
    double next_due;
    char *identity, *ip, *ua;
} rs_direct_client;

// The muxed output for one stream, shared by every .ts viewer of it. Muxing
// once and fanning out is what keeps a second viewer free; it also means every
// viewer sees the same byte stream, so a join point is a join point for all.
// 24 MB is ~27 s of a 7 Mbit/s 720p feed. 8 MB held barely two 3.5 MB
// segments (~9 s), so a restreamer reading at live pace slipped out of the
// window and was jumped to the live edge, losing the bytes in between, over a
// hundred times an hour on production Disney streams.
#define RS_TS_RING_CAP   (24u * 1024u * 1024u)
#define RS_TS_MAX_JOINS  128

// Pumps a rendition may produce nothing for before the mux stops waiting on it.
// Comfortably longer than a segment duration plus a slow poll, so an ordinary
// hiccup never trips it.
#define RS_TS_STALL_TICKS 30   // 15 s at RS_DIRECT_PUMP_MS

// How long a mux outlives its last viewer. Tearing it down the instant someone
// disconnects means the next viewer — a player reconnecting after a hiccup, or
// simply the next person to open the link — pays for a fresh bind, preroll and
// track alignment before a single byte arrives, which can take longer than a
// client's own timeout. Lingering keeps a warm ring for the reconnect, at the
// cost of muxing a few more seconds of a stream nobody is watching.
#define RS_TS_LINGER_TICKS 20  // 10 s at RS_DIRECT_PUMP_MS

#define RS_TS_HLS_WAITERS 32
#define RS_TS_HLS_SEGMENTS 6      // segments listed in the TS-HLS playlist
// The first playlist waits for a cushion: players start three segments from
// the end, so a list of two put them at the first segment with ~8 s in hand
// (TV4's 3.84 s segments) and every late origin publish froze playback. Three
// segments, or two that already add up to RS_TS_HLS_MIN_SECONDS for sources
// with long segments, so those don't wait longer than they need to.
#define RS_TS_HLS_MIN_READY 3     // complete segments before the first playlist is served
#define RS_TS_HLS_MIN_SECONDS 12.0
#define RS_TS_HLS_WAIT_S 30.0     // how long a first playlist request is held
#define RS_TS_HLS_ALIVE_S 15.0    // a TS-HLS player counts as a viewer this long after a request

typedef struct rs_ts_retired {
    struct rs_ts_retired *next;
    rs_tsout *out;
} rs_ts_retired;

// One native TS destination attached to a stream's shared mux session.
typedef struct rs_ts_sink {
    struct rs_ts_sink *next;
    rs_tsout *out;
    char *mode;
    char *target;
    uint64_t generation;
    uint64_t pos;
    bool seated;
} rs_ts_sink;

typedef struct rs_ts_session {
    struct rs_ts_session *next;
    char *stream_id;
    rs_ts_mux *mux;
    // Native TS outputs (SRT/UDP/custom pipe). Each consumes the shared ring
    // like a viewer but keeps the session alive without any HTTP viewer and
    // re-seats itself at the newest join point whenever its destination
    // connects or falls behind.
    rs_ts_sink *sinks;
    bool bound;             // every rendition's init has been handed to the mux
    size_t ntracks;
    struct {
        int rep_index;
        int track;          // rs_mpegts handle
        long long last_seq;
        int idle_ticks;     // pumps in a row that produced nothing
        bool ended;         // given up on; no longer gates the other track
        double next_due;    // clocked playout; prevents instantly draining the buffer
    } tracks[RS_TS_MAX_TRACKS];

    // Recent output, as a byte window with absolute positions so a viewer's
    // cursor stays meaningful after the oldest bytes are dropped.
    uint8_t *ring;
    size_t ring_len;
    uint64_t ring_base;     // absolute position of ring[0]
    uint64_t joins[RS_TS_MAX_JOINS];
    size_t njoins;
    // TS-over-HLS (/play/<id>/ts.m3u8) cuts the ring into segments at the join
    // points: segment k runs from joins[k] to joins[k+1]. Each join carries the
    // video PTS found there (seconds, <0 when unreadable) for exact EXTINFs,
    // and join_seq_base numbers joins[0] so media sequences survive the oldest
    // joins scrolling away.
    double join_pts[RS_TS_MAX_JOINS];
    uint64_t join_seq_base;
    uint64_t disc_seq;  // first segment after a mux rebuild (EXT-X-DISCONTINUITY); UINT64_MAX = none
    double hls_seen;  // last TS-HLS request, seconds; keeps the mux alive like a viewer
    struct { unsigned long conn_id; double deadline; char *key; } hls_wait[RS_TS_HLS_WAITERS];
    int nhls_wait;    // playlist requests held until the first segments exist

    int viewers;
    int idle_pumps;   // consecutive pumps with no viewer; see RS_TS_LINGER_TICKS
} rs_ts_session;

// One muxed-TS viewer. `pos` is an absolute position in its session's stream.
typedef struct rs_ts_client {
    struct rs_ts_client *next;
    unsigned long conn_id;
    char *stream_id;
    uint64_t pos;
    bool seated;            // has been placed at a join point
    char *identity, *ip, *ua;
} rs_ts_client;

static struct mg_connection *conn_by_id(restream_server_t *s, unsigned long id) {
    for (struct mg_connection *c = s->mgr.conns; c != NULL; c = c->next)
        if (c->id == id) return c;
    return NULL;
}

static void direct_client_free(rs_direct_client *d) {
    if (!d) return;
    rs_free(d->stream_id);
    rs_free(d->identity);
    rs_free(d->ip);
    rs_free(d->ua);
    free(d);
}

static void ts_client_free(rs_ts_client *t) {
    if (!t) return;
    rs_free(t->stream_id);
    rs_free(t->identity);
    rs_free(t->ip);
    rs_free(t->ua);
    free(t);
}

static void ts_session_free(rs_ts_session *s) {
    if (!s) return;
    for (int i = 0; i < s->nhls_wait; i++) free(s->hls_wait[i].key);
    rs_ts_mux_destroy(s->mux);
    while (s->sinks) {
        rs_ts_sink *sink = s->sinks;
        s->sinks = sink->next;
        rs_tsout_destroy(sink->out);
        rs_free(sink->mode);
        rs_free(sink->target);
        free(sink);
    }
    rs_free(s->stream_id);
    free(s->ring);
    free(s);
}

// Drops every viewer registration belonging to a closed connection. Called from
// MG_EV_CLOSE, so a viewer that just walks away is reaped immediately rather
// than on the next failed send.
static void direct_forget_conn(restream_server_t *s, unsigned long conn_id) {
    for (rs_direct_client **pp = &s->direct_head; *pp;) {
        if ((*pp)->conn_id == conn_id) {
            rs_direct_client *dead = *pp;
            *pp = dead->next;
            direct_client_free(dead);
        } else {
            pp = &(*pp)->next;
        }
    }
    for (rs_ts_client **pp = &s->ts_head; *pp;) {
        if ((*pp)->conn_id == conn_id) {
            rs_ts_client *dead = *pp;
            *pp = dead->next;
            for (rs_ts_session *sess = s->ts_sessions; sess; sess = sess->next)
                if (strcmp(sess->stream_id, dead->stream_id) == 0 && sess->viewers > 0)
                    sess->viewers--;
            ts_client_free(dead);
        } else {
            pp = &(*pp)->next;
        }
    }
}

static rs_ts_session *ts_session_find(restream_server_t *s, const char *stream_id) {
    for (rs_ts_session *sess = s->ts_sessions; sess; sess = sess->next)
        if (strcmp(sess->stream_id, stream_id) == 0) return sess;
    return NULL;
}

static rs_ts_session *ts_session_open(restream_server_t *s, const char *stream_id);

static void tsout_retire(restream_server_t *s, rs_tsout *out) {
    if (!out) return;
    rs_tsout_stop(out);
    rs_ts_retired *r = s ? (rs_ts_retired *)calloc(1, sizeof(*r)) : NULL;
    if (!r) {
        rs_tsout_destroy(out);
        return;
    }
    r->out = out;
    r->next = s->tsout_retired;
    s->tsout_retired = r;
}

static void tsout_reap(restream_server_t *s, bool all) {
    if (!s) return;
    rs_ts_retired **pp = &s->tsout_retired;
    while (*pp) {
        rs_ts_retired *r = *pp;
        if (all || rs_tsout_finished(r->out)) {
            *pp = r->next;
            rs_tsout_destroy(r->out);
            free(r);
        } else {
            pp = &r->next;
        }
    }
}

static void ts_output_detach_all(restream_server_t *s, rs_ts_session *sess) {
    if (!sess) return;
    while (sess->sinks) {
        rs_ts_sink *sink = sess->sinks;
        sess->sinks = sink->next;
        tsout_retire(s, sink->out);
        rs_free(sink->mode);
        rs_free(sink->target);
        free(sink);
    }
}

static void tsout_log_cb(void *ctx, const char *stream_id, const char *level,
                         const char *event, const char *message) {
    restream_server_t *s = (restream_server_t *)ctx;
    if (s) log_record(s, stream_id, level, event, NULL, 0, -1, message);
}

#define RS_TS_MAX_SINKS 32
typedef struct {
    const char *mode;
    const char *target;
} ts_desired_sink;

static int collect_ts_sinks(const rs_json *stream, ts_desired_sink *desired,
                            size_t *out_count, char *errbuf, size_t errbuf_len) {
    size_t n = 0;
    const char *mode = rs_json_obj_str(stream, "outputMode", "hls");
    const char *target = rs_json_obj_str(stream, "outputTarget", "");
    if (strcmp(mode, "hls") != 0) {
        char perr[256] = {0};
        if (rs_tsout_probe(mode, target, perr, sizeof(perr)) != 0) {
            if (errbuf && errbuf_len)
                snprintf(errbuf, errbuf_len, "%s", perr[0] ? perr : "invalid primary TS output");
            return -1;
        }
        desired[n].mode = mode;
        desired[n].target = target;
        n++;
    }
    const rs_json *extra = rs_json_obj_get(stream, "tsOutputs");
    for (size_t i = 0; i < rs_json_arr_len(extra); i++) {
        const rs_json *item = rs_json_arr_at(extra, i);
        const char *em = rs_json_obj_str(item, "mode", "");
        const char *et = rs_json_obj_str(item, "target", "");
        if (!em[0] || !et[0]) continue;
        if (n >= RS_TS_MAX_SINKS) {
            if (errbuf && errbuf_len)
                snprintf(errbuf, errbuf_len, "too many native TS outputs (max %d)", RS_TS_MAX_SINKS);
            return -1;
        }
        char perr[256] = {0};
        if (rs_tsout_probe(em, et, perr, sizeof(perr)) != 0) {
            if (errbuf && errbuf_len)
                snprintf(errbuf, errbuf_len, "tsOutputs[%lu] (%s): %s", (unsigned long)i, em,
                         perr[0] ? perr : "invalid target");
            return -1;
        }
        desired[n].mode = em;
        desired[n].target = et;
        n++;
    }
    *out_count = n;
    return 0;
}

static int ts_output_sync_stream(restream_server_t *s, const char *stream_id,
                                 char *errbuf, size_t errbuf_len) {
    if (!s || !stream_id || !stream_id[0]) return -1;
    const rs_json *stream = rs_panel_find_stream(&s->state, stream_id);
    if (!stream) return -1;
    bool allowed = !rs_json_obj_bool(stream, "directSource", false) && stream_uses_engine(stream);
    rs_ts_session *sess = ts_session_find(s, stream_id);
    if (!allowed) {
        if (sess) ts_output_detach_all(s, sess);
        return 0;
    }
    ts_desired_sink desired[RS_TS_MAX_SINKS];
    size_t ndesired = 0;
    if (collect_ts_sinks(stream, desired, &ndesired, errbuf, errbuf_len) != 0) return -1;
    if (ndesired == 0) {
        if (sess) ts_output_detach_all(s, sess);
        return 0;
    }
    if (!sess) sess = ts_session_open(s, stream_id);
    if (!sess) {
        if (errbuf && errbuf_len) snprintf(errbuf, errbuf_len, "out of memory creating the TS output session");
        return -1;
    }
    bool same = true;
    size_t i = 0;
    for (rs_ts_sink *sink = sess->sinks; sink; sink = sink->next, i++) {
        if (i >= ndesired || strcmp(sink->mode, desired[i].mode) != 0 ||
            strcmp(sink->target, desired[i].target) != 0) {
            same = false;
            break;
        }
    }
    if (same && i == ndesired) return 0;

    ts_output_detach_all(s, sess);
    rs_ts_sink **tail = &sess->sinks;
    for (size_t k = 0; k < ndesired; k++) {
        char err[256] = {0};
        rs_tsout *out = rs_tsout_create(stream_id, desired[k].mode, desired[k].target,
                                        tsout_log_cb, s, err, sizeof(err));
        if (!out) {
            if (errbuf && errbuf_len)
                snprintf(errbuf, errbuf_len, "%s", err[0] ? err : "invalid TS output settings");
            ts_output_detach_all(s, sess);
            return -1;
        }
        if (rs_tsout_start(out, err, sizeof(err)) != 0) {
            rs_tsout_destroy(out);
            if (errbuf && errbuf_len)
                snprintf(errbuf, errbuf_len, "%s", err[0] ? err : "could not start the TS output");
            ts_output_detach_all(s, sess);
            return -1;
        }
        rs_ts_sink *sink = (rs_ts_sink *)calloc(1, sizeof(*sink));
        if (!sink) {
            rs_tsout_destroy(out);
            if (errbuf && errbuf_len) snprintf(errbuf, errbuf_len, "out of memory");
            ts_output_detach_all(s, sess);
            return -1;
        }
        sink->out = out;
        sink->mode = rs_strdup(desired[k].mode);
        sink->target = rs_strdup(desired[k].target);
        if (!sink->mode || !sink->target) {
            rs_tsout_destroy(out);
            rs_free(sink->mode);
            rs_free(sink->target);
            free(sink);
            if (errbuf && errbuf_len) snprintf(errbuf, errbuf_len, "out of memory");
            ts_output_detach_all(s, sess);
            return -1;
        }
        *tail = sink;
        tail = &sink->next;
        log_recordf(s, stream_id, "info", "tsOutput", NULL, 0, -1,
                    "native MPEG-TS output configured: %s", sink->mode);
    }
    return 0;
}

static void ts_output_stop_stream(restream_server_t *s, const char *stream_id) {
    if (!s || !stream_id) return;
    rs_ts_session *sess = ts_session_find(s, stream_id);
    if (sess) ts_output_detach_all(s, sess);
}

static rs_ts_session *ts_session_open(restream_server_t *s, const char *stream_id) {
    rs_ts_session *sess = ts_session_find(s, stream_id);
    if (sess) return sess;
    sess = (rs_ts_session *)calloc(1, sizeof(*sess));
    if (!sess) return NULL;
    sess->mux = rs_ts_mux_create();
    sess->ring = (uint8_t *)malloc(RS_TS_RING_CAP);
    sess->stream_id = rs_strdup(stream_id);
    if (!sess->mux || !sess->ring || !sess->stream_id) {
        ts_session_free(sess);
        return NULL;
    }
    sess->disc_seq = UINT64_MAX;
    sess->next = s->ts_sessions;
    s->ts_sessions = sess;
    return sess;
}

static void ts_session_close(restream_server_t *s, const char *stream_id) {
    for (rs_ts_session **pp = &s->ts_sessions; *pp;) {
        if (strcmp((*pp)->stream_id, stream_id) == 0) {
            rs_ts_session *dead = *pp;
            *pp = dead->next;
            ts_output_detach_all(s, dead);
            // Players still waiting for a first TS-HLS playlist get an answer.
            for (int i = 0; i < dead->nhls_wait; i++) {
                struct mg_connection *c = conn_by_id(s, dead->hls_wait[i].conn_id);
                if (c) reply_error(c, 503, "The stream stopped before its MPEG-TS HLS was ready.");
            }
            ts_session_free(dead);
        } else {
            pp = &(*pp)->next;
        }
    }
}

// Binds the mux to the stream's renditions once every one of them has an init
// segment. Partial binding is deliberately not allowed: a mux that started with
// video only would have already emitted a PMT without the audio PID, and no
// player re-reads a PMT it has already accepted.
static void ts_session_bind(restream_server_t *server, rs_ts_session *sess) {
    if (sess->bound) return;
    rs_live_rep_desc *all = NULL;
    size_t total = rs_live_reps(server->live, sess->stream_id, &all);
    if (!total) return;

    // Subtitle renditions are moved out of the way before anything else looks
    // at them. This muxer emits video and audio PES only, so a text track could
    // never be carried — and a sidecar WebVTT rendition has no initialization
    // segment at all, which would leave the completeness check below
    // permanently false and stop the .ts link ever binding for a stream that
    // merely has subtitles.
    //
    // Swapped rather than overwritten so every allocation stays in the array
    // exactly once and the whole of it is still released below.
    rs_live_rep_desc *reps = all;
    size_t n = 0;
    for (size_t i = 0; i < total; i++) {
        if (strcmp(all[i].kind, "text") == 0) continue;
        if (n != i) {
            rs_live_rep_desc tmp = reps[n];
            reps[n] = reps[i];
            reps[i] = tmp;
        }
        n++;
    }
    if (!n) { rs_live_reps_free(all, total); return; }
    if (n > RS_TS_MAX_TRACKS) n = RS_TS_MAX_TRACKS;

    // Every init must be in hand before the first one is registered, so a
    // half-bound mux is never left behind on the early return.
    uint8_t *inits[RS_TS_MAX_TRACKS] = {0};
    size_t lens[RS_TS_MAX_TRACKS] = {0};
    bool complete = true;
    for (size_t i = 0; i < n; i++) {
        inits[i] = rs_live_take_indexed(server->live, sess->stream_id, reps[i].index,
                                        0, true, &lens[i]);
        if (!inits[i] || !lens[i]) complete = false;
    }
    if (complete) {
        const rs_json *stream = rs_panel_find_stream(&server->state, sess->stream_id);
        int buffer_seconds = stream
                                 ? (int)rs_json_obj_int(stream, "playbackDelaySeconds", 0) : 0;
        bool have_video = false, have_audio = false;
        for (size_t i = 0; i < n; i++) {
            // One video and one audio. A stream configured with several video
            // renditions is offering a player a bitrate choice, which is an HLS
            // idea — a single TS stream has no way to express it, and a player
            // handed two video PIDs picks one arbitrarily. The first is the one
            // the master playlist leads with.
            bool is_audio = strcmp(reps[i].kind, "audio") == 0;
            if (is_audio ? have_audio : have_video) continue;

            int track = rs_ts_mux_add_track(sess->mux, reps[i].kind, inits[i], lens[i]);
            if (track < 0) {
                log_recordf(server, sess->stream_id, "error", "tsMuxTrack", NULL, 0, -1,
                            "rendition %s (%s) has a codec the TS muxer can't carry — "
                            "the .ts direct link will leave it out",
                            reps[i].rep_id, reps[i].kind);
                continue;
            }
            if (is_audio) have_audio = true; else have_video = true;
            sess->tracks[sess->ntracks].rep_index = reps[i].index;
            sess->tracks[sess->ntracks].track = track;
            sess->tracks[sess->ntracks].last_seq = direct_start_seq(&reps[i], buffer_seconds);
            sess->ntracks++;
        }
        sess->bound = sess->ntracks > 0;
        if (sess->bound)
            log_recordf(server, sess->stream_id, "info", "tsMuxReady", NULL, 0, -1,
                        "muxing %lu renditions into MPEG-TS", (unsigned long)sess->ntracks);
    }
    for (size_t i = 0; i < n; i++) rs_free(inits[i]);
    // `total`, not `n`: `n` skips the text renditions and is clamped to the
    // muxer's track limit, and freeing by it would leak everything past it.
    rs_live_reps_free(all, total);
}

// Appends muxed output to the ring, dropping the oldest bytes when it is full.
// The PTS (seconds) of the first video PES that starts at or after `p`, read
// from the TS packets themselves. Negative when none is found nearby.
static double ts_video_pts(const uint8_t *p, size_t len) {
    for (size_t off = 0, n = 0; off + RS_TS_PACKET_SIZE <= len && n < 64; off += RS_TS_PACKET_SIZE, n++) {
        const uint8_t *pkt = p + off;
        if (pkt[0] != 0x47 || !(pkt[1] & 0x40)) continue;  // sync, payload_unit_start
        int afc = (pkt[3] >> 4) & 3;
        if (!(afc & 1)) continue;
        size_t pl = 4 + ((afc & 2) ? 1u + pkt[4] : 0u);
        if (pl + 14 > RS_TS_PACKET_SIZE) continue;
        const uint8_t *pes = pkt + pl;
        if (pes[0] || pes[1] || pes[2] != 1 || (pes[3] & 0xF0) != 0xE0) continue;  // video PES
        if (!(pes[7] & 0x80)) continue;  // no PTS
        const uint8_t *t = pes + 9;
        uint64_t pts = ((uint64_t)((t[0] >> 1) & 7) << 30) | ((uint64_t)t[1] << 22) |
                       ((uint64_t)(t[2] >> 1) << 15) | ((uint64_t)t[3] << 7) | (uint64_t)(t[4] >> 1);
        return (double)pts / 90000.0;
    }
    return -1;
}

// Drops the oldest join point (and its PTS), advancing the sequence numbering.
static void ts_drop_oldest_join(rs_ts_session *sess) {
    memmove(sess->joins, sess->joins + 1, (sess->njoins - 1) * sizeof(*sess->joins));
    memmove(sess->join_pts, sess->join_pts + 1, (sess->njoins - 1) * sizeof(*sess->join_pts));
    sess->njoins--;
    sess->join_seq_base++;
}

static void ts_ring_append(rs_ts_session *sess, const uint8_t *data, size_t len,
                           const size_t *joins, size_t njoins) {
    uint64_t append_pos = sess->ring_base + sess->ring_len;
    for (size_t i = 0; i < njoins; i++) {
        // Newest wins: a full array must drop its oldest entry rather than
        // refuse the new one, or the "newest join point" a viewer is seated at
        // would freeze at whatever was recorded first and strand every later
        // viewer that far behind the live edge.
        if (sess->njoins == RS_TS_MAX_JOINS) ts_drop_oldest_join(sess);
        sess->join_pts[sess->njoins] = joins[i] < len ? ts_video_pts(data + joins[i], len - joins[i]) : -1;
        sess->joins[sess->njoins++] = append_pos + joins[i];
    }

    if (len >= RS_TS_RING_CAP) {
        // A single take larger than the whole ring: keep only its tail.
        memcpy(sess->ring, data + (len - RS_TS_RING_CAP), RS_TS_RING_CAP);
        sess->ring_base = append_pos + (len - RS_TS_RING_CAP);
        sess->ring_len = RS_TS_RING_CAP;
    } else {
        if (sess->ring_len + len > RS_TS_RING_CAP) {
            // Drop a quarter of the ring at minimum, so this memmove happens
            // once in a while rather than on every append.
            size_t drop = (sess->ring_len + len) - RS_TS_RING_CAP;
            size_t slack = RS_TS_RING_CAP / 4;
            if (drop < slack) drop = slack;
            if (drop > sess->ring_len) drop = sess->ring_len;
            memmove(sess->ring, sess->ring + drop, sess->ring_len - drop);
            sess->ring_len -= drop;
            sess->ring_base += drop;
        }
        memcpy(sess->ring + sess->ring_len, data, len);
        sess->ring_len += len;
    }

    // Forget join points that have scrolled out of the window. Joins are in
    // ascending order, so the ones that went are always a prefix.
    while (sess->njoins && sess->joins[0] < sess->ring_base) ts_drop_oldest_join(sess);
}

// The newest position a viewer can start decoding from, or the live edge when
// no keyframe has been seen yet.
static uint64_t ts_newest_join(const rs_ts_session *sess) {
    if (sess->njoins) return sess->joins[sess->njoins - 1];
    return sess->ring_base + sess->ring_len;
}

// A track cannot be added back to an MPEG-TS mux after it has been ended: its
// PID and codec belong in the PMT emitted at mux creation. Rebuild the shared
// mux when a stalled rendition starts producing again, and re-seat every
// viewer on the first keyframe from the rebuilt stream.
static bool ts_session_rebuild(restream_server_t *server, rs_ts_session *sess,
                               int recovered_rep) {
    rs_ts_mux *replacement = rs_ts_mux_create();
    if (!replacement) return false;

    rs_ts_mux_destroy(sess->mux);
    sess->mux = replacement;
    sess->bound = false;
    sess->ntracks = 0;
    // A rebuilt mux gets new track handles, so every piece of state associated
    // with the old handles must be new as well. Leaving `ended` set made the
    // very next pump "recover" the same track again, repeatedly clearing the
    // TS ring and re-seating every viewer even though both renditions were
    // healthy.
    memset(sess->tracks, 0, sizeof(sess->tracks));
    sess->ring_base += sess->ring_len;
    sess->ring_len = 0;
    for (rs_ts_sink *sink = sess->sinks; sink; sink = sink->next) sink->seated = false;
    // Keep TS-HLS sequence numbers moving forward across the rebuild — a player
    // that saw a number reused would skip the new media as already played —
    // and flag the first new segment as a discontinuity (new PTS timeline).
    sess->join_seq_base += sess->njoins;
    sess->disc_seq = sess->join_seq_base;
    sess->njoins = 0;

    for (rs_ts_client *client = server->ts_head; client; client = client->next)
        if (strcmp(client->stream_id, sess->stream_id) == 0) client->seated = false;

    log_recordf(server, sess->stream_id, "info", "tsMuxRecovered", NULL, 0, -1,
                "rendition %d resumed — rebuilding the MPEG-TS mux with all tracks",
                recovered_rep);
    return true;
}

// Pulls whatever the live engine has produced since last tick into the mux, and
// pushes the muxed result into the ring.
static void ts_session_pump(restream_server_t *server, rs_ts_session *sess) {
    ts_session_bind(server, sess);
    if (!sess->bound) return;

    // rs_ts_mux_end_track permanently removes a stalled track from the current
    // mux. Probe ended tracks before pushing anything; if one has new media,
    // rebuild so the recovered audio/video is not silently discarded forever.
    for (size_t i = 0; i < sess->ntracks; i++) {
        if (!sess->tracks[i].ended) continue;
        size_t len = 0;
        long long seq = 0;
        uint8_t *seg = rs_live_take_after(server->live, sess->stream_id,
                                          sess->tracks[i].rep_index,
                                          sess->tracks[i].last_seq, &seq, NULL, &len);
        bool resumed = seg != NULL;
        rs_free(seg);
        if (!resumed) continue;
        int recovered_rep = sess->tracks[i].rep_index;
        if (!ts_session_rebuild(server, sess, recovered_rep)) return;
        ts_session_bind(server, sess);
        if (!sess->bound) return;
        break;
    }

    double pump_now = (double)mg_millis() / 1000.0;
    for (size_t i = 0; i < sess->ntracks; i++) {
        int taken = 0;
        for (int n = 0; n < RS_DIRECT_BURST; n++) {
            if (sess->tracks[i].next_due > pump_now) break;
            size_t len = 0;
            long long seq = 0;
            double duration = 0;
            uint8_t *seg = rs_live_take_after(server->live, sess->stream_id,
                                              sess->tracks[i].rep_index,
                                              sess->tracks[i].last_seq, &seq, &duration, &len);
            if (!seg) break;
            rs_ts_mux_push(sess->mux, sess->tracks[i].track, seg, len);
            sess->tracks[i].last_seq = seq;
            rs_free(seg);
            if (duration <= 0.01) duration = 2.0;
            sess->tracks[i].next_due = sess->tracks[i].next_due > 0
                                            ? sess->tracks[i].next_due + duration
                                            : pump_now + duration;
            taken++;
        }
        // Interleaving holds a sample back until every other rendition has
        // delivered something at least as late, so one rendition whose worker
        // has died would otherwise stop the whole stream rather than just its
        // own half of it. Past the stall window, stop waiting on it.
        if (taken) {
            sess->tracks[i].idle_ticks = 0;
        } else if (!sess->tracks[i].ended &&
                   ++sess->tracks[i].idle_ticks > RS_TS_STALL_TICKS) {
            sess->tracks[i].ended = true;
            rs_ts_mux_end_track(sess->mux, sess->tracks[i].track);
            log_recordf(server, sess->stream_id, "error", "tsMuxStalled", NULL, 0, -1,
                        "rendition %d produced nothing for %ds — muxing the rest without it",
                        sess->tracks[i].rep_index, RS_TS_STALL_TICKS * RS_DIRECT_PUMP_MS / 1000);
        }
    }

    size_t out_len = 0;
    uint8_t *out = rs_ts_mux_take(sess->mux, false, &out_len);
    if (out && out_len) {
        const size_t *joins = NULL;
        size_t njoins = rs_ts_mux_join_points(sess->mux, &joins);
        ts_ring_append(sess, out, out_len, joins, njoins);
    }
    rs_free(out);
}

// Feeds a native TS output from the shared mux ring. It behaves like a viewer
// except that it never blocks the event loop: rs_tsout_push copies into the
// output's bounded queue and returns false when the destination is not ready or
// the queue overflowed, in which case the next ready tick re-seats at the
// newest keyframe join point.
static void ts_output_pump(restream_server_t *s, rs_ts_session *sess) {
    (void)s;
    for (rs_ts_sink *sink = sess->sinks; sink; sink = sink->next) {
        rs_tsout *out = sink->out;
        if (!rs_tsout_ready(out)) {
            sink->seated = false;
            continue;
        }
        uint64_t gen = rs_tsout_generation(out);
        bool reseat = !sink->seated || sink->generation != gen || sink->pos < sess->ring_base;
        if (reseat) {
            if (sess->njoins > 0) {
                sink->pos = sess->joins[sess->njoins - 1];
            } else if (sess->ring_len == 0) {
                // Before the first muxed bytes arrive the start of the ring is
                // the PAT/PMT + keyframe, so sending from here keeps the stream
                // joinable.
                sink->pos = sess->ring_base;
            } else {
                // Bytes are present but no keyframe has been seen yet. Wait
                // rather than starting a receiver in the middle of a GOP.
                sink->seated = false;
                continue;
            }
            sink->generation = gen;
            sink->seated = true;
        }

        uint64_t head = sess->ring_base + sess->ring_len;
        if (sink->pos >= head) continue;
        size_t offset = (size_t)(sink->pos - sess->ring_base);
        size_t avail = sess->ring_len - offset;
        if (rs_tsout_push(out, sess->ring + offset, avail))
            sink->pos += avail;
        else
            sink->seated = false;
    }
}

// Moves bytes to one fMP4 tail viewer. Returns false if the viewer should be
// dropped.
static bool direct_client_pump(restream_server_t *server, rs_direct_client *d,
                               struct mg_connection *c) {
    if (c->send.len >= RS_DIRECT_SEND_CAP) {
        log_recordf(server, d->stream_id, "error", "directSlow", NULL, 0,
                    (long long)c->send.len,
                    "%s can't keep up with the stream — dropping the direct link", d->ip);
        return false;
    }
    size_t sent = 0;
    if (!d->sent_init) {
        size_t len = 0;
        uint8_t *init = rs_live_take_indexed(server->live, d->stream_id, d->rep_index,
                                             0, true, &len);
        if (!init) return true;  // engine hasn't produced one yet; try next tick
        mg_send(c, init, len);
        sent += len;
        rs_free(init);
        d->sent_init = true;
    }
    double pump_now = (double)mg_millis() / 1000.0;
    for (int n = 0; n < RS_DIRECT_BURST; n++) {
        if (d->next_due > pump_now) break;
        size_t len = 0;
        long long seq = 0;
        double duration = 0;
        uint8_t *seg = rs_live_take_after(server->live, d->stream_id, d->rep_index,
                                          d->last_seq, &seq, &duration, &len);
        if (!seg) break;
        mg_send(c, seg, len);
        sent += len;
        d->last_seq = seq;
        rs_free(seg);
        if (duration <= 0.01) duration = 2.0;
        d->next_due = d->next_due > 0 ? d->next_due + duration : pump_now + duration;
    }
    if (sent)
        rs_metrics_record(server->metrics, d->stream_id, d->identity, d->ip, d->ua, (int)sent);
    return true;
}

// Moves bytes to one muxed-TS viewer.
static void ts_client_pump(restream_server_t *server, rs_ts_client *t,
                           rs_ts_session *sess, struct mg_connection *c) {
    // A viewer that has fallen out of the window (or has just arrived) is placed
    // at the newest keyframe: a TS decoder needs one to start, and the bytes it
    // missed are gone anyway.
    if (!t->seated || t->pos < sess->ring_base) {
        uint64_t seat = ts_newest_join(sess);
        if (t->seated)
            log_recordf(server, t->stream_id, "info", "tsResync", NULL, 0, -1,
                        "%s fell behind the buffer — resuming at the live edge", t->ip);
        t->pos = seat;
        t->seated = true;
    }
    if (c->send.len >= RS_DIRECT_SEND_CAP) return;  // let it drain; resync if it can't

    uint64_t head = sess->ring_base + sess->ring_len;
    if (t->pos >= head) return;
    size_t offset = (size_t)(t->pos - sess->ring_base);
    size_t avail = sess->ring_len - offset;
    mg_send(c, sess->ring + offset, avail);
    t->pos += avail;
    rs_metrics_record(server->metrics, t->stream_id, t->identity, t->ip, t->ua, (int)avail);
}

static void ts_hls_answer_waiters(restream_server_t *s, rs_ts_session *sess);

// The direct-link timer. Runs the muxes, then feeds every viewer.
static void pump_direct_links(void *arg) {
    restream_server_t *s = (restream_server_t *)arg;
    if (!s->direct_head && !s->ts_head && !s->ts_sessions) return;

    // A mux whose last viewer left, or whose stream stopped, is torn down —
    // otherwise it would keep draining the engine's queue forever.
    for (rs_ts_session *sess = s->ts_sessions; sess;) {
        rs_ts_session *next = sess->next;
        if (!rs_live_is_running(s->live, sess->stream_id)) {
            ts_session_close(s, sess->stream_id);
        } else if (sess->viewers > 0 || sess->nhls_wait > 0 || sess->sinks != NULL ||
                   (double)mg_millis() / 1000.0 - sess->hls_seen < RS_TS_HLS_ALIVE_S) {
            sess->idle_pumps = 0;
        } else if (++sess->idle_pumps > RS_TS_LINGER_TICKS) {
            ts_session_close(s, sess->stream_id);
        }
        sess = next;
    }
    for (rs_ts_session *sess = s->ts_sessions; sess; sess = sess->next) {
        ts_session_pump(s, sess);
        ts_output_pump(s, sess);
        ts_hls_answer_waiters(s, sess);
    }

    for (rs_direct_client **pp = &s->direct_head; *pp;) {
        rs_direct_client *d = *pp;
        struct mg_connection *c = conn_by_id(s, d->conn_id);
        if (!c || !direct_client_pump(s, d, c)) {
            *pp = d->next;
            if (c) c->is_closing = 1;
            direct_client_free(d);
            continue;
        }
        pp = &d->next;
    }
    for (rs_ts_client **pp = &s->ts_head; *pp;) {
        rs_ts_client *t = *pp;
        struct mg_connection *c = conn_by_id(s, t->conn_id);
        rs_ts_session *sess = ts_session_find(s, t->stream_id);
        if (!c || !sess) {
            *pp = t->next;
            if (c) c->is_closing = 1;
            if (sess && sess->viewers > 0) sess->viewers--;
            ts_client_free(t);
            continue;
        }
        ts_client_pump(s, t, sess, c);
        pp = &t->next;
    }
}

// Resolves the rendition a /direct or /download path names. An empty name means
// "the stream's first rendition", which is what a single-rendition stream's URL
// carries. Returns -1 when the name matches nothing; `*out_start` receives the
// sequence to tail from (see direct_start_seq) and may be NULL.
static int direct_rep_index(restream_server_t *server, const char *stream_id,
                            const char *rep, long long *out_start) {
    rs_live_rep_desc *reps = NULL;
    size_t n = rs_live_reps(server->live, stream_id, &reps);
    int index = -1;
    size_t found = 0;
    if (n) {
        if (!rep || !rep[0]) {
            index = reps[0].index;
        } else {
            for (size_t i = 0; i < n; i++)
                if (strcmp(reps[i].rep_id, rep) == 0) { index = reps[i].index; found = i; break; }
            // The panel labels a single-rendition stream's link with the
            // representation id from the config, which the engine may not have
            // adopted verbatim; fall back rather than 404 on a link it built.
            if (index < 0 && n == 1) index = reps[0].index;
        }
    }
    const rs_json *stream = rs_panel_find_stream(&server->state, stream_id);
    int buffer_seconds = stream ? (int)rs_json_obj_int(stream, "playbackDelaySeconds", 0) : 0;
    if (out_start) *out_start = (index >= 0)
                                   ? direct_start_seq(&reps[found], buffer_seconds) : -1;
    rs_live_reps_free(reps, n);
    return index;
}

// GET /direct/<id>[/<rep>] — the fMP4 byte tail.
static void serve_direct(restream_server_t *server, struct mg_connection *c,
                         struct mg_http_message *hm, const char *stream_id,
                         const char *rep) {
    long long start_seq = -1;
    int rep_index = direct_rep_index(server, stream_id, rep, &start_seq);
    if (rep_index < 0) {
        reply_error(c, 404, "Stream isn't producing that rendition yet — start it first.");
        return;
    }
    rs_direct_client *d = (rs_direct_client *)calloc(1, sizeof(*d));
    if (!d) { reply_error(c, 500, "Out of memory."); return; }
    char *ip = client_ip(server, c, hm);
    char *ua = header_dup(hm, "User-Agent");
    char *key = playback_key(hm);
    d->conn_id = c->id;
    d->stream_id = rs_strdup(stream_id);
    d->rep_index = rep_index;
    d->last_seq = start_seq;
    d->ip = ip ? ip : rs_strdup("");
    d->ua = ua ? ua : rs_strdup("");
    d->identity = (key && key[0]) ? key : rs_strdup(d->ip);
    if (key && !key[0]) free(key);

    // Framed by the connection closing, not by a length — the same contract the
    // shape every player that takes a raw URL expects.
    mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS "Content-Type: video/mp4\r\n"
                 "Cache-Control: no-store\r\n"
                 "Connection: close\r\n\r\n");
    c->data[0] = RS_DIRECT_MARKER;
    d->next = server->direct_head;
    server->direct_head = d;
    log_recordf(server, stream_id, "info", "directOpen", NULL, 200, -1,
                "fMP4 direct link opened by %s (rendition %d)", d->ip, rep_index);
    direct_client_pump(server, d, c);
}

// --- MPEG-TS over HLS ---------------------------------------------------------
//
// /play/<id>/ts.m3u8 lists the shared mux's output cut at its keyframe join
// points, each piece one MPEG-TS segment with video and audio together and
// starting on PAT/PMT + a keyframe; /play/<id>/ts/<seq>.ts serves one. It is
// the same mux the /direct/<id>.ts viewers share, so it costs nothing extra
// upstream. For players and boxes that want classic muxed-TS HLS rather than
// fMP4 with separate audio and video renditions.

// Complete segments currently in the ring (the newest join has no end yet).
static size_t ts_hls_complete(const rs_ts_session *sess) {
    return sess->njoins > 1 ? sess->njoins - 1 : 0;
}

static double ts_hls_duration(const rs_ts_session *sess, size_t k, double fallback) {
    double a = sess->join_pts[k], b = sess->join_pts[k + 1];
    double d = b - a;
    return (a >= 0 && b >= 0 && d > 0.05 && d < 30) ? d : fallback;
}

// Enough complete segments to hand a player its first playlist.
static bool ts_hls_ready(const rs_ts_session *sess) {
    size_t complete = ts_hls_complete(sess);
    if (complete >= RS_TS_HLS_MIN_READY) return true;
    if (complete < 2) return false;
    double total = 0, fallback = 2.0;
    for (size_t k = 0; k < complete; k++) {
        double d = ts_hls_duration(sess, k, fallback);
        fallback = d;
        total += d;
    }
    return total >= RS_TS_HLS_MIN_SECONDS;
}

static char *ts_hls_playlist(const rs_ts_session *sess, const char *stream_id, const char *key) {
    size_t complete = ts_hls_complete(sess);
    size_t first = complete > RS_TS_HLS_SEGMENTS ? complete - RS_TS_HLS_SEGMENTS : 0;
    // A fallback duration for a segment whose PTS could not be read: the
    // median-ish of its neighbours is overkill; the previous good one will do.
    double fallback = 2.0, longest = 1.0;
    for (size_t k = first; k < complete; k++) {
        double d = ts_hls_duration(sess, k, fallback);
        fallback = d;
        if (d > longest) longest = d;
    }
    char *enc_key = key && key[0] ? query_encode(key) : NULL;
    rs_buf b = RS_BUF_INIT;
    rs_buf_appendf(&b, "#EXTM3U\n#EXT-X-VERSION:3\n#EXT-X-TARGETDURATION:%d\n#EXT-X-MEDIA-SEQUENCE:%llu\n",
                   (int)(longest + 0.999), (unsigned long long)(sess->join_seq_base + first));
    fallback = 2.0;
    for (size_t k = first; k < complete; k++) {
        uint64_t seq = sess->join_seq_base + k;
        double d = ts_hls_duration(sess, k, fallback);
        fallback = d;
        if (seq == sess->disc_seq && k > first) rs_buf_append_str(&b, "#EXT-X-DISCONTINUITY\n");
        rs_buf_appendf(&b, "#EXTINF:%.3f,\n/play/%s/ts/%llu.ts%s%s\n", d, stream_id,
                       (unsigned long long)seq, enc_key ? "?key=" : "", enc_key ? enc_key : "");
    }
    free(enc_key);
    return rs_buf_take(&b);
}

static void ts_hls_reply_playlist(struct mg_connection *c, const rs_ts_session *sess,
                                  const char *stream_id, const char *key) {
    char *text = ts_hls_playlist(sess, stream_id, key);
    if (!text) { reply_error(c, 500, "Out of memory."); return; }
    mg_http_reply(c, 200, RS_CORS_HEADERS "Content-Type: application/vnd.apple.mpegurl\r\n"
                          "Cache-Control: no-store\r\n", "%s", text);
    rs_free(text);
}

// Answers held first-playlist requests once there is enough to play, or with
// a 503 when the wait runs out. Runs on every pump.
static void ts_hls_answer_waiters(restream_server_t *s, rs_ts_session *sess) {
    if (!sess->nhls_wait) return;
    bool ready = ts_hls_ready(sess);
    double now = (double)mg_millis() / 1000.0;
    int keep = 0;
    for (int i = 0; i < sess->nhls_wait; i++) {
        struct mg_connection *c = conn_by_id(s, sess->hls_wait[i].conn_id);
        if (c && !c->is_closing && (ready || now >= sess->hls_wait[i].deadline)) {
            if (ready) ts_hls_reply_playlist(c, sess, sess->stream_id, sess->hls_wait[i].key);
            else reply_error(c, 503, "MPEG-TS HLS is still warming up; retry in a few seconds.");
            free(sess->hls_wait[i].key);
        } else if (!c || c->is_closing) {
            free(sess->hls_wait[i].key);
        } else {
            sess->hls_wait[keep++] = sess->hls_wait[i];
        }
    }
    sess->nhls_wait = keep;
    if (keep) sess->hls_seen = now;
}

// GET /play/<id>/ts.m3u8
static void serve_ts_hls_playlist(restream_server_t *server, struct mg_connection *c,
                                  struct mg_http_message *hm, const char *stream_id) {
    rs_ts_session *sess = ts_session_open(server, stream_id);
    if (!sess) { reply_error(c, 500, "Out of memory."); return; }
    sess->hls_seen = (double)mg_millis() / 1000.0;
    char *key = playback_key(hm);
    if (ts_hls_ready(sess)) {
        ts_hls_reply_playlist(c, sess, stream_id, key);
        free(key);
        return;
    }
    // The mux has only just started (or the stream just did): hold the request
    // until the first segments exist rather than hand a player an empty list.
    if (sess->nhls_wait >= RS_TS_HLS_WAITERS) {
        free(key);
        reply_error(c, 503, "MPEG-TS HLS is still warming up; retry in a few seconds.");
        return;
    }
    sess->hls_wait[sess->nhls_wait].conn_id = c->id;
    sess->hls_wait[sess->nhls_wait].deadline = sess->hls_seen + RS_TS_HLS_WAIT_S;
    sess->hls_wait[sess->nhls_wait].key = key;
    sess->nhls_wait++;
}

// GET /play/<id>/ts/<seq>.ts
static void serve_ts_hls_segment(restream_server_t *server, struct mg_connection *c,
                                 struct mg_http_message *hm, const char *stream_id,
                                 const char *name) {
    rs_ts_session *sess = ts_session_find(server, stream_id);
    char *end = NULL;
    unsigned long long seq = strtoull(name, &end, 10);
    if (!sess || !end || end == name || strcmp(end, ".ts") != 0 || seq < sess->join_seq_base ||
        seq - sess->join_seq_base >= ts_hls_complete(sess)) {
        reply_error(c, 404, "That MPEG-TS segment is no longer (or not yet) available.");
        return;
    }
    sess->hls_seen = (double)mg_millis() / 1000.0;
    size_t k = (size_t)(seq - sess->join_seq_base);
    size_t start = (size_t)(sess->joins[k] - sess->ring_base);
    size_t len = (size_t)(sess->joins[k + 1] - sess->joins[k]);
    mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS "Content-Type: video/mp2t\r\n"
                 "Content-Length: %lu\r\nCache-Control: no-store\r\n\r\n", (unsigned long)len);
    mg_send(c, sess->ring + start, len);
    c->is_resp = 0;  // see pending_job_finish_item: a raw reply must clear it by hand
    char *ip = client_ip(server, c, hm);
    char *ua = header_dup(hm, "User-Agent");
    char *key = playback_key(hm);
    rs_metrics_record(server->metrics, stream_id, key && key[0] ? key : (ip ? ip : ""),
                      ip ? ip : "", ua ? ua : "", (int)len);
    rs_free(ip); free(ua); free(key);
}

// GET /direct/<id>[/<rep>].ts — video and audio muxed into one MPEG-TS stream.
static void serve_direct_ts(restream_server_t *server, struct mg_connection *c,
                            struct mg_http_message *hm, const char *stream_id) {
    rs_ts_session *sess = ts_session_open(server, stream_id);
    if (!sess) { reply_error(c, 500, "Out of memory."); return; }
    rs_ts_client *t = (rs_ts_client *)calloc(1, sizeof(*t));
    if (!t) { reply_error(c, 500, "Out of memory."); return; }
    char *ip = client_ip(server, c, hm);
    char *ua = header_dup(hm, "User-Agent");
    char *key = playback_key(hm);
    t->conn_id = c->id;
    t->stream_id = rs_strdup(stream_id);
    t->ip = ip ? ip : rs_strdup("");
    t->ua = ua ? ua : rs_strdup("");
    t->identity = (key && key[0]) ? key : rs_strdup(t->ip);
    if (key && !key[0]) free(key);

    mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS "Content-Type: video/mp2t\r\n"
                 "Cache-Control: no-store\r\n"
                 "Connection: close\r\n\r\n");
    c->data[0] = RS_TSMUX_MARKER;
    t->next = server->ts_head;
    server->ts_head = t;
    sess->viewers++;
    log_recordf(server, stream_id, "info", "tsOpen", NULL, 200, -1,
                "MPEG-TS direct link opened by %s (%d viewer%s on this mux)",
                t->ip, sess->viewers, sess->viewers == 1 ? "" : "s");
    // First bytes go out on the next tick, once the mux has bound its tracks.
}

// GET /download/<id>[/<rep>][.mp4] — everything currently held for a rendition,
// as one fragmented MP4. The init segment followed by its fragments is already
// a valid, playable file (each fragment is a self-contained moof+mdat), so this
// is a concatenation, not a remux.
static void serve_download(restream_server_t *server, struct mg_connection *c,
                           struct mg_http_message *hm, const char *stream_id,
                           const char *rep) {
    // A download wants the whole buffered window, not the live edge, so it
    // deliberately does not take direct_rep_index's start hint.
    int rep_index = direct_rep_index(server, stream_id, rep, NULL);
    if (rep_index < 0) {
        reply_error(c, 404, "Stream isn't producing that rendition yet — start it first.");
        return;
    }
    size_t cap = 0, len = 0;
    uint8_t *body = NULL;
    size_t init_len = 0;
    uint8_t *init = rs_live_take_indexed(server->live, stream_id, rep_index, 0, true, &init_len);
    if (!init) {
        reply_error(c, 404, "Stream isn't running yet — start it and let a few segments arrive.");
        return;
    }
    cap = init_len + 1;
    body = (uint8_t *)malloc(cap);
    if (body) { memcpy(body, init, init_len); len = init_len; }
    rs_free(init);
    if (!body) { reply_error(c, 500, "Out of memory."); return; }

    long long seq = -1;
    for (;;) {
        size_t slen = 0;
        long long got = 0;
        uint8_t *seg = rs_live_take_after(server->live, stream_id, rep_index, seq, &got, NULL, &slen);
        if (!seg) break;
        if (len + slen > cap) {
            size_t want = cap * 2;
            while (want < len + slen) want *= 2;
            uint8_t *nb = (uint8_t *)realloc(body, want);
            if (!nb) { rs_free(seg); break; }
            body = nb;
            cap = want;
        }
        memcpy(body + len, seg, slen);
        len += slen;
        seq = got;
        rs_free(seg);
    }

    const rs_json *stream = rs_panel_find_stream(&server->state, stream_id);
    const char *name = stream ? rs_json_obj_str(stream, "name", "stream") : "stream";
    char filename[160];
    size_t fi = 0;
    for (size_t i = 0; name[i] && fi + 1 < sizeof(filename); i++) {
        unsigned char ch = (unsigned char)name[i];
        filename[fi++] = (isalnum(ch) || ch == '.' || ch == '_' || ch == '-') ? (char)ch : '_';
    }
    filename[fi] = '\0';
    if (!fi) snprintf(filename, sizeof(filename), "stream");

    char *ip = client_ip(server, c, hm);
    log_recordf(server, stream_id, "info", "download", NULL, 200, (long long)len,
                "rendition %d downloaded by %s", rep_index, ip);
    rs_free(ip);
    mg_printf(c, "HTTP/1.1 200 OK\r\n" RS_CORS_HEADERS "Content-Type: video/mp4\r\nContent-Length: %lu\r\n"
                 "Content-Disposition: attachment; filename=\"%s.mp4\"\r\n"
                 "Cache-Control: no-store\r\n\r\n",
              (unsigned long)len, filename);
    mg_send(c, body, len);
    c->is_resp = 0;
    free(body);
}

static bool safe_pipeline_relative_path(const char *path) {
    if (!path || !path[0] || path[0] == '/' || strstr(path, "..") || strstr(path, "//")) return false;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++)
        if (!(isalnum(*p) || *p == '/' || *p == '.' || *p == '_' || *p == '-')) return false;
    return true;
}

static char *pipeline_playlist_uri(void *ctx, const char *absolute) {
    static const char base[] = "http://pipeline.local";
    if (strncmp(absolute, base, sizeof(base) - 1)) return NULL;
    return playlist_with_playback_key(absolute + sizeof(base) - 1, (const char *)ctx);
}

static char *pipeline_playlist_media_uri(void *ctx, const char *absolute,
                                          rs_m3u8_line_kind kind, int64_t sequence) {
    (void)kind; (void)sequence;
    return pipeline_playlist_uri(ctx, absolute);
}

static void pipeline_reply_playlist(struct mg_connection *c, const char *id, const char *path,
                                     const char *data, const char *key) {
    char base[1024];
    const char *relative_path = strstr(path, id);
    snprintf(base, sizeof(base), "http://pipeline.local/play/%s", relative_path ? relative_path : "");
    char *playlist = data ? (rs_m3u8_is_master(data)
        ? rs_m3u8_rewrite_master(data, base, false, pipeline_playlist_uri, (void *)key)
        : rs_m3u8_rewrite(data, base, false, pipeline_playlist_media_uri, (void *)key)) : NULL;
    if (!playlist) { reply_error(c, 503, "HLS buffer is updating; retry shortly."); return; }
    mg_http_reply(c, 200, RS_CORS_HEADERS "Content-Type: application/vnd.apple.mpegurl\r\nCache-Control: no-store\r\n", "%s", playlist);
    free(playlist);
}

static void pending_job_finish_buffer(restream_server_t *server, struct mg_connection *c, rs_pending_job *pf) {
    if (!pipeline_feed_active(server, pf->stream_id)) {
        reply_error(c, 404, "HLS buffer was stopped."); return;
    }
    if (!pf->body) {
        mg_http_reply(c, 503, RS_CORS_HEADERS "Content-Type: application/json\r\nRetry-After: 1\r\n",
                      "{\"error\":\"HLS buffer is still warming up; check the stream logs.\"}");
        return;
    }
    rs_json_obj_set(provider_timer(server, pf->stream_id), "bufferedViewerAt", rs_json_new_num(now_ms() / 1000.0));
    rs_metrics_record(server->metrics, pf->stream_id,
        pf->playback_key_str && pf->playback_key_str[0] ? pf->playback_key_str : pf->client_ip,
        pf->client_ip, pf->user_agent ? pf->user_agent : "", (int)pf->body_len);
    pipeline_reply_playlist(c, pf->stream_id, pf->url, pf->body, pf->playback_key_str);
}

static bool serve_pipeline_hls(restream_server_t *server, struct mg_connection *c,
                               struct mg_http_message *hm) {
    char *tail = capture(hm, "/play/#");
    if (!tail) return false;
    char *slash = strchr(tail, '/');
    if (!slash) { free(tail); return false; }
    *slash++ = '\0';
    const rs_json *stream = rs_panel_find_stream(&server->state, tail);
    if (!stream || !stream_needs_pipeline(stream)) {
        free(tail);
        return false;
    }
    if (strcmp(rs_json_obj_str(stream, "outputMode", "hls"), "hls") != 0) {
        free(tail);
        reply_error(c, 409, "This FFmpeg pipeline pushes to an external output and has no HLS playback URL.");
        return true;
    }
    if (strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") != 0) {
        free(tail);
        reply_error(c, 404, "Stream is stopped.");
        return true;
    }

    if (!strcmp(rs_json_obj_str(stream, "inputMode", ""), "hlsBuffered")) {
        const char *sid = rs_json_obj_str(stream, "id", tail);
        rs_json *timer = provider_timer(server, sid);
        bool first = rs_json_obj_num(timer, "bufferedViewerAt", 0) <= 0;
        rs_json_obj_set(timer, "bufferedViewerAt", rs_json_new_num(now_ms() / 1000.0));
        if (first) {
            // A previous viewer's files are no longer live. Recreate only this
            // stream's generated output directory before the next session.
            char directory[512]; snprintf(directory, sizeof(directory), "runtime/ffmpeg/%s", sid);
            if (remove_tree(directory) != 0) {
                rs_json_obj_remove(timer, "bufferedViewerAt");
                free(tail); reply_error(c, 500, "Could not clear the previous HLS buffer."); return true;
            }
            char error[256] = {0};
            if (pipeline_sync_stream(server, sid, error, sizeof(error)) != 0) {
                rs_json_obj_remove(timer, "bufferedViewerAt");
                free(tail); reply_error(c, 502, error); return true;
            }
            log_record(server, sid, "info", "hlsBufferStart", NULL, 0, -1,
                       "First viewer connected; downloading HLS into a shared local buffer.");
        }
    }
    const char *relative = slash;
    bool wait_for_buffer = !strcmp(relative, "index.m3u8") &&
        !strcmp(rs_json_obj_str(stream, "inputMode", ""), "hlsBuffered");
    char path[1024];
    const char *id = rs_json_obj_str(stream, "id", "");
    if (strcmp(relative, "index.m3u8") == 0) {
        const char *mode = rs_json_obj_str(stream, "inputMode", "ffmpegResident");
        snprintf(path, sizeof(path), "runtime/ffmpeg/%s/%s", id,
                 (!strcmp(mode, "ffmpegMultiTsHls") || !strcmp(mode, "hlsBuffered")) ? "master.m3u8" : "live.m3u8");
        if (!strcmp(mode, "ffmpegMultiTsHls") || !strcmp(mode, "hlsBuffered")) {
            struct stat master;
            if (stat(path, &master) != 0) snprintf(path, sizeof(path), "runtime/ffmpeg/%s/live.m3u8", id);
        }
    } else {
        if (!safe_pipeline_relative_path(relative)) {
            free(tail);
            reply_error(c, 400, "Bad HLS item path.");
            return true;
        }
        snprintf(path, sizeof(path), "runtime/ffmpeg/%s/%s", id, relative);
    }
    free(tail);

    // stat, not fopen: an existence check should not spend a descriptor, and
    // must not mistake "out of descriptors" for "not written yet".
    struct stat item;
    if (stat(path, &item) != 0) {
        if (wait_for_buffer) {
            rs_pending_job *pf = (rs_pending_job *)calloc(1, sizeof(*pf));
            if (!pf) { reply_error(c, 500, "Out of memory."); return true; }
            pf->kind = RS_PENDING_BUFFER;
            pf->stream_id = rs_strdup(id);
            snprintf(path, sizeof(path), "runtime/ffmpeg/%s/master.m3u8", id);
            pf->url = rs_strdup(path);
            snprintf(path, sizeof(path), "runtime/ffmpeg/%s/live.m3u8", id);
            pf->source_base = rs_strdup(path);
            pf->client_ip = client_ip(server, c, hm);
            pf->user_agent = header_dup(hm, "User-Agent");
            pf->playback_key_str = playback_key(hm);
            if (!pending_job_dispatch(server, c, pf)) {
                pending_job_free(pf); reply_error(c, 503, "Could not wait for the HLS buffer.");
            }
            return true;
        }
        mg_http_reply(c, 503, RS_CORS_HEADERS "Content-Type: application/json\r\nRetry-After: 1\r\n",
                      "{\"error\":\"FFmpeg output is warming up.\"}");
        return true;
    }
    long long length = (long long)item.st_size;
    char *ip = client_ip(server, c, hm);
    char *ua = header_dup(hm, "User-Agent");
    char *key = playback_key(hm);
    rs_metrics_record(server->metrics, id, key && key[0] ? key : ip,
                      ip, ua ? ua : "", length > 0 && length < INT_MAX ? (int)length : 0);
    free(ip); free(ua);
    if (strstr(path, ".m3u8") && strlen(path) >= 5 && !strcmp(path + strlen(path) - 5, ".m3u8")) {
        size_t size = 0;
        uint8_t *data = read_file(path, &size);
        pipeline_reply_playlist(c, id, path, (char *)data, key);
        free(data); free(key);
        return true;
    }
    free(key);
    struct mg_http_serve_opts opts = {0};
    opts.extra_headers = RS_CORS_HEADERS "Cache-Control: no-store\r\n";
    rs_file_gate_serve_file(server->file_gate, c, hm, path, &opts);
    return true;
}

// Playback routes. Direct-source streams redirect; internal HLS/DASH is
// proxied live, while resident FFmpeg HLS is served from its scoped runtime dir.
// Verbose only: one line per playback request, filed under its stream, with
// what a "why won't it play" question needs — client, player, range, how it
// authenticated. The key itself is never logged.
static void log_playback_request(restream_server_t *server, struct mg_connection *c,
                                 struct mg_http_message *hm, const char *key,
                                 bool feed, bool allowed) {
    if (!restream_debug_enabled()) return;
    char sid[160] = "__panel__";
    struct mg_str caps[3];
    if (mg_match(hm->uri, mg_str("/*/*/#"), caps) || mg_match(hm->uri, mg_str("/*/*"), caps)) {
        int n = (int)caps[1].len;
        const char *dot = memchr(caps[1].buf, '.', caps[1].len);  // /direct/<id>.ts
        if (dot) n = (int)(dot - caps[1].buf);
        if (n > 0 && n < (int)sizeof(sid)) snprintf(sid, sizeof(sid), "%.*s", n, caps[1].buf);
    }
    char *ip = client_ip(server, c, hm);
    char *ua = header_dup(hm, "User-Agent");
    char *range = header_dup(hm, "Range");
    const char *auth = feed ? "internal pipeline feed"
        : !(key && key[0]) ? "no playback key"
        : mg_http_var(hm->query, mg_str("key")).len > 0 ? "playback key in ?key="
        : "playback key in Authorization: Bearer";
    log_recordf(server, sid, "debug", "playRequest", NULL, allowed ? 0 : 401, -1,
                "%.*s %.*s\nclient: %s\nplayer: %s\nrange: %s\nauth: %s → %s",
                (int)hm->method.len, hm->method.buf, (int)hm->uri.len, hm->uri.buf, ip,
                ua && ua[0] ? ua : "(none)", range && range[0] ? range : "(none)",
                auth, allowed ? "allowed" : "rejected");
    rs_free(ip); free(ua); free(range);
}

// --- On Demand streams -------------------------------------------------------
//
// A stream with "onDemand" set doesn't have to be started from the panel: the
// first viewer request starts it, and it stops itself once nobody has watched
// for RS_OD_IDLE_S. While the start runs (a provider script can take a while
// to fetch a manifest and keys), the viewer's request is held rather than
// refused, then re-dispatched as if it had just arrived — so a player that
// never retries still gets the playlist.

struct rs_od_waiter {
    unsigned long conn_id;
    double deadline;
    char *sid;
    char *msg;      // the raw request, re-parsed on re-dispatch
    size_t len;
};

static void ev_handler(struct mg_connection *c, int ev, void *ev_data);

// Ready to serve: running, and when the internal engine carries it, the
// engine has a master and every media playlist — otherwise the request would
// just get the engine's "still starting up" 503, which some players never retry.
static bool on_demand_ready(restream_server_t *s, const rs_json *stream, const char *sid) {
    if (strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") != 0) return false;
    return !s->live || !rs_live_is_running(s->live, sid) || rs_live_is_ready(s->live, sid);
}

// The stream a playback URL names: the first path component after the route
// prefix, tried as given and then without its extension (/direct/<slug>.ts).
static const rs_json *on_demand_stream_for(restream_server_t *s, struct mg_http_message *hm) {
    static const char *prefixes[] = {"/play/", "/restream/", "/direct/", "/download/", "/source/"};
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        size_t plen = strlen(prefixes[i]);
        if (hm->uri.len <= plen || strncmp(hm->uri.buf, prefixes[i], plen) != 0) continue;
        const char *ref = hm->uri.buf + plen;
        size_t n = 0;
        while (plen + n < hm->uri.len && ref[n] != '/' && ref[n] != '?') n++;
        if (n == 0 || n >= 512) return NULL;
        char buf[512];
        memcpy(buf, ref, n); buf[n] = '\0';
        const rs_json *stream = rs_panel_find_stream(&s->state, buf);
        char *dot = strrchr(buf, '.');
        if (!stream && dot) { *dot = '\0'; stream = rs_panel_find_stream(&s->state, buf); }
        return stream;
    }
    return NULL;
}

// Called for every authorised, non-feed playback request. Notes the viewer,
// and for a stopped On Demand stream starts it and holds the request.
// Returns true when the request was taken (held or answered).
static bool on_demand_intercept(restream_server_t *s, struct mg_connection *c,
                                struct mg_http_message *hm) {
    const rs_json *stream = on_demand_stream_for(s, hm);
    if (!stream || !rs_json_obj_bool(stream, "onDemand", false) ||
        rs_json_obj_bool(stream, "directSource", false)) return false;
    char *sid = rs_strdup(rs_json_obj_str(stream, "id", ""));
    if (!sid || !sid[0]) { free(sid); return false; }
    double now = now_ms() / 1000.0;
    rs_json *timer = provider_timer(s, sid);
    rs_json_obj_set(timer, "onDemandSeenAt", rs_json_new_num(now));
    bool running = !strcmp(rs_json_obj_str(stream, "status", "stopped"), "running");
    if (on_demand_ready(s, stream, sid)) { free(sid); return false; }

    double kicked = rs_json_obj_num(timer, "onDemandStartAt", 0);
    if (!running && (kicked <= 0 || now - kicked > RS_OD_WAIT_S)) {
        rs_panel_set_stream_error(&s->state, sid, NULL);
        rs_panel_set_stream_user_stopped(&s->state, sid, false);
        char *ip = client_ip(s, c, hm);
        log_recordf(s, sid, "info", "onDemandStart", NULL, 0, -1,
                    "On Demand: %.*s from %s — starting the stream",
                    (int)hm->uri.len, hm->uri.buf, ip);
        rs_free(ip);
        scheduled_stream_start(s, sid, "On Demand: started for a viewer");
        // Stop and the scheduler drop the stream's timer; take it afresh.
        timer = provider_timer(s, sid);
        rs_json_obj_set(timer, "onDemandStartAt", rs_json_new_num(now));
        rs_json_obj_set(timer, "onDemandSeenAt", rs_json_new_num(now));
    }
    stream = rs_panel_find_stream(&s->state, sid);
    if (!stream) { free(sid); reply_error(c, 404, "Stream not found."); return true; }
    if (on_demand_ready(s, stream, sid)) { free(sid); return false; }
    // Warming, but not from an On Demand start (started from the panel), or
    // for longer than a hold lasts: let the engine answer as it always has.
    if (running && (kicked <= 0 || now - kicked > RS_OD_WAIT_S)) { free(sid); return false; }
    const char *err = rs_json_obj_str(stream, "lastError", "");
    if (err[0]) {
        rs_json_obj_remove(timer, "onDemandStartAt");
        reply_error(c, 502, err);
        free(sid);
        return true;
    }
    if (s->od_count >= RS_OD_MAX_WAITERS) {
        free(sid);
        mg_http_reply(c, 503, RS_CORS_HEADERS "Content-Type: application/json\r\nRetry-After: 2\r\n",
                      "{\"error\":\"Stream is starting on demand; retry shortly.\"}");
        return true;
    }
    if (s->od_count == s->od_cap) {
        size_t cap = s->od_cap ? s->od_cap * 2 : 16;
        struct rs_od_waiter *grown = realloc(s->od_waiters, cap * sizeof(*grown));
        if (!grown) { free(sid); reply_error(c, 500, "Out of memory."); return true; }
        s->od_waiters = grown; s->od_cap = cap;
    }
    char *msg = malloc(hm->message.len + 1);
    if (!msg) { free(sid); reply_error(c, 500, "Out of memory."); return true; }
    memcpy(msg, hm->message.buf, hm->message.len);
    msg[hm->message.len] = '\0';
    s->od_waiters[s->od_count++] = (struct rs_od_waiter){
        c->id, now + RS_OD_WAIT_S, sid, msg, hm->message.len};
    return true;
}

// Answers held viewers: re-dispatches each once its stream runs, or replies
// with why it didn't start. Runs on the event loop every 250 ms.
static void on_demand_tick(void *arg) {
    restream_server_t *s = (restream_server_t *)arg;
    if (!s->od_count) return;
    struct rs_od_waiter *list = s->od_waiters;
    size_t n = s->od_count;
    s->od_waiters = NULL; s->od_count = 0; s->od_cap = 0;
    double now = now_ms() / 1000.0;
    for (size_t i = 0; i < n; i++) {
        struct rs_od_waiter *w = &list[i];
        struct mg_connection *c = open_conn_by_id(s, w->conn_id);
        const rs_json *stream = c ? rs_panel_find_stream(&s->state, w->sid) : NULL;
        bool done = true;
        if (!c) {
            // The player gave up.
        } else if (!stream) {
            reply_error(c, 404, "Stream not found.");
        } else if (on_demand_ready(s, stream, w->sid) ||
                   (now >= w->deadline && !strcmp(rs_json_obj_str(stream, "status", "stopped"), "running"))) {
            // Ready — or out of time but running, so the engine's own reply
            // (a warm-up 503) goes back instead of a bare timeout.
            struct mg_http_message hm;
            if (mg_http_parse(w->msg, w->len, &hm) > 0) ev_handler(c, MG_EV_HTTP_MSG, &hm);
            else reply_error(c, 400, "Bad request.");
        } else if (rs_json_obj_str(stream, "lastError", "")[0]) {
            reply_error(c, 502, rs_json_obj_str(stream, "lastError", ""));
        } else if (now >= w->deadline) {
            reply_error(c, 504, "The On Demand start took too long; check the stream logs.");
        } else {
            done = false;
        }
        if (done) { free(w->sid); free(w->msg); continue; }
        // Still waiting: back onto the (possibly re-grown) list.
        if (s->od_count == s->od_cap) {
            size_t cap = s->od_cap ? s->od_cap * 2 : 16;
            struct rs_od_waiter *grown = realloc(s->od_waiters, cap * sizeof(*grown));
            if (!grown) { reply_error(c, 500, "Out of memory."); free(w->sid); free(w->msg); continue; }
            s->od_waiters = grown; s->od_cap = cap;
        }
        s->od_waiters[s->od_count++] = *w;
    }
    free(list);
}

static void on_demand_free(restream_server_t *s) {
    for (size_t i = 0; i < s->od_count; i++) { free(s->od_waiters[i].sid); free(s->od_waiters[i].msg); }
    free(s->od_waiters);
    s->od_waiters = NULL; s->od_count = s->od_cap = 0;
}

static bool handle_playback(restream_server_t *server, struct mg_connection *c,
                            struct mg_http_message *hm) {
    bool is_source = mg_match(hm->uri, mg_str("/source/*"), NULL);
    bool is_play = mg_match(hm->uri, mg_str("/play/#"), NULL);
    bool is_restream = mg_match(hm->uri, mg_str("/restream/#"), NULL);
    bool is_direct = mg_match(hm->uri, mg_str("/direct/#"), NULL);
    bool is_download = mg_match(hm->uri, mg_str("/download/#"), NULL);
    if (!is_source && !is_play && !is_restream && !is_direct && !is_download) return false;

    // Playback auth: an API key is required only once at least one exists.
    char *key = playback_key(hm);
    bool feed = is_pipeline_feed(server, c, key);
    bool allowed = feed || rs_panel_playback_allowed(&server->state, key);
    log_playback_request(server, c, hm, key, feed, allowed);
    if (!allowed) {
        char *ip = client_ip(server, c, hm);
        log_recordf(server, "__panel__", "error", "playbackDenied", NULL, 401, -1,
                    "%.*s from %s rejected: %s", (int)hm->uri.len, hm->uri.buf, ip,
                    (key && key[0]) ? "invalid playback key" : "no playback key");
        rs_free(ip);
        free(key);
        reply_error(c, 401, "A valid playback key is required.");
        return true;
    }
    free(key);

    // An On Demand stream that isn't running yet is started here, and the
    // request held until it is. The pipeline's own feed never counts as a viewer.
    if (!feed && on_demand_intercept(server, c, hm)) return true;

    if (is_restream) {
        if (!g_fetch_handler) { reply_error(c, 501, "Restreaming isn't in this build."); return true; }
        struct mg_str rcaps[2];
        char *id = NULL, *fname = NULL;
        if (mg_match(hm->uri, mg_str("/restream/*/*"), rcaps)) {
            id = capture_dup(rcaps[0]);
            fname = capture_dup(rcaps[1]);
        }
        if (feed && id && !pipeline_feed_active(server, id)) reply_error(c, 404, "HLS buffer is idle.");
        else if (id && fname) serve_restream_item(server, c, hm, id, fname);
        else reply_error(c, 400, "Bad restream path.");
        free(id); free(fname);
        return true;
    }

    // /direct/<id>[/<rep>] and /download/<id>[/<rep>], with an optional
    // extension: ".ts" selects the muxed MPEG-TS stream, anything else (".mp4",
    // or nothing) the raw fragmented-MP4 of a single rendition.
    if (is_direct || is_download) {
        char *tail = capture(hm, is_direct ? "/direct/#" : "/download/#");
        if (!tail || !tail[0]) {
            free(tail);
            reply_error(c, 400, "Bad direct-link path.");
            return true;
        }
        char *slash = strchr(tail, '/');
        char *rep = NULL;
        if (slash) { *slash = '\0'; rep = slash + 1; }

        // The extension rides on whichever component is last.
        char *last = rep ? rep : tail;
        bool want_ts = false;
        char *dot = strrchr(last, '.');
        if (dot) {
            want_ts = strcmp(dot, ".ts") == 0;
            *dot = '\0';
        }

        const rs_json *stream = rs_panel_find_stream(&server->state, tail);
        if (!stream) { free(tail); reply_error(c, 404, "Stream not found."); return true; }
        const char *sid = rs_json_obj_str(stream, "id", tail);
        if (strcmp(rs_json_obj_str(stream, "status", "stopped"), "running") != 0) {
            double restart_at = server->provider_timers
                ? rs_json_obj_num(rs_json_obj_get(server->provider_timers, sid), "restartAt", 0) : 0;
            free(tail);
            if (restart_at > 0) {
                // Temporary: a player that retries gets the stream back.
                // Past the timer means the start is underway (a provider
                // script can take a while to fetch a fresh manifest).
                long wait = (long)(restart_at - now_ms() / 1000.0) + 1;
                char msg[96];
                if (wait <= 1) snprintf(msg, sizeof(msg), "Stream is restarting — fetching a fresh source, retry shortly.");
                else snprintf(msg, sizeof(msg), "Stream is restarting — retry in %lds.", wait);
                reply_error(c, 503, msg);
            } else {
                reply_error(c, 404, "Stream is stopped — start it first.");
            }
            return true;
        }
        if (stream_needs_pipeline(stream)) {
            free(tail);
            reply_error(c, 400, "Direct/download links belong to the internal live engine. Use this FFmpeg stream's HLS play URL or configured output target.");
            return true;
        }
        // A pass-through HLS stream has no engine output to hand out, so its
        // direct link is the source itself. One the engine runs (input mode
        // "engine") is served exactly like a DASH stream below.
        if (strcmp(rs_json_obj_str(stream, "kind", "mpd"), "m3u8") == 0 && !stream_uses_engine(stream)) {
            if (is_download) {
                free(tail);
                reply_error(c, 400, "Buffered MP4 download is available only for live MPD streams.");
                return true;
            }
            const char *target = stream_source_target(stream);
            if (!target[0]) { free(tail); reply_error(c, 400, "Stream has no source URL."); return true; }
            send_redirect(c, target);
            free(tail);
            return true;
        }
        if (is_download) serve_download(server, c, hm, sid, rep);
        else if (want_ts) serve_direct_ts(server, c, hm, sid);
        else serve_direct(server, c, hm, sid, rep);
        free(tail);
        return true;
    }

    if (is_source) {
        char *id = capture(hm, "/source/*");
        const rs_json *stream = rs_panel_find_stream(&server->state, id);
        free(id);
        if (!stream) { reply_error(c, 404, "Stream not found."); return true; }
        const char *target = stream_source_target(stream);
        if (!target[0]) { reply_error(c, 400, "Stream has no source URL."); return true; }
        send_redirect(c, target);
        return true;
    }

    if (is_play && !feed && serve_pipeline_hls(server, c, hm)) return true;

    // /play/<segment>/index.m3u8 or index.mpd
    // MPEG-TS HLS (video+audio muxed) from the internal engine's shared mux.
    struct mg_str tscaps[3];
    bool is_ts_m3u8 = mg_match(hm->uri, mg_str("/play/*/ts.m3u8"), tscaps);
    bool is_ts_seg = !is_ts_m3u8 && mg_match(hm->uri, mg_str("/play/*/ts/*"), tscaps);
    if (is_ts_m3u8 || is_ts_seg) {
        char *ref = capture_dup(tscaps[0]);
        char *name = is_ts_seg ? capture_dup(tscaps[1]) : NULL;
        const rs_json *stream = ref ? rs_panel_find_stream(&server->state, ref) : NULL;
        const char *sid = stream ? rs_json_obj_str(stream, "id", "") : "";
        if (!stream) reply_error(c, 404, "Stream not found.");
        else if (!rs_live_is_running(server->live, sid))
            reply_error(c, 404, "MPEG-TS HLS needs the stream running on the internal DASH engine "
                                "(for HLS sources, use the Buffered HLS input mode, which outputs MPEG-TS).");
        else if (is_ts_m3u8) serve_ts_hls_playlist(server, c, hm, sid);
        else serve_ts_hls_segment(server, c, hm, sid, name);
        free(ref); free(name);
        return true;
    }
    bool is_m3u8 = mg_match(hm->uri, mg_str("/play/*/index.m3u8"), NULL);
    bool is_mpd = mg_match(hm->uri, mg_str("/play/*/index.mpd"), NULL);
    if (is_m3u8 || is_mpd) {
        char *segment = capture(hm, "/play/*/#");
        const rs_json *stream = segment ? rs_panel_find_stream(&server->state, segment) : NULL;
        free(segment);
        if (!stream) { reply_error(c, 404, "Stream not found."); return true; }
        const char *st_val = rs_json_obj_str(stream, "status", "stopped");
        if (feed && !pipeline_feed_active(server, rs_json_obj_str(stream, "id", ""))) {
            reply_error(c, 404, "HLS buffer is idle."); return true;
        }
        if (strcmp(st_val, "running") != 0 && !rs_json_obj_bool(stream, "directSource", false)) {
            reply_error(c, 404, "Stream is stopped.");
            return true;
        }

        if (rs_json_obj_bool(stream, "directSource", false)) {
            const char *target = stream_source_target(stream);
            if (!target[0]) { reply_error(c, 400, "Stream has no source URL."); return true; }
            send_redirect(c, target);
            return true;
        }

        const char *kind = rs_json_obj_str(stream, "kind", "mpd");
        const char *input_mode = rs_json_obj_str(stream, "inputMode", "internal");
        // HLS passthrough is the one live path in C so far: a kind=m3u8 stream on
        // the internal remuxer, fetched and rewritten per request.
        if (is_m3u8 && strcmp(kind, "m3u8") == 0 &&
            (!strcmp(input_mode, "internal") || (feed && !strcmp(input_mode, "hlsBuffered")))) {
            if (!g_fetch_handler) { reply_error(c, 501, "Proxy playback isn't in this build."); return true; }
            serve_hls_playlist(server, c, hm, stream);
            return true;
        }
        // DASH: MPD->HLS, served entirely out of what the background live
        // engine has already downloaded and decrypted. The master lists a video
        // and (when present) an audio rendition; ?rep= selects a rendition's
        // media playlist. Segments and init flow through /proxy with live=1.
        if (is_m3u8 && stream_uses_engine(stream)) {
            if (!g_dash_handler || !g_fetch_handler) { reply_error(c, 501, "DASH playback isn't in this build."); return true; }
            char *rep = query_var(hm, "rep");
            if (rep && rep[0]) serve_dash_media(server, c, hm, stream, rep);
            else serve_dash_master(server, c, hm, stream);
            free(rep);
            return true;
        }
    }

    reply_error(c, 501,
                "This stream needs the DASH/worker layer, which isn't in the C server yet. "
                "Enable Direct source, or use an HLS (.m3u8) source for live proxying.");
    return true;
}

// Mongoose event handler
// The front-end router's view addresses (VIEW_ROUTES in public/app.js). Kept in
// step with VIEW_ROUTES in public/app.js.
static bool is_panel_view_path(struct mg_str uri) {
    static const char *const views[] = {
        "/providers", "/streams", "/server", "/monitoring", "/logs", "/keys", "/settings", "/help",
    };
    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); i++)
        if (mg_strcmp(uri, mg_str(views[i])) == 0) return true;
    return false;
}

#ifdef RS_HAVE_ZLIB
// The panel's text files, compressed once and kept: the same few files are
// asked for on every page load. An entry is reused while the file's size and
// modification time are unchanged.
struct gz_static_entry {
    char path[1024];
    long long mtime, size;
    unsigned char *gz;
    size_t len;
};
static struct gz_static_entry g_gz_static[16];
static size_t g_gz_static_next;

static const char *gz_static_type(const char *path) {
    static const char *const types[][2] = {
        {".html", "text/html; charset=utf-8"}, {".js", "text/javascript; charset=utf-8"},
        {".css", "text/css; charset=utf-8"}, {".json", "application/json"},
        {".webmanifest", "application/manifest+json"}, {".md", "text/markdown; charset=utf-8"},
        {".svg", "image/svg+xml"}, {".txt", "text/plain; charset=utf-8"},
    };
    size_t n = strlen(path);
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        size_t e = strlen(types[i][0]);
        if (n > e && strcmp(path + n - e, types[i][0]) == 0) return types[i][1];
    }
    return NULL;
}
#endif

// Answers a GET for one of the panel's text files with a gzip body. Returns
// false, having sent nothing, for anything it does not handle (no gzip offered,
// a Range request, another file type, a path it would rather not judge), and
// the ordinary static file path then serves it exactly as before.
static bool serve_static_gzip(restream_server_t *s, struct mg_connection *c, struct mg_http_message *hm) {
#ifdef RS_HAVE_ZLIB
    if (!method_is(hm, "GET") || c->data[RS_GZIP_FLAG] != 1 || mg_http_get_header(hm, "Range")) return false;
    char rel[512];
    if (is_panel_view_path(hm->uri) || mg_strcmp(hm->uri, mg_str("/")) == 0) {
        snprintf(rel, sizeof(rel), "/index.html");
    } else {
        if (hm->uri.len < 2 || hm->uri.len >= sizeof(rel) || hm->uri.buf[0] != '/') return false;
        for (size_t i = 0; i < hm->uri.len; i++) {
            unsigned char ch = (unsigned char)hm->uri.buf[i];
            if (!(isalnum(ch) || ch == '/' || ch == '.' || ch == '-' || ch == '_')) return false;
            if (ch == '.' && i > 0 && (hm->uri.buf[i - 1] == '.' || hm->uri.buf[i - 1] == '/')) return false;
        }
        snprintf(rel, sizeof(rel), "%.*s", (int)hm->uri.len, hm->uri.buf);
    }
    const char *type = gz_static_type(rel);
    if (!type) return false;
    char path[1024];
    int plen = snprintf(path, sizeof(path), "%s%s", s->web_root, rel);
    if (plen <= 0 || (size_t)plen >= sizeof(path)) return false;
    struct stat st;
    if (stat(path, &st) != 0 || (st.st_mode & S_IFMT) != S_IFREG ||
        st.st_size < RS_GZIP_MIN_BYTES || st.st_size > 8 * 1024 * 1024) return false;

    char etag[64];
    snprintf(etag, sizeof(etag), "\"gz-%llx-%llx\"", (unsigned long long)st.st_mtime,
             (unsigned long long)st.st_size);
    char headers[sizeof(g_request_security) + sizeof(RS_CORS_HEADERS) + 256];
    snprintf(headers, sizeof(headers), "%s%sContent-Type: %s\r\nETag: %s\r\n",
             RS_CORS_HEADERS, g_request_security, type, etag);
    struct mg_str *inm = mg_http_get_header(hm, "If-None-Match");
    if (inm && mg_strcmp(*inm, mg_str(etag)) == 0) {
        mg_printf(c, "HTTP/1.1 304 Not Modified\r\n%sVary: Accept-Encoding\r\nContent-Length: 0\r\n\r\n", headers);
        c->is_resp = 0;
        return true;
    }

    struct gz_static_entry *hit = NULL;
    for (size_t i = 0; i < sizeof(g_gz_static) / sizeof(g_gz_static[0]); i++) {
        struct gz_static_entry *e = &g_gz_static[i];
        if (e->gz && strcmp(e->path, path) == 0 && e->mtime == (long long)st.st_mtime &&
            e->size == (long long)st.st_size) { hit = e; break; }
    }
    if (!hit) {
        FILE *f = fopen(path, "rb");
        if (!f) return false;
        size_t size = (size_t)st.st_size, gz_len = 0;
        char *raw = (char *)malloc(size);
        bool read_ok = raw && fread(raw, 1, size, f) == size;
        fclose(f);
        unsigned char *gz = read_ok ? gzip_bytes(raw, size, 6, &gz_len) : NULL;
        free(raw);
        if (!gz || gz_len >= size) { free(gz); return false; }
        // Replace this file's older copy if there is one, else the next slot.
        for (size_t i = 0; i < sizeof(g_gz_static) / sizeof(g_gz_static[0]) && !hit; i++)
            if (g_gz_static[i].gz && strcmp(g_gz_static[i].path, path) == 0) hit = &g_gz_static[i];
        if (!hit) {
            hit = &g_gz_static[g_gz_static_next];
            g_gz_static_next = (g_gz_static_next + 1) % (sizeof(g_gz_static) / sizeof(g_gz_static[0]));
        }
        free(hit->gz);
        snprintf(hit->path, sizeof(hit->path), "%s", path);
        hit->mtime = (long long)st.st_mtime;
        hit->size = (long long)st.st_size;
        hit->gz = gz;
        hit->len = gz_len;
    }
    send_gzip(c, headers, hit->gz, hit->len);
    return true;
#else
    (void)s; (void)c; (void)hm;
    return false;
#endif
}

static void ev_handler(struct mg_connection *c, int ev, void *ev_data) {
    restream_server_t *server = (restream_server_t *)c->fn_data;
    // A connection with an in-flight async job (see pending_job_dispatch)
    // closing before the worker finishes — the player gave up, or the panel
    // request was aborted. Mark it so the worker frees its own result instead
    // of replying to a connection that no longer exists.
    if (ev == MG_EV_CLOSE) {
        if (server) {
            pending_job_cancel(server, c->id);
            direct_forget_conn(server, c->id);
            rs_file_gate_forget(server->file_gate, c->id);
        }
        return;
    }
    // A worker thread's fetch finished; ev_data is the struct mg_str mg_wakeup()
    // delivers, carrying the rs_pending_job* it was called with. This is the
    // only thread that may build a reply from it — pending_job_finish builds
    // and sends it, then frees the job.
    if (ev == MG_EV_WAKEUP) {
        // The request that started this job is long gone, so there is nothing
        // to describe: reply without a stale request's headers.
        g_request_security[0] = '\0';
        if (server) pending_job_finish(server, c, (struct mg_str *)ev_data);
        return;
    }
    if (ev != MG_EV_HTTP_MSG) return;
    struct mg_http_message *hm = (struct mg_http_message *)ev_data;
    c->data[RS_GZIP_FLAG] = accepts_gzip(hm) ? 1 : 0;

    if (server) security_headers(server, c, hm, g_request_security, sizeof(g_request_security));
    else g_request_security[0] = '\0';

    // Preflight is capability discovery, before authentication and all routes.
    // Echo only valid header-name tokens; never reflect arbitrary header text.
    if (method_is(hm, "OPTIONS")) {
        struct mg_str *requested = mg_http_get_header(hm, "Access-Control-Request-Headers");
        if (requested) {
            for (size_t i = 0; i < requested->len; i++) {
                unsigned char ch = (unsigned char)requested->buf[i];
                if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
                      (ch >= '0' && ch <= '9') ||
                      (ch != 0 && strchr("!#$%&'*+-.^_`|~, \t", ch)))) {
                    reply_error(c, 400, "Invalid preflight header names.");
                    return;
                }
            }
        }
        char *headers = mg_mprintf(RS_CORS_HEADERS
            "Access-Control-Allow-Methods: GET, HEAD, POST, PUT, PATCH, DELETE, OPTIONS\r\n"
            "Access-Control-Allow-Headers: Authorization, Content-Type, Range, Accept, Last-Event-ID%.*s%.*s\r\n"
            "Access-Control-Max-Age: 86400\r\n"
            "Vary: Access-Control-Request-Headers\r\n",
            requested && requested->len ? 2 : 0, ", ",
            requested ? (int)requested->len : 0, requested ? requested->buf : "");
        if (!headers) { reply_error(c, 500, "Out of memory."); return; }
        mg_http_reply(c, 204, headers, "");
        free(headers);
        return;
    }

    // Liveness probe. Carries the binary's build time so it's trivial to tell,
    // from an unauthenticated curl, whether a rebuilt server was actually
    // restarted (a stale process reports the old stamp).
    if (mg_match(hm->uri, mg_str("/ping"), NULL)) {
        mg_http_reply(c, 200, JSON_HEADERS, "{\"status\":\"ok\",\"build\":\"%s %s\"}", __DATE__, __TIME__);
        return;
    }

    // Xtream clients authenticate with playback-key credentials, not a panel
    // session cookie, so these routes must be dispatched before /api and UI.
    if (server && handle_xtream(server, c, hm)) return;

    // Playback routes: /source and direct-source /play redirect; HLS
    // passthrough is proxied live; /proxy streams the segments.
    if (server && (mg_match(hm->uri, mg_str("/source/#"), NULL) ||
                   mg_match(hm->uri, mg_str("/play/#"), NULL) ||
                   mg_match(hm->uri, mg_str("/restream/#"), NULL) ||
                   mg_match(hm->uri, mg_str("/direct/#"), NULL) ||
                   mg_match(hm->uri, mg_str("/download/#"), NULL))) {
        if (handle_playback(server, c, hm)) return;
    }

    if (mg_match(hm->uri, mg_str("/api/#"), NULL)) {
        // Panel access log, under "__panel__". The panel polls /api/state,
        // /api/logs and /api/events every second or two; those are recorded as
        // a separate low-detail event so they can be told apart from — and do
        // not bury — real API calls, while still showing that the panel is
        // connected at all. Everything else is logged in full.
        if (server) {
            bool poll = mg_match(hm->uri, mg_str("/api/state"), NULL) ||
                        mg_match(hm->uri, mg_str("/api/logs"), NULL) ||
                        mg_match(hm->uri, mg_str("/api/events"), NULL);
            char line[512];
            char *ip = client_ip(server, c, hm);
            snprintf(line, sizeof(line), "%.*s %.*s  from %s",
                     (int)hm->method.len, hm->method.buf, (int)hm->uri.len, hm->uri.buf, ip);
            log_record(server, "__panel__", "info", poll ? "poll" : "access", NULL, 0, -1, line);
            rs_free(ip);
        }
        if (server && handle_api(server, c, hm)) return;
        // A recognised prefix but not a route we serve yet: honest 501, so a
        // browser gets a clean error rather than an HTML page as JSON.
        reply_error(c, 501,
                    "This endpoint isn't implemented yet.");
        return;
    }

    // Serve the panel's static assets when a web root is configured.
    if (server && server->web_root) {
        struct mg_http_serve_opts opts = {0};
        opts.root_dir = server->web_root;
        char static_headers[sizeof(g_request_security) + sizeof(RS_CORS_HEADERS)];
        snprintf(static_headers, sizeof(static_headers), "%s%s", RS_CORS_HEADERS, g_request_security);
        opts.extra_headers = static_headers;
        if (serve_static_gzip(server, c, hm)) return;
        // The panel is a single page that gives every view its own address, so
        // each of those addresses has to return index.html and let the
        // front-end router pick the view up from the path. A fixed list, not a
        // catch-all fallback: an unknown path must still 404 rather than
        // silently answer with the panel's HTML, which would make a mistyped
        // asset or API path look like a broken JSON response instead of a 404.
        if (is_panel_view_path(hm->uri)) {
            char index_path[1024];
            snprintf(index_path, sizeof(index_path), "%s/index.html", server->web_root);
            rs_file_gate_serve_file(server->file_gate, c, hm, index_path, &opts);
            return;
        }
        rs_file_gate_serve_dir(server->file_gate, c, hm, &opts);
        return;
    }

    // No web root: explain, rather than a bare 404.
    mg_http_reply(c, 404, RS_CORS_HEADERS "Content-Type: text/plain\r\n",
                  "restreamair-server: this is the C core. It answers /ping, the panel API "
                  "(auth, management, monitoring), live DASH and HLS playback, and — with "
                  "--root pointing at public/ — the panel's static files. ffmpeg input "
                  "modes and script providers aren't in the C server yet.\n");
}

restream_server_t* restream_server_create(void) {
    restream_server_t* server = (restream_server_t*)calloc(1, sizeof(restream_server_t));
    if (!server) return NULL;
    mg_mgr_init(&server->mgr);
    // Lets pending_job_worker() (spawned by the HLS-passthrough playback
    // routes) hand a finished fetch back to this thread instead of ever
    // touching a struct mg_connection itself. If this fails (should not
    // happen — it's just a local socketpair) pending_job_dispatch refuses to
    // dispatch and those routes reply with a clean 500 instead of hanging.
    server->wakeup_ok = mg_wakeup_init(&server->mgr);
    // NULL only on OOM, in which case files are served unbounded as before.
    server->file_gate = rs_file_gate_create(&server->mgr);
    server->c = NULL;
    server->is_running = false;
    server->web_root = NULL;
    server->auth = rs_auth_create();
    server->sysstats = rs_sysstats_create();
    server->metrics = rs_metrics_create();
    server->pending_head = NULL;
    server->last_backup_s = -1;
    server->pending_workers = 0;
    pthread_mutex_init(&server->pending_mu, NULL);
    pthread_cond_init(&server->pending_cv, NULL);
    pthread_mutex_init(&server->fetch_mu, NULL);
    pthread_cond_init(&server->fetch_cv, NULL);
    pthread_mutex_init(&server->logo_mu, NULL);
    pthread_mutex_init(&server->key_req_mu, NULL);
    pthread_mutex_init(&server->log_mu, NULL);
    pthread_mutex_init(&server->webhook_mu, NULL);
    pthread_cond_init(&server->webhook_cv, NULL);
    // NULL only on OOM, which just leaves verbose logging unavailable.
    server->debug_ring = (rs_log_entry *)calloc(RS_DEBUG_LOG_CAP, sizeof(rs_log_entry));
    // The engine needs both hooks; without them (a core-only build registers
    // neither) it stays NULL and the DASH routes report that honestly instead
    // of half-working. The C++ app registers them before calling this.
    server->live = rs_live_create(g_fetch_handler, g_dash_handler, live_log_sink, server);
    if (server->live) rs_live_set_key_handler(server->live, live_key_request, server);
    // state.json lives in the working directory.
    if (rs_state_load(&server->state, "state.json") != 0 || !server->auth || !server->sysstats || !server->metrics) {
        // A malformed state.json is fatal — better to refuse than to risk
        // overwriting it with a fresh one and losing the user's data.
        rs_auth_destroy(server->auth);
        rs_sysstats_destroy(server->sysstats);
        rs_metrics_destroy(server->metrics);
        rs_live_destroy(server->live);
        rs_json_free(server->provider_timers);
        rs_state_dispose(&server->state);
        mg_mgr_free(&server->mgr);
        rs_file_gate_destroy(server->file_gate);
        pthread_mutex_destroy(&server->pending_mu);
        pthread_cond_destroy(&server->pending_cv);
        pthread_mutex_destroy(&server->logo_mu);
        pthread_mutex_destroy(&server->log_mu);
        pthread_mutex_destroy(&server->webhook_mu);
        pthread_cond_destroy(&server->webhook_cv);
        free(server->debug_ring);
        free(server);
        return NULL;
    }
    // First launch (no state.json, or an empty one): seed a key labelled
    // "first" so playback and Xtream logins are gated from the start and the
    // API Keys page has a ready-made login. Never on a later start, so a user
    // who revoked every key keeps playback open.
    if (rs_json_obj_len(server->state.root) == 0) {
        rs_json *seed = rs_json_new_obj();
        rs_json_obj_set_str(seed, "label", "first");
        const char *seed_err = NULL;
        if (rs_panel_create_key(&server->state, seed, &seed_err) == 0)
            rs_state_save(&server->state);
        rs_json_free(seed);
    }
    webhook_rebuild_targets(server);
    const char *down_env = getenv("RESTREAMAIR_ALERT_DOWN_SECONDS");
    if (down_env && down_env[0] && atof(down_env) >= 0) g_alert_down_ms = atof(down_env) * 1000.0;
    g_debug_server = server;
    if (g_webhook_handler && pthread_create(&server->webhook_thread, NULL, webhook_worker, server) == 0)
        server->webhook_thread_started = true;
    // Resume the sessions the previous run persisted, so a restart (or a switch
    // across a restart, since state.json carries them) leaves signed-in
    // browsers signed in.
    rs_auth_import_sessions(server->auth, rs_json_obj_get(server->state.root, "sessions"));
    log_recordf(server, "__panel__", "info", "serverStart", NULL, 0, -1,
                "ReStreamAir C server started (build %s %s, live DASH engine %s)",
                __DATE__, __TIME__, server->live ? "available" : "unavailable");
    return server;
}

void restream_server_set_service_handler(restream_service_status_fn status,
                                         restream_service_action_fn action) {
    g_service_status = status;
    g_service_action = action;
}

void restream_server_set_pipeline_handler(restream_pipeline_start_fn start,
                                          restream_pipeline_stop_fn stop,
                                          restream_pipeline_running_fn running,
                                          restream_pipeline_poll_fn poll) {
    g_pipeline_start = start;
    g_pipeline_stop = stop;
    g_pipeline_running = running;
    g_pipeline_poll = poll;
}

void restream_server_log_external(restream_server_t *server, const char *stream_id,
                                  const char *level, const char *event,
                                  const char *message) {
    if (!server) return;
    log_record(server, stream_id && stream_id[0] ? stream_id : "__panel__",
               level && level[0] ? level : "info",
               event && event[0] ? event : "external", NULL, 0, -1, message);
    // The app supervisor calls this on the event-loop thread. A terminal
    // failure releases the provider's concurrency slot; cleanup runs next tick
    // after the supervisor has finished accessing its current entry.
    if (stream_id && event && level && !strcmp(event, "ffmpegHalted") && !strcmp(level, "error")) {
        const char *err = NULL;
        if (rs_panel_set_stream_running(&server->state, stream_id, false, &err) == 0)
            rs_state_save(&server->state);
    }
}

void restream_server_set_web_root(restream_server_t* server, const char* path) {
    if (!server) return;
    free(server->web_root);
    server->web_root = (path && path[0]) ? rs_strdup(path) : NULL;
}

void restream_server_set_verbose(bool verbose) {
    g_verbose_forced = verbose;
    mg_log_set(verbose ? MG_LL_DEBUG : MG_LL_ERROR);
}

void restream_server_set_epg_handler(restream_epg_fn handler) { g_epg_handler = handler; }

void restream_server_set_probe_handler(restream_probe_fn handler) {
    g_probe_handler = handler;
}

void restream_server_set_fetch_handler(restream_fetch_fn handler) {
    g_fetch_handler = handler;
}

void restream_server_set_webhook_handler(restream_webhook_fn handler) {
    g_webhook_handler = handler;
}

void restream_server_set_traffic_handler(restream_proxy_stats_fn proxies,
                                         restream_stream_traffic_fn traffic) {
    g_proxy_stats_handler = proxies;
    g_stream_traffic_handler = traffic;
}

void restream_server_set_proxy_test_handler(restream_proxy_test_fn handler) {
    g_proxy_test_handler = handler;
}

void restream_server_set_dash_handler(restream_dash_fn handler) {
    g_dash_handler = handler;
}

void restream_server_set_file_limits(restream_server_t *server, size_t max_open,
                                     unsigned queue_timeout_s, unsigned open_timeout_s) {
    if (!server) return;
    rs_file_gate_limits limits = {0};
    limits.max_open = max_open;
    limits.queue_timeout_ms = (uint64_t)queue_timeout_s * 1000;
    limits.open_timeout_ms = (uint64_t)open_timeout_s * 1000;
    rs_file_gate_set_limits(server->file_gate, &limits);
}

uint16_t restream_server_stored_port(const restream_server_t* server) {
    if (!server) return 0;
    const rs_json *settings = rs_json_obj_get(server->state.root, "settings");
    double v = rs_json_as_num(rs_json_obj_get(settings, "port"), 0);
    if (v <= 0 || v > 65535) return 0;
    return (uint16_t)v;
}

const char* restream_server_stored_bind(const restream_server_t* server) {
    if (!server) return NULL;
    const rs_json *settings = rs_json_obj_get(server->state.root, "settings");
    const char *v = rs_json_as_str(rs_json_obj_get(settings, "bindAddress"), "");
    return (v && v[0]) ? v : NULL;
}

bool restream_server_start(restream_server_t* server, uint16_t port, const char* bind_address) {
    if (!server) return false;
    
    char listen_url[256];
    if (bind_address && strlen(bind_address) > 0) {
        snprintf(listen_url, sizeof(listen_url), "http://%s:%d", bind_address, port);
    } else {
        snprintf(listen_url, sizeof(listen_url), "http://0.0.0.0:%d", port);
    }

    server->listen_port = port;
    const char *feed_host = bind_address && bind_address[0] ? bind_address : "127.0.0.1";
    if (!strcmp(feed_host, "0.0.0.0")) feed_host = "127.0.0.1";
    if (!strcmp(feed_host, "[::]") || !strcmp(feed_host, "::")) feed_host = "[::1]";
    snprintf(server->pipeline_feed_origin, sizeof(server->pipeline_feed_origin), "http://%s:%u", feed_host, (unsigned)port);

    // Pass the server through as fn_data so ev_handler can read the web root.
    server->c = mg_http_listen(&server->mgr, listen_url, ev_handler, server);
    if (server->c == NULL) {
        return false;
    }
    // Maintenance cadence stays independent of each subscriber's refresh rate.
    mg_timer_add(&server->mgr, 1000, MG_TIMER_REPEAT, maintenance_tick, server);
    mg_timer_add(&server->mgr, RS_REFRESH_MIN_MS, MG_TIMER_REPEAT, broadcast_metrics, server);
    // Direct links run on their own faster timer: a second of added latency on
    // every segment is the very cost they exist to avoid.
    mg_timer_add(&server->mgr, RS_DIRECT_PUMP_MS, MG_TIMER_REPEAT, pump_direct_links, server);
    // Hands freed file slots to waiting requests promptly; cheap when idle.
    mg_timer_add(&server->mgr, 100, MG_TIMER_REPEAT, file_gate_tick, server);
    mg_timer_add(&server->mgr, 250, MG_TIMER_REPEAT, on_demand_tick, server);
    server->is_running = true;
    // Streams that state.json says were running come back up on their own, so a
    // restart does not silently leave every stream dark until someone notices.
    live_sync_all(server);
    return true;
}

void restream_server_poll(restream_server_t* server, int timeout_ms) {
    if (server && server->is_running) {
        if (g_pipeline_poll) g_pipeline_poll();
        mg_mgr_poll(&server->mgr, timeout_ms);
    }
}

void restream_server_stop(restream_server_t* server) {
    if (server && server->is_running) {
        server->is_running = false;
        // In Mongoose, closing the connections or destroying the manager handles stopping
    }
}

void restream_server_destroy(restream_server_t* server) {
    if (server) {
        // Detached pending-job workers (see pending_job_dispatch) may still be
        // fetching, logging, or queueing mg_wakeup() against this server. Drain
        // them before freeing the mongoose manager and lifecycle locks.
        pending_job_wait_idle(server);
        fetch_pool_stop(server);
        seg_cache_evict(server, true);
        rs_json_free(server->speed);
        mg_mgr_free(&server->mgr);
        // After mg_mgr_free: closing the connections closes their files,
        // which still report back to the gate.
        rs_file_gate_destroy(server->file_gate);
        server->file_gate = NULL;
        // Direct-link viewers and their muxes hold no threads, but they do hold
        // buffers; their connections are gone with the manager.
        while (server->direct_head) {
            rs_direct_client *d = server->direct_head;
            server->direct_head = d->next;
            direct_client_free(d);
        }
        while (server->ts_head) {
            rs_ts_client *t = server->ts_head;
            server->ts_head = t->next;
            ts_client_free(t);
        }
        on_demand_free(server);
        while (server->ts_sessions) {
            rs_ts_session *s = server->ts_sessions;
            server->ts_sessions = s->next;
            ts_output_detach_all(server, s);
            ts_session_free(s);
        }
        tsout_reap(server, true);
        // Stops and joins every worker first: they hold a pointer to this
        // server as their log sink, so nothing else may be torn down while one
        // is still running.
        rs_live_destroy(server->live);
        server->live = NULL;
        // No live worker can enqueue another provider error now. Stop after
        // any in-flight delivery and discard queued alerts during shutdown.
        webhook_stop(server);
        rs_auth_destroy(server->auth);
        rs_sysstats_destroy(server->sysstats);
        rs_metrics_destroy(server->metrics);
        if (server->logo_cache) rs_logo_cache_destroy(server->logo_cache);
        if (g_debug_server == server) g_debug_server = NULL;
        log_clear(server, "");  // frees ring-buffer strings
        if (server->log_file) { fclose(server->log_file); server->log_file = NULL; }
        free(server->debug_ring);
        pthread_mutex_destroy(&server->pending_mu);
        pthread_cond_destroy(&server->pending_cv);
        pthread_mutex_destroy(&server->fetch_mu);
        pthread_cond_destroy(&server->fetch_cv);
        pthread_mutex_destroy(&server->logo_mu);
        pthread_mutex_destroy(&server->key_req_mu);
        pthread_mutex_destroy(&server->log_mu);
        pthread_mutex_destroy(&server->webhook_mu);
        pthread_cond_destroy(&server->webhook_cv);
        webhook_targets_free(server->webhook_targets);
        while (server->alerts) {
            rs_alert_state *a = server->alerts;
            server->alerts = a->next;
            alert_state_free(a);
        }
        while (server->webhook_head) {
            rs_webhook_job *job = server->webhook_head;
            server->webhook_head = job->next;
            webhook_job_free(job);
        }
        rs_json_free(server->provider_timers);
        rs_state_dispose(&server->state);
        free(server->web_root);
        free(server);
    }
}
