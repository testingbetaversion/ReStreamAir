#ifndef RS_TSOUT_H
#define RS_TSOUT_H

// Native MPEG-TS output fan-out.
//
// The live engine already muxes its selected video and audio renditions into
// one MPEG-TS byte stream for /direct/<id>.ts and /play/<id>/ts.m3u8. This
// module lets the same shared TS stream leave the server as an IPTV feed too:
//
//   * udpSrt       udp://host:port[?options] or srt://host:port push target
//                  (UDP options: pkt_size, ttl, iface/mcast_iface, localaddr)
//   * srtServer    SRT listener (bare port, host:port, or srt://host:port)
//                  that fans the stream out to multiple simultaneous callers
//   * customPipe   argv-style program whose stdin receives the TS bytes
//
// Each output owns one worker thread and a bounded queue, so a slow or
// reconnecting destination never blocks the server's event loop or the other
// viewers of the stream. Bytes are emitted in 1316-byte (7 x 188-byte packet)
// chunks, the usual MPEG-TS/UDP and SRT live payload size. The server only
// feeds the output while it is ready and re-seats it at a keyframe join point
// whenever a destination connects or falls behind.
//
// Two calls are deliberately split: rs_tsout_stop() only asks the worker to
// stop so an event-loop caller can retire an output without waiting on a DNS
// lookup or socket operation; rs_tsout_destroy() joins and frees it once the
// caller observes rs_tsout_finished() or during process shutdown.

#include "rs_common.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct rs_tsout rs_tsout;

// Log sink, called from the output worker thread (or create/start). It must be
// thread-safe. `stream_id` is the id passed to rs_tsout_create.
typedef void (*rs_tsout_log_fn)(void *ctx, const char *stream_id, const char *level,
                                const char *event, const char *message);

// True when native SRT caller/listener support was compiled in (libsrt).
bool rs_tsout_have_srt(void);

// Checks whether `output_mode` / `output_target` can be handled natively.
// Returns 0 when valid and supported, negative with a message in `err` when the
// target is malformed or needs a build without native SRT support.
int rs_tsout_probe(const char *output_mode, const char *output_target,
                   char *err, size_t errlen);

// Creates an output from `output_mode` ("udpSrt", "srtServer", "customPipe")
// and `output_target`. Does not start its worker yet; call rs_tsout_start().
// Returns NULL with a message in `err` on invalid/unsupported settings.
rs_tsout *rs_tsout_create(const char *stream_id, const char *output_mode,
                          const char *output_target, rs_tsout_log_fn log, void *log_ctx,
                          char *err, size_t errlen);

// Starts the worker thread. Returns 0 on success, negative with `err` filled.
int rs_tsout_start(rs_tsout *o, char *err, size_t errlen);

// Signals the worker to stop without joining it. Safe to call from the server's
// event-loop thread. After this, rs_tsout_ready() is false.
void rs_tsout_stop(rs_tsout *o);

// True once the worker thread has exited and the object can be destroyed
// without waiting. Always false for a running UDP stream until stopped.
bool rs_tsout_finished(rs_tsout *o);

// Signals (if needed), joins the worker, and frees the object. Blocks only as
// long as the worker needs to notice the stop flag (or finish a resolver call).
void rs_tsout_destroy(rs_tsout *o);

// True while the destination can accept bytes: UDP socket resolved, SRT caller
// connected, SRT listener has at least one accepted caller, or the pipe program
// is running. A generation counter changes each time the destination becomes
// ready again, so the producer knows to restart at a fresh keyframe join point.
bool rs_tsout_ready(rs_tsout *o);
uint64_t rs_tsout_generation(rs_tsout *o);

// Copies `len` bytes onto the output queue. Returns false when the output is
// not ready, is stopping, or its bounded queue would overflow (the queue is
// cleared in that case so the producer can re-seat at a keyframe). Never
// blocks on the destination. Callers normally pass MPEG-TS bytes starting at a
// PAT/PMT + keyframe join point, in multiples of 188 bytes.
bool rs_tsout_push(rs_tsout *o, const uint8_t *data, size_t len);

// Bytes currently queued but not yet sent. Diagnostics/tests.
size_t rs_tsout_queued(rs_tsout *o);

#ifdef __cplusplus
}
#endif

#endif  // RS_TSOUT_H
