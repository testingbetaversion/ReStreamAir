// Native MPEG-TS output fan-out: UDP push, SRT caller/listener, and a
// program-pipe bounded queue. See core/include/rs_tsout.h for the contract.

#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#endif

#include "rs_tsout.h"
#include "rs_ffargs.h"
#include "rs_proc.h"
#include "rs_internal.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
// winsock2 must precede windows.h (rs_thread.h includes the latter through the
// Win32 shim, so the network headers come first here).
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
typedef SOCKET rs_sock_t;
typedef int rs_socklen_t;
#define RS_BAD_SOCK INVALID_SOCKET
#define rs_sock_close closesocket
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
typedef int rs_sock_t;
typedef socklen_t rs_socklen_t;
#define RS_BAD_SOCK (-1)
#define rs_sock_close close
#endif

#include "rs_thread.h"

#ifdef RS_HAVE_SRT
#define SRT_NO_DEPRECATED 1
#include <srt/srt.h>
#endif

// MPEG-TS over UDP and SRT live both use 7 transport packets per payload.
#define RS_TSOUT_PAYLOAD 1316u
// Per-output queue ceiling. A live output that cannot keep up is better off
// dropping its backlog and re-joining at a keyframe than buffering stale video.
#define RS_TSOUT_QUEUE_MAX (4u * 1024u * 1024u)
#define RS_TSOUT_PIPE_LINE 512u
// SRT Server is a fan-out listener: each caller gets its own small backlog so a
// slow or stalled client cannot hold up the others. Past this many simultaneous
// callers, new handshakes are closed with a log line.
#define RS_TSOUT_MAX_SRT_CLIENTS 32
#define RS_TSOUT_CLIENT_QUEUE_MAX (1u * 1024u * 1024u)

typedef enum {
    TSOUT_UDP,
    TSOUT_SRT,
    TSOUT_PIPE,
} tsout_kind;

typedef struct tsout_chunk {
    struct tsout_chunk *next;
    size_t len;
    size_t off;
    uint8_t data[];
} tsout_chunk;

typedef struct {
    tsout_kind kind;
    bool listener;
    char host[256];
    char port[16];
    size_t payload_size;
    char streamid[512];
    char passphrase[80];
    int pbkeylen;
    int latency_ms;
    int conn_timeout_ms;
    // UDP socket tuning: TTL for multicast (0 = unset), outgoing multicast
    // interface (address or name), and a local source address to bind.
    int udp_ttl;
    char udp_iface[128];
    char udp_local[128];
    char **argv;
    size_t argc;
} tsout_spec;

struct rs_tsout {
    char *stream_id;
    char *mode_name;
    char *target;
    tsout_spec spec;
    rs_tsout_log_fn log;
    void *log_ctx;

    pthread_t thread;
    bool thread_started;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    tsout_chunk *q_head, *q_tail;
    size_t q_bytes;
    bool stop;
    bool ready;
    bool worker_finished;
    uint64_t generation;

    // Pipe child state. Worker owns the descriptors; stop() may kill the child
    // to break a blocked write, so the process handle is separately locked.
    pthread_mutex_t proc_mu;
    rs_proc proc;
    rs_fd pipe_in;
    rs_fd err_fd;
    char pipe_line[RS_TSOUT_PIPE_LINE];
    size_t pipe_line_len;
};

// ---------------------------------------------------------------------------
// platform one-time setup
// ---------------------------------------------------------------------------

static pthread_once_t net_once = PTHREAD_ONCE_INIT;
static int net_init_rc = 0;

static void net_init_once(void) {
#ifdef _WIN32
    WSADATA wsa;
    net_init_rc = WSAStartup(MAKEWORD(2, 2), &wsa) == 0 ? 0 : -1;
#else
    net_init_rc = 0;
#endif
}

static bool net_init(void) {
    pthread_once(&net_once, net_init_once);
    return net_init_rc == 0;
}

#ifdef RS_HAVE_SRT
static pthread_once_t srt_once = PTHREAD_ONCE_INIT;
static int srt_init_rc = -1;

static void srt_init_once(void) {
    srt_init_rc = srt_startup();
}

static bool srt_init(void) {
    if (!net_init()) return false;
    pthread_once(&srt_once, srt_init_once);
    return srt_init_rc == 0;
}
#endif

// ---------------------------------------------------------------------------
// small helpers
// ---------------------------------------------------------------------------

static void log_msg(rs_tsout *o, const char *level, const char *event,
                    const char *fmt, ...) {
    if (!o || !o->log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    o->log(o->log_ctx, o->stream_id, level, event, buf);
}

static bool starts_with_ci(const char *s, const char *prefix) {
    while (*prefix) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*prefix)) return false;
        s++;
        prefix++;
    }
    return true;
}

static double monotonic_seconds(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void timespec_after_ms(struct timespec *ts, int ms) {
    clock_gettime(CLOCK_REALTIME, ts);
    if (ms < 0) ms = 0;
    ts->tv_sec += (time_t)(ms / 1000);
    long long nsec = (long long)ts->tv_nsec + (long long)(ms % 1000) * 1000000LL;
    if (nsec >= 1000000000LL) {
        ts->tv_sec += (time_t)(nsec / 1000000000LL);
        nsec %= 1000000000LL;
    }
    ts->tv_nsec = (long)nsec;
}

// Waits up to `ms`, returning false when stop was requested. The condition
// variable is broadcast by rs_tsout_stop(), so a stop is not delayed by the
// full timeout.
static bool worker_sleep(rs_tsout *o, int ms) {
    pthread_mutex_lock(&o->mu);
    if (!o->stop) {
        struct timespec ts;
        timespec_after_ms(&ts, ms);
        pthread_cond_timedwait(&o->cv, &o->mu, &ts);
    }
    bool run = !o->stop;
    pthread_mutex_unlock(&o->mu);
    return run;
}

static bool worker_running(rs_tsout *o) {
    pthread_mutex_lock(&o->mu);
    bool run = !o->stop;
    pthread_mutex_unlock(&o->mu);
    return run;
}

static int parse_uint_range(const char *s, int lo, int hi, int *out) {
    if (!s || !s[0]) return -1;
    for (const char *p = s; *p; p++)
        if (!isdigit((unsigned char)*p)) return -1;
    errno = 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (errno || !end || *end || v < lo || v > hi) return -1;
    *out = (int)v;
    return 0;
}

static bool valid_port(const char *s) {
    int port = 0;
    return parse_uint_range(s, 1, 65535, &port) == 0;
}

static int url_decode_value(const char *s, size_t len, char *out, size_t cap) {
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        if (ch == '%' && i + 2 < len && isxdigit((unsigned char)s[i + 1]) &&
            isxdigit((unsigned char)s[i + 2])) {
            char hex[3] = {s[i + 1], s[i + 2], '\0'};
            ch = (unsigned char)strtol(hex, NULL, 16);
            i += 2;
        } else if (ch == '+') {
            ch = ' ';
        }
        if (n + 1 >= cap) return -1;
        out[n++] = (char)ch;
    }
    out[n] = '\0';
    return 0;
}

// Parses host[:port] from an authority string. IPv6 literals are bracketed:
// [::1]:9000. An empty host is allowed for a listener and filled with
// 0.0.0.0 by the caller.
static int parse_authority(const char *auth, size_t len, char *host, size_t host_cap,
                           char *port, size_t port_cap, bool *had_port,
                           char *err, size_t errlen) {
    if (had_port) *had_port = false;
    if (!auth || len == 0) return 0;
    for (size_t i = 0; i < len; i++)
        if (auth[i] == '@' || auth[i] == '/' || auth[i] == '#' ||
            (unsigned char)auth[i] <= 0x20) {
            snprintf(err, errlen, "invalid host in output target");
            return -1;
        }

    size_t hlen = 0;
    const char *hstart = auth;
    const char *pstart = NULL;
    size_t plen = 0;
    if (auth[0] == '[') {
        const char *close = memchr(auth + 1, ']', len - 1);
        if (!close) {
            snprintf(err, errlen, "unterminated IPv6 address in output target");
            return -1;
        }
        hstart = auth + 1;
        hlen = (size_t)(close - (auth + 1));
        if ((size_t)(close - auth) + 1 < len) {
            const char *rest = close + 1;
            size_t rlen = len - (size_t)(rest - auth);
            if (rest[0] != ':' || rlen < 2) {
                snprintf(err, errlen, "expected :port after IPv6 address");
                return -1;
            }
            pstart = rest + 1;
            plen = rlen - 1;
            if (had_port) *had_port = true;
        }
    } else {
        const char *colon = NULL;
        for (size_t i = 0; i < len; i++) {
            if (auth[i] == ':') {
                if (colon) {
                    snprintf(err, errlen, "bracket IPv6 addresses as [addr]:port");
                    return -1;
                }
                colon = auth + i;
            }
        }
        if (colon) {
            hlen = (size_t)(colon - auth);
            pstart = colon + 1;
            plen = len - hlen - 1;
            if (had_port) *had_port = true;
        } else {
            hlen = len;
        }
    }
    if (hlen >= host_cap || (pstart && plen >= port_cap)) {
        snprintf(err, errlen, "output target is too long");
        return -1;
    }
    memcpy(host, hstart, hlen);
    host[hlen] = '\0';
    if (pstart) {
        memcpy(port, pstart, plen);
        port[plen] = '\0';
        if (!valid_port(port)) {
            snprintf(err, errlen, "output target port must be 1-65535");
            return -1;
        }
    } else if (port && port_cap) {
        port[0] = '\0';
    }
    return 0;
}

// Applies ?key=value&... options. `srt` selects the SRT option set; otherwise
// only UDP's pkt_size is recognised.
static int parse_target_query(tsout_spec *spec, const char *query, bool srt,
                              char *err, size_t errlen) {
    const char *p = query;
    while (p && *p) {
        const char *amp = strchr(p, '&');
        size_t item_len = amp ? (size_t)(amp - p) : strlen(p);
        if (item_len) {
            const char *eq = memchr(p, '=', item_len);
            size_t key_len = eq ? (size_t)(eq - p) : item_len;
            const char *val = eq ? eq + 1 : "";
            size_t val_len = eq ? item_len - key_len - 1 : 0;
            char key[48], value[512];
            if (key_len == 0 || key_len >= sizeof(key) ||
                url_decode_value(p, key_len, key, sizeof(key)) != 0) {
                snprintf(err, errlen, "invalid query option in output target");
                return -1;
            }
            if (url_decode_value(val, val_len, value, sizeof(value)) != 0) {
                snprintf(err, errlen, "output target option value is too long");
                return -1;
            }
            if (!srt) {
                if (!strcmp(key, "pkt_size")) {
                    int v = 0;
                    if (parse_uint_range(value, 188, 65507, &v) != 0 || v % 188 != 0) {
                        snprintf(err, errlen, "pkt_size must be a multiple of 188 between 188 and 65507");
                        return -1;
                    }
                    spec->payload_size = (size_t)v;
                } else if (!strcmp(key, "ttl")) {
                    int v = 0;
                    if (parse_uint_range(value, 1, 255, &v) != 0) {
                        snprintf(err, errlen, "ttl must be 1-255");
                        return -1;
                    }
                    spec->udp_ttl = v;
                } else if (!strcmp(key, "iface") || !strcmp(key, "mcast_iface")) {
                    if (!value[0] || strlen(value) >= sizeof(spec->udp_iface)) {
                        snprintf(err, errlen, "iface must name an interface or address");
                        return -1;
                    }
                    memcpy(spec->udp_iface, value, strlen(value) + 1);
                } else if (!strcmp(key, "localaddr")) {
                    if (!value[0] || strlen(value) >= sizeof(spec->udp_local)) {
                        snprintf(err, errlen, "localaddr must be a local IP address");
                        return -1;
                    }
                    memcpy(spec->udp_local, value, strlen(value) + 1);
                } else {
                    snprintf(err, errlen, "unsupported UDP option '%s'", key);
                    return -1;
                }
            } else if (!strcmp(key, "mode")) {
                if (!strcmp(value, "listener")) {
                    spec->listener = true;
                } else if (!strcmp(value, "caller")) {
                    spec->listener = false;
                } else {
                    snprintf(err, errlen, "SRT mode must be caller or listener");
                    return -1;
                }
            } else if (!strcmp(key, "streamid")) {
                if (strlen(value) >= sizeof(spec->streamid)) {
                    snprintf(err, errlen, "streamid is too long");
                    return -1;
                }
                snprintf(spec->streamid, sizeof(spec->streamid), "%s", value);
            } else if (!strcmp(key, "passphrase")) {
                size_t n = strlen(value);
                if (n >= sizeof(spec->passphrase) || (n > 0 && (n < 10 || n > 79))) {
                    snprintf(err, errlen, "passphrase must be 10-79 characters");
                    return -1;
                }
                memcpy(spec->passphrase, value, n + 1);
            } else if (!strcmp(key, "pbkeylen")) {
                int v = 0;
                if (parse_uint_range(value, 0, 32, &v) != 0 ||
                    (v != 0 && v != 16 && v != 24 && v != 32)) {
                    snprintf(err, errlen, "pbkeylen must be 16, 24, or 32");
                    return -1;
                }
                spec->pbkeylen = v;
            } else if (!strcmp(key, "latency")) {
                int v = 0;
                if (parse_uint_range(value, 20, 60000, &v) != 0) {
                    snprintf(err, errlen, "latency must be 20-60000 milliseconds");
                    return -1;
                }
                spec->latency_ms = v;
            } else if (!strcmp(key, "conntimeo")) {
                int v = 0;
                if (parse_uint_range(value, 100, 60000, &v) != 0) {
                    snprintf(err, errlen, "conntimeo must be 100-60000 milliseconds");
                    return -1;
                }
                spec->conn_timeout_ms = v;
            } else {
                snprintf(err, errlen, "unsupported SRT option '%s'", key);
                return -1;
            }
        }
        p = amp ? amp + 1 : NULL;
    }
    return 0;
}

static void spec_dispose(tsout_spec *spec) {
    if (!spec) return;
    if (spec->argv) rs_free_strv(spec->argv, spec->argc);
    memset(spec, 0, sizeof(*spec));
}

static int parse_udp_target(tsout_spec *spec, const char *after_scheme,
                            char *err, size_t errlen) {
    const char *q = strchr(after_scheme, '?');
    const char *hash = strchr(after_scheme, '#');
    size_t auth_len = strcspn(after_scheme, "?#");
    bool had_port = false;
    spec->kind = TSOUT_UDP;
    spec->payload_size = RS_TSOUT_PAYLOAD;
    if (parse_authority(after_scheme, auth_len, spec->host, sizeof(spec->host),
                        spec->port, sizeof(spec->port), &had_port, err, errlen) != 0)
        return -1;
    if (!spec->host[0] || !had_port) {
        snprintf(err, errlen, "udp:// output needs host:port");
        return -1;
    }
    if (hash) {
        snprintf(err, errlen, "fragments are not supported in UDP output targets");
        return -1;
    }
    if (q && parse_target_query(spec, q + 1, false, err, errlen) != 0) return -1;
    return 0;
}

static int parse_srt_target(tsout_spec *spec, const char *after_scheme, bool listener,
                            char *err, size_t errlen) {
    const char *q = strchr(after_scheme, '?');
    const char *hash = strchr(after_scheme, '#');
    size_t auth_len = strcspn(after_scheme, "?#");
    bool had_port = false;
    spec->kind = TSOUT_SRT;
    spec->listener = listener;
    spec->payload_size = RS_TSOUT_PAYLOAD;
    spec->conn_timeout_ms = 3000;
    if (parse_authority(after_scheme, auth_len, spec->host, sizeof(spec->host),
                        spec->port, sizeof(spec->port), &had_port, err, errlen) != 0)
        return -1;
    if (hash) {
        snprintf(err, errlen, "fragments are not supported in SRT output targets");
        return -1;
    }
    if (q && parse_target_query(spec, q + 1, true, err, errlen) != 0) return -1;
    if (spec->port[0] == '\0') {
        snprintf(err, errlen, "SRT output needs a port");
        return -1;
    }
    if (!spec->listener && !spec->host[0]) {
        snprintf(err, errlen, "srt:// push target needs a host");
        return -1;
    }
    if (spec->listener && !spec->host[0])
        snprintf(spec->host, sizeof(spec->host), "0.0.0.0");
    return 0;
}

static int parse_srt_server_target(tsout_spec *spec, const char *after_scheme,
                                   char *err, size_t errlen) {
    if (parse_srt_target(spec, after_scheme, true, err, errlen) != 0) return -1;
    if (!spec->listener) {
        snprintf(err, errlen, "srtServer output always listens; use udpSrt for srt:// callers");
        return -1;
    }
    return 0;
}

static int spec_parse(const char *mode, const char *target, tsout_spec *spec,
                      char *err, size_t errlen) {
    memset(spec, 0, sizeof(*spec));
    if (!mode || !target) {
        snprintf(err, errlen, "missing output mode or target");
        return -1;
    }
    if (!strcmp(mode, "customPipe")) {
        char **tokens = NULL;
        size_t count = 0;
        if (rs_ffargs_tokenize(target, &tokens, &count) != 0 || count == 0 || !tokens) {
            rs_free_strv(tokens, count);
            snprintf(err, errlen, "customPipe target must be an argv-style command");
            return -1;
        }
        spec->kind = TSOUT_PIPE;
        spec->argv = tokens;
        spec->argc = count;
        spec->payload_size = RS_TSOUT_PAYLOAD;
        return 0;
    }
    if (!strcmp(mode, "srtServer")) {
        // A bare port (or an empty target, defaulting to 9000) means listen on
        // all interfaces, matching the FFmpeg SRT Server mode's UI contract.
        const char *t = target;
        while (*t && isspace((unsigned char)*t)) t++;
        size_t n = strlen(t);
        while (n > 0 && isspace((unsigned char)t[n - 1])) n--;
        char trimmed[512];
        if (n >= sizeof(trimmed)) {
            snprintf(err, errlen, "SRT Server target is too long");
            return -1;
        }
        memcpy(trimmed, t, n);
        trimmed[n] = '\0';
        if (!trimmed[0]) return parse_srt_server_target(spec, ":9000", err, errlen);
        if (starts_with_ci(trimmed, "srt://"))
            return parse_srt_server_target(spec, trimmed + 6, err, errlen);
        if (strstr(trimmed, "://")) {
            snprintf(err, errlen, "srtServer target must be a port or srt://[host]:port");
            return -1;
        }
        int port = 0;
        if (parse_uint_range(trimmed, 1, 65535, &port) == 0) {
            char listen[16];
            snprintf(listen, sizeof(listen), ":%d", port);
            return parse_srt_server_target(spec, listen, err, errlen);
        }
        // host:port (leading colon means all interfaces) is also accepted.
        return parse_srt_server_target(spec, trimmed, err, errlen);
    }
    if (!strcmp(mode, "udpSrt")) {
        if (starts_with_ci(target, "udp://"))
            return parse_udp_target(spec, target + 6, err, errlen);
        if (starts_with_ci(target, "srt://"))
            return parse_srt_target(spec, target + 6, false, err, errlen);
        snprintf(err, errlen, "udpSrt target must start with udp:// or srt://");
        return -1;
    }
    snprintf(err, errlen, "output mode '%s' has no native MPEG-TS sink", mode);
    return -1;
}

static bool spec_needs_srt(const tsout_spec *spec) {
    return spec && spec->kind == TSOUT_SRT;
}

bool rs_tsout_have_srt(void) {
#ifdef RS_HAVE_SRT
    return true;
#else
    return false;
#endif
}

int rs_tsout_probe(const char *output_mode, const char *output_target,
                   char *err, size_t errlen) {
    char local_err[256];
    if (!err || errlen == 0) {
        err = local_err;
        errlen = sizeof(local_err);
    }
    if (errlen) err[0] = '\0';
    if (output_mode && !strcmp(output_mode, "hls")) return 0;
    tsout_spec spec;
    if (spec_parse(output_mode, output_target ? output_target : "", &spec, err, errlen) != 0) {
        spec_dispose(&spec);
        return -1;
    }
    if (spec_needs_srt(&spec) && !rs_tsout_have_srt()) {
        snprintf(err, errlen, "native SRT output needs libsrt support in this build");
        spec_dispose(&spec);
        return -1;
    }
    spec_dispose(&spec);
    return 0;
}

// ---------------------------------------------------------------------------
// queue and destination state
// ---------------------------------------------------------------------------

static void queue_clear_locked(rs_tsout *o) {
    tsout_chunk *c = o->q_head;
    while (c) {
        tsout_chunk *next = c->next;
        free(c);
        c = next;
    }
    o->q_head = o->q_tail = NULL;
    o->q_bytes = 0;
}

static bool queue_push(rs_tsout *o, const uint8_t *data, size_t len) {
    if (!o || !data || len == 0) return false;
    tsout_chunk *chunk = NULL;
    if (len <= RS_TSOUT_QUEUE_MAX) {
        chunk = (tsout_chunk *)malloc(sizeof(*chunk) + len);
        if (chunk) {
            chunk->next = NULL;
            chunk->len = len;
            chunk->off = 0;
            memcpy(chunk->data, data, len);
        }
    }
    pthread_mutex_lock(&o->mu);
    if (o->stop || !o->ready || !chunk || o->q_bytes + len > RS_TSOUT_QUEUE_MAX) {
        // An overflow drops the whole backlog: a live receiver should resume at
        // the next keyframe join point, not at an arbitrary mid-GOP byte.
        if (o->q_bytes > 0) queue_clear_locked(o);
        pthread_cond_broadcast(&o->cv);
        pthread_mutex_unlock(&o->mu);
        free(chunk);
        return false;
    }
    if (o->q_tail) o->q_tail->next = chunk;
    else o->q_head = chunk;
    o->q_tail = chunk;
    o->q_bytes += len;
    pthread_cond_signal(&o->cv);
    pthread_mutex_unlock(&o->mu);
    return true;
}

static void set_ready(rs_tsout *o, bool ready) {
    pthread_mutex_lock(&o->mu);
    if (o->ready != ready) {
        o->ready = ready;
        if (ready) o->generation++;
        queue_clear_locked(o);
    }
    pthread_cond_broadcast(&o->cv);
    pthread_mutex_unlock(&o->mu);
}

// Removes `want` bytes from the shared queue. Caller holds o->mu and has
// already checked q_bytes >= want and !stop.
static size_t queue_drain_locked(rs_tsout *o, uint8_t *out, size_t want) {
    size_t left = want;
    size_t written = 0;
    while (left > 0) {
        tsout_chunk *c = o->q_head;
        if (!c) break;
        size_t avail = c->len - c->off;
        size_t take = avail < left ? avail : left;
        memcpy(out + written, c->data + c->off, take);
        c->off += take;
        written += take;
        left -= take;
        o->q_bytes -= take;
        if (c->off == c->len) {
            o->q_head = c->next;
            if (!o->q_head) o->q_tail = NULL;
            free(c);
        }
    }
    return written == want ? want : 0;
}

// Pops exactly `want` bytes, waiting up to `timeout_ms` for enough to arrive.
// Returns 0 on timeout/stop, or `want` on success.
static size_t queue_pop(rs_tsout *o, uint8_t *out, size_t want, int timeout_ms) {
    pthread_mutex_lock(&o->mu);
    struct timespec deadline;
    bool has_deadline = timeout_ms > 0;
    if (has_deadline) timespec_after_ms(&deadline, timeout_ms);
    while (!o->stop && o->q_bytes < want) {
        if (has_deadline) {
            int rc = pthread_cond_timedwait(&o->cv, &o->mu, &deadline);
            if (rc == ETIMEDOUT) break;
        } else {
            pthread_cond_wait(&o->cv, &o->mu);
        }
    }
    size_t got = (!o->stop && o->q_bytes >= want)
                     ? queue_drain_locked(o, out, want) : 0;
    pthread_mutex_unlock(&o->mu);
    return got;
}

#ifdef RS_HAVE_SRT
// Non-blocking variant for the multi-caller SRT listener loop.
static size_t queue_try_pop(rs_tsout *o, uint8_t *out, size_t want) {
    pthread_mutex_lock(&o->mu);
    size_t got = (!o->stop && o->q_bytes >= want)
                     ? queue_drain_locked(o, out, want) : 0;
    pthread_mutex_unlock(&o->mu);
    return got;
}
#endif

bool rs_tsout_ready(rs_tsout *o) {
    if (!o) return false;
    pthread_mutex_lock(&o->mu);
    bool ready = o->ready && !o->stop;
    pthread_mutex_unlock(&o->mu);
    return ready;
}

uint64_t rs_tsout_generation(rs_tsout *o) {
    if (!o) return 0;
    pthread_mutex_lock(&o->mu);
    uint64_t gen = o->generation;
    pthread_mutex_unlock(&o->mu);
    return gen;
}

bool rs_tsout_push(rs_tsout *o, const uint8_t *data, size_t len) {
    return queue_push(o, data, len);
}

size_t rs_tsout_queued(rs_tsout *o) {
    if (!o) return 0;
    pthread_mutex_lock(&o->mu);
    size_t n = o->q_bytes;
    pthread_mutex_unlock(&o->mu);
    return n;
}

// ---------------------------------------------------------------------------
// UDP push worker
// ---------------------------------------------------------------------------

static int udp_setopt(rs_sock_t fd, int level, int opt, const void *val, int len) {
#ifdef _WIN32
    return setsockopt(fd, level, opt, (const char *)val, len);
#else
    return setsockopt(fd, level, opt, val, (socklen_t)len);
#endif
}

static int udp_opt_error(char *err, size_t errlen, const char *what) {
#ifdef _WIN32
    snprintf(err, errlen, "%s failed (Winsock error %d)", what, (int)WSAGetLastError());
#else
    snprintf(err, errlen, "%s failed: %s", what, strerror(errno));
#endif
    return -1;
}

// Applies the optional udp:// tuning query parameters: localaddr binds the
// source address before sending, while ttl and iface configure multicast hops
// and the outgoing interface. The same options are harmless on a unicast
// target and let one deployment template serve both unicast and multicast.
static int udp_configure(rs_tsout *o, rs_sock_t fd, const struct addrinfo *res,
                         char *err, size_t errlen) {
    int family = res->ai_family;
    if (o->spec.udp_local[0]) {
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = family;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_flags = AI_NUMERICHOST;
        struct addrinfo *local = NULL;
        int gai = getaddrinfo(o->spec.udp_local, "0", &hints, &local);
        if (gai != 0 || !local) {
            snprintf(err, errlen, "invalid localaddr '%s'", o->spec.udp_local);
            return -1;
        }
        int rc = bind(fd, local->ai_addr, (int)local->ai_addrlen);
        freeaddrinfo(local);
        if (rc != 0) return udp_opt_error(err, errlen, "bind localaddr");
    }
    if (o->spec.udp_ttl > 0) {
        if (family == AF_INET) {
#ifdef _WIN32
            int ttl = o->spec.udp_ttl;
            if (udp_setopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)) != 0)
                return udp_opt_error(err, errlen, "set UDP TTL");
#else
            unsigned char ttl = (unsigned char)o->spec.udp_ttl;
            if (udp_setopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, (int)sizeof(ttl)) != 0)
                return udp_opt_error(err, errlen, "set UDP TTL");
#endif
        } else if (family == AF_INET6) {
            int hops = o->spec.udp_ttl;
            if (udp_setopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &hops, (int)sizeof(hops)) != 0)
                return udp_opt_error(err, errlen, "set UDP multicast hops");
        }
    }
    if (o->spec.udp_iface[0]) {
        if (family == AF_INET) {
#ifndef _WIN32
            struct in_addr iface4;
            if (inet_pton(AF_INET, o->spec.udp_iface, &iface4) == 1) {
                if (udp_setopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &iface4, (int)sizeof(iface4)) != 0)
                    return udp_opt_error(err, errlen, "set UDP multicast interface");
            } else {
#ifdef __linux__
                unsigned int index = if_nametoindex(o->spec.udp_iface);
                if (index == 0) {
                    snprintf(err, errlen, "unknown UDP interface '%s'", o->spec.udp_iface);
                    return -1;
                }
                struct ip_mreqn mreq;
                memset(&mreq, 0, sizeof(mreq));
                mreq.imr_ifindex = (int)index;
                if (udp_setopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &mreq, (int)sizeof(mreq)) != 0)
                    return udp_opt_error(err, errlen, "set UDP multicast interface");
#else
                snprintf(err, errlen, "UDP iface must be an IPv4 address on this platform");
                return -1;
#endif
            }
#else
            struct in_addr iface4;
            if (inet_pton(AF_INET, o->spec.udp_iface, &iface4) != 1) {
                snprintf(err, errlen, "UDP iface must be an IPv4 or IPv6 address on Windows");
                return -1;
            }
            if (udp_setopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &iface4, (int)sizeof(iface4)) != 0)
                return udp_opt_error(err, errlen, "set UDP multicast interface");
#endif
        } else if (family == AF_INET6) {
            unsigned int index = 0;
            int numeric = 0;
            if (parse_uint_range(o->spec.udp_iface, 1, INT_MAX, &numeric) == 0) {
                index = (unsigned int)numeric;
            } else {
#ifndef _WIN32
                index = if_nametoindex(o->spec.udp_iface);
#endif
            }
            if (index == 0) {
                snprintf(err, errlen, "unknown IPv6 UDP interface '%s'", o->spec.udp_iface);
                return -1;
            }
            if (udp_setopt(fd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &index, (int)sizeof(index)) != 0)
                return udp_opt_error(err, errlen, "set IPv6 UDP multicast interface");
        }
    }
    return 0;
}

static long udp_send(rs_sock_t fd, const uint8_t *data, size_t len,
                     const struct sockaddr *addr, rs_socklen_t addrlen) {
#ifdef _WIN32
    int n = sendto(fd, (const char *)data, (int)len, 0, addr, (int)addrlen);
    if (n >= 0) return (long)n;
    if (WSAGetLastError() == WSAEWOULDBLOCK) return 0;
    return -1;
#else
    ssize_t n = sendto(fd, data, len, 0, addr, addrlen);
    if (n >= 0) return (long)n;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    return -1;
#endif
}

static void run_udp(rs_tsout *o) {
    if (!net_init()) {
        log_msg(o, "error", "tsOutputError", "network initialization failed");
        return;
    }
    int backoff = 1;
    unsigned fail_logged = 0;
    while (worker_running(o)) {
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_DGRAM;
        struct addrinfo *res = NULL;
        int gai = getaddrinfo(o->spec.host, o->spec.port, &hints, &res);
        if (gai != 0 || !res) {
            log_msg(o, "error", "tsOutputError", "could not resolve %s:%s",
                    o->spec.host, o->spec.port);
            if (!worker_sleep(o, backoff * 1000)) break;
            if (backoff < 10) backoff *= 2;
            continue;
        }
        rs_sock_t fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
        if (fd == RS_BAD_SOCK) {
            log_msg(o, "error", "tsOutputError", "could not create UDP socket for %s:%s",
                    o->spec.host, o->spec.port);
            freeaddrinfo(res);
            if (!worker_sleep(o, backoff * 1000)) break;
            if (backoff < 10) backoff *= 2;
            continue;
        }
#ifndef _WIN32
        int flags = fcntl(fd, F_GETFL, 0);
        if (flags >= 0) fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#else
        u_long one = 1;
        ioctlsocket(fd, FIONBIO, &one);
#endif
        char opt_err[256];
        if (udp_configure(o, fd, res, opt_err, sizeof(opt_err)) != 0) {
            log_msg(o, "error", "tsOutputError", "%s", opt_err);
            rs_sock_close(fd);
            freeaddrinfo(res);
            if (!worker_sleep(o, backoff * 1000)) break;
            if (backoff < 10) backoff *= 2;
            continue;
        }
        set_ready(o, true);
        log_msg(o, "info", "tsOutputReady", "sending MPEG-TS to udp://%s:%s",
                o->spec.host, o->spec.port);
        uint8_t payload[65536];
        while (worker_running(o)) {
            size_t want = o->spec.payload_size;
            if (want > sizeof(payload)) want = sizeof(payload);
            size_t got = queue_pop(o, payload, want, 200);
            if (!got) {
                // Check for stop between idle waits; queue_pop returns 0 on timeout.
                bool running = worker_running(o);
                if (!running) break;
                continue;
            }
            long n = udp_send(fd, payload, got, res->ai_addr,
                              (rs_socklen_t)res->ai_addrlen);
            if (n < 0) {
                if (fail_logged++ < 3 || (fail_logged % 100) == 0)
                    log_msg(o, "error", "tsOutputError", "UDP send to %s:%s failed",
                            o->spec.host, o->spec.port);
                if (!worker_sleep(o, 20)) break;
            } else if (n == 0) {
                if (!worker_sleep(o, 5)) break;
            }
        }
        set_ready(o, false);
        rs_sock_close(fd);
        freeaddrinfo(res);
        break;
    }
}

#ifndef _WIN32
static int pipe_set_nonblocking(rs_fd fd) {
    int flags = fcntl((int)fd, F_GETFL, 0);
    if (flags < 0) return -1;
    return fcntl((int)fd, F_SETFL, flags | O_NONBLOCK);
}
#endif

static long pipe_write_some(rs_fd fd, const uint8_t *data, size_t len) {
#ifdef _WIN32
    DWORD wrote = 0;
    if (!WriteFile((HANDLE)fd, data, (DWORD)len, &wrote, NULL)) return -1;
    return (long)wrote;
#else
    ssize_t n = write((int)fd, data, len);
    if (n > 0) return (long)n;
    if (n == 0) return 0;
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) return 0;
    return -1;
#endif
}

static void pipe_drain_stderr(rs_tsout *o) {
    if (o->err_fd == RS_FD_INVALID) return;
    char buf[1024];
    for (;;) {
        long n = rs_fd_read_nonblocking(o->err_fd, buf, sizeof(buf));
        if (n <= 0) break;
        for (long i = 0; i < n; i++) {
            char ch = buf[i];
            if (ch == '\n' || ch == '\r') {
                o->pipe_line[o->pipe_line_len] = '\0';
                if (o->pipe_line_len) {
                    bool bad = strstr(o->pipe_line, "error") || strstr(o->pipe_line, "Error") ||
                               strstr(o->pipe_line, "failed") || strstr(o->pipe_line, "Failed") ||
                               strstr(o->pipe_line, "Invalid") || strstr(o->pipe_line, "Unable");
                    log_msg(o, bad ? "error" : "info", "tsPipe", "%s", o->pipe_line);
                }
                o->pipe_line_len = 0;
            } else if (o->pipe_line_len + 1 < sizeof(o->pipe_line)) {
                o->pipe_line[o->pipe_line_len++] = ch;
            }
        }
    }
}

static void pipe_close_fds(rs_tsout *o) {
    if (o->pipe_in != RS_FD_INVALID) {
        rs_fd_close(o->pipe_in);
        o->pipe_in = RS_FD_INVALID;
    }
    if (o->err_fd != RS_FD_INVALID) {
        rs_fd_close(o->err_fd);
        o->err_fd = RS_FD_INVALID;
    }
    o->pipe_line_len = 0;
}

static void pipe_reap_child(rs_tsout *o, bool force) {
    pthread_mutex_lock(&o->proc_mu);
    if (rs_proc_valid(&o->proc)) {
        if (force) rs_proc_kill(&o->proc);
        rs_proc_wait(&o->proc, 0, NULL, NULL);
    }
    pthread_mutex_unlock(&o->proc_mu);
}

static int pipe_spawn(rs_tsout *o, char *err, size_t errlen) {
    rs_pipe in_pipe = {RS_FD_INVALID, RS_FD_INVALID};
    rs_pipe err_pipe = {RS_FD_INVALID, RS_FD_INVALID};
    if (rs_pipe_open(&in_pipe) != 0) {
        snprintf(err, errlen, "could not create the pipe program's stdin");
        return -1;
    }
    if (rs_pipe_open(&err_pipe) != 0) {
        rs_fd_close(in_pipe.read_end);
        rs_fd_close(in_pipe.write_end);
        snprintf(err, errlen, "could not create the pipe program's stderr");
        return -1;
    }
#ifndef _WIN32
    // rs_pipe_open leaves the read end non-blocking for the parent's reader.
    // Here the child is the reader, so clear O_NONBLOCK on that open file
    // description before spawn; otherwise its stdin reads report EAGAIN/EOF
    // (the same description is inherited across dup2).
    int rflags = fcntl((int)in_pipe.read_end, F_GETFL, 0);
    if (rflags >= 0) fcntl((int)in_pipe.read_end, F_SETFL, rflags & ~O_NONBLOCK);
    pipe_set_nonblocking(in_pipe.write_end);
#endif
    rs_stdio in_io = rs_stdio_fd(in_pipe.read_end);
    rs_stdio out_io = rs_stdio_null();
    rs_stdio err_io = rs_stdio_fd(err_pipe.write_end);
    int rc;
    pthread_mutex_lock(&o->proc_mu);
    rc = rs_proc_spawn(&o->proc, (const char *const *)o->spec.argv, NULL,
                        &in_io, &out_io, &err_io, err, errlen);
    pthread_mutex_unlock(&o->proc_mu);
    rs_fd_close(in_pipe.read_end);
    rs_fd_close(err_pipe.write_end);
    if (rc != 0) {
        rs_fd_close(in_pipe.write_end);
        rs_fd_close(err_pipe.read_end);
        return -1;
    }
    o->pipe_in = in_pipe.write_end;
    o->err_fd = err_pipe.read_end;
    o->pipe_line_len = 0;
    log_msg(o, "info", "tsPipeStart", "started %s (%lu argument%s)",
            o->spec.argv[0], (unsigned long)(o->spec.argc > 0 ? o->spec.argc - 1 : 0),
            o->spec.argc == 2 ? "" : "s");
    return 0;
}

static void run_pipe(rs_tsout *o) {
    int backoff = 1;
    uint8_t payload[RS_TSOUT_PAYLOAD];
    while (worker_running(o)) {
        char err[256] = {0};
        if (pipe_spawn(o, err, sizeof(err)) != 0) {
            log_msg(o, "error", "tsOutputError", "could not start pipe output: %s",
                    err[0] ? err : "spawn failed");
            if (!worker_sleep(o, backoff * 1000)) break;
            if (backoff < 10) backoff *= 2;
            continue;
        }
        double started = monotonic_seconds();
        set_ready(o, true);
        while (worker_running(o)) {
            pipe_drain_stderr(o);
            int status = 0, sig = 0;
            pthread_mutex_lock(&o->proc_mu);
            int rc = rs_proc_valid(&o->proc) ? rs_proc_try_wait(&o->proc, &status, &sig) : 1;
            pthread_mutex_unlock(&o->proc_mu);
            if (rc == 1) {
                pipe_drain_stderr(o);
                log_msg(o, status || sig ? "error" : "info", "tsPipeExit",
                        "pipe program exited with status %d, signal %d", status, sig);
                break;
            }
            size_t got = queue_pop(o, payload, sizeof(payload), 100);
            pipe_drain_stderr(o);
            if (!got) {
                if (!worker_running(o)) break;
                continue;
            }
            size_t off = 0;
            bool write_failed = false;
            while (off < got && worker_running(o)) {
                long n = pipe_write_some(o->pipe_in, payload + off, got - off);
                if (n > 0) {
                    off += (size_t)n;
                    continue;
                }
                if (n == 0) {
                    pipe_drain_stderr(o);
                    pthread_mutex_lock(&o->proc_mu);
                    bool alive = rs_proc_valid(&o->proc);
                    pthread_mutex_unlock(&o->proc_mu);
                    if (!alive) { write_failed = true; break; }
                    if (!worker_sleep(o, 5)) { write_failed = true; break; }
                    continue;
                }
                log_msg(o, "error", "tsOutputError", "writing MPEG-TS to pipe program failed");
                write_failed = true;
                break;
            }
            if (write_failed) break;
        }
        set_ready(o, false);
        pipe_reap_child(o, true);
        pipe_close_fds(o);
        if (!worker_running(o)) break;
        // A command that ran healthily before exiting gets an immediate restart;
        // a broken one backs off so a typo cannot spawn ten processes a second.
        if (monotonic_seconds() - started >= 10.0) backoff = 1;
        if (!worker_sleep(o, backoff * 1000)) break;
        if (backoff < 10) backoff *= 2;
    }
    pipe_reap_child(o, true);
    pipe_close_fds(o);
}

// ---------------------------------------------------------------------------
// SRT caller and listener
// ---------------------------------------------------------------------------

#ifdef RS_HAVE_SRT
static const char *srt_error_text(void) {
    int err = 0;
    srt_getlasterror(&err);
    const char *text = srt_getlasterror_str();
    if (!text || !text[0] || (!err && !strcmp(text, "Success")))
        return "connection timed out or peer unreachable";
    return text;
}

static bool srt_poll_connected(rs_tsout *o, SRTSOCKET sock, int timeout_ms) {
    for (int waited = 0; waited < timeout_ms; waited += 20) {
        if (!worker_running(o)) return false;
        SRT_SOCKSTATUS st = srt_getsockstate(sock);
        if (st == SRTS_CONNECTED) return true;
        if (st == SRTS_BROKEN || st == SRTS_CLOSING || st == SRTS_CLOSED ||
            st == SRTS_NONEXIST)
            return false;
        if (!worker_sleep(o, 20)) return false;
    }
    return srt_getsockstate(sock) == SRTS_CONNECTED;
}

static int srt_send_all(rs_tsout *o, SRTSOCKET sock, const uint8_t *data, size_t len) {
    size_t off = 0;
    while (off < len) {
        if (!worker_running(o)) return -1;
        int n = srt_sendmsg(sock, (const char *)data + off, (int)(len - off), -1, 0);
        if (n > 0) {
            off += (size_t)n;
            continue;
        }
        int err = srt_getlasterror(NULL);
        if (err == SRT_EASYNCSND || err == SRT_EASYNCFAIL) {
            SRT_SOCKSTATUS st = srt_getsockstate(sock);
            if (st != SRTS_CONNECTED) return -1;
            if (!worker_sleep(o, 5)) return -1;
            continue;
        }
        return -1;
    }
    return 0;
}

static SRTSOCKET srt_open_socket(rs_tsout *o, const struct addrinfo *ai) {
    SRTSOCKET sock = srt_socket(ai->ai_family, SOCK_DGRAM, 0);
    if (sock == SRT_INVALID_SOCK) {
        log_msg(o, "error", "tsOutputError", "could not create SRT socket: %s",
                srt_getlasterror_str());
        return sock;
    }
    bool nosyn = false;
    srt_setsockflag(sock, SRTO_RCVSYN, &nosyn, sizeof(nosyn));
    srt_setsockflag(sock, SRTO_SNDSYN, &nosyn, sizeof(nosyn));
    SRT_TRANSTYPE tt = SRTT_LIVE;
    srt_setsockflag(sock, SRTO_TRANSTYPE, &tt, sizeof(tt));
    if (o->spec.latency_ms > 0)
        srt_setsockflag(sock, SRTO_LATENCY, &o->spec.latency_ms, sizeof(o->spec.latency_ms));
    if (o->spec.conn_timeout_ms > 0)
        srt_setsockflag(sock, SRTO_CONNTIMEO, &o->spec.conn_timeout_ms,
                        sizeof(o->spec.conn_timeout_ms));
    if (o->spec.pbkeylen > 0)
        srt_setsockflag(sock, SRTO_PBKEYLEN, &o->spec.pbkeylen, sizeof(o->spec.pbkeylen));
    if (o->spec.passphrase[0])
        srt_setsockflag(sock, SRTO_PASSPHRASE, o->spec.passphrase,
                        (int)strlen(o->spec.passphrase));
    if (o->spec.streamid[0])
        srt_setsockflag(sock, SRTO_STREAMID, o->spec.streamid,
                        (int)strlen(o->spec.streamid));
    return sock;
}

static void run_srt_caller(rs_tsout *o, const struct addrinfo *ai) {
    int backoff = 1;
    uint8_t payload[RS_TSOUT_PAYLOAD];
    while (worker_running(o)) {
        SRTSOCKET sock = srt_open_socket(o, ai);
        if (sock == SRT_INVALID_SOCK) {
            if (!worker_sleep(o, backoff * 1000)) return;
            if (backoff < 10) backoff *= 2;
            continue;
        }
        int rc = srt_connect(sock, ai->ai_addr, (int)ai->ai_addrlen);
        bool connected = rc == 0 || srt_getsockstate(sock) == SRTS_CONNECTING ||
                         srt_getsockstate(sock) == SRTS_CONNECTED;
        if (connected)
            connected = srt_poll_connected(o, sock, o->spec.conn_timeout_ms > 0
                                                      ? o->spec.conn_timeout_ms : 3000);
        if (!connected) {
            if (worker_running(o))
                log_msg(o, "error", "tsOutputConnect", "SRT connection to %s:%s failed: %s",
                        o->spec.host, o->spec.port, srt_error_text());
            srt_close(sock);
            if (!worker_sleep(o, backoff * 1000)) return;
            if (backoff < 10) backoff *= 2;
            continue;
        }
        backoff = 1;
        set_ready(o, true);
        log_msg(o, "info", "tsOutputReady", "SRT caller connected to %s:%s",
                o->spec.host, o->spec.port);
        while (worker_running(o)) {
            if (srt_getsockstate(sock) != SRTS_CONNECTED) break;
            size_t got = queue_pop(o, payload, sizeof(payload), 200);
            if (!got) continue;
            if (srt_send_all(o, sock, payload, got) != 0) {
                if (worker_running(o))
                    log_msg(o, "error", "tsOutputConnect", "SRT connection lost: %s",
                            srt_error_text());
                break;
            }
        }
        set_ready(o, false);
        srt_close(sock);
        if (!worker_running(o)) return;
        if (!worker_sleep(o, 500)) return;
    }
}

typedef struct {
    SRTSOCKET sock;
    tsout_chunk *head, *tail;
    size_t bytes;
} srt_listener_client;

static void srt_client_clear(srt_listener_client *c) {
    tsout_chunk *chunk = c->head;
    while (chunk) {
        tsout_chunk *next = chunk->next;
        free(chunk);
        chunk = next;
    }
    c->head = c->tail = NULL;
    c->bytes = 0;
}

static void srt_client_close(srt_listener_client *c) {
    if (c->sock != SRT_INVALID_SOCK) srt_close(c->sock);
    c->sock = SRT_INVALID_SOCK;
    srt_client_clear(c);
}

static bool srt_client_queue_push(srt_listener_client *c, const uint8_t *data, size_t len) {
    if (len == 0) return true;
    if (c->bytes + len > RS_TSOUT_CLIENT_QUEUE_MAX) return false;
    tsout_chunk *chunk = (tsout_chunk *)malloc(sizeof(*chunk) + len);
    if (!chunk) return false;
    chunk->next = NULL;
    chunk->len = len;
    chunk->off = 0;
    memcpy(chunk->data, data, len);
    if (c->tail) c->tail->next = chunk;
    else c->head = chunk;
    c->tail = chunk;
    c->bytes += len;
    return true;
}

// Delivers one 1316-byte chunk (or just drains the backlog when data is NULL)
// without blocking the other SRT callers. Returns false when the caller is
// broken or has fallen too far behind and should be dropped.
static bool srt_client_deliver(srt_listener_client *c, const uint8_t *data, size_t len) {
    if (len > 0) {
        if (c->bytes == 0) {
            int n = srt_sendmsg(c->sock, (const char *)data, (int)len, -1, 0);
            if (n == (int)len) return true;
            if (n > 0) {
                if (!srt_client_queue_push(c, data + n, len - (size_t)n)) return false;
            } else {
                int err = srt_getlasterror(NULL);
                if (err != SRT_EASYNCSND && err != SRT_EASYNCFAIL) return false;
                if (srt_getsockstate(c->sock) != SRTS_CONNECTED) return false;
                if (!srt_client_queue_push(c, data, len)) return false;
            }
        } else if (!srt_client_queue_push(c, data, len)) {
            return false;
        }
    }
    while (c->head) {
        tsout_chunk *chunk = c->head;
        size_t avail = chunk->len - chunk->off;
        int n = srt_sendmsg(c->sock, (const char *)chunk->data + chunk->off,
                            (int)avail, -1, 0);
        if (n > 0) {
            chunk->off += (size_t)n;
            c->bytes -= (size_t)n;
            if (chunk->off == chunk->len) {
                c->head = chunk->next;
                if (!c->head) c->tail = NULL;
                free(chunk);
            }
            continue;
        }
        int err = srt_getlasterror(NULL);
        if (err == SRT_EASYNCSND || err == SRT_EASYNCFAIL) {
            if (srt_getsockstate(c->sock) != SRTS_CONNECTED) return false;
            return true;
        }
        return false;
    }
    return true;
}

static void srt_accept_pending(rs_tsout *o, SRTSOCKET listener,
                               srt_listener_client *clients, size_t *count) {
    for (;;) {
        SRTSOCKET sock = srt_accept(listener, NULL, NULL);
        if (sock == SRT_INVALID_SOCK) {
            int err = srt_getlasterror(NULL);
            if (err != SRT_EASYNCRCV && err != SRT_EASYNCFAIL && err != 0 &&
                worker_running(o))
                log_msg(o, "error", "tsOutputError", "SRT accept failed: %s",
                        srt_error_text());
            break;
        }
        if (*count >= RS_TSOUT_MAX_SRT_CLIENTS) {
            log_msg(o, "error", "tsOutputError",
                    "SRT listener is full (%d callers); refusing a new caller",
                    RS_TSOUT_MAX_SRT_CLIENTS);
            srt_close(sock);
            continue;
        }
        bool nosyn = false;
        srt_setsockflag(sock, SRTO_SNDSYN, &nosyn, sizeof(nosyn));
        srt_listener_client *c = &clients[*count];
        memset(c, 0, sizeof(*c));
        c->sock = sock;
        (*count)++;
        if (*count == 1) set_ready(o, true);
        log_msg(o, "info", "tsOutputConnect", "SRT caller connected (%zu active)",
                *count);
    }
}

static void run_srt_listener(rs_tsout *o, const struct addrinfo *ai) {
    uint8_t payload[RS_TSOUT_PAYLOAD];
    while (worker_running(o)) {
        SRTSOCKET listener = srt_open_socket(o, ai);
        if (listener == SRT_INVALID_SOCK) {
            if (!worker_sleep(o, 1000)) return;
            continue;
        }
        int reuse = 1;
        srt_setsockflag(listener, SRTO_REUSEADDR, &reuse, sizeof(reuse));
        if (srt_bind(listener, ai->ai_addr, (int)ai->ai_addrlen) != 0 ||
            srt_listen(listener, 8) != 0) {
            log_msg(o, "error", "tsOutputError", "could not listen for SRT on %s:%s: %s",
                    o->spec.host, o->spec.port, srt_error_text());
            srt_close(listener);
            if (!worker_sleep(o, 1000)) return;
            continue;
        }
        log_msg(o, "info", "tsOutputReady", "listening for SRT on %s:%s",
                o->spec.host, o->spec.port);

        srt_listener_client clients[RS_TSOUT_MAX_SRT_CLIENTS];
        memset(clients, 0, sizeof(clients));
        for (size_t i = 0; i < RS_TSOUT_MAX_SRT_CLIENTS; i++)
            clients[i].sock = SRT_INVALID_SOCK;
        size_t nclients = 0;

        while (worker_running(o)) {
            srt_accept_pending(o, listener, clients, &nclients);
            size_t got = 0;
            if (nclients > 0) got = queue_try_pop(o, payload, sizeof(payload));
            size_t kept = 0, dropped = 0;
            for (size_t i = 0; i < nclients; i++) {
                srt_listener_client *c = &clients[i];
                bool alive = srt_client_deliver(c, got ? payload : NULL, got);
                if (alive) {
                    if (kept != i) {
                        clients[kept] = *c;
                        c->sock = SRT_INVALID_SOCK;
                        c->head = c->tail = NULL;
                        c->bytes = 0;
                    }
                    kept++;
                } else {
                    srt_client_close(c);
                    dropped++;
                }
            }
            nclients = kept;
            if (dropped)
                log_msg(o, "info", "tsOutputConnect",
                        "%zu SRT caller%s disconnected (%zu active)", dropped,
                        dropped == 1 ? "" : "s", nclients);
            if (nclients == 0) {
                set_ready(o, false);
                if (!worker_sleep(o, 20)) break;
            } else if (!got) {
                if (!worker_sleep(o, 5)) break;
            }
        }
        for (size_t i = 0; i < nclients; i++) srt_client_close(&clients[i]);
        set_ready(o, false);
        srt_close(listener);
        return;
    }
}

#endif

static void run_srt(rs_tsout *o) {
#ifdef RS_HAVE_SRT
    if (!srt_init()) {
        log_msg(o, "error", "tsOutputError", "libsrt initialization failed");
        return;
    }
    while (worker_running(o)) {
        struct addrinfo hints;
        memset(&hints, 0, sizeof(hints));
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_DGRAM;
        hints.ai_flags = o->spec.listener ? AI_PASSIVE : 0;
        const char *host = o->spec.host[0] ? o->spec.host : NULL;
        struct addrinfo *res = NULL;
        int gai = getaddrinfo(host, o->spec.port, &hints, &res);
        if (gai != 0 || !res) {
            log_msg(o, "error", "tsOutputError", "could not resolve %s:%s",
                    o->spec.host[0] ? o->spec.host : "*", o->spec.port);
            if (!worker_sleep(o, 1000)) break;
            continue;
        }
        if (o->spec.listener) run_srt_listener(o, res);
        else run_srt_caller(o, res);
        freeaddrinfo(res);
        break;
    }
#else
    (void)o;
#endif
}

// ---------------------------------------------------------------------------
// worker / lifecycle
// ---------------------------------------------------------------------------

static void *tsout_worker(void *arg) {
    rs_tsout *o = (rs_tsout *)arg;
    if (o->spec.kind == TSOUT_UDP) run_udp(o);
    else if (o->spec.kind == TSOUT_SRT) run_srt(o);
    else run_pipe(o);
    pthread_mutex_lock(&o->mu);
    o->ready = false;
    o->worker_finished = true;
    pthread_cond_broadcast(&o->cv);
    pthread_mutex_unlock(&o->mu);
    return NULL;
}

rs_tsout *rs_tsout_create(const char *stream_id, const char *output_mode,
                          const char *output_target, rs_tsout_log_fn log, void *log_ctx,
                          char *err, size_t errlen) {
    char local_err[256];
    if (!err || errlen == 0) {
        err = local_err;
        errlen = sizeof(local_err);
    }
    if (errlen) err[0] = '\0';
    if (!stream_id || !stream_id[0]) stream_id = "?";
    if (!output_mode || !output_target) {
        snprintf(err, errlen, "missing output mode or target");
        return NULL;
    }
    rs_tsout *o = (rs_tsout *)calloc(1, sizeof(*o));
    if (!o) {
        snprintf(err, errlen, "out of memory");
        return NULL;
    }
    pthread_mutex_init(&o->mu, NULL);
    pthread_cond_init(&o->cv, NULL);
    pthread_mutex_init(&o->proc_mu, NULL);
    o->stream_id = rs_strdup(stream_id);
    o->mode_name = rs_strdup(output_mode);
    o->target = rs_strdup(output_target);
    o->log = log;
    o->log_ctx = log_ctx;
    o->pipe_in = RS_FD_INVALID;
    o->err_fd = RS_FD_INVALID;
    if (!o->stream_id || !o->mode_name || !o->target) {
        snprintf(err, errlen, "out of memory");
        rs_tsout_destroy(o);
        return NULL;
    }
    if (spec_parse(output_mode, output_target, &o->spec, err, errlen) != 0) {
        rs_tsout_destroy(o);
        return NULL;
    }
    if (spec_needs_srt(&o->spec) && !rs_tsout_have_srt()) {
        snprintf(err, errlen, "native SRT output needs libsrt support in this build");
        rs_tsout_destroy(o);
        return NULL;
    }
    return o;
}

int rs_tsout_start(rs_tsout *o, char *err, size_t errlen) {
    char local_err[256];
    if (!err || errlen == 0) {
        err = local_err;
        errlen = sizeof(local_err);
    }
    if (errlen) err[0] = '\0';
    if (!o) {
        snprintf(err, errlen, "no output object");
        return -1;
    }
    if (o->thread_started) return 0;
    if (pthread_create(&o->thread, NULL, tsout_worker, o) != 0) {
        snprintf(err, errlen, "could not start the output worker thread");
        return -1;
    }
    o->thread_started = true;
    return 0;
}

void rs_tsout_stop(rs_tsout *o) {
    if (!o) return;
    pthread_mutex_lock(&o->mu);
    o->stop = true;
    pthread_cond_broadcast(&o->cv);
    pthread_mutex_unlock(&o->mu);
    if (o->spec.kind == TSOUT_PIPE) {
        // A write to a pipe whose reader is stuck does not observe the stop
        // flag; killing the child closes the read end and unblocks it.
        pthread_mutex_lock(&o->proc_mu);
        if (rs_proc_valid(&o->proc)) rs_proc_kill(&o->proc);
        pthread_mutex_unlock(&o->proc_mu);
    }
}

bool rs_tsout_finished(rs_tsout *o) {
    if (!o) return true;
    pthread_mutex_lock(&o->mu);
    bool done = o->worker_finished;
    pthread_mutex_unlock(&o->mu);
    return done;
}

void rs_tsout_destroy(rs_tsout *o) {
    if (!o) return;
    rs_tsout_stop(o);
    if (o->thread_started) pthread_join(o->thread, NULL);
    if (o->spec.kind == TSOUT_PIPE) {
        pthread_mutex_lock(&o->proc_mu);
        if (rs_proc_valid(&o->proc)) {
            rs_proc_kill(&o->proc);
            rs_proc_wait(&o->proc, 0, NULL, NULL);
        }
        pthread_mutex_unlock(&o->proc_mu);
        pipe_close_fds(o);
    }
    pthread_mutex_lock(&o->mu);
    queue_clear_locked(o);
    pthread_mutex_unlock(&o->mu);
    spec_dispose(&o->spec);
    rs_free(o->stream_id);
    rs_free(o->mode_name);
    rs_free(o->target);
    pthread_mutex_destroy(&o->proc_mu);
    pthread_mutex_destroy(&o->mu);
    pthread_cond_destroy(&o->cv);
    free(o);
}
