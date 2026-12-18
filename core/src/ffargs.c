#include "rs_ffargs.h"

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <fcntl.h>

#include "rs_internal.h"
#include "rs_proc.h"

#ifdef _WIN32
#include <windows.h>
#include <io.h>
#ifndef F_OK
#define F_OK 0
#endif
#define access_fn _access
#else
#include <unistd.h>
#include <sys/stat.h>
#endif

static bool str_equal(const char *a, const char *b) {
    return a && b && strcmp(a, b) == 0;
}

static const char *or_empty(const char *s) {
    return s ? s : "";
}

static bool is_key_separator(char c) {
    return c == '\n' || c == '\r' || c == '|';
}

char *rs_ffargs_first_clear_key(const char *keys) {
    if (!keys) return NULL;
    size_t len = strlen(keys);
    size_t i = 0;
    while (i < len) {
        while (i < len && is_key_separator(keys[i])) i++;  // the split omits empties
        size_t start = i;
        while (i < len && !is_key_separator(keys[i])) i++;

        const char *line = NULL;
        size_t line_len = rs_trim(keys + start, i - start, false, &line);
        if (line_len == 0) continue;

        // "KID:KEY" splits into two pieces and the key is the second; a bare
        // "KEY" (or a line whose other half is empty) leaves just one piece,
        // which is then the key itself.
        const char *colon = (const char *)memchr(line, ':', line_len);
        const char *candidate = line;
        size_t candidate_len = line_len;
        if (colon) {
            size_t left_len = (size_t)(colon - line);
            size_t right_len = line_len - left_len - 1;
            if (left_len > 0 && right_len > 0) {
                candidate = colon + 1;
                candidate_len = right_len;
            } else if (left_len > 0) {
                candidate_len = left_len;
            } else if (right_len > 0) {
                candidate = colon + 1;
                candidate_len = right_len;
            } else {
                continue;
            }
        }
        char *key = rs_trim_dup(candidate, candidate_len, false);
        if (key && key[0] != '\0') return key;
        free(key);
    }
    return NULL;
}

char *rs_ffargs_header_block(const char *headers) {
    if (!headers) return NULL;
    size_t len = strlen(headers);
    rs_buf out = RS_BUF_INIT;
    bool any = false;
    size_t i = 0;
    while (i < len) {
        while (i < len && (headers[i] == '\n' || headers[i] == '\r')) i++;
        size_t start = i;
        while (i < len && headers[i] != '\n' && headers[i] != '\r') i++;

        const char *line = NULL;
        size_t line_len = rs_trim(headers + start, i - start, false, &line);
        if (line_len == 0) continue;
        if (any) rs_buf_append_str(&out, "\r\n");
        rs_buf_append(&out, line, line_len);
        any = true;
    }
    if (!any) {
        rs_buf_dispose(&out);
        return NULL;
    }
    rs_buf_append_str(&out, "\r\n");
    return rs_buf_take(&out);
}

int rs_ffargs_tokenize(const char *text, char ***tokens, size_t *count) {
    if (!tokens || !count) return -1;
    *tokens = NULL;
    *count = 0;
    if (!text) return 0;

    rs_strv out = RS_STRV_INIT;
    rs_buf current = RS_BUF_INIT;
    size_t current_len = 0;
    char quote = '\0';
    for (const char *p = text; *p; p++) {
        char c = *p;
        if (quote != '\0') {
            if (c == quote) {
                quote = '\0';
            } else {
                rs_buf_append_char(&current, c);
                current_len++;
            }
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == ' ' || c == '\t' || c == '\n') {
            if (current_len > 0) {
                rs_strv_push_owned(&out, rs_buf_take(&current));
                current_len = 0;
            }
        } else {
            rs_buf_append_char(&current, c);
            current_len++;
        }
    }
    if (current_len > 0) {
        rs_strv_push_owned(&out, rs_buf_take(&current));
    } else {
        rs_buf_dispose(&current);
    }

    if (quote != '\0' || out.err) {
        rs_strv_dispose(&out);
        return -1;
    }
    // Program-pipe startup passes this array to the process supervisor as
    // argv. rs_strv reserves the terminator slot but does not initialise it.
    if (out.items) out.items[out.len] = NULL;
    *tokens = out.items;
    *count = out.len;
    return 0;
}

// True when the source is itself an MPEG-TS stream — the only case where
// mapping subtitles into a TS output is safe.
//
// DVB subtitles and teletext exist only in MPEG-TS, and `-c copy` remuxes them
// into another TS output without complaint. Every other subtitle codec a source
// can carry (WebVTT from HLS, TTML/stpp from DASH) has no MPEG-TS mapping at
// all, and asking ffmpeg to copy one into `-f mpegts` does not skip the track —
// it fails the whole process at startup. So the mapping is added only where the
// stream that could be there is one that can travel: a TS-family scheme, or a
// TS file extension over HTTP.
static bool source_is_mpegts(const char *url) {
    if (!url || !url[0]) return false;
    static const char *schemes[] = {"srt://", "udp://", "rtp://", "tcp://"};
    for (size_t i = 0; i < sizeof(schemes) / sizeof(schemes[0]); i++) {
        size_t n = strlen(schemes[i]);
        if (strncmp(url, schemes[i], n) == 0) return true;
    }
    // Compare against the path only: a query string routinely mentions other
    // formats ("?fallback=stream.m3u8") and must not decide this.
    size_t path_len = strcspn(url, "?#");
    static const char *exts[] = {".ts", ".m2ts", ".mts", ".mpegts", ".trp"};
    for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
        size_t n = strlen(exts[i]);
        if (path_len >= n && strncmp(url + path_len - n, exts[i], n) == 0) return true;
    }
    return false;
}

// Appends the query fragment to the source URL, trimming any leading or
// trailing " ?&" the caller left on it.
static char *with_params(const char *url, const char *params) {
    const char *trimmed = NULL;
    size_t len = params ? strlen(params) : 0;
    size_t start = 0;
    while (start < len && (params[start] == ' ' || params[start] == '?' || params[start] == '&')) start++;
    while (len > start && (params[len - 1] == ' ' || params[len - 1] == '?' || params[len - 1] == '&')) len--;
    trimmed = params + start;
    size_t trimmed_len = len - start;

    if (trimmed_len == 0) return rs_strdup(or_empty(url));

    rs_buf buf = RS_BUF_INIT;
    rs_buf_append_str(&buf, or_empty(url));
    rs_buf_append_char(&buf, strchr(or_empty(url), '?') ? '&' : '?');
    rs_buf_append(&buf, trimmed, trimmed_len);
    return rs_buf_take(&buf);
}

static const char *representation_type(const rs_ffargs_inputs *in, const char *id) {
    for (size_t i = 0; i < in->rep_type_count; i++) {
        if (str_equal(in->rep_type_ids[i], id)) return in->rep_type_values[i];
    }
    return NULL;
}

static void append_hls_output(rs_strv *args, const rs_ffargs_inputs *in, bool multi, size_t variants, size_t audio_count, bool buffered_multi) {
    // The TS modes emit MPEG-TS segments; the fmp4 mode and the generic
    // resident default emit CMAF/fMP4.
    bool use_ts = str_equal(in->input_mode, "ffmpegTsHls") || str_equal(in->input_mode, "ffmpegMultiTsHls") || str_equal(in->input_mode, "hlsBuffered");
    const char *ext = use_ts ? "ts" : "m4s";
    const char *dir = or_empty(in->temp_dir);

    rs_strv_push(args, "-f");
    rs_strv_push(args, "hls");
    rs_strv_push(args, "-hls_time");
    rs_strv_pushf(args, "%d", in->segment_seconds);
    rs_strv_push(args, "-hls_list_size");
    rs_strv_pushf(args, "%d", in->playlist_segments);
    rs_strv_push(args, "-hls_delete_threshold");
    rs_strv_push(args, "1");
    rs_strv_push(args, "-hls_flags");
    rs_strv_push(args, "delete_segments+independent_segments+program_date_time+temp_file");
    rs_strv_push(args, "-hls_segment_type");
    rs_strv_push(args, use_ts ? "mpegts" : "fmp4");
    if (!use_ts) {
        rs_strv_push(args, "-hls_fmp4_init_filename");
        rs_strv_push(args, multi && variants > 1 ? "%v/init.mp4" : "init.mp4");
        // MPEG-TS sources carry AAC as ADTS; muxing that into fMP4 with -c copy
        // fails unless the headers are stripped to ASC. A no-op when the source
        // audio is already fMP4/CMAF.
        rs_strv_push(args, "-bsf:a");
        rs_strv_push(args, "aac_adtstoasc");
    }

    if (buffered_multi || (multi && variants > 1)) {
        rs_strv_push(args, "-hls_segment_filename");
        rs_strv_pushf(args, "%s/%%v/seg_%%05d.%s", dir, ext);
        rs_strv_push(args, "-master_pl_name");
        rs_strv_push(args, "master.m3u8");

        rs_buf map = RS_BUF_INIT;
        if (buffered_multi) {
            for (size_t i = 0; i < audio_count; i++) {
                if (map.len) rs_buf_append_char(&map, ' ');
                rs_buf_appendf(&map, "a:%zu,agroup:audio,name:audio_%zu%s", i, i,
                               i == 0 ? ",default:yes" : "");
            }
            for (size_t i = 0; i < variants; i++) {
                if (map.len) rs_buf_append_char(&map, ' ');
                rs_buf_appendf(&map, "v:%zu,name:video_%zu%s", i, i,
                               audio_count ? ",agroup:audio" : "");
            }
        } else for (size_t i = 0; i < variants; i++) {
            if (i > 0) rs_buf_append_char(&map, ' ');
            rs_buf_appendf(&map, "v:%zu,a:0", i);
        }
        rs_strv_push(args, "-var_stream_map");
        rs_strv_push_owned(args, rs_buf_take(&map));
        rs_strv_pushf(args, "%s/%%v/live.m3u8", dir);
    } else {
        rs_strv_push(args, "-hls_segment_filename");
        rs_strv_pushf(args, "%s/seg_%%05d.%s", dir, ext);
        rs_strv_push(args, or_empty(in->output_playlist));
    }
}

int rs_ffargs_build(const rs_ffargs_inputs *in, rs_ffargs_command *out) {
    if (!in || !out) return -1;
    memset(out, 0, sizeof(*out));

    rs_strv args = RS_STRV_INIT;
    rs_strv_push(&args, "-hide_banner");
    rs_strv_push(&args, "-loglevel");
    rs_strv_push(&args, "warning");
    rs_strv_push(&args, "-nostdin");
    rs_strv_push(&args, "-y");
    if (in->report_progress) {
        rs_strv_push(&args, "-progress");
        rs_strv_push(&args, "pipe:2");
        rs_strv_push(&args, "-nostats");
    }

    // Input options, which must precede -i.
    const char *source = or_empty(in->source_url);
    bool pipe_input = str_equal(in->input_mode, "pipe");
    if (!pipe_input && strncmp(source, "http", 4) == 0) {
        // Survive routine live-edge network blips instead of exiting.
        if (!in->no_reconnect) {
            rs_strv_push(&args, "-reconnect");
            rs_strv_push(&args, "1");
            rs_strv_push(&args, "-reconnect_streamed");
            rs_strv_push(&args, "1");
            if (!in->no_network_error_reconnect) {
                rs_strv_push(&args, "-reconnect_on_network_error");
                rs_strv_push(&args, "1");
            }
            rs_strv_push(&args, "-reconnect_delay_max");
            rs_strv_push(&args, "2");
        }
        // Microseconds; guards a wedged socket at the live edge.
        rs_strv_push(&args, "-rw_timeout");
        rs_strv_pushf(&args, "%lld", (long long)(in->http_timeout_seconds > 0 ? in->http_timeout_seconds : 15) * 1000000);
    }
    char *block = pipe_input ? NULL : rs_ffargs_header_block(in->headers);
    if (block) {
        rs_strv_push(&args, "-headers");
        rs_strv_push_owned(&args, block);
    }
    // Clearkey: ffmpeg decrypts CENC itself given the content key. DASH uses
    // -cenc_decryption_key; HLS SAMPLE-AES/clearkey uses -decryption_key.
    char *key = pipe_input ? NULL : rs_ffargs_first_clear_key(in->decryption_keys);
    if (key) {
        rs_strv_push(&args, str_equal(in->kind, "m3u8") ? "-decryption_key" : "-cenc_decryption_key");
        rs_strv_push_owned(&args, key);
    }
    rs_strv_push(&args, "-i");
    rs_strv_push_owned(&args, pipe_input ? rs_strdup("pipe:0")
                                        : with_params(source, in->segment_url_params));

    // Mapping and codec: copy only, no transcode.
    bool multi = str_equal(in->input_mode, "ffmpegMultiTsHls");
    size_t video_count = 0;
    size_t audio_count = 0;
    size_t first_video_index = 0;
    size_t first_audio_index = 0;
    bool have_video_index = false, have_audio_index = false;
    for (size_t i = 0; i < in->representation_id_count; i++) {
        const char *type = representation_type(in, in->representation_ids[i]);
        if (str_equal(type, "audio")) {
            size_t source_index = in->representation_input_indices
                ? in->representation_input_indices[i] : audio_count;
            if (!have_audio_index) { first_audio_index = source_index; have_audio_index = true; }
            audio_count++;
        } else {
            size_t source_index = in->representation_input_indices
                ? in->representation_input_indices[i] : video_count;
            if (!have_video_index) { first_video_index = source_index; have_video_index = true; }
            video_count++;
        }
    }

    bool buffered_multi = str_equal(in->input_mode, "hlsBuffered") &&
                           (video_count > 1 || audio_count > 1);
    if (buffered_multi) {
        for (size_t i = 0; i < in->representation_id_count; i++) {
            const char *type = representation_type(in, in->representation_ids[i]);
            rs_strv_push(&args, "-map");
            rs_strv_pushf(&args, "0:%s:%zu", str_equal(type, "audio") ? "a" : "v",
                          in->representation_input_indices ? in->representation_input_indices[i] : 0);
        }
        if (audio_count == 0 && in->muxed_audio) {
            rs_strv_push(&args, "-map"); rs_strv_push(&args, "0:a:0");
            audio_count = 1;
        }
    } else if (multi && video_count > 1) {
        // One HLS variant per selected video, each mapped to a distinct source
        // video stream, all sharing the first audio. The trailing "?" keeps a
        // missing stream non-fatal, and the var_stream_map built in
        // append_hls_output lines up with this ordering.
        size_t legacy_video_index = 0;
        for (size_t i = 0; i < in->representation_id_count; i++) {
            if (str_equal(representation_type(in, in->representation_ids[i]), "audio")) continue;
            size_t source_index = in->representation_input_indices
                ? in->representation_input_indices[i] : legacy_video_index;
            rs_strv_push(&args, "-map");
            rs_strv_pushf(&args, "0:v:%zu?", source_index);
            legacy_video_index++;
        }
        rs_strv_push(&args, "-map");
        rs_strv_pushf(&args, "0:a:%zu?", have_audio_index ? first_audio_index : 0);
    } else {
        rs_strv_push(&args, "-map");
        rs_strv_pushf(&args, "0:v:%zu?", have_video_index ? first_video_index : 0);
        rs_strv_push(&args, "-map");
        rs_strv_pushf(&args, "0:a:%zu?", have_audio_index ? first_audio_index : 0);
    }
    // Carry DVB subtitles and teletext through to a TS output. The "?" keeps a
    // source without any non-fatal, exactly as it does for the audio map above.
    // There is deliberately no equivalent for the HLS output modes: HLS has no
    // container that can hold a bitmap subtitle, so there is nowhere for the
    // track to go and the only way to keep those captions is to burn them into
    // the video, which would mean transcoding a pipeline that is copy-only by
    // design.
    bool ts_output = str_equal(in->output_mode, "srtServer") || str_equal(in->output_mode, "udpSrt");
    if (ts_output && (source_is_mpegts(source) || in->copy_subtitles)) {
        rs_strv_push(&args, "-map");
        rs_strv_push(&args, "0:s?");
    }
    rs_strv_push(&args, "-c");
    rs_strv_push(&args, "copy");

    // Output and delivery.
    const char *target = or_empty(in->output_target);
    if (str_equal(in->output_mode, "srtServer")) {
        // Listen for pulls. output_target is a bare port, or a full srt:// URL.
        rs_strv_push(&args, "-f");
        rs_strv_push(&args, "mpegts");
        if (strstr(target, "://")) {
            rs_strv_push(&args, target);
        } else {
            rs_strv_pushf(&args, "srt://0.0.0.0:%s?mode=listener", target[0] ? target : "9000");
        }
    } else if (str_equal(in->output_mode, "udpSrt")) {
        // Push out. output_target is the full udp:// / srt:// / tcp:// URL.
        rs_strv_push(&args, "-f");
        rs_strv_push(&args, "mpegts");
        rs_strv_push(&args, target);
    } else if (str_equal(in->output_mode, "custom")) {
        // Raw pass-through: the user supplies -map/-f/target themselves.
        char **tokens = NULL;
        size_t token_count = 0;
        if (rs_ffargs_tokenize(target, &tokens, &token_count) != 0) {
            args.err = true;
        } else {
            for (size_t i = 0; i < token_count; i++) rs_strv_push(&args, tokens[i]);
            rs_free_strv(tokens, token_count);
        }
    } else {
        append_hls_output(&args, in, multi, buffered_multi ? video_count : (video_count > 1 ? video_count : 1), audio_count, buffered_multi);
    }

    rs_strv env_keys = RS_STRV_INIT;
    rs_strv env_values = RS_STRV_INIT;
    if (in->proxy && in->proxy[0] != '\0') {
        rs_strv_push(&env_keys, "http_proxy");
        rs_strv_push(&env_values, in->proxy);
        rs_strv_push(&env_keys, "https_proxy");
        rs_strv_push(&env_values, in->proxy);
    }

    if (args.err || !args.items || env_keys.err || env_values.err) {
        rs_strv_dispose(&args);
        rs_strv_dispose(&env_keys);
        rs_strv_dispose(&env_values);
        return -1;
    }

    args.items[args.len] = NULL;  // rs_strv always keeps room for the terminator
    out->argv = args.items;
    out->argc = args.len;
    out->env_keys = env_keys.items;
    out->env_values = env_values.items;
    out->env_count = env_keys.len;
    return 0;
}

void rs_ffargs_command_dispose(rs_ffargs_command *cmd) {
    if (!cmd) return;
    rs_free_strv(cmd->argv, cmd->argc);
    rs_free_strv(cmd->env_keys, cmd->env_count);
    rs_free_strv(cmd->env_values, cmd->env_count);
    memset(cmd, 0, sizeof(*cmd));
}

static bool ffmpeg_is_exec(const char *path) {
#ifdef _WIN32
    return _access(path, F_OK) == 0;
#else
    struct stat st;
    if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && (st.st_mode & S_IXUSR)) return true;
    return false;
#endif
}

static char *check_ffmpeg_bin(const char *dir, const char *name) {
    if (!dir || !name || strlen(dir) == 0) return NULL;
    rs_buf b = RS_BUF_INIT;
    rs_buf_append_str(&b, dir);
#ifdef _WIN32
    if (dir[strlen(dir) - 1] != '\\' && dir[strlen(dir) - 1] != '/') rs_buf_append_char(&b, '\\');
#else
    if (dir[strlen(dir) - 1] != '/') rs_buf_append_char(&b, '/');
#endif
    rs_buf_append_str(&b, name);
    char *path = rs_buf_take(&b);
    if (path && ffmpeg_is_exec(path)) return path;
    rs_free(path);
    return NULL;
}

char *rs_ffmpeg_resolve(void) {
    const char *names[] = {
#ifdef _WIN32
        "ffmpeg.exe", "ffmpeg"
#else
        "ffmpeg"
#endif
    };
    size_t names_cnt = sizeof(names) / sizeof(names[0]);
    char sep =
#ifdef _WIN32
        ';'
#else
        ':'
#endif
    ;
    const char *env_path = getenv("PATH");
    if (env_path) {
        size_t len = strlen(env_path);
        size_t i = 0;
        while (i < len) {
            size_t start = i;
            while (i < len && env_path[i] != sep) i++;
            const char *dir_str = NULL;
            size_t dir_len = rs_trim(env_path + start, i - start, false, &dir_str);
            if (dir_len > 0) {
                char *dir = rs_trim_dup(dir_str, dir_len, false);
                if (dir) {
                    for (size_t j = 0; j < names_cnt; j++) {
                        char *found = check_ffmpeg_bin(dir, names[j]);
                        if (found) { free(dir); return found; }
                    }
                    free(dir);
                }
            }
            if (i < len && env_path[i] == sep) i++;
        }
    }
#ifndef _WIN32
    const char *common_dirs[] = { "/opt/homebrew/bin", "/usr/local/bin", "/usr/bin", "/bin", "/snap/bin" };
    for (size_t i = 0; i < sizeof(common_dirs) / sizeof(common_dirs[0]); i++) {
        for (size_t j = 0; j < names_cnt; j++) {
            char *found = check_ffmpeg_bin(common_dirs[i], names[j]);
            if (found) return found;
        }
    }
#endif
    return NULL;
}

char *rs_ffmpeg_install_plan(void) {
#if defined(__APPLE__)
    return rs_strdup("brew install ffmpeg-full");
#elif defined(__linux__)
    return rs_strdup("apt-get update && apt-get install -y ffmpeg libavcodec-dev libavformat-dev libavfilter-dev libavdevice-dev libavutil-dev libswresample-dev libswscale-dev");
#elif defined(_WIN32)
    // The command to run, not a command the panel runs: unattended package
    // installs on Windows commonly need an elevated prompt and an interactive
    // agreement, so the server only offers the line and the operator runs it.
    // The POST that installs in place stays POSIX-only for that reason.
    return rs_strdup("winget install --id Gyan.FFmpeg -e");
#else
    return NULL;
#endif
}

// --- capability probing ------------------------------------------------------
//
// See rs_ffmpeg_caps in the header for why this exists: an ffmpeg that is
// present but built without libxml2 has no DASH demuxer, and the resulting
// failure looks like a broken stream rather than a missing feature.

// Runs `path arg...` and returns its stdout, or NULL if it could not be run at
// all. rs_proc_run drains stdout while the child runs, so an ffmpeg that writes
// more than a pipe buffer's worth of demuxers cannot deadlock the probe.
static char *ff_capture(const char *path, const char *const *args) {
    size_t argc = 0;
    while (args[argc]) argc++;
    const char **argv = (const char **)calloc(argc + 2, sizeof(char *));
    if (!argv) return NULL;
    argv[0] = path;
    for (size_t i = 0; i < argc; i++) argv[i + 1] = args[i];

    // stderr is discarded: -version and -demuxers answer on stdout, and the
    // banner noise on stderr is not what we are parsing. 20s is generous for a
    // program that prints a list and exits, and stops a wedged binary from
    // holding the request thread that is probing it.
    rs_run_result res;
    int rc = rs_proc_run(argv, NULL, 20.0, true, false, NULL, &res, NULL, 0);
    free((void *)argv);
    if (rc != 0) { rs_run_result_dispose(&res); return NULL; }

    char *out = res.out;
    res.out = NULL;           // handed to the caller
    rs_run_result_dispose(&res);
    return out;
}

int rs_ffmpeg_probe_caps(const char *path, rs_ffmpeg_caps *out) {
    if (!out) return -1;
    memset(out, 0, sizeof(*out));
    char *owned = NULL;
    if (!path || !path[0]) {
        owned = rs_ffmpeg_resolve();
        path = owned;
    }
    if (!path) return -1;

    const char *ver_args[] = {"-hide_banner", "-version", NULL};
    char *ver = ff_capture(path, ver_args);
    if (ver) {
        out->has_libxml2 = strstr(ver, "--enable-libxml2") != NULL;
        // First line is "ffmpeg version N.N ...".
        char *nl = strchr(ver, '\n');
        if (nl) *nl = '\0';
        out->version = rs_strdup(ver);
        free(ver);
    }

    // The demuxer list is the authority on whether a DASH input can be opened at
    // all. Matching on line starts keeps "webm_dash_manifest" from counting.
    const char *dem_args[] = {"-hide_banner", "-demuxers", NULL};
    char *dem = ff_capture(path, dem_args);
    if (dem) {
        for (char *line = dem; line && *line;) {
            char *nl = strchr(line, '\n');
            if (nl) *nl = '\0';
            const char *p = line;
            while (*p == ' ' || *p == '\t' || *p == 'D' || *p == 'E') p++;
            if (strncmp(p, "dash", 4) == 0 && (p[4] == ' ' || p[4] == '\t' || p[4] == '\0'))
                out->has_dash = true;
            if (strncmp(p, "hls", 3) == 0 && (p[3] == ' ' || p[3] == '\t' || p[3] == ',' || p[3] == '\0'))
                out->has_hls = true;
            line = nl ? nl + 1 : NULL;
        }
        free(dem);
    }

    const char *proto_args[] = {"-hide_banner", "-protocols", NULL};
    char *proto = ff_capture(path, proto_args);
    if (proto) {
        for (char *line = proto; line && *line;) {
            char *nl = strchr(line, '\n');
            if (nl) *nl = '\0';
            const char *p = line;
            while (*p == ' ' || *p == '\t') p++;
            if (strcmp(p, "srt") == 0) out->has_srt = true;
            if (strcmp(p, "https") == 0) out->has_https = true;
            line = nl ? nl + 1 : NULL;
        }
        free(proto);
    }

    free(owned);
    return 0;
}

bool rs_ffmpeg_version_at_least(const char *line, int major, int minor) {
    if (!line) return true;
    const char *v = strstr(line, "version ");
    if (!v) return true;
    v += 8;
    if (*v == 'n') v++;  // "n4.4.2" tags from git builds
    if (*v < '0' || *v > '9') return true;  // "N-112345-g…" snapshot
    char *end = NULL;
    long maj = strtol(v, &end, 10);
    if (!end || *end != '.') return true;  // "2024-01-01-git-…" style dates
    long min = strtol(end + 1, NULL, 10);
    if (maj > 1000) return true;  // a year, not a release
    return maj > major || (maj == major && min >= minor);
}

bool rs_ffmpeg_binary_at_least(const char *path, int major, int minor) {
    if (!path || !path[0]) return true;
    const char *ver_args[] = {"-hide_banner", "-version", NULL};
    char *ver = ff_capture(path, ver_args);
    if (!ver) return true;
    char *nl = strchr(ver, '\n');
    if (nl) *nl = '\0';
    bool ok = rs_ffmpeg_version_at_least(ver, major, minor);
    free(ver);
    return ok;
}

void rs_ffmpeg_caps_dispose(rs_ffmpeg_caps *caps) {
    if (!caps) return;
    rs_free(caps->version);
    memset(caps, 0, sizeof(*caps));
}
