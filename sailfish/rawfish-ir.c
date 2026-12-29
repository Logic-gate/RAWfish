/*
 * rawfish-ir.c -- Sailfish side of indraw (glibc program, built with the Sailfish SDK).
 *
 * Loads the Android-side library librawfish-ir.so through libhybris and drives it:
 * camera listing and capabilities, the device profile files, and a session
 * ("run" / "stream") that keeps the camera open and executes one command per
 * line of stdin (photos, stacks, live viewfinder settings). The complete
 * reference -- every command, option, range and exit code, with examples -- is
 * docs/ENGINE.md; `indraw` with no argument prints a summary.
 *
 * Every result is ONE line of JSON on stdout; diagnostics go to stderr.
 * --log FILE appends a timestamped copy of the command line, every stdin
 * command ("> ...") and every JSON result to FILE, ready to be shared.
 */

#define _DEFAULT_SOURCE  /* getline(), strtok_r() */

#include <dlfcn.h>   /* dlopen/dlsym: load libhybris            */
#include <stdint.h>  /* int64_t exposure times                  */
#include <stdio.h>   /* printf, getline, fopen                  */
#include <dirent.h>  /* the shipped device profiles directory   */
#include <ctype.h>   /* tolower: matching model names           */
#include <stdlib.h>  /* atoi, free, getenv                      */
#include <string.h>  /* strcmp, strncmp, strtok_r               */
#include <errno.h>   /* errno for mkdir_p                       */
#include <time.h>    /* time, localtime_r, strftime            */
#include <sys/stat.h> /* mkdir, for the device-profiles directory */
#include <sys/types.h>
#include <unistd.h>   /* access, unlink                          */
#include <signal.h>   /* sigaction: SIGUSR1 aborts a stack       */
#include <poll.h>     /* poll: notice the app's stdin closing    */
#include <math.h>     /* fabsf: comparing calibration distances  */
#include <pthread.h>  /* the stdin hang-up watcher thread         */
#include "../rawfish-ir-version.h"   /* IR_VERSION, shared with the library  */
#include "controller.h"
#include "yuvjpeg.h"
#include "yuvproc.h"
#include "lensfix.h"   /* the lens distortion correction of the photos */
#include "adjust.h"    /* haze removal, contrast, vibrance, saturation (patch 0671) */
#include "rolapoid_photo.h"  /* the photo as an old instant one, in its card (patch 0695) */
#include "../android/dngread.h"    /* the values a photo's description says   */
#include "../android/devfinish.h"  /* Develop's look; its local contrast and sharpness */
#include "devvalues.h" /* the values of Develop's Saves: their mean, a photo's last ones */
#include "dngpair.h"   /* the DNG saved with a JPG takes its name and description */
#include "looks.h"     /* the filters' effects in one pass: bleach bypass, vignette, ... */
#include "colourfix.h" /* the colour shading fix of our JPG (the device profile's jpg_colour_fix) */
#include "../android/exifwrite.h"  /* the Exif of our JPG                   */
#include <limits.h>   /* LLONG_MIN: a profile key absent         */

#define OUT_SIZE 32768 /* room for any JSON report (caps lists per-size timings) */

/* Exit codes: which layer broke. */
enum {
    EXIT_USAGE = 2,       /* bad command line                          */
    EXIT_HYBRIS = 10,     /* libhybris or android_dlopen unavailable   */
    EXIT_BRIDGE = 12,     /* librawfish-ir.so not loaded / symbol missing */
    EXIT_DROIDMEDIA = 14, /* binder thread pool could not be started   */
    EXIT_FAILED = 20,     /* the bridge reported an error              */
};

/* Signatures of what we look up by name. */
typedef void *(*android_dlopen_fn)(const char *name, int flags);
typedef void *(*android_dlsym_fn)(void *handle, const char *name);
typedef const char *(*indraw_version_fn)(void);
typedef int (*indraw_caps_fn)(const char *id, char *out, size_t n);
typedef int (*indraw_cameras_fn)(char *out, size_t n);
typedef int (*indraw_open_fn)(const char *id, int jw, int jh, int pw, int ph, int rw, int rh,
                          char *out, size_t n);
typedef int (*indraw_raw_fn)(const char *path, const char *datetime, int focus_mode,
                         float focus_diopters, int ae_precapture, int64_t exposure_ns,
                         int iso, int variant, int timeout_ms, char *out, size_t n);
typedef int (*indraw_stack_fn)(const char *path, const char *datetime, int64_t film_ns,
                           int64_t sub_ns, int iso, char *out, size_t n);
typedef int (*indraw_noiseprofile_fn)(const char *path, int64_t sub_ns, char *out, size_t n);
typedef int (*indraw_hdr_fn)(const char *path, const char *datetime, int64_t exposure_ns, int iso,
                             char *out, size_t n);
typedef int (*indraw_set_override_fn)(int64_t observed_shutter_max_ns, int64_t min_frame_ns,
                                      char *out, size_t n);
typedef int (*indraw_set_aids_override_fn)(int64_t peak_edge, int64_t zebra_jpeg, int64_t zebra_raw,
                                           int64_t peak_width, char *out, size_t n);
typedef int (*indraw_set_af_wait_fn)(int ms, char *out, size_t n);
typedef void (*indraw_request_abort_fn)(void);
typedef float (*indraw_lens_position_fn)(void);
typedef int (*indraw_burst_fn)(const char *const *paths, int n, int quality, int nr, int edge,
                               int64_t exposure_ns, int iso, int timeout_ms, char *out, size_t n_out);
typedef int (*indraw_flash_fn)(int mode, char *out, size_t n);
typedef int (*indraw_ae_lock_fn)(int on, char *out, size_t n);
typedef int (*indraw_loupe_fn)(float factor, float cx, float cy, char *out, size_t n);
typedef int (*indraw_vendor_set_fn)(uint32_t tag, int type, double value, int on, char *out, size_t n);
typedef int (*indraw_vendor_report_fn)(char *out, size_t n);
typedef int (*indraw_shading_load_fn)(const char *user_dir, const char *sys_dir, int mode, char *out, size_t n);
typedef int (*indraw_shading_params_fn)(double balance, double strength, double max_gain, char *out, size_t n);
typedef int (*indraw_shading_calibrate_fn)(const char *dir, int full, double cct, const float *lens, int nlens, int shots, char *out, size_t n);
static indraw_shading_params_fn g_shading_params;   /* for the "shading" command */
static void *g_bridge_for_vendor;            /* the loaded library, for apply_vendor_requests */
typedef int (*indraw_orient_fn)(int degrees, char *out, size_t n);
typedef int (*indraw_view_window_fn)(double x, double y, double w, double h, char *out, size_t n);
typedef int (*indraw_wb_pick_fn)(char *out, size_t n);
typedef int (*indraw_wb_fixed_fn)(const float *gains, char *out, size_t n);
typedef int (*indraw_emit_fn)(const char *line);
typedef int (*indraw_set_event_fd_fn)(int fd);
typedef int (*indraw_set_state_events_fn)(int on);
typedef int (*indraw_tap_fn)(float nx, float ny, int do_ae, int do_af, char *out, size_t n);
typedef int (*indraw_wb_fn)(int mode, char *out, size_t n);
typedef int (*indraw_scene_fn)(int mode, char *out, size_t n);
typedef int (*indraw_wb_manual_fn)(int shift, int tint, char *out, size_t n);
typedef int (*indraw_focus_fn)(int mode, float diopters, char *out, size_t n);
typedef int (*indraw_focus_opt_fn)(int mode, float diopters, int wait, char *out, size_t n);
typedef int (*indraw_preview_frame_fn)(const char *path, char *out, size_t n);
typedef int (*indraw_preview_settings_fn)(int nr, int edge, char *out, size_t n);
typedef int (*indraw_stream_start_fn)(int fd, char *out, size_t n);
typedef int (*indraw_preview_exposure_fn)(int64_t exposure_ns, int iso, char *out, size_t n);
typedef int (*indraw_ev_fn)(int steps, char *out, size_t n);
typedef int (*indraw_meter_fn)(int on, int interval_ms, char *out, size_t n);
typedef int (*indraw_zoom_fn)(float factor, char *out, size_t n);
typedef int (*indraw_set_focus_cal_fn)(const float *real_d, const float *hal_d, int n,
                                       char *out, size_t n2);

/* Capture variants, same values as IR_V_* on the Android side. */
#define V_PAUSE 1        /* preview=pause : stop the preview during the capture */
#define V_FPS_LOW 2      /* fps=low       : lowest AE target FPS range          */
#define V_CONTROL_OFF 4  /* control=off   : CONTROL_MODE OFF                    */
typedef int (*indraw_jpeg_fn)(const char *path, int quality, int nr, int edge,
                          int focus_mode, float focus_diopters, int ae_precapture,
                          int64_t exposure_ns, int iso, int variant, int timeout_ms,
                          char *out, size_t n);
typedef int (*indraw_close_fn)(char *out, size_t n);

static android_dlopen_fn a_dlopen; /* libhybris' dlopen for Android libraries */
static android_dlsym_fn a_dlsym;   /* libhybris' dlsym                         */
static FILE *g_log;                /* --log file, or NULL                       */

/* "HH:MM:SS.mmm" now. Milliseconds since 0.47.70: a command and its reply
 * in the same second said nothing about a 0.5 s capture against a 2 s one. */
static void log_stamp(char stamp[16])
{
    char hms[12];
    struct timespec ts;
    struct tm tm;
    clock_gettime(CLOCK_REALTIME, &ts);
    localtime_r(&ts.tv_sec, &tm);
    strftime(hms, sizeof hms, "%H:%M:%S", &tm);
    snprintf(stamp, 16, "%.8s.%03d", hms, (int)(ts.tv_nsec / 1000000L) % 1000);   /* "HH:MM:SS.mmm", 12 chars */
}

/* The end's watchdog (see the end of the stream mode): the close of the
 * camera did not return in time -- the process exits anyway, with a line in
 * the log written by write() alone (async-signal-safe). A process left
 * hanging there kept the app from starting again: the launcher took the
 * app as still running, its sandbox not empty (log of 14 Nov, 15:32). The
 * camera is released by the system with the process. */
#define CLOSE_WATCHDOG_S 5
static void close_watchdog(int sig)
{
    static const char msg[] = "# the camera's close did not return in 5 s: the engine exits anyway (the system releases the camera)\n";
    (void)sig;
    if (g_log) { ssize_t r = write(fileno(g_log), msg, sizeof msg - 1); (void)r; }
    _exit(EXIT_FAILED);
}

/* Appends "<stamp> <prefix><text>" to the log (no-op without --log). */
static void log_line_at(const char *stamp, const char *prefix, const char *text)
{
    if (!g_log) return;
    fprintf(g_log, "%s %s%s\n", stamp, prefix, text);
    fflush(g_log);                              /* survive a crash          */
}
static void log_line(const char *prefix, const char *text)
{
    char stamp[16];
    if (!g_log) return;
    log_stamp(stamp);
    log_line_at(stamp, prefix, text);
}

/* ---- What the log keeps (0376, the user's choice: "only what really
 * helps when a user has a problem") ----
 *
 * The normal log keeps: each session's start (the command line, version,
 * device, streams, shading, the caps), the settings sent at the start as
 * commands only (their "ok" replies are not written), every photo (the
 * press, the capture line, the report), every error preceded by the
 * command that caused it, the "#" diagnostics, and the end.
 *
 * The detailed log (Settings > "Detailed log", which sends "checks on")
 * keeps everything, as before 0376: the gestures (loupe, pan, view window,
 * zoom), the wheels and the exposure modes, the focus taps and the sun with
 * their replies, the orientation, aestate, the controller's engine lines,
 * every reply, and the camera's request templates (logged at the start,
 * held until "checks on" says the log is detailed).
 *
 * Each command is classed when it arrives (log_command); its replies (emit)
 * follow its class. The class is per thread: the main loop's commands and
 * the controller's (its reader thread) do not mix their replies. */
enum { LOG_FULL = 0, LOG_CMD, LOG_NONE };       /* command + replies / command / neither (errors aside) */
static int g_log_detail;                         /* "checks on": everything is written */
static __thread int t_log_class;                 /* the current command's class (LOG_FULL outside one) */
static __thread char t_pending[16 + 4 + 256];    /* a command not written yet: stamp, prefix, text */
static __thread int t_pending_on;
static char *g_templates;                        /* the start's "# templates", until "checks on" */

static int log_detailed(void) { return __atomic_load_n(&g_log_detail, __ATOMIC_RELAXED); }

/* The commands of the normal log, by first word. "c> " lines are the
 * controller's: only its capture lines are kept. */
static int log_class(const char *prefix, const char *line)
{
    static const char *const capture[] = { "jpeg", "raw", "stack", "burst", "yuv", "hdr", "hdrpreview", "noiseprofile", NULL };
    static const char *const chatty[] = { "xp", "fc", "vw", "exposure", "ev", "meter", "tap", "focus",
                                          "zoom", "loupe", "viewwin", "orient", "aestate", "aelock",
                                          "afwait", "preview-frame", NULL };
    char w[24] = "";
    int i;
    if (log_detailed()) return LOG_FULL;
    if (sscanf(line, "%23s", w) != 1) return LOG_NONE;                            /* an empty line */
    for (i = 0; capture[i]; ++i) if (!strcmp(w, capture[i])) return LOG_FULL;      /* a photo and its report */
    if (!strcmp(prefix, "c> ")) return LOG_NONE;                                   /* the controller's other lines */
    if (w[0] == '#' || !strcmp(w, "sh") || !strcmp(w, "quit") || !strcmp(w, "calib")) return LOG_FULL;
    if (!strcmp(w, "wb") && (strstr(line, " pick") || strstr(line, " fixed"))) return LOG_FULL;  /* a white measured */
    if (!strcmp(w, "shading") && strstr(line, " calibrate")) return LOG_FULL;
    for (i = 0; chatty[i]; ++i) if (!strcmp(w, chatty[i])) return LOG_NONE;
    return LOG_CMD;                                                                /* a setting: the command only */
}

/* A command arrives: written now, or held to be written only if it fails. */
static void log_command(const char *prefix, const char *line)
{
    char stamp[16];
    if (!g_log) return;
    log_stamp(stamp);
    t_log_class = log_class(prefix, line);
    t_pending_on = 0;
    if (t_log_class != LOG_NONE) { log_line_at(stamp, prefix, line); return; }
    snprintf(t_pending, sizeof t_pending, "%s %s%s", stamp, prefix, line);
    t_pending_on = 1;
}

/* A reply: written as its command's class says; an error always, with its
 * command if that was held. */
static void log_reply(const char *json)
{
    if (!g_log) return;
    if (t_log_class == LOG_FULL || log_detailed()) { log_line("", json); return; }
    if (strncmp(json, "{\"ok\":false", 11)) return;                  /* an "ok": not in the normal log */
    if (t_pending_on) { fprintf(g_log, "%s\n", t_pending); t_pending_on = 0; }
    log_line("", json);
}

/* Prints one JSON result on stdout and copies it to the log. */
static int g_streaming = 0;   /* 1 in stream mode: stdout carries binary frames */

/* The last reply, for shot_failed_event: a photo that failed is said to the
 * interface, with its reason, from what its command answered. */
static char g_last_reply[512];
static void emit(const char *json)
{
    snprintf(g_last_reply, sizeof g_last_reply, "%s", json);
    if (!g_streaming) {                         /* normal: JSON on stdout   */
        puts(json);
        fflush(stdout);                         /* readers see it at once   */
    }
    log_reply(json);                            /* to the log, as its command's class says */
}

/* Tells the interface that a file is on the disk ("written", as the engine does for
 * its own) or has another name ("renamed"): its gallery changes that row alone and
 * does not read the folder again (app/capturelist.h). */
static void file_event(void *bridge, const char *from, const char *path)
{
    indraw_emit_fn em = (indraw_emit_fn)a_dlsym(bridge, "indraw_emit");
    char ev[2500];
    const int k = from ? snprintf(ev, sizeof ev, "renamed from=%s to=%s\n", from, path)
                       : snprintf(ev, sizeof ev, "written kind=jpeg path=%s\n", path);
    if (em && k > 0 && k < (int)sizeof ev) em(ev);
}

/* A photo the interface asked for failed: "shotfailed full=0|1 why=WORDS"
 * to the interface, so that it says so on the screen (a photo silently not
 * saved, a full memory card above all, was seen only in the log). full=1
 * when the storage is full (ENOSPC: "No space left on device"). WORDS: the
 * reply's error, spaces as '_' (the event's fields are split on spaces). */
static void shot_failed_event(void *bridge)
{
    typedef int (*emit_fn)(const char *);
    emit_fn em = (emit_fn)a_dlsym(bridge, "indraw_emit");
    char why[160] = "", ev[220];
    const char *e = strstr(g_last_reply, "\"error\":\"");
    int full = strstr(g_last_reply, "No space left") != NULL || strstr(g_last_reply, "\"status\":28") != NULL;
    size_t k = 0;
    if (!em) return;
    if (e) {
        e += 9;
        while (*e && *e != '"' && k + 1 < sizeof why) { why[k++] = (*e == ' ' || *e == '\t') ? '_' : *e; ++e; }
        why[k] = '\0';
    }
    snprintf(ev, sizeof ev, "shotfailed full=%d why=%s\n", full, why[0] ? why : "unknown");
    em(ev);
}

/* "shotstart" and "shotend" round a shutter press ("sh", all its photos and
 * their files): the app then knows which press the engine's other events are
 * about, and when it is done (one press waits at most). */
static void shot_event(void *bridge, const char *line)
{
    typedef int (*emit_fn)(const char *);
    emit_fn em = (emit_fn)a_dlsym(bridge, "indraw_emit");
    if (em) em(line);
}

/* Resolves the device-profiles directory, honouring the Sailjail sandbox.
 * Order: INDRAW_PROFILE_DIR (a developer's build only, -DIR_DEV_ENV: a
 * distributed binary does not read it), else $XDG_DATA_HOME/com.rawfish/rawfish-ir,
 * else $HOME/.local/share/com.rawfish/rawfish-ir. Sailjail whitelists exactly
 * $HOME/.local/share/<OrganizationName>/<ApplicationName>, i.e.
 * com.rawfish/rawfish-ir, and sets XDG_DATA_HOME inside the sandbox, so reading it
 * (as Qt's QStandardPaths does) is correct both inside and outside the jail.
 * Writes the path into `buf`; returns 0 on success, -1 if it does not fit. */
static int profile_dir(char *buf, size_t n)
{
#ifdef IR_DEV_ENV
    const char *over = getenv("INDRAW_PROFILE_DIR");  /* developer's override   */
#else
    const char *over = NULL;                          /* not in a distributed binary */
#endif
    const char *xdg = getenv("XDG_DATA_HOME");        /* set by Sailjail        */
    const char *home = getenv("HOME");
    int len;
    if (over && over[0])
        len = snprintf(buf, n, "%s", over);
    else if (xdg && xdg[0])
        len = snprintf(buf, n, "%s/com.rawfish/rawfish-ir/device-profiles", xdg);
    else if (home && home[0])
        len = snprintf(buf, n, "%s/.local/share/com.rawfish/rawfish-ir/device-profiles", home);
    else
        return -1;                                    /* no HOME: give up       */
    return (len < 0 || (size_t)len >= n) ? -1 : 0;
}

/* Creates `path` and the parents in it that are missing (like mkdir -p). The
 * profile dir is several levels deep and Sailjail only pre-creates the top two,
 * so the rest must be made. Returns 0 on success or an errno value. */
static int mkdir_p(const char *path)
{
    char tmp[1024];
    size_t i, len = strlen(path);
    if (len >= sizeof tmp) return ENAMETOOLONG;
    snprintf(tmp, sizeof tmp, "%s", path);
    for (i = 1; i < len; ++i)                         /* make each component     */
        if (tmp[i] == '/') {
            tmp[i] = '\0';
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return errno;
            tmp[i] = '/';
        }
    if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return errno; /* the leaf      */
    return 0;
}

static char *ov_source(int which);
static char *ov_cam(char *text, const char *id, char **end);
static char *find_key(char *from, const char *to, const char *kq);
static char *ov_slurp(const char *file);
/* One integer field of camera `id`: the first "<field>": <integer> in its
 * block, the user's override-hal.json first, then the shipped profile (see
 * ov_source). A deliberately tiny reader, not a JSON parser: the files are
 * small and hand-written, and the engine stays JSON-free. Returns the value,
 * or `fallback` if no source has it. */
static long long read_override_i64(const char *id, const char *field, long long fallback)
{
    int which;
    char fkey[80];
    snprintf(fkey, sizeof fkey, "\"%s\"", field);
    for (which = 0; which < 2; ++which) {           /* the user's, then the shipped */
        char *text = ov_source(which), *end = NULL, *cam, *key, *e;
        long long v;
        if (!text) continue;
        cam = ov_cam(text, id, &end);
        if (cam && (key = find_key(cam, end, fkey)) && (key = strchr(key, ':'))) {
            v = strtoll(key + 1, &e, 10);
            if (e != key + 1) return v;
        }
    }
    return fallback;
}

/* The focus_calibration points of camera `id` in one profile text (the
 * shipped profile, override-hal.json, or the assistant's
 * focus-calibration.json: the same shape) into real_d[] / hal_d[]: real
 * focus diopters, and the HAL diopters to send. An entry is {"real_m":
 * <metres> | null, "hal_diopters": <d>}; real_m null or <= 0 means
 * infinity (real diopter 0). Returns the number of points (0: none),
 * sorted by real diopter. */
static int read_focus_calibration_text(char *text, const char *id, float *real_d, float *hal_d, int max)
{
    char *cam, *end = NULL, *arr, *close, *p2;
    int n = 0, i, j;
    if (!text || !(cam = ov_cam(text, id, &end))) return 0;
    if (!(arr = find_key(cam, end, "\"focus_calibration\"")) || !(p2 = strchr(arr, '['))) return 0;
    close = strchr(p2, ']');
    /* Walk the {...} objects in the array, reading real_m and hal_diopters. */
    while (n < max) {
        char *obj = strchr(p2, '{'), *oend = obj ? strchr(obj, '}') : NULL, *rk, *hk;
        if (!obj || !oend || (close && obj > close)) break;
        rk = strstr(obj, "\"real_m\"");
        hk = strstr(obj, "\"hal_diopters\"");
        if (hk && hk < oend) {
            float real = 0.0f, hal;
            char *c = strchr(hk, ':');
            hal = c ? (float)atof(c + 1) : 0.0f;
            if (rk && rk < oend) {                 /* real_m: null or a number     */
                char *rc = strchr(rk, ':');
                while (rc && (*rc == ':' || *rc == ' ')) ++rc;
                if (rc && strncmp(rc, "null", 4) != 0) {
                    float m = (float)atof(rc);
                    real = (m > 0.0f) ? 1.0f / m : 0.0f;
                }
            }
            real_d[n] = real; hal_d[n] = hal; ++n;
        }
        p2 = oend + 1;
    }
    for (i = 1; i < n; ++i)                         /* sorted by real diopter (tiny n) */
        for (j = i; j > 0 && real_d[j] < real_d[j - 1]; --j) {
            float t = real_d[j]; real_d[j] = real_d[j - 1]; real_d[j - 1] = t;
            t = hal_d[j]; hal_d[j] = hal_d[j - 1]; hal_d[j - 1] = t;
        }
    return n;
}
/* The same, from a file (the assistant's focus-calibration.json). */
static int read_focus_calibration_file(const char *file, const char *id, float *real_d, float *hal_d, int max)
{
    char *text = ov_slurp(file);
    int n = read_focus_calibration_text(text, id, real_d, hal_d, max);
    free(text);
    return n;
}

/* Formats a timespec as an EXIF datetime string "YYYY:MM:DD HH:MM:SS". */
static void exif_from_ts(const struct timespec *ts, char *buf, size_t n)
{
    time_t t = ts->tv_sec;
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, n, "%Y:%m:%d %H:%M:%S", &tm);
}

/* True if `name` is a safe filename prefix: non-empty and only letters, digits,
 * '-' and '_'. This refuses '/', spaces and shell/path metacharacters, so a
 * prefix can never escape ~/Pictures/RAWfish-ir/ or make an odd filename. */
/* The NAME that means "no prefix": the files are then named
 * YYYYMMDD_HHMMSS.EXT. A word of its own because the command's NAME
 * cannot be empty, and outside the prefix charset so that no prefix can mean
 * it (the interface sends it when its prefix setting is empty). */
#define NO_PREFIX "+"

/* The prefix a NAME puts in front of the file names: "" for NO_PREFIX. */
static const char *name_prefix(const char *name)
{
    return !strcmp(name, NO_PREFIX) ? "" : name;
}

static int valid_name(const char *name)
{
    const char *p;
    if (!name || !name[0]) return 0;
    if (!strcmp(name, NO_PREFIX)) return 1;
    for (p = name; *p; ++p) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '-' || c == '_'))
            return 0;
    }
    return 1;
}

/* --- Checking override-hal.json ---------------------------------------
 * The file is hand-edited, so it is checked before use and every finding is
 * written to the log (and stderr): a key the engine does not know (a typo
 * such as "peak_egde" was ignored in silence before), a value outside its
 * range (ignored, the default stays), unbalanced braces or quotes (the file
 * is then not trusted at all). Keys starting with "_" are comments or
 * references (the starter's "_hal_..." values) and are never read. */
typedef struct { const char *key; long long lo, hi; } ov_field_t;
static const ov_field_t k_ov_fields[] = {
    { "observed_shutter_max_ns", 1000000LL, 60000000000LL },   /* 1 ms .. 60 s  */
    { "min_frame_ns",            1000000LL, 1000000000LL },    /* 1 ms .. 1 s   */
    { "observed_iso_max",        100, 1000000 },                /* a manual ISO ceiling above the declared one */
    { "observed_exposure_max_ns", 1000000LL, 60000000000LL },   /* a longest exposure above the declared one */
    { "peak_edge",               1, 255 },
    { "peak_width",              1, 6 },
    { "zebra_jpeg",              1, 255 },
    { "zebra_raw",               1, 1000 },
    { "capture_delay_ms",        1, 3000 },                     /* a pause before each capture */
    { "touch_focus_off",         0, 1 },                        /* 1: no focus by touch on this camera */
    { "focus_max_diopters",      1, 100 },                      /* the lens' real closest stop (HAL units), below the declared one */
    { "focus_step_percent",      1, 49 },                       /* manual steps above 1 D as a % of the value */
    { "lens_fix_default",        0, 1 },                        /* the lens fix on by default on this camera (0.3.11-563) */
    { "film_animate",            0, 1 },                        /* 1: the Super 8 film moves in the viewfinder by default (the app; docs/FILTERS.md) */
    { "photo_white_in_camera",   0, 1 },                        /* 1: our JPG's white asked of the camera itself (android/photowhite.h) */
    { "hdr_warmth_less",         0, 50 },                       /* how much less warmth the HDR photo takes than the others (white_send) */
    { "hdr_tint_less",           0, 50 },                       /* and how much less magenta tint */
    { "photo_white_effect",      100, 300 },                    /* how strong that white comes out in the picture, % (colourfix.h, effect=) */
    /* our JPG's processing by default on this camera (jpg_default_csv;
     * luma_nr is jpg_luma_nr's name until 0.3.11-550) */
    { "jpg_merge_frames",        0, 8 },                        /* 0 (by the ISO), 1, 2, 4, 8 */
    { "jpg_frame_noise",         10, 5000 },                    /* this camera's noise, for that (ctl_auto_frames) */
    { "jpg_colour_nr",           0, 5 },
    { "jpg_moire",               0, 4 },
    { "jpg_luma_nr",             0, 3 },
    { "jpg_sharpen",             0, 5 },
    { "luma_nr",                 0, 3 },
    { NULL, 0, 0 }
};
/* Keys allowed anywhere in a camera block besides the fields above. */
static const char *const k_ov_struct[] = { "camera_id", "overrides", "focus_calibration",
                                           "real_m", "hal_diopters", "cameras",
                                           "vendor_request", "tag", "type", "value", "on",
                                           "shading", "still_template", "session_request",
                                           "raw_stream", "jpeg_max", "streams", "fps_max", "hidden",
                                           "camera_order",
                                           /* a shipped device profile's own keys */
                                           "match", "make", "models", "raw", "notch", "shading_file", "distortion_file",
                                           "name", "jpg_colour_fix", NULL };

static void ov_log(const char *msg)
{
    log_line("# ", msg);
    fprintf(stderr, "rawfish-ir-cli: %s\n", msg);
}

/* Two sources of device corrections, read in this order for every key:
 *   0. the user's override-hal.json (device-profiles/ in the app's data),
 *      used unless its structure is broken (check_override);
 *   1. the device profile shipped with indRAW for this phone
 *      (/usr/share/rawfish-ir/device-profiles/, one JSON file per camera
 *      module), matched by make and model,
 *      or by the camera's RAW size when no model matches.
 * A key the user writes replaces the shipped one; a key the user does not
 * write comes from the shipped profile; neither: the built-in default. */
static char g_ov_shipped[1100];      /* the matched shipped profile ("" none) */
static int g_ov_user_ok = 1;         /* the user's file is usable              */
/* The two texts, read once per start: every key read its file again (some
 * twenty reads of each per start). Read on first use, dropped by
 * find_shipped_profile at each start; owned here, never freed by a reader. */
static char *g_ov_text[2];
static int g_ov_read[2];
static char *ov_slurp(const char *file)
{
    char *buf;
    long sz;
    FILE *f;
    if (!file || !file[0] || !(f = fopen(file, "r"))) return NULL;
    fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1 << 20 || !(buf = malloc((size_t)sz + 1))) { fclose(f); return NULL; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return NULL; }
    buf[sz] = '\0';
    fclose(f);
    return buf;
}
static void ov_forget(void)
{
    int i;
    for (i = 0; i < 2; ++i) { free(g_ov_text[i]); g_ov_text[i] = NULL; g_ov_read[i] = 0; }
}
/* The text of source `which` (0 the user's file, 1 the shipped profile),
 * usable or not; NULL if absent. Not to be freed. */
static char *ov_text(int which)
{
    if (!g_ov_read[which]) {
        char dir[1024], file[1100];
        if (which == 1) g_ov_text[1] = ov_slurp(g_ov_shipped);
        else if (profile_dir(dir, sizeof dir) == 0) {
            snprintf(file, sizeof file, "%s/override-hal.json", dir);
            g_ov_text[0] = ov_slurp(file);
        }
        g_ov_read[which] = 1;
    }
    return g_ov_text[which];
}
/* The text of source `which` to read keys from: NULL if absent, and for the
 * user's file when its structure is broken (check_override). Not to be
 * freed. */
static char *ov_source(int which)
{
    if (which == 0 && !g_ov_user_ok) return NULL;
    return ov_text(which);
}
/* The block of camera `id` in a profile text: from its "camera_id" to the
 * next one (or the end). NULL if the camera is not listed. */
static char *ov_cam(char *text, const char *id, char **end)
{
    char *cam = text;
    while (cam && (cam = strstr(cam, "\"camera_id\"")) != NULL) {
        char *q = strchr(cam + 11, '"'), *q2 = q ? strchr(q + 1, '"') : NULL;
        if (q && q2 && (size_t)(q2 - q - 1) == strlen(id) && !strncmp(q + 1, id, strlen(id))) break;
        cam += 11;
    }
    if (cam && end) *end = strstr(cam + 11, "\"camera_id\"");
    return cam;
}
/* A string value "key": "..." in camera `id`'s block, first source that has
 * it; 1 if found. */
static int ov_string(const char *id, const char *key, char *val, size_t n)
{
    int which, found = 0;
    char kq[80];
    snprintf(kq, sizeof kq, "\"%s\"", key);
    for (which = 0; which < 2 && !found; ++which) {
        char *text = ov_source(which), *end = NULL, *cam, *p, *q;
        if (!text) continue;
        cam = ov_cam(text, id, &end);
        if (cam && (p = find_key(cam, end, kq)) && (p = strchr(p + strlen(kq), ':'))
            && (p = strchr(p, '"')) && (q = strchr(p + 1, '"')) && (!end || q < end)) {
            snprintf(val, n, "%.*s", (int)(q - p - 1), p + 1);
            found = 1;
        }
    }
    return found;
}

static int parse_size(const char *s, int *w, int *h);   /* defined with the commands below */

/* "key": true|false in camera `id`'s block (the user's file, then the
 * shipped profile); 1 found. */
static int ov_bool(const char *id, const char *key, int *val)
{
    int which, found = 0;
    char kq[80];
    snprintf(kq, sizeof kq, "\"%s\"", key);
    for (which = 0; which < 2 && !found; ++which) {
        char *text = ov_source(which), *end = NULL, *cam, *p;
        if (!text) continue;
        cam = ov_cam(text, id, &end);
        if (cam && (p = find_key(cam, end, kq)) && (p = strchr(p + strlen(kq), ':'))) {
            for (++p; *p == ' ' || *p == '\t'; ++p) {}
            if (!strncmp(p, "true", 4)) { *val = 1; found = 1; }
            else if (!strncmp(p, "false", 5)) { *val = 0; found = 1; }
        }
    }
    return found;
}

/* An integer "key": N in camera `id`'s block (the user's file, then the
 * shipped profile); 1 found. */
static int ov_int(const char *id, const char *key, int *val)
{
    int which, found = 0;
    char kq[80];
    snprintf(kq, sizeof kq, "\"%s\"", key);
    for (which = 0; which < 2 && !found; ++which) {
        char *text = ov_source(which), *end = NULL, *cam, *p, *e;
        long v;
        if (!text) continue;
        cam = ov_cam(text, id, &end);
        if (cam && (p = find_key(cam, end, kq)) && (p = strchr(p + strlen(kq), ':'))) {
            v = strtol(p + 1, &e, 10);
            if (e != p + 1 && v >= 0 && v <= 1000) { *val = (int)v; found = 1; }
        }
    }
    return found;
}

/* The device profile's "fps_max", applied BEFORE open: the highest AE
 * frame rate asked, for a HAL that picks a binned sensor mode past it (the
 * Xperia 10 III). Logged. */
static void apply_fps_max(void *bridge, const char *id)
{
    typedef int (*fps_fn)(int);
    fps_fn ff = (fps_fn)a_dlsym(bridge, "indraw_set_fps_max");
    int v = 0;
    char msg[160];
    if (!ff || !ov_int(id, "fps_max", &v) || v <= 0) return;
    ff(v);
    snprintf(msg, sizeof msg, "fps_max (device profile) for camera %s: the AE frame rate asked at most %d fps "
             "(the full-size sensor mode; the open's reply gives the range)", id, v);
    log_line("# ", msg);
}

/* Waits, before a session opens, until the camera service lists camera
 * `id` again: at most 10 s, looking every 250 ms. On the Xperia 10 III,
 * closing a session that held the camera's JPEG stream (a bracket, the HAL
 * JPG) takes the camera driver 0.5 to 1.1 s, and for up to 6 s after it the
 * camera service lists no camera at all: the next engine failed at once
 * with "unknown camera id", the app's three restarts went by in those
 * seconds, and the camera stayed on "engine stopped" (log of 24 Nov 2026).
 * The wait ends early when the app writes to us or goes away (stdin readable
 * or closed): it has moved on (another camera, the app closed), and an
 * engine opening a camera behind its back would only be in the way; the
 * open then fails as before. A camera listed at once costs one lookup. */
static void wait_camera_listed(void *bridge, const char *id)
{
    typedef int (*cams_fn)(char *, size_t);
    cams_fn cams = (cams_fn)a_dlsym(bridge, "indraw_cameras");
    char out[512], needle[40], msg[160];
    int waited = 0;
    if (!cams || !id || snprintf(needle, sizeof needle, "\"%s\"", id) >= (int)sizeof needle) return;
    for (;;) {
        struct pollfd pf = { 0, POLLIN, 0 };
        if (cams(out, sizeof out) == 0 && strstr(out, needle)) {
            if (waited) {
                snprintf(msg, sizeof msg, "camera %s listed again after %d ms (the camera service was busy)", id, waited);
                log_line("# ", msg);
            }
            return;
        }
        if (waited == 0) {
            snprintf(msg, sizeof msg, "camera %s not listed by the camera service: waiting for it (at most 10 s)", id);
            log_line("# ", msg);
        }
        if (waited >= 10000) {
            snprintf(msg, sizeof msg, "camera %s still not listed after 10 s", id);
            log_line("# ", msg);
            return;
        }
        if (poll(&pf, 1, 250) != 0) {           /* the app wrote or left: stop waiting */
            log_line("# ", "the app moved on while waiting for the camera: not waiting any more");
            return;
        }
        waited += 250;
    }
}

/* The cameras the app offers and their order, from the device profile:
 * "camera_order": ["2", "0", "3", "1"] at the top level (the ids listed,
 * in that order, then any other) and "hidden": true in a camera's
 * overrides (left out: the Xperia 10 III's logical multi-cameras, which
 * open no session of ours). Only ids the HAL lists count, so one profile
 * serves a phone whose cameras change (the 10 III: 0 and 1, or 0 to 6 with
 * its three back cameras enabled). Neither key: nothing is set, the HAL's
 * list as before. The CLI can still open any camera.
 * How: the HAL's ids are read from indraw_cameras' reply; the hidden ones
 * are marked used; then the order's ids are taken in their order (those the
 * HAL lists and not yet taken), and last every id still not taken, in the
 * HAL's order. The result goes to the engine (indraw_set_camera_list), whose
 * caps line then gives the app that list. */
static void apply_camera_list(void *bridge)
{
    typedef int (*cams_fn)(char *, size_t);
    typedef int (*list_fn)(const char *);
    cams_fn cams = (cams_fn)a_dlsym(bridge, "indraw_cameras");
    list_fn setl = (list_fn)a_dlsym(bridge, "indraw_set_camera_list");
    char out[512], hal[16][16], order[16][16], list[64] = "", msg[200];
    int n_hal = 0, n_ord = 0, used[16] = {0}, i, j, which, any = 0;
    char *p, *e;
    if (!cams || !setl || cams(out, sizeof out) != 0 || !(p = strstr(out, "\"cameras\""))
        || !(p = strchr(p, '[')) || !(e = strchr(p, ']'))) return;
    while (n_hal < 16 && (p = strchr(p, '"')) && p < e) {     /* the HAL's ids */
        char *q = strchr(p + 1, '"');
        if (!q || q > e || q - p - 1 >= (long)sizeof hal[0]) break;
        snprintf(hal[n_hal++], sizeof hal[0], "%.*s", (int)(q - p - 1), p + 1);
        p = q + 1;
    }
    for (which = 0; which < 2 && !n_ord; ++which) {          /* "camera_order", the user's first */
        char *text = ov_source(which), *o, *oe;
        if (!text || !(o = strstr(text, "\"camera_order\"")) || !(o = strchr(o, '[')) || !(oe = strchr(o, ']'))) continue;
        while (n_ord < 16 && (o = strchr(o, '"')) && o < oe) {
            char *q = strchr(o + 1, '"');
            if (!q || q > oe || q - o - 1 >= (long)sizeof order[0]) break;
            snprintf(order[n_ord++], sizeof order[0], "%.*s", (int)(q - o - 1), o + 1);
            o = q + 1;
        }
    }
    any = n_ord > 0;
    for (i = 0; i < n_hal; ++i) {                             /* hidden ones: used already */
        int h = 0;
        if (ov_bool(hal[i], "hidden", &h) && h) { used[i] = 1; any = 1; }
    }
    if (!any) return;
    /* Pass j < n_ord: order[j], if the HAL lists it; the last pass (j ==
     * n_ord): every id not taken yet. */
    for (j = 0; j <= n_ord; ++j)                              /* the order's ids, then the rest */
        for (i = 0; i < n_hal; ++i)
            if (!used[i] && (j == n_ord || !strcmp(hal[i], order[j])) && strlen(list) + strlen(hal[i]) + 2 < sizeof list) {
                snprintf(list + strlen(list), sizeof list - strlen(list), "%s%s", list[0] ? "," : "", hal[i]);
                used[i] = 1;
            }
    if (!list[0] || setl(list) != 0) return;
    snprintf(msg, sizeof msg, "cameras offered (device profile: camera_order / hidden): %s", list);
    log_line("# ", msg);
}

/* The device profile's limits on the streams, applied BEFORE open:
 * "raw_stream": false (no RAW stream) and "jpeg_max": "WxH" (the largest
 * JPEG asked for). For a camera driver that dies with the full combination
 * of streams (the Xperia 10 III seemed to, until 0.3.9-489 found the cause:
 * its binned sensor mode, see "fps_max"). Logged, so a limited phone is
 * never silent. */
static void apply_stream_limits(void *bridge, const char *id, int type_raw)
{
    typedef int (*lim_fn)(int, int, int);
    typedef int (*flag_fn)(int);
    lim_fn lf = (lim_fn)a_dlsym(bridge, "indraw_set_stream_limits");
    flag_fn jsf = (flag_fn)a_dlsym(bridge, "indraw_set_jpeg_stream");
    flag_fn exf = (flag_fn)a_dlsym(bridge, "indraw_set_streams_exclusive");
    char v[32], msg[200];
    int raw_on = 1, jw = 0, jh = 0, excl = 0;
    if (!lf) return;
    ov_bool(id, "raw_stream", &raw_on);
    /* "streams": "exclusive": JPEG or RAW, one session each, by the type asked
     * (type=raw|jpeg on the command line; JPEG without it). For a driver that
     * takes either stream alone but dies with both in one session. (The
     * Xperia 10 III's profile had it until 0.3.9-494; at 30 fps its
     * driver takes every combination.) */
    if (ov_string(id, "streams", v, sizeof v)) {
        if (!strcmp(v, "exclusive")) {
            excl = 1;
            if (exf) exf(1);
            if (type_raw) { if (jsf) jsf(0); }
            else raw_on = 0;
            snprintf(msg, sizeof msg, "streams exclusive (device profile) for camera %s: this session is %s only"
                     " (no YUV stream: JPG is the camera's JPEG)",
                     id, type_raw ? "RAW + viewfinder" : "JPEG + viewfinder");
            log_line("# ", msg);
        } else if (strcmp(v, "both")) {
            snprintf(msg, sizeof msg, "streams: \"%s\" is not \"exclusive\" or \"both\" -- ignored", v);
            ov_log(msg);
        }
    }
    if (ov_string(id, "jpeg_max", v, sizeof v) && !parse_size(v, &jw, &jh)) {
        snprintf(msg, sizeof msg, "jpeg_max: \"%s\" is not WxH -- ignored", v);
        ov_log(msg); jw = jh = 0;
    }
    if (jw < 0) jw = jh = 0;                           /* "max" means no limit */
    if (raw_on && jw == 0) return;
    lf(!raw_on, jw, jh);
    /* An exclusive JPEG session has no RAW stream by design, not as a
     * stopgap: said above already. */
    if (excl && jw == 0) return;
    snprintf(msg, sizeof msg, "streams limited by the device profile for camera %s:%s%s -- a stopgap: please report this phone (docs/DEVICE-PROFILES.md)",
             id, raw_on ? "" : " no RAW stream", jw > 0 ? " JPEG at most" : "");
    if (jw > 0) snprintf(msg + strlen(msg), sizeof msg - strlen(msg), " %dx%d", jw, jh);
    log_line("# ", msg);
}

/* "key" (quoted) in [from, to), skipping an escaped quote (a key named
 * inside a "_comment" string). NULL if absent. */
static char *find_key(char *from, const char *to, const char *kq)
{
    size_t n = strlen(kq);
    char *p = from;
    while ((p = strstr(p, kq)) != NULL && (!to || p < to)) {
        if (p == from || p[-1] != '\\') return p;
        p += n;
    }
    return NULL;
}

/* Case-insensitive equality of two strings. */
static int ieq(const char *a, const char *b)
{
    for (; *a && *b; ++a, ++b) if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
    return *a == *b;
}
/* A quoted string value after "key" within [from, to); 1 if found. */
static int str_in(const char *from, const char *to, const char *key, char *val, size_t n)
{
    char kq[64];
    const char *p, *q;
    snprintf(kq, sizeof kq, "\"%s\"", key);
    if (!(p = find_key((char *)from, to, kq)) || !(p = strchr(p + strlen(kq), ':')) ||
        !(p = strchr(p, '"')) || !(q = strchr(p + 1, '"')) || (to && q >= to)) return 0;
    snprintf(val, n, "%.*s", (int)(q - p - 1), p + 1);
    return 1;
}
/* Finds the device profile shipped for this phone: the files in
 * /usr/share/rawfish-ir/device-profiles/, each with a "match" block
 *   "match": { "make": "Sony", "models": ["Xperia XA2", "H4113", ...],
 *              "raw": [5984, 3392] }
 * A model listed (any case) with the same make wins; else, with the same
 * make, a profile whose "raw" size is this camera's (one camera module, two
 * phones with different model names). Sets g_ov_shipped, and the screen's
 * notch ("notch": true/false at the top level) for the interface. */
static void find_shipped_profile(void *bridge, const char *id)
{
    static const char *const dirpath = "/usr/share/rawfish-ir/device-profiles";
    typedef int (*info_fn)(char *, size_t);
    typedef int (*caps_fn)(const char *, char *, size_t);
    typedef int (*notch_fn)(int);
    info_fn info = (info_fn)a_dlsym(bridge, "indraw_device_info");
    caps_fn caps = (caps_fn)a_dlsym(bridge, "indraw_caps");
    notch_fn setnotch = (notch_fn)a_dlsym(bridge, "indraw_set_screen_notch");
    char buf[4096], make[96] = "", model[96] = "", msg[1600];
    int raw_w = 0, raw_h = 0, pass;
    DIR *d;
    struct dirent *de;
    g_ov_shipped[0] = '\0';
    ov_forget();                             /* a start: both sources read afresh */
    if (!info || info(buf, sizeof buf) != 0) return;
    str_in(buf, NULL, "make", make, sizeof make);
    str_in(buf, NULL, "model", model, sizeof model);
    for (pass = 0; pass < 2 && !g_ov_shipped[0]; ++pass) {
        if (pass == 1) {                     /* by the camera's RAW size, only if needed */
            const char *r;
            if (!caps || caps(id, buf, sizeof buf) != 0 || !(r = strstr(buf, "\"raw16\":[["))) break;
            if (sscanf(r + 10, "%d,%d", &raw_w, &raw_h) != 2) break;
        }
        if (!(d = opendir(dirpath))) return;
        while ((de = readdir(d)) != NULL && !g_ov_shipped[0]) {
            char file[1100], pmake[96] = "", *text, *m, *mend, *list, *lend, *q;
            size_t l = strlen(de->d_name);
            if (l < 6 || strcmp(de->d_name + l - 5, ".json")) continue;
            snprintf(file, sizeof file, "%s/%s", dirpath, de->d_name);
            if (!(text = ov_slurp(file))) continue;
            m = strstr(text, "\"match\"");
            mend = m ? strchr(m, '}') : NULL;
            if (m && mend && str_in(m, mend, "make", pmake, sizeof pmake) && ieq(pmake, make)) {
                if (pass == 0 && (list = strstr(m, "\"models\"")) && list < mend &&
                    (list = strchr(list, '[')) && (lend = strchr(list, ']')) && lend < mend) {
                    for (q = list; (q = strchr(q, '"')) && q < lend; ) {
                        char *q2 = strchr(q + 1, '"'), one[96];
                        if (!q2 || q2 > lend) break;
                        snprintf(one, sizeof one, "%.*s", (int)(q2 - q - 1), q + 1);
                        if (ieq(one, model)) {
                            snprintf(g_ov_shipped, sizeof g_ov_shipped, "%s", file);
                            snprintf(msg, sizeof msg, "%s (model %s %s)", file, make, model);
                            break;
                        }
                        q = q2 + 1;
                    }
                }
                if (pass == 1) {
                    char *r = strstr(m, "\"raw\"");
                    int w = 0, h = 0;
                    if (r && r < mend && (r = strchr(r, '[')) && sscanf(r + 1, "%d , %d", &w, &h) == 2 &&
                        w == raw_w && h == raw_h) {
                        snprintf(g_ov_shipped, sizeof g_ov_shipped, "%s", file);
                        snprintf(msg, sizeof msg, "%s (camera %s: RAW %dx%d, make %s; model %s not listed)",
                                 file, id, raw_w, raw_h, make, model);
                    }
                }
            }
            free(text);
        }
        closedir(d);
    }
    if (g_ov_shipped[0]) {
        char *text = ov_text(1), *n;
        log_line("# device profile: ", msg);
        if (text && setnotch && (n = strstr(text, "\"notch\"")) && (n = strchr(n, ':'))) {
            while (*++n == ' ') {}
            setnotch(!strncmp(n, "true", 4) ? 1 : !strncmp(n, "false", 5) ? 0 : -1);
        }
    } else {
        snprintf(msg, sizeof msg, "none for %s %s (built-in defaults; your override-hal.json if any)", make, model);
        log_line("# device profile: ", msg);
    }
}

/* Checks the file once per open; returns 0 when it must not be used (broken
 * structure), 1 otherwise (findings, if any, are logged). */
static int check_override(const char *id)
{
    char *buf = ov_text(0), *p, msg[300];
    int depth = 0, in_str = 0, problems = 0, found_cam = 0;
    if (!buf) return 1;                             /* no file: defaults, fine     */
    for (p = buf; *p; ++p) {                         /* structure: braces & quotes  */
        if (in_str) { if (*p == '\\' && p[1]) ++p; else if (*p == '"') in_str = 0; continue; }
        if (*p == '"') in_str = 1;
        else if (*p == '{' || *p == '[') ++depth;
        else if (*p == '}' || *p == ']') { if (--depth < 0) break; }
    }
    if (in_str || depth != 0) {
        ov_log("override-hal.json: unbalanced braces or quotes -- the whole file is IGNORED, built-in defaults used");
        return 0;
    }
    /* Every key ("name" followed by ':') must be known, or start with '_'. */
    for (p = buf; (p = strchr(p, '"')) != NULL; ) {
        char *q = strchr(p + 1, '"'), *c;
        size_t l;
        int known = 0, i;
        if (!q) break;
        for (c = q + 1; *c == ' ' || *c == '\t' || *c == '\r' || *c == '\n'; ++c) {}
        l = (size_t)(q - p - 1);
        if (*c == ':' && l > 0 && p[1] != '_') {
            for (i = 0; k_ov_fields[i].key; ++i)
                if (strlen(k_ov_fields[i].key) == l && !strncmp(p + 1, k_ov_fields[i].key, l)) known = 1;
            for (i = 0; k_ov_struct[i]; ++i)
                if (strlen(k_ov_struct[i]) == l && !strncmp(p + 1, k_ov_struct[i], l)) known = 1;
            if (!known) {
                snprintf(msg, sizeof msg, "override-hal.json: unknown key \"%.*s\" ignored (typo? see docs/DEVICE-PROFILES.md)", (int)l, p + 1);
                ov_log(msg);
                problems++;
            }
            if (l == 9 && !strncmp(p + 1, "camera_id", 9)) {      /* our camera listed? */
                char *v1 = strchr(c, '"'), *v2 = v1 ? strchr(v1 + 1, '"') : NULL;
                if (v1 && v2 && (size_t)(v2 - v1 - 1) == strlen(id) && !strncmp(v1 + 1, id, strlen(id))) found_cam = 1;
            }
        }
        p = q + 1;                                    /* next string (key or value)  */
    }
    if (!found_cam) {
        snprintf(msg, sizeof msg, "override-hal.json: no entry for camera %s -- built-in defaults for it", id);
        ov_log(msg);
    } else if (!problems) {
        snprintf(msg, sizeof msg, "override-hal.json: checked, camera %s found, no unknown key", id);
        log_line("# ", msg);
    }
    return 1;
}

/* The device profile's "vendor_request" list for camera `id`, applied one
 * entry at a time: { "tag": "0x80010000", "type": "i32", "value": 0,
 * "on": "preview" } (type: u8 | i32 | float | i64; on: preview | photo |
 * all). Each entry is logged with the engine's answer. The scanner is the
 * same simple one as for the other fields: it finds the camera's block,
 * then the list, then each {...} in it. */
static void apply_vendor_requests(indraw_vendor_set_fn vs, const char *id, char *out)
{
    char *buf, *cam, *lst = NULL, *end = NULL, *p;
    char msg[200];
    int n = 0, which;
    if (!vs) return;
    for (which = 0; which < 2 && !lst; ++which) {    /* the user's list, else the shipped */
        if (!(buf = ov_source(which))) continue;
        cam = ov_cam(buf, id, &end);
        lst = cam ? find_key(cam, end, "\"vendor_request\"") : NULL;
    }
    if (!lst) return;
    p = strchr(lst, '[');
    end = p ? strchr(p, ']') : NULL;
    if (!p || !end) return;
    while ((p = strchr(p, '{')) != NULL && p < end) {
        char *close = strchr(p, '}'), *t, *ty, *va, *on;
        unsigned long tag = 0;
        int type = -1, onv = 0;
        double value = 0;
        if (!close) break;
        /* one entry on its own (the cached text is shared: not cut in place) */
        if (!(p = strndup(p, (size_t)(close - p)))) break;
        if ((t = strstr(p, "\"tag\"")) && (t = strchr(t, ':'))) { while (*++t == ' ' || *t == '"') {} tag = strtoul(t, NULL, 16); }
        if ((ty = strstr(p, "\"type\"")) && (ty = strchr(ty, ':'))) {
            while (*++ty == ' ' || *ty == '"') {}
            type = !strncmp(ty, "u8", 2) ? 0 : !strncmp(ty, "i32", 3) ? 1 : !strncmp(ty, "float", 5) ? 2 : !strncmp(ty, "i64", 3) ? 3 : -1;
        }
        if ((va = strstr(p, "\"value\"")) && (va = strchr(va, ':'))) value = strtod(va + 1, NULL);
        if ((on = strstr(p, "\"on\"")) && (on = strchr(on, ':'))) {
            while (*++on == ' ' || *on == '"') {}
            onv = !strncmp(on, "photo", 5) ? 1 : !strncmp(on, "all", 3) ? 2 : 0;
        }
        free(p);
        if (tag >= 0x80000000UL && type >= 0) {
            vs((uint32_t)tag, type, value, onv, out, OUT_SIZE);
            snprintf(msg, sizeof msg, "vendor_request 0x%08lx: %.150s", tag, out);
            log_line("# ", msg);
            n++;
        } else {
            snprintf(msg, sizeof msg, "vendor_request: entry ignored (tag must be 0x8000xxxx, type u8|i32|float|i64)");
            ov_log(msg);
        }
        p = close + 1;
    }
    if (n) {
        indraw_vendor_report_fn vr = (indraw_vendor_report_fn)a_dlsym(g_bridge_for_vendor, "indraw_vendor_report");
        snprintf(msg, sizeof msg, "vendor_request: %d entr%s applied for camera %s", n, n > 1 ? "ies" : "y", id);
        log_line("# ", msg);
        /* What the HAL reports back for those keys, a moment later: does it
         * apply what we sent? ("absent": the results do not carry the key.) */
        if (vr) {
            usleep(700000);
            vr(out, OUT_SIZE);
            log_line("# vendor_request in the results: ", out);
        }
    }
}

/* The camera block's "shading": "measured" (default: the measured lens-
 * shading calibration when one is found for this phone, else the HAL's
 * map), "hal", or "none". As the engine's mode: 1, 0, 2. */
static int read_override_shading(const char *id)
{
    char v[32];
    if (!ov_string(id, "shading", v, sizeof v)) return 1;
    return !strcmp(v, "hal") ? 0 : !strcmp(v, "none") ? 2 : 1;
}

/* The camera block's "session_request": [ {tag, type, value}, ... ] -- keys
 * the HAL reads at session creation (the probe's session_keys). Same entry
 * syntax as vendor_request, without "on". Passed to the engine before open;
 * the user's list if any, else the shipped profile's. */
static void apply_session_requests(void *bridge, const char *id)
{
    typedef int (*set_fn)(uint32_t, int, double);
    set_fn ss = (set_fn)a_dlsym(bridge, "indraw_set_session_request");
    char *buf, *cam, *lst = NULL, *end = NULL, *p;
    char msg[200];
    int n = 0, which;
    if (!ss) return;
    for (which = 0; which < 2 && !lst; ++which) {
        if (!(buf = ov_source(which))) continue;
        cam = ov_cam(buf, id, &end);
        lst = cam ? find_key(cam, end, "\"session_request\"") : NULL;
    }
    if (!lst) return;
    {   /* the list ends at its ']': the entries of a vendor_request list that
         * follows are not session parameters (the first version read on to
         * the camera block's end and counted them twice) */
        char *lend = strchr(lst, ']');
        if (lend && (!end || lend < end)) end = lend;
    }
    p = lst;
    while ((p = strstr(p, "\"tag\"")) != NULL && (!end || p < end)) {
        char *q = strchr(p, ':'), *e;
        unsigned long tag;
        int type = 1;
        double value = 0;
        char *t, *v;
        if (!q) break;
        tag = strtoul(q + 1, &e, 0);
        if (e == q + 1) { char *qq = strchr(q, '"'); if (!qq) break; tag = strtoul(qq + 1, &e, 0); }
        /* the type's value, after the key and its colon (until 0.3.8 the
         * quotes of the word "type" itself were taken for the value's: every
         * entry went as i32) */
        t = strstr(p, "\"type\"");
        if (t && (!end || t < end) && (t = strchr(t + 6, ':'))) {
            while (*++t == ' ' || *t == '\t' || *t == '"') {}
            if (!strncmp(t, "u8", 2)) type = 0; else if (!strncmp(t, "i32", 3)) type = 1;
            else if (!strncmp(t, "float", 5)) type = 2; else if (!strncmp(t, "i64", 3)) type = 3;
            else if (!strncmp(t, "double", 6)) type = 4;
        }
        v = strstr(p, "\"value\"");
        if (v && (!end || v < end) && (v = strchr(v, ':'))) value = strtod(v + 1, NULL);
        if (ss((uint32_t)tag, type, value) == 0) ++n;
        p = e;
    }
    snprintf(msg, sizeof msg, "%d entr%s for the session (applied at open if the HAL supports session parameters)", n, n == 1 ? "y" : "ies");
    log_line("# session_request: ", msg);
}

/* The camera block's "still_template": "preview" builds the photo and RAW
 * requests from the preview template (a device-profile test, e.g. the XA2);
 * anything else or absent: the still template, as always. */
static int read_override_still_template(const char *id)
{
    char v[32];
    return ov_string(id, "still_template", v, sizeof v) && !strcmp(v, "preview");
}

/* An override field, range-checked: 0 (= not set, default kept) when the
 * value is outside the field's range, with a log line saying so. */
static long long read_override_checked(const char *id, const char *field)
{
    long long v = read_override_i64(id, field, 0);
    int i;
    char msg[200];
    if (v == 0) return 0;
    for (i = 0; k_ov_fields[i].key; ++i)
        if (!strcmp(k_ov_fields[i].key, field) && (v < k_ov_fields[i].lo || v > k_ov_fields[i].hi)) {
            snprintf(msg, sizeof msg, "override-hal.json: %s = %lld is outside %lld..%lld -- ignored, default kept",
                     field, v, k_ov_fields[i].lo, k_ov_fields[i].hi);
            ov_log(msg);
            return 0;
        }
    return v;
}

/* The focus calibration, merged from three sources: the shipped profile's
 * table first (the JP2's measured one), then the user's override-hal.json
 * (unless broken), then the assistant's focus-calibration.json (see
 * cmd_calib). A later source replaces a distance it also has, and adds the
 * others. */
static int read_focus_calibration(const char *id, float *real_d, float *hal_d, int max)
{
    char dir[1024], file[1100];
    float r2[16], h2[16];
    int n, n2, i, j;
    n = read_focus_calibration_text(ov_source(1), id, real_d, hal_d, max);
    {
        int pass;
        for (pass = 0; pass < 2; ++pass) {
            if (pass == 0) n2 = read_focus_calibration_text(ov_source(0), id, r2, h2, 16);
            else if (profile_dir(dir, sizeof dir) != 0) break;
            else {
                snprintf(file, sizeof file, "%s/focus-calibration.json", dir);
                n2 = read_focus_calibration_file(file, id, r2, h2, 16);
            }
            for (i = 0; i < n2; ++i) {
                for (j = 0; j < n; ++j) if (fabsf(real_d[j] - r2[i]) < 1e-4f) { hal_d[j] = h2[i]; break; }
                if (j == n && n < max) { real_d[n] = r2[i]; hal_d[n] = h2[i]; ++n; }
            }
        }
    }
    for (i = 1; i < n; ++i)                        /* keep it sorted               */
        for (j = i; j > 0 && real_d[j] < real_d[j - 1]; --j) {
            float t = real_d[j]; real_d[j] = real_d[j - 1]; real_d[j - 1] = t;
            t = hal_d[j]; hal_d[j] = hal_d[j - 1]; hal_d[j - 1] = t;
        }
    return n;
}

/* Writes the assistant's calibration file for one camera (whole file, one
 * camera per file is enough: the file is ours and tiny). */
static int write_focus_calibration(const char *id, const float *real_d, const float *hal_d, int n)
{
    char dir[1024], file[1100], part[1110];
    FILE *f;
    int i;
    if (profile_dir(dir, sizeof dir) != 0 || mkdir_p(dir) != 0) return -1;
    snprintf(file, sizeof file, "%s/focus-calibration.json", dir);
    snprintf(part, sizeof part, "%s.part", file);
    f = fopen(part, "w");
    if (!f) return -1;
    fprintf(f, "{\n  \"_comment\": \"written by 'rawfish-ir-cli calib': manual focus distance -> the HAL's lens value; merged over override-hal.json\",\n"
               "  \"cameras\": [\n    {\n      \"camera_id\": \"%s\",\n      \"focus_calibration\": [\n", id);
    for (i = 0; i < n; ++i) {
        if (real_d[i] > 0) fprintf(f, "        { \"real_m\": %.3f, \"hal_diopters\": %.3f }%s\n", 1.0 / real_d[i], hal_d[i], i + 1 < n ? "," : "");
        else fprintf(f, "        { \"real_m\": null, \"hal_diopters\": %.3f }%s\n", hal_d[i], i + 1 < n ? "," : "");
    }
    fprintf(f, "      ]\n    }\n  ]\n}\n");
    if (fclose(f) != 0 || rename(part, file) != 0) { unlink(part); return -1; }
    return 0;
}

/* An exposure as people read it: "1/48 s" under a second, "2.5 s" above. */
static void exposure_text(int64_t ns, char *buf, size_t n)
{
    if (ns <= 0) snprintf(buf, n, "?");
    else if (ns >= 1000000000LL) snprintf(buf, n, "%.3g s", ns / 1e9);
    else snprintf(buf, n, "1/%d s", (int)(1e9 / (double)ns + 0.5));
}

/* Output folders: ~/Pictures/RAWfish-ir by default for everything; the app (or
 * the caller) can put JPEGs and DNGs elsewhere with --jpgdir / --dngdir, a
 * "~/" prefix standing for HOME. Nothing else decides where files go. */
static char g_jpgdir[1024], g_dngdir[1024];
static int expand_home(const char *in, char *out, size_t n)
{
    const char *home = getenv("HOME");
    if (!in || !in[0]) return -1;
    if (in[0] == '~' && (in[1] == '/' || in[1] == '\0')) {
        if (!home || !home[0]) return -1;
        return snprintf(out, n, "%s%s", home, in + 1) >= (int)n ? -1 : 0;
    }
    return snprintf(out, n, "%s", in) >= (int)n ? -1 : 0;
}
/* The file names already given out by this process, newest last (a ring):
 * a stem is the name without folder or extension, and `sec`/`nsec` the shot
 * it belongs to. The files of one shot (a JPEG and its DNG, the bracket's
 * three JPEGs named before any is written) are not on the disk yet when the
 * next name is chosen, so the disk alone cannot tell they are taken. */
#define STEM_RING 32
static struct { char stem[192]; long long sec; long nsec; } g_stems[STEM_RING];
static int g_stem_next;
static pthread_mutex_t g_stem_lock = PTHREAD_MUTEX_INITIALIZER;

/* 1 when `stem` belongs to another shot than `ts`: given out by this process
 * for another shot, or on the disk (as a JPEG in the JPEG folder, or a DNG
 * in the DNG folder, whatever the file asked for now: the two files of a
 * shot share their name). Under g_stem_lock. */
static int stem_taken(const char *stem, const char *jdir, const char *ddir, const struct timespec *ts)
{
    char p[1400];
    int k;
    for (k = 0; k < STEM_RING; ++k)
        if (g_stems[k].stem[0] && !strcmp(g_stems[k].stem, stem)
            && (g_stems[k].sec != (long long)ts->tv_sec || g_stems[k].nsec != ts->tv_nsec)) return 1;
    snprintf(p, sizeof p, "%s/%s.jpg", jdir, stem);
    if (access(p, F_OK) == 0) return 1;
    snprintf(p, sizeof p, "%s/%s.dng", ddir, stem);
    if (access(p, F_OK) == 0) return 1;
    return 0;
}

/* Builds an output path: <folder>/<prefix>_<YYYYMMDD>_<HHMMSS>.<ext>, the
 * folder being the DNG one for a DNG (or .raw16) and the JPEG one otherwise
 * (~/Pictures/RAWfish-ir by default, created if missing). The command's NAME
 * becomes <prefix>; NAME "+" (NO_PREFIX) gives <YYYYMMDD>_<HHMMSS>.<ext>.
 * The milliseconds are added (<HHMMSS>_<mmm>) only when that name is already
 * taken by another shot -- a second photo in the same second -- or always
 * with `force_ms` (the files of a series: a burst, a bracket, so that its
 * photos are named alike and sort in order), and a counter after them
 * (_<mmm>-2 ...) in the unlikely case that is taken too. All the files of
 * one shot (the same `ts`) get the same name, whatever their order.
 * Returns 0, or -1 if the path does not fit, the folder cannot be made or
 * HOME is unset. (~/Pictures is not one of the folders Sailjail opens by
 * itself: the app declares the Pictures permission; the CLI tool runs
 * unsandboxed.) */
static int build_output_path_ms(const char *prefix, const char *ext, const struct timespec *ts,
                                int force_ms, char *buf, size_t n)
{
    const char *home = getenv("HOME");
    const int is_dng = !strcmp(ext, "dng") || !strcmp(ext, "raw16");
    char jdir[1024], ddir[1024], base[160], stem[sizeof g_stems[0].stem];
    struct tm tm;
    time_t t = ts->tv_sec;
    int len, ms, k, found = 0;
    const char *pf = name_prefix(prefix);         /* NO_PREFIX: the date first     */
    if (!g_jpgdir[0] || !g_dngdir[0]) {
        if (!home || !home[0]) return -1;
    }
    if (g_jpgdir[0]) snprintf(jdir, sizeof jdir, "%s", g_jpgdir);
    else if (snprintf(jdir, sizeof jdir, "%s/Pictures/RAWfish-ir", home) >= (int)sizeof jdir) return -1;
    if (g_dngdir[0]) snprintf(ddir, sizeof ddir, "%s", g_dngdir);
    else if (snprintf(ddir, sizeof ddir, "%s/Pictures/RAWfish-ir", home) >= (int)sizeof ddir) return -1;
    if (mkdir_p(is_dng ? ddir : jdir) != 0) return -1;   /* ensure the folder exists */
    localtime_r(&t, &tm);                         /* the SAME instant as the EXIF */
    ms = (int)(ts->tv_nsec / 1000000);            /* milliseconds 0..999          */
    len = snprintf(base, sizeof base, "%s%s%04d%02d%02d_%02d%02d%02d", pf, pf[0] ? "_" : "",
                   tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec);
    if (len < 0 || (size_t)len >= sizeof base) return -1;
    pthread_mutex_lock(&g_stem_lock);
    for (k = 0; k < STEM_RING; ++k)               /* this shot named already: the same name */
        if (g_stems[k].stem[0] && g_stems[k].sec == (long long)ts->tv_sec && g_stems[k].nsec == ts->tv_nsec
            && !strncmp(g_stems[k].stem, base, strlen(base))) {
            memcpy(stem, g_stems[k].stem, sizeof stem);   /* same size, NUL-terminated */
            found = 1;
            break;
        }
    if (!found) {
        snprintf(stem, sizeof stem, "%s", base);
        if (force_ms || stem_taken(stem, jdir, ddir, ts)) {
            snprintf(stem, sizeof stem, "%s_%03d", base, ms);
            for (k = 2; k < 100 && stem_taken(stem, jdir, ddir, ts); ++k)
                snprintf(stem, sizeof stem, "%s_%03d-%d", base, ms, k);
        }
        memcpy(g_stems[g_stem_next].stem, stem, sizeof stem);
        g_stems[g_stem_next].sec = (long long)ts->tv_sec;
        g_stems[g_stem_next].nsec = ts->tv_nsec;
        g_stem_next = (g_stem_next + 1) % STEM_RING;
    }
    pthread_mutex_unlock(&g_stem_lock);
    len = snprintf(buf, n, "%s/%s.%s", is_dng ? ddir : jdir, stem, ext);
    return (len < 0 || (size_t)len >= n) ? -1 : 0;
}

/* The usual name: the milliseconds only when needed. */
static int build_output_path(const char *prefix, const char *ext,
                             const struct timespec *ts, char *buf, size_t n)
{
    return build_output_path_ms(prefix, ext, ts, 0, buf, n);
}

/* Loads libhybris-common and its android_dlopen/android_dlsym. */
static int load_hybris(void)
{
    void *h = dlopen("libhybris-common.so.1", RTLD_NOW | RTLD_LOCAL); /* usual name */
    if (!h) h = dlopen("libhybris-common.so", RTLD_NOW | RTLD_LOCAL); /* fallback   */
    if (!h) { fprintf(stderr, "rawfish-ir-cli: %s\n", dlerror()); return 0; }
    a_dlopen = (android_dlopen_fn)dlsym(h, "android_dlopen");
    a_dlsym = (android_dlsym_fn)dlsym(h, "android_dlsym");
    if (!a_dlopen || !a_dlsym) { fprintf(stderr, "rawfish-ir-cli: no android_dlopen\n"); return 0; }
    return 1;
}

/* Starts the process's binder thread pool by initialising libdroidmedia.
 * Without it the camera service cannot call us back: no image ever arrives. */
static int start_binder_pool(void)
{
    void *dm = a_dlopen("libdroidmedia.so", RTLD_NOW);
    void (*init)(void);
    if (!dm) { fprintf(stderr, "rawfish-ir-cli: libdroidmedia.so not loaded\n"); return 0; }
    init = (void (*)(void))a_dlsym(dm, "_droid_media_init");
    if (!init) { fprintf(stderr, "rawfish-ir-cli: _droid_media_init missing\n"); return 0; }
    init();
    return 1;
}

/* Parses "4096x3072" into w and h. Returns 1 on success. */
/* "WxH", "max" (= -1 x -1: the engine picks the largest listed size; for
 * the preview, the largest no wider than 1280), or "default" (= -3 x -3, for
 * the JPEG: the largest of at most 13 megapixels in the largest size's shape,
 * the app's default when no size is chosen). */
static int parse_size(const char *s, int *w, int *h)
{
    char extra;
    if (s && !strcmp(s, "max")) { *w = *h = -1; return 1; }
    if (s && !strcmp(s, "default")) { *w = *h = -3; return 1; }
    return s && sscanf(s, "%dx%d%c", w, h, &extra) == 2 && *w > 0 && *h > 0;
}

/* Name -> Camera2 value in a table; -1 for "default", -2 if unknown. */
typedef struct { const char *name; int value; } name_value_t;
/* "default_*" = leave the template's value (-1). */
static const name_value_t k_noise[] = { /* NOISE_REDUCTION_MODE_* */
    { "default_noise", -1 }, { "off_noise", 0 }, { "fast_noise", 1 }, { "hq_noise", 2 },
    { "minimal_noise", 3 }, { "zsl_noise", 4 }, { NULL, 0 } };
static const name_value_t k_edge[] = {  /* EDGE_MODE_*            */
    { "default_edge", -1 }, { "off_edge", 0 }, { "fast_edge", 1 }, { "hq_edge", 2 },
    { "zsl_edge", 3 }, { NULL, 0 } };

/* Returns 1 and sets *value if `s` is a name in table `t`, else 0. */
static int lookup(const name_value_t *t, const char *s, int *value)
{
    for (; t->name; ++t)
        if (!strcmp(t->name, s)) { *value = t->value; return 1; }
    return 0;
}

/* Parses an exposure in seconds ("16", "0.5", "1/125") into nanoseconds.
 * Returns 1 on success. */
/* Parses an exposure in DECIMAL seconds ("16", "0.5", "0.008") into
 * nanoseconds. Fractions like 1/125 are not accepted here (the CLI stays
 * decimal, so no "/" ever appears in a command); a UI can offer fractions and
 * pass the decimal value. Returns 1 on success. */
static int parse_exposure(const char *s, int64_t *ns)
{
    double sec;
    char extra;
    if (sscanf(s, "%lf%c", &sec, &extra) != 1 || sec <= 0) return 0; /* seconds   */
    /* sscanf also reads "nan", "inf" and 1e30: the cast to int64_t below is
     * then undefined (INT64_MIN seen on x86; audit, November 2026). The
     * engine refused them later by its range check, but the value must not
     * be made at all. 1e6 s (11 days) is far beyond any film= or exp= the
     * engine takes (a stack is 4096 frames at most), and keeps the cast
     * defined (int64_t holds about 9.2e9 s). */
    if (!isfinite(sec) || sec > 1e6) return 0;
    *ns = (int64_t)(sec * 1e9 + 0.5);
    return 1;
}

/* Parses a whole decimal integer in [lo, hi]. atoi() took "iso=abc" as 0
 * (the camera's AE for a photo, no error) and "iso=99999999999" as whatever
 * the overflow gave; docs/ROBUSTNESS.md promises range checks on every
 * option (audit, November 2026). Returns 1 on success. */
static int parse_int(const char *s, int lo, int hi, int *out)
{
    char *end;
    long v;
    errno = 0;
    v = strtol(s, &end, 10);
    if (errno || end == s || *end != '\0' || v < lo || v > hi) return 0;
    *out = (int)v;
    return 1;
}
/* iso=N on a capture line: 0 (= not given: the camera's AE, or the stream's
 * pair) up to a million; the engine checks the sensor's own range. */
#define PARSE_ISO(tok, iso) parse_int((tok) + 4, 0, 1000000, &(iso))

/* Focus mode codes, same values as IR_FOCUS_* on the Android side. */
#define F_KEEP 0
#define F_AUTO 1
#define F_CONTINUOUS 2
#define F_CONTINUOUS_VIDEO 3
#define F_MACRO 4
#define F_EDOF 5
#define F_MANUAL 6
#define F_HOLD 7
#define F_RAW 8        /* the HAL's own lens value, no focus calibration */

/* Parses a focus= option into a mode and (for manual) a distance in diopters.
 * Names stay close to Camera2 (the UI renames for display):
 *   focus=auto | continuous | continuous_video | macro | edof | inf
 *   focus=<metres>m   e.g. focus=0.5m  -> AF off, lens at 1/0.5 = 2 diopters
 * Returns 1 on success, filling *mode and *diopters (0 unless manual). */
static int parse_focus(const char *v, int *mode, float *diopters)
{
    *diopters = 0.0f;
    if (!strcmp(v, "auto")) { *mode = F_AUTO; return 1; }
    if (!strcmp(v, "continuous")) { *mode = F_CONTINUOUS; return 1; }
    if (!strcmp(v, "continuous_video")) { *mode = F_CONTINUOUS_VIDEO; return 1; }
    if (!strcmp(v, "macro")) { *mode = F_MACRO; return 1; }
    if (!strcmp(v, "edof")) { *mode = F_EDOF; return 1; }
    if (!strcmp(v, "inf")) { *mode = F_MANUAL; *diopters = 0.0f; return 1; } /* infinity */
    if (!strcmp(v, "hold")) { *mode = F_HOLD; return 1; }   /* the lens where it is now */
    if (!strncmp(v, "raw", 3)) {   /* "rawD" -> the HAL's lens value D, no calibration */
        char *end = NULL;
        double d = strtod(v + 3, &end);
        if (end && *end == '\0' && d >= 0) { *mode = F_RAW; *diopters = (float)d; return 1; }
    }
    {   /* "<metres>m" -> manual distance */
        char *end = NULL;
        double m = strtod(v, &end);
        if (end && *end == 'm' && end[1] == '\0' && m > 0) {
            *mode = F_MANUAL;
            *diopters = (float)(1.0 / m);          /* diopters = 1 / metres        */
            return 1;
        }
    }
    return 0;
}

/* Recognises a variant option; returns its flag, or 0 if `tok` is not one. */
static int parse_variant(const char *tok)
{
    if (!strcmp(tok, "preview=pause")) return V_PAUSE;
    if (!strcmp(tok, "fps=low")) return V_FPS_LOW;
    if (!strcmp(tok, "control=off")) return V_CONTROL_OFF;
    return 0;
}

/* Max wait for a photo: 10 s of margin plus twice the exposure. */
static int timeout_for(int64_t exposure_ns)
{
    return 10000 + (int)(exposure_ns / 500000);       /* 2 x exposure, in ms */
}

static void usage(void)
{
    fprintf(stderr,
            "usage: rawfish-ir-cli [--log FILE] [--jpgdir DIR] [--dngdir DIR] caps ID\n"
            "       rawfish-ir-cli [--log FILE] cameras\n"
            "       rawfish-ir-cli [--log FILE] probe          (write generated-hal.json)\n"
            "       rawfish-ir-cli [--log FILE] streamtest ID  (which streams this camera survives, five combinations; the override to use)\n"
            "       rawfish-ir-cli [--log FILE] [--lensfix on|off|default|FILE] run ID JPEG_WxH [PREVIEW_WxH] [raw=WxH] [yuv=WxH|max|jpeg|jpeg+largest] [type=raw|jpeg] [streams=jpeg,raw,yuv]\n"
            "         (default preview 1280x960; yuv=jpeg: at the JPEG size; jpeg+largest: and, where no stream is a multiple of it, the largest stream averaged down; streams=: only these beside the viewfinder)\n"
            "       rawfish-ir-cli [--log FILE] [--lensfix on|off|default|FILE] stream ID JPEG_WxH [PREVIEW_WxH] [raw=WxH] [type=raw|jpeg]   (SF2P frames on stdout)\n"
            "         type=raw|jpeg: the session's type on a phone whose profile says \"streams\": \"exclusive\"\n"
            "         any size may be 'max' (largest listed; preview: widest <= 1280)\n"
            "       rawfish-ir-cli lensfix PROFILE.json IN.jpg OUT.jpg [q=95] [rot=0|90|180|270]   (a JPEG lens-corrected, no camera:\n"
            "         also on a PC; rot=: its pixels were turned clockwise by that, with no Exif orientation)\n"
            "  --lensfix on|off|default|FILE: the lens distortion correction of the viewfinder and the JPEGs, with this\n"
            "  phone's profile (/usr/share/rawfish-ir/lens-distortion/) or FILE; default: the camera's own (its device\n"
            "  profile's lens_fix_default, else off); without the option off (the app sends \"lensfix on|off|default\")\n"
            "  files are written to ~/Pictures/RAWfish-ir/ (or --jpgdir / --dngdir) as NAME_YYYYMMDD_HHMMSS.EXT\n"
            "  (NAME: letters, digits, - and _; NAME + = no prefix: YYYYMMDD_HHMMSS.EXT; _mmm, the milliseconds,\n"
            "  added when another shot already has that name, a second photo in the same second; always for a\n"
            "  burst, and for jpeg / raw with ms=1: the photos of a bracket)\n"
            "  stdin: jpeg NAME [q=95] [default_noise|off_noise|fast_noise|hq_noise|minimal_noise|zsl_noise]\n"
            "                   [default_edge|off_edge|fast_edge|hq_edge|zsl_edge]\n"
            "                   [focus=auto|continuous|continuous_video|macro|edof|inf|<m>m] [easy]\n"
            "                   [exp=T] [iso=N] [ms=1]   (ms=1: the milliseconds always in the name)\n"
            "         raw NAME|- [focus=auto|continuous|...|inf|<m>m] [exp=SEC] [iso=N] [ms=1]   (- = measure only)\n"
            "                [vres=KEY,...]   (diagnosis: up to 8 vendor keys of the photo's result in the reply,\n"
            "                 \"vendor_results\"; e.g. the sensor gain the HAL applied)\n"
            "         lensfix on|off|default|status|file=PATH   (lens distortion correction of the viewfinder and the JPEGs;\n"
            "                     default: the camera's own, see --lensfix)\n"
            "         colourfix on|off|status   (the colour shading fix of our JPGs, from the camera's device profile\n"
            "                     (jpg_colour_fix: a red cast by distance from the centre, partly removed, a warmth,\n"
            "                     and the vignetting partly evened out about a pivot); on by default; a\n"
            "                     camera without one is not changed; docs/DEVICE-PROFILES.md)\n"
            "         colourfix base W T | colourfix base off   (the user's warmth W and tint T for the open camera,\n"
            "                     -50..50 %% each, replacing the profile's: our JPG (by the camera itself where the\n"
            "                     device profile allows it and it follows: \"white_by\" in the yuv reply),\n"
            "                     the viewfinder and the DNG's as-shot white, whatever the setting above;\n"
            "                     off: the profile's again. At each camera open the engine sends\n"
            "                     \"wbbase camera=ID warmth=W tint=T\", the profile's two)\n"
            "         fx [bleach=0..100] [vignette=0..100] [grain=0..100] [grainsize=100|400|1600|3200] [soft=0..100]\n"
            "            [super8=0..100] [leaks=0..100] [tone=0..100] [toner=sepia|selenium|blue|copper|green|platinum]\n"
            "            [split=0..100] [pair=teal-orange|blue-yellow|purple-gold|green-magenta] [super8on=0|1]\n"
            "            [rolapoid=0..100] [rolapoidon=0|1]\n"
            "            [haze=0..100] [contrast=-100..100] [vibrance=-100..100] [saturation=-100..100]\n"
            "            | fx off | fx status\n"
            "                     (haze, contrast, vibrance, saturation: applied early, on the merged frame, before the\n"
            "                      sharpening and the effects; haze: haze removal, 0 off)\n"
            "                     (super8on=1: the Super 8 film on even at 0: its gate's frame drawn; grainsize: the\n"
            "                      grain's size, as a film's speed, default 400)\n"
            "                     (the filter's toning and split toning (applied first), bleach bypass,\n"
            "                      vignette, film grain, soft focus, Super 8 film and light leaks (a moment of these two\n"
            "                      chosen by chance for each photo, unless fx moment), applied to every\n"
            "                      yuv JPG; 0: off; named in the photo's description; docs/FILTERS.md)\n"
            "                     (rolapoid: the photo as an old instant one, square, in its card; rolapoidon=1: on even\n"
            "                      at 0, the plain square in its card; the Super 8 film is then not drawn. Its settings:\n"
            "                      ~/.config/com.rawfish/rawfish-ir/rolapoid.conf, read again for each photo)\n"
            "         fx moment [s8=SEED:STEPS] [lk=SEED:STEPS]\n"
            "                     (the photos of the next press, or the next yuv, take the frame of the Super 8 film and\n"
            "                      of the light leaks reached from SEED after STEPS frames: the app's viewfinder's, sent\n"
            "                      before each press, so that the photo matches the viewfinder at the shutter)\n"
            "         yuv NAME [q=Q] [n=N] [ev=E1,E2,..] [exp=SEC iso=N] [focus=..] [save=yuv] [denoise=on]\n"
            "                                [colour=0..5] [median=0..4] [luma=0..3] [sharpen=0..5]\n"
            "                                (colour: our colour filter, 1, 2, 3, 5, 8 x the noise (denoise=on = 2); median:\n"
            "                                 a 3x3 .. 9x9 on the colour first (false colour); with n=2..8 the frames are\n"
            "                                 aligned part by part and merged; luma: ours on the luminance, after the merge, averaging\n"
            "                                 what differs by less than 1, 1.5, 2.2 x the noise (none given: the device\n"
            "                                 profile's jpg_luma_nr, else 0); sharpen: ours, 0.5 .. 4 x the fine detail, last)\n"
            "                                (N YUV frames in one burst, 1..8, the camera's NR and sharpening off; the\n"
            "                                 first compressed by us; save=yuv keeps every frame as NAME-fK.yuv + .json)\n"
            "                                [dng=1]   (the same exposure as a DNG too: the JPG's name and description)\n"
            "                                [plain=1]   (a Rolapoid: the photo without it too, NAME_original_...jpg, q 100)\n"
            "                                [hdr=1]   (this JPG, and at once an HDR photo, NAME_hdr_...jpg: six RAW frames\n"
            "                                           merged, developed with the hdrlook of now, sharpness included;\n"
            "                                           dng=1: the merged RAW too; no ev=; where the YUV cannot be taken\n"
            "                                           beside the RAW, the HDR photo alone; burst=1: as for hdr)\n"
            "                                [hdr=again]   (the DNG of hdrload developed, with the hdrlook of now)\n"
            "         hdr NAME [exp=SEC iso=N] [burst=1]   (the HDR photo as one DNG: six RAW frames, aligned and merged, measured\n"
            "                                 from this exposure, else from the RAW meter's; needs raw=. burst=1: the six\n"
            "                                 asked of the camera at once; else each once the one before it has come)\n"
            "         hdrlook [mean] N1 ... N38   (the look of the photo of hdrload, and of the HDR photos (yuv hdr=1): 8\n"
            "                     numbers for the whole photo, EXPOSURE (tenths of a stop, -30..30) CONTRAST\n"
            "                     TEMPERATURE TINT SATURATION (-100..100) LOCAL SHARPNESS HAZE (0..100), then for\n"
            "                     the blacks, the shadows, the mids, the highlights and the whites, 6 each, -100..100:\n"
            "                     LUMINOSITY CONTRAST TEMPERATURE TINT SATURATION SHARPNESS; docs/DEVELOP.md.\n"
            "                     mean: these numbers, counted as three photos, averaged with every Save made in\n"
            "                     Develop on an HDR photo, read from develop-values.txt; EXPOSURE stays the one given)\n"
            "         hdrload DNG[<tab>JPG]   (a photo of ours, HDR or not, to be developed again: hdrpreview,\n"
            "                     hdrlook and yuv NAME hdr=again work on it, until hdrload off, which frees its\n"
            "                     25 MB; the viewfinder sleeps meanwhile; the new JPG is named after it, NAME_dev.jpg; JPG: the one saved with it,\n"
            "                     for its zoom and shape)\n"
            "         hdrpreview [start] [full]   (it is developed, small or full, with the hdrlook of now, or the last\n"
            "                     one before hdrload: a JPEG in the app's cache)\n"
            "         stack NAME film=T [sub=T] [iso=N]\n"
            "         noiseprofile FILE.json [sub=T]   (darktable noise profile)\n"
            "         focus MODE|hold|rawD [nowait]   (set preview focus live; hold = the lens where it is; rawD = the HAL lens value D)\n"
            "         preview [off_noise|...] [off_edge|...]   (live viewfinder noise/edge)\n"
            "         preview-frame FILE.ppm   (save one preview frame, phase-1 diagnostic)\n"
            "         vf hwb PATH  (stream mode: frames as SF2H buffer handles, the handles to the unix socket PATH: zero copy)\n"
            "         vf aids N [E] (stream mode, with vf hwb: the aids' values per 2x2 cell as SF2A; N = 1 peaking,\n"
            "                      2 luma max, 4 channel max, 8 2x2 mean luma, summed; 0 none; E: one frame in E, 1-4)\n"
            "         vf yuv|rgb   (stream mode: viewfinder frames as SF2Y I420, converted by the interface, or SF2P RGB888)\n"
            "         exposure auto | exp=SEC iso=N   (live preview exposure: AE, or a manual pair)\n"
            "         ev STEPS   (AE compensation in HAL steps, see the caps line)\n"
            "         meter on|off [rate=HZ]   (RAW16 exposure meter -> SF2M meter lines)\n"
            "         zoom FACTOR   (digital zoom, crop region on preview and photos; RAW stays full)\n"
            "         tap NX NY [ae] [af] [clear|aeclear|afclear]   (exposure / focus region at a point of the viewfinder frame 0..1; what is not named is kept)\n"
            "         wb auto|incandescent|fluorescent|warm_fluorescent|daylight|cloudy|twilight|shade\n"
            "         wb shift=S [tint=T]   (manual, from the AWB: S %% red/blue -600..600, T %% green..magenta -300..300;\n"
            "                                a negative value undoes the positive one)\n"
            "         scene off|N   (Camera2 scene mode number from caps; the HAL then drives 3A)\n"
            "         afwait MS   (a photo's 3A wait with the flash or an AF scan; 0 = 1500; otherwise <= 500)\n"
            "         calib D|inf|clear   (focus calibration assistant: record 'lens now' for distance D m)\n"
            "         burst NAME [n=2..8] [q=Q] [NOISE] [EDGE] [exp=SEC iso=N]   (JPEGs back to back, one exposure)\n"
            "         flash off|auto|on|torch\n"
            "         aelock on|off   (hold / free the automatic exposure)\n"
            "         orient DEG      (the phone's physical rotation: photos come out upright on the ground)\n"
            "         viewwin X Y W H (the window the interface shows, 0..1: what the histograms cover)\n"
            "         wb pick | wb fixed R,GE,GO,B | wb fixed off   (a white measured on the spot / centre, kept)\n"
            "         shading balance=B strength=S maxgain=M   (the measured lens-shading map's dosing)\n"
            "         shading calibrate full lens=D1,D2,... [cct=K] (measure a calibration; flat field, diffuser)\n"
            "         shading calibrate light [cct=K]               (add a light to the existing calibration)\n"
            "                 cct=K: the light's temperature (default: as the camera sees it, which photos are matched by)\n"
            "         loupe FACTOR [CX CY]   (focus loupe: crops the preview only; 1 = off)\n"
            "         variants for jpeg/raw: [preview=pause] [fps=low] [control=off]\n"
            "         # TEXT   (comment: logged, ignored -- the app writes its diagnostics this way)\n"
            "         quit\n");
}

/* Handles one "noiseprofile ..." line. */
static int cmd_noiseprofile(indraw_noiseprofile_fn np, char **save, char *out)
{
    char *file = strtok_r(NULL, " \t\r\n", save);
    char *tok;
    int64_t sub_ns = 0;
    if (!file) { emit("{\"ok\":false,\"error\":\"noiseprofile: missing FILE\"}"); return 1; }
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strncmp(tok, "sub=", 4)) {
            if (!parse_exposure(tok + 4, &sub_ns)) { emit("{\"ok\":false,\"error\":\"noiseprofile: bad sub\"}"); return 1; }
        } else { emit("{\"ok\":false,\"error\":\"noiseprofile: unknown option\"}"); return 1; }
    }
    if (!np) { emit("{\"ok\":false,\"error\":\"noiseprofile: bridge has no indraw_noiseprofile\"}"); return 1; }
    if (np(file, sub_ns, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "preview ..." line: set the live preview (and photo default)
 * noise/edge modes. Accepts the same mode names as jpeg (off_noise, hq_edge...).
 * The viewfinder changes at once; this is the lever behind the UI menu. */
static int cmd_preview(indraw_preview_settings_fn ps, char **save, char *out)
{
    char *tok;
    int nr = -1, edge = -1, v;
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (lookup(k_noise, tok, &v)) nr = v;          /* a *_noise name          */
        else if (lookup(k_edge, tok, &v)) edge = v;    /* a *_edge name           */
        else { emit("{\"ok\":false,\"error\":\"preview: unknown option (use *_noise / *_edge)\"}"); return 1; }
    }
    if (nr < 0 && edge < 0) { emit("{\"ok\":false,\"error\":\"preview: give a noise and/or edge mode\"}"); return 1; }
    if (!ps) { emit("{\"ok\":false,\"error\":\"preview: bridge has no indraw_preview_settings\"}"); return 1; }
    if (ps(nr, edge, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "preview-frame ..." line: save one live preview frame as a PPM
 * (phase-1 diagnostic, to check the viewfinder content and framing). */
static int cmd_preview_frame(indraw_preview_frame_fn pf, char **save, char *out)
{
    char *file = strtok_r(NULL, " \t\r\n", save);
    if (!file) { emit("{\"ok\":false,\"error\":\"preview-frame: missing FILE\"}"); return 1; }
    if (!pf) { emit("{\"ok\":false,\"error\":\"preview-frame: bridge has no indraw_preview_frame\"}"); return 1; }
    if (pf(file, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "focus ..." line: set the preview focus live, take no photo. */
static indraw_focus_opt_fn g_focus_opt;         /* resolved at open: focus without the wait */
static int cmd_focus(indraw_focus_fn focusfn, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save), *opt = strtok_r(NULL, " \t\r\n", save);
    int mode = F_KEEP, wait = !(opt && !strcmp(opt, "nowait"));
    float diopters = 0.0f;
    if (!v) { emit("{\"ok\":false,\"error\":\"focus: missing MODE\"}"); return 1; }
    if (!parse_focus(v, &mode, &diopters)) {
        emit("{\"ok\":false,\"error\":\"focus: bad MODE\"}");
        return 1;
    }
    if (!focusfn) { emit("{\"ok\":false,\"error\":\"focus: bridge has no indraw_focus\"}"); return 1; }
    /* "nowait": a manual distance returns at once (live stepping). */
    if (!wait && g_focus_opt) { if (g_focus_opt(mode, diopters, 0, out, OUT_SIZE)) { emit(out); return 1; } }
    else if (focusfn(mode, diopters, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "exposure ..." line: live preview exposure. `exposure auto` hands
 * back to the HAL's AE; `exposure exp=SEC iso=N` sets a manual pair (both are
 * required: the engine takes fixed values, the UI decides what to pin). */
static int cmd_exposure(indraw_preview_exposure_fn pe, char **save, char *out)
{
    char *tok;
    int64_t exposure_ns = 0;
    int iso = 0, is_auto = 0;
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strcmp(tok, "auto")) is_auto = 1;
        else if (!strncmp(tok, "exp=", 4)) {
            if (!parse_exposure(tok + 4, &exposure_ns)) { emit("{\"ok\":false,\"error\":\"exposure: bad exp\"}"); return 1; }
        } else if (!strncmp(tok, "iso=", 4)) {
            if (!PARSE_ISO(tok, iso) || iso <= 0) { emit("{\"ok\":false,\"error\":\"exposure: bad iso\"}"); return 1; }
        } else { emit("{\"ok\":false,\"error\":\"exposure: unknown option\"}"); return 1; }
    }
    if (!is_auto && (exposure_ns <= 0 || iso <= 0)) {
        emit("{\"ok\":false,\"error\":\"exposure: give auto, or exp=SEC and iso=N\"}"); return 1;
    }
    if (!pe) { emit("{\"ok\":false,\"error\":\"exposure: bridge has no indraw_preview_exposure\"}"); return 1; }
    if (pe(is_auto ? 0 : exposure_ns, is_auto ? 0 : iso, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "ev STEPS" line: AE compensation in the HAL's steps. */
static int cmd_ev(indraw_ev_fn evfn, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save), extra;
    int steps;
    if (!v || sscanf(v, "%d%c", &steps, &extra) != 1) { emit("{\"ok\":false,\"error\":\"ev: bad STEPS\"}"); return 1; }
    if (!evfn) { emit("{\"ok\":false,\"error\":\"ev: bridge has no indraw_ev\"}"); return 1; }
    if (evfn(steps, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "meter on|off [rate=HZ]" line: the RAW16 exposure meter. */
/* "checks on|off": the reports carry the viewfinder-vs-photo histograms. */
static int cmd_checks(void *bridge, char **save, char *out)
{
    typedef void (*checks_fn)(int);
    checks_fn cf = (checks_fn)a_dlsym(bridge, "indraw_set_checks");
    char *tok = strtok_r(NULL, " \t\r\n", save);
    if (!tok || (strcmp(tok, "on") && strcmp(tok, "off")) || !cf) { emit("{\"ok\":false,\"error\":\"checks on|off\"}"); return 1; }
    cf(!strcmp(tok, "on"));
    snprintf(out, OUT_SIZE, "{\"ok\":true,\"checks\":%s}", !strcmp(tok, "on") ? "true" : "false");
    emit(out);
    return 0;
}

/* focuswait MS: how long a photo may wait for a continuous-AF search in
 * progress at the release (0 = never). The app sends rawfish-ir.conf's
 * focusWaitMaxMs at each start. */
static int cmd_focuswait(void *bridge, char **save, char *out)
{
    typedef int (*fw_fn)(int, char *, size_t);
    fw_fn fw = (fw_fn)a_dlsym(bridge, "indraw_set_focus_scan_wait");
    char *tok = strtok_r(NULL, " \t\r\n", save), *end = NULL;
    long ms = tok ? strtol(tok, &end, 10) : -1;
    if (!tok || *end || ms < 0 || ms > 3000 || !fw) { emit("{\"ok\":false,\"error\":\"focuswait 0..3000 (ms)\"}"); return 1; }
    fw((int)ms, out, OUT_SIZE);
    emit(out);
    return 0;
}

static int cmd_meter(indraw_meter_fn mt, char **save, char *out)
{
    char *tok;
    int on = -1, interval_ms = 0;
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strcmp(tok, "on")) on = 1;
        else if (!strcmp(tok, "off")) on = 0;
        else if (!strncmp(tok, "rate=", 5)) {
            double hz = atof(tok + 5);
            if (hz <= 0 || hz > 20) { emit("{\"ok\":false,\"error\":\"meter: bad rate (0 < HZ <= 20)\"}"); return 1; }
            interval_ms = (int)(1000.0 / hz + 0.5);
        } else { emit("{\"ok\":false,\"error\":\"meter: unknown option\"}"); return 1; }
    }
    if (on < 0) { emit("{\"ok\":false,\"error\":\"meter: give on or off\"}"); return 1; }
    if (!mt) { emit("{\"ok\":false,\"error\":\"meter: bridge has no indraw_meter\"}"); return 1; }
    if (mt(on, interval_ms, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "tap NX NY [ae] [af] [clear]" line: a metering/focus region at
 * the normalised sensor point (NX, NY), 0..1. Default ae+af; "clear" removes
 * both regions. The UI maps the touch to sensor coords before calling. */
static int cmd_tap(indraw_tap_fn tf, char **save, char *out)
{
    char *xs = strtok_r(NULL, " \t\r\n", save), *ys = strtok_r(NULL, " \t\r\n", save), *tok, ex;
    float nx, ny;
    int do_ae = -1, do_af = -1;     /* 0 keep, 1 set at this point, 2 clear */
    if (!xs || !ys || sscanf(xs, "%f%c", &nx, &ex) != 1 || sscanf(ys, "%f%c", &ny, &ex) != 1) {
        emit("{\"ok\":false,\"error\":\"tap: need NX NY (0..1)\"}"); return 1;
    }
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strcmp(tok, "ae")) do_ae = 1;
        else if (!strcmp(tok, "af")) do_af = 1;
        else if (!strcmp(tok, "clear")) { do_ae = 2; do_af = 2; }
        else if (!strcmp(tok, "aeclear")) do_ae = 2;
        else if (!strcmp(tok, "afclear")) do_af = 2;
        else { emit("{\"ok\":false,\"error\":\"tap: unknown option (ae|af|clear|aeclear|afclear)\"}"); return 1; }
    }
    if (do_ae < 0 && do_af < 0) { do_ae = 1; do_af = 1; }   /* default: both       */
    if (do_ae < 0) do_ae = 0;
    if (do_af < 0) do_af = 0;
    if (!tf) { emit("{\"ok\":false,\"error\":\"tap: bridge has no indraw_tap\"}"); return 1; }
    if (tf(nx, ny, do_ae, do_af, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "wb MODE" line: auto | incandescent | fluorescent |
 * warm_fluorescent | daylight | cloudy | twilight | shade (Camera2 names). */
static int cmd_wb(indraw_wb_fn wf, indraw_wb_manual_fn wm, char **save, char *out)
{
    static const name_value_t k_awb[] = {
        { "auto", 1 }, { "incandescent", 2 }, { "fluorescent", 3 }, { "warm_fluorescent", 4 },
        { "daylight", 5 }, { "cloudy", 6 }, { "twilight", 7 }, { "shade", 8 }, { NULL, 0 } };
    char *v = strtok_r(NULL, " \t\r\n", save), *v2, extra;
    int mode, shift, tint = 0;
    if (!v) { emit("{\"ok\":false,\"error\":\"wb: give a MODE or shift=S [tint=T]\"}"); return 1; }
    /* Manual: "wb shift=S [tint=T]": S percent on the red/blue ratio from
     * the AWB (-600..600, + = warmer; steps of 5 % before patch 0645), T
     * percent of green (-300..300, + = magenta). */
    if (!strncmp(v, "shift=", 6)) {
        if (sscanf(v + 6, "%d%c", &shift, &extra) != 1) { emit("{\"ok\":false,\"error\":\"wb: bad shift\"}"); return 1; }
        if ((v2 = strtok_r(NULL, " \t\r\n", save)) && (strncmp(v2, "tint=", 5) || sscanf(v2 + 5, "%d%c", &tint, &extra) != 1)) {
            emit("{\"ok\":false,\"error\":\"wb: bad tint\"}"); return 1;
        }
        if (!wm) { emit("{\"ok\":false,\"error\":\"wb: bridge has no indraw_wb_manual\"}"); return 1; }
        if (wm(shift, tint, out, OUT_SIZE)) { emit(out); return 1; }
        emit(out);
        return 0;
    }
    if (!lookup(k_awb, v, &mode)) { emit("{\"ok\":false,\"error\":\"wb: bad MODE\"}"); return 1; }
    if (!wf) { emit("{\"ok\":false,\"error\":\"wb: bridge has no indraw_wb\"}"); return 1; }
    if (wm) wm(0, 0, out, OUT_SIZE);                 /* leave manual first, if on */
    if (wf(mode, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "scene MODE" line: off, or a Camera2 scene mode number
 * (caps scene_modes), e.g. 5 night, 18 hdr. */
static int cmd_scene(indraw_scene_fn sf, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save), extra;
    int mode;
    if (!v) { emit("{\"ok\":false,\"error\":\"scene: give off or a mode number\"}"); return 1; }
    if (!strcmp(v, "off")) mode = 0;
    else if (sscanf(v, "%d%c", &mode, &extra) != 1 || mode < 0) { emit("{\"ok\":false,\"error\":\"scene: bad MODE\"}"); return 1; }
    if (!sf) { emit("{\"ok\":false,\"error\":\"scene: bridge has no indraw_scene\"}"); return 1; }
    if (sf(mode, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* --- Aborting a running stack ---
 * Two ways reach indraw_request_abort() while the command loop is busy inside
 * a long stack: SIGUSR1 from the app (its "abort" button), and the end of
 * stdin -- the app closed or died, so nothing must stay running: the stack
 * stops at the next sub-frame, writes what it accumulated, and the loop's
 * getline() then returns EOF and the engine closes the camera. The EOF is
 * noticed by a small thread polling stdin for hang-up while a command runs. */
static indraw_request_abort_fn g_abort_fn;
static void on_sigusr1(int sig) { (void)sig; if (g_abort_fn) g_abort_fn(); }
static void *eof_watch(void *arg)
{
    struct pollfd pfd = { 0, POLLHUP | POLLERR, 0 };
    (void)arg;
    for (;;) {
        if (poll(&pfd, 1, 200) > 0 && (pfd.revents & (POLLHUP | POLLERR))) { if (g_abort_fn) g_abort_fn(); break; }
        if (!g_abort_fn) break;
    }
    return NULL;
}

/* Handles one "calib D" line (D in metres, or "inf"): the focus calibration
 * assistant. The user has just focused (circle) on a target at the known
 * distance D; the HAL's current lens value is recorded as the value D maps
 * to, in focus-calibration.json, replacing an earlier point at the same
 * distance; the running engine applies the merged table at once. "calib
 * clear" forgets the assistant's points (override-hal.json ones stay). */
static int cmd_calib(indraw_lens_position_fn lp, indraw_set_focus_cal_fn setcal, const char *id, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save), extra;
    char dir[1024], file[1100];
    float real_d[16], hal_d[16], real, lens;
    int n, i;
    if (!v) { emit("{\"ok\":false,\"error\":\"calib: give a distance in metres, inf, or clear\"}"); return 1; }
    if (profile_dir(dir, sizeof dir) != 0) { emit("{\"ok\":false,\"error\":\"calib: no profile directory\"}"); return 1; }
    if (!strcmp(v, "clear")) {
        snprintf(file, sizeof file, "%s/focus-calibration.json", dir);
        unlink(file);
        emit("{\"ok\":true,\"cleared\":true}");
        return 0;
    }
    if (!strcmp(v, "inf")) real = 0.0f;
    else {
        float m;
        if (sscanf(v, "%f%c", &m, &extra) != 1 || m <= 0) { emit("{\"ok\":false,\"error\":\"calib: bad distance\"}"); return 1; }
        real = 1.0f / m;
    }
    if (!lp || !setcal) { emit("{\"ok\":false,\"error\":\"calib: bridge has no lens position\"}"); return 1; }
    lens = lp();
    if (!(lens >= 0.0f)) { emit("{\"ok\":false,\"error\":\"calib: lens position unknown yet\"}"); return 1; }
    /* Current assistant points (not the override's), updated, written back. */
    snprintf(file, sizeof file, "%s/focus-calibration.json", dir);
    n = read_focus_calibration_file(file, id, real_d, hal_d, 16);
    for (i = 0; i < n; ++i) if (fabsf(real_d[i] - real) < 1e-4f) break;
    if (i == n) { if (n >= 16) { emit("{\"ok\":false,\"error\":\"calib: 16 points max\"}"); return 1; } n++; }
    real_d[i] = real; hal_d[i] = lens;
    if (write_focus_calibration(id, real_d, hal_d, n) != 0) { emit("{\"ok\":false,\"error\":\"calib: cannot write focus-calibration.json\"}"); return 1; }
    /* Apply the merged table to the running engine right away. */
    n = read_focus_calibration(id, real_d, hal_d, 16);
    if (n > 0) setcal(real_d, hal_d, n, out, OUT_SIZE);
    snprintf(out, OUT_SIZE, "{\"ok\":true,\"real_m\":%s%.3f,\"hal_diopters\":%.3f,\"points\":%d}",
             real > 0 ? "" : "null,\"infinity\":true,\"x\":", real > 0 ? 1.0 / real : 0.0, lens, n);
    emit(out);
    return 0;
}

/* Handles one "afwait MS" line: how long a photo waits for its AF scan /
 * AE precapture (0 = the default 2000 ms). */
static int cmd_afwait(indraw_set_af_wait_fn fn, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save), extra;
    int ms;
    if (!v || sscanf(v, "%d%c", &ms, &extra) != 1 || ms < 0) { emit("{\"ok\":false,\"error\":\"afwait: bad MS\"}"); return 1; }
    if (!fn) { emit("{\"ok\":false,\"error\":\"afwait: bridge has no indraw_set_af_wait\"}"); return 1; }
    if (fn(ms, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "zoom FACTOR" line. */
static int cmd_zoom(indraw_zoom_fn zf, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save), extra;
    float f;
    if (!v || sscanf(v, "%f%c", &f, &extra) != 1 || f <= 0) { emit("{\"ok\":false,\"error\":\"zoom: bad FACTOR\"}"); return 1; }
    if (!zf) { emit("{\"ok\":false,\"error\":\"zoom: bridge has no indraw_zoom\"}"); return 1; }
    if (zf(f, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "stack ..." line. */
static int cmd_stack(indraw_stack_fn stack, char **save, char *out)
{
    char *prefix = strtok_r(NULL, " \t\r\n", save); /* filename prefix (1st)   */
    char file[1200];                                  /* built timestamped path  */
    char *tok;
    int iso = 0;
    int64_t film_ns = 0, sub_ns = 0;
    struct timespec now;
    char dt[24];
    if (!prefix) { emit("{\"ok\":false,\"error\":\"stack: missing NAME\"}"); return 1; }
    if (!valid_name(prefix)) {
        emit("{\"ok\":false,\"error\":\"stack: invalid name (letters, digits, - _ only)\"}");
        return 1;
    }
    clock_gettime(CLOCK_REALTIME, &now);          /* name and EXIF share this     */
    exif_from_ts(&now, dt, sizeof dt);
    if (build_output_path(prefix, "dng", &now, file, sizeof file)) {
        emit("{\"ok\":false,\"error\":\"stack: cannot build output path\"}");
        return 1;
    }
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strncmp(tok, "film=", 5)) {
            if (!parse_exposure(tok + 5, &film_ns)) { emit("{\"ok\":false,\"error\":\"stack: bad film\"}"); return 1; }
        } else if (!strncmp(tok, "sub=", 4)) {
            if (!parse_exposure(tok + 4, &sub_ns)) { emit("{\"ok\":false,\"error\":\"stack: bad sub\"}"); return 1; }
        } else if (!strncmp(tok, "iso=", 4)) {
            if (!PARSE_ISO(tok, iso)) { emit("{\"ok\":false,\"error\":\"stack: bad iso\"}"); return 1; }
        }
        else { emit("{\"ok\":false,\"error\":\"stack: unknown option\"}"); return 1; }
    }
    if (!film_ns) { emit("{\"ok\":false,\"error\":\"stack: film= required\"}"); return 1; }
    if (!stack) { emit("{\"ok\":false,\"error\":\"stack: bridge has no indraw_stack\"}"); return 1; }
    if (stack(file, dt, film_ns, sub_ns, iso, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* burst=1: the next HDR photo's six frames asked of the camera at once, not one by one. */
static void hdr_burst(void *bridge, int on)
{
    void (*fn)(int) = (void (*)(int))a_dlsym(bridge, "indraw_hdr_burst");
    if (fn) fn(on);
}
/* Handles one "hdr NAME [exp=T iso=N] [burst=1]" line: the HDR photo (android/hdrmerge.h),
 * one DNG from five short frames and one long, exposed from the pair given
 * (the viewfinder's; none: the RAW meter's latest frame). */
static void white_send(int less, int less_tint);  /* below, with the colour fix */
static void white_dev(int less, int less_tint, int temperature, int tint);
/* The open camera's profile's hdr_warmth_less (colourfix_load): the HDR photo
 * is made from the RAW, whose lens shading is evened out in colour too, which
 * the camera does not do to its own pictures; on the JP2's 26 mm that leaves
 * the edges redder and the whole warmer. The HDR photo then takes that much
 * less of the same warmth, and hdr_tint_less less of the magenta tint. */
static int g_hdr_warmth_less, g_hdr_tint_less;
/* A photo of the gallery developed again (hdrload, patch 0769): the name its new
 * JPG gets (its own, "_dev" added), its date, whether we merged it, and
 * whether the camera open now took it; start: the starting look, the last hdrlook
 * before it was opened. */
static struct { int on, hdr, same_camera, start[DEVT_N]; char base[256], date[24]; } g_dev;
static int g_hdr_said[DEVT_N] = { 3, 10, -6, -11, 9, 16, 29 };        /* hdrlook's last numbers (devtone.h says which is which) */
static const char *const g_hdr_zone[DEVT_ZONES] = { "blacks", "shadows", "mids", "highlights", "whites" };
/* Gives them to the engine (but the temperature and the tint, which go with the white). */
static int hdr_look_send(void *bridge, const int v[DEVT_N])
{
    typedef void (*look_fn)(const int *);
    look_fn look = (look_fn)a_dlsym(bridge, "indraw_set_hdr_look");
    if (!look) return -1;
    look(v);
    return 0;
}
/* Develop's haze removal, on the developed picture, before its last two steps: the Filters' own (adjust.h), at the
 * look's strength or a filter's, whichever is stronger. */
static adjust_t hdr_haze(const int v[DEVT_N], int filter)
{
    adjust_t a;
    memset(&a, 0, sizeof a);
    a.haze = v[DEVT_HAZE] > filter ? v[DEVT_HAZE] : filter;
    return a;
}
/* Develop's last two steps, on a finished frame: scale, its size against the photo's. */
static void hdr_look_finish(const int v[DEVT_N], ir_yuv_t *f, double scale)
{
    devt_look_t l;
    int i;
    for (i = 0; i < DEVT_GLOBALS; ++i) l.g[i] = v[i];
    for (; i < DEVT_N; ++i) l.z[(i - DEVT_GLOBALS) / DEVT_Z_VALUES][(i - DEVT_GLOBALS) % DEVT_Z_VALUES] = v[i];
    if (devf_apply(f->y, f->w, f->h, &l, scale, 0)) log_line("# develop: ", "out of memory: no local contrast nor sharpness");
}
static int cmd_hdr(void *bridge, indraw_hdr_fn hdr, char **save, char *out)
{
    int failed;
    char *prefix = strtok_r(NULL, " \t\r\n", save);
    char file[1200], *tok, dt[24];
    int iso = 0, burst = 0;
    int64_t exposure_ns = 0;
    struct timespec now;
    if (!prefix) { emit("{\"ok\":false,\"error\":\"hdr: missing NAME\"}"); return 1; }
    if (!valid_name(prefix)) { emit("{\"ok\":false,\"error\":\"hdr: invalid name (letters, digits, - _ only)\"}"); return 1; }
    clock_gettime(CLOCK_REALTIME, &now);          /* name and EXIF share this     */
    exif_from_ts(&now, dt, sizeof dt);
    if (build_output_path(prefix, "dng", &now, file, sizeof file)) { emit("{\"ok\":false,\"error\":\"hdr: cannot build output path\"}"); return 1; }
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strncmp(tok, "exp=", 4)) {
            if (!parse_exposure(tok + 4, &exposure_ns)) { emit("{\"ok\":false,\"error\":\"hdr: bad exp\"}"); return 1; }
        } else if (!strncmp(tok, "iso=", 4)) {
            if (!PARSE_ISO(tok, iso)) { emit("{\"ok\":false,\"error\":\"hdr: bad iso\"}"); return 1; }
        } else if (!strcmp(tok, "burst=1")) burst = 1;
        else if (!strcmp(tok, "burst=0")) burst = 0;
        else { emit("{\"ok\":false,\"error\":\"hdr: unknown option\"}"); return 1; }
    }
    if (!hdr) { emit("{\"ok\":false,\"error\":\"hdr: bridge has no indraw_hdr\"}"); return 1; }
    white_send(g_hdr_warmth_less, g_hdr_tint_less);     /* hdrlook's own are for the development */
    hdr_burst(bridge, burst);
    failed = hdr(file, dt, exposure_ns, iso, out, OUT_SIZE);
    white_send(0, 0);
    emit(out);
    return failed ? 1 : 0;
}

/* develop-values.txt, in the user's configuration folder, beside rolapoid.conf. NULL:
 * none yet (errno says). */
static FILE *dev_values_open(const char *mode)
{
    char path[1200], *dot;
    if (rolapoid_path(path, sizeof path, 0) || !(dot = strrchr(path, '/'))) { errno = ENOENT; return NULL; }
    snprintf(dot + 1, sizeof path - (size_t)(dot + 1 - path), "develop-values.txt");
    return fopen(path, mode);
}
/* "hdrlook [mean] N1 ... N38": the look of the DNG developed again (hdrload) and of the JPG
 * `yuv NAME hdr=1` makes from the RAW: devtone.h's numbers, in its order and limits.
 * The temperature and the tint are added to the camera's white. "mean": not these
 * numbers but their mean with the Saves made in Develop on HDR photos (devvalues.h; the
 * exposure stays the one given); the
 * app sends it before each HDR photo, with rawfish-ir.conf's [develop]. */
static int cmd_hdrlook(void *bridge, char **save)
{
    int v[DEVT_N], i, lo, hi, n = 0, mean = 0;
    char *tok, out[400];
    for (i = 0; (tok = strtok_r(NULL, " \t\r\n", save)); ++i) {
        char *end = NULL;
        const long x = strtol(tok, &end, 10);
        if (i == 0 && !mean && !strcmp(tok, "mean")) { mean = 1; i = -1; continue; }
        if (i >= DEVT_N) { i = 0; break; }
        devt_limits(i, &lo, &hi);
        if (*end || x < lo || x > hi) { i = 0; break; }
        v[i] = (int)x;
    }
    if (i != DEVT_N) { emit("{\"ok\":false,\"error\":\"hdrlook: [mean] 38 numbers, each in its limits (-h)\"}"); return 1; }
    if (mean) {                                  /* these numbers, and Develop's Saves (devvalues.h) */
        int start[DEVT_N];
        FILE *f = dev_values_open("r");
        memcpy(start, v, sizeof start);
        n = devv_mean(f, start, v);
        if (f) fclose(f);
    }
    if (hdr_look_send(bridge, v)) { emit("{\"ok\":false,\"error\":\"hdrlook: not in this engine\"}"); return 1; }
    memcpy(g_hdr_said, v, sizeof g_hdr_said);
    if (!mean) { emit("{\"ok\":true,\"hdrlook\":\"set\"}"); return 0; }
    snprintf(out, sizeof out, "{\"ok\":true,\"hdrlook\":\"mean\",\"saves\":%d,\"look\":[", n);
    for (i = 0; i < DEVT_N; ++i) snprintf(out + strlen(out), sizeof out - strlen(out), "%s%d", i ? "," : "", v[i]);
    snprintf(out + strlen(out), sizeof out - strlen(out), "]}");
    emit(out);
    return 0;
}

/* Handles one "raw ..." line. */
static int cmd_raw(void *bridge, indraw_raw_fn raw, char **save, char *out)
{
    /* vres=KEY[,KEY...]: diagnosis, the photo result's vendor keys in the
     * reply (engine indraw_set_raw_vres), at most 8 */
    typedef void (*vres_fn)(const uint32_t *, int);
    vres_fn vf = NULL;
    uint32_t vres[8];
    int nvres = 0;
    char *prefix = strtok_r(NULL, " \t\r\n", save); /* filename prefix (1st)   */
    char file[1200];                                  /* built timestamped path  */
    char *tok;
    int iso = 0, variant = 0, v, force_ms = 0;
    int focus_mode = F_KEEP, focus_set = 0;    /* default: keep the auto focus   */
    float focus_diopters = 0.0f;
    int64_t exposure_ns = 0;
    /* "-" keeps its measure-only meaning (writes nothing); any other value is a
     * filename prefix. raw writes a DNG, so the auto name uses .dng. */
    struct timespec now = { 0, 0 };
    char dt[24] = "";
    if (!prefix) { emit("{\"ok\":false,\"error\":\"raw: missing NAME\"}"); return 1; }
    if (!strcmp(prefix, "-")) {
        snprintf(file, sizeof file, "-");          /* measure only              */
    } else {
        if (!valid_name(prefix)) {
            emit("{\"ok\":false,\"error\":\"raw: invalid name (letters, digits, - _ only)\"}");
            return 1;
        }
        clock_gettime(CLOCK_REALTIME, &now);       /* name and EXIF share this   */
        exif_from_ts(&now, dt, sizeof dt);
    }
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strcmp(tok, "ms=1")) force_ms = 1;    /* a bracket's: _mmm always   */
        else if (!strcmp(tok, "ms=0")) force_ms = 0;
        else if (!strncmp(tok, "exp=", 4)) {
            if (!parse_exposure(tok + 4, &exposure_ns)) {
                emit("{\"ok\":false,\"error\":\"raw: bad exp\"}");
                return 1;
            }
        }
        else if (!strncmp(tok, "iso=", 4)) {
            if (!PARSE_ISO(tok, iso)) { emit("{\"ok\":false,\"error\":\"raw: bad iso\"}"); return 1; }
        }
        else if ((v = parse_variant(tok))) variant |= v;
        else if (!strncmp(tok, "focus=", 6)) {
            if (!parse_focus(tok + 6, &focus_mode, &focus_diopters)) {
                emit("{\"ok\":false,\"error\":\"raw: bad focus\"}");
                return 1;
            }
            focus_set = 1;
        }
        else if (!strncmp(tok, "vres=", 5)) {
            char *p = tok + 5, *end;
            nvres = 0;
            while (*p) {
                unsigned long k = strtoul(p, &end, 0);
                if (end == p || nvres == 8 || k > 0xffffffffUL || (*end && *end != ',')) {
                    emit("{\"ok\":false,\"error\":\"raw: bad vres (up to 8 keys, e.g. vres=0x80060010,0x80060011)\"}");
                    return 1;
                }
                vres[nvres++] = (uint32_t)k;
                p = *end ? end + 1 : end;
            }
        }
        else { emit("{\"ok\":false,\"error\":\"raw: unknown option\"}"); return 1; }
    }
    /* The name once the options are read (ms=), at the instant taken above. */
    if (strcmp(prefix, "-") && build_output_path_ms(prefix, "dng", &now, force_ms, file, sizeof file)) {
        emit("{\"ok\":false,\"error\":\"raw: cannot build output path\"}");
        return 1;
    }
    if (!raw) { emit("{\"ok\":false,\"error\":\"raw: bridge has no indraw_raw\"}"); return 1; }
    if (nvres) {
        vf = (vres_fn)a_dlsym(bridge, "indraw_set_raw_vres");
        if (!vf) { emit("{\"ok\":false,\"error\":\"raw: vres= not in this engine\"}"); return 1; }
        vf(vres, nvres);
    }
    /* Default (nothing set): all-auto -- keep the session's continuous focus and,
     * when exposure is auto, run an AE precapture. A manual exposure (exp=/iso=)
     * turns AE off, so no precapture then. Focus set explicitly overrides. */
    {
        int ae_precapture = (exposure_ns <= 0 && iso <= 0);
        (void)focus_set;
        int failed = raw(file, dt, focus_mode, focus_diopters, ae_precapture, exposure_ns, iso,
                         variant, timeout_for(exposure_ns), out, OUT_SIZE);
        if (vf) vf(NULL, 0);                       /* the keys are for this shot only */
        if (failed) {
            emit(out);
            return 1;
        }
    }
    emit(out);
    return 0;
}

/* --- Lens distortion correction ("lensfix", docs/LENS-DISTORTION.md) -----
 * The setting (--lensfix on|off|default|FILE, the "lensfix" command) corrects the
 * viewfinder (drawn by the interface's GPU, from the model sent with the
 * "lensfix" event; the engine maps the taps back) and every JPEG: ours from the YUV stream
 * before it is compressed, the camera's after the engine wrote it
 * (decoded, corrected, compressed again, its metadata kept and a new Exif
 * thumbnail). The model is the phone's and camera's own file
 * (distortion_<maker>-<model>_cam<ID>.json: the user's device-profiles/
 * lens-distortion/, then /usr/share/rawfish-ir/lens-distortion/), or the
 * file given. None: nothing is corrected, and a warning says so. DNGs are
 * never touched.
 * "default" (the app's setting until the user picks on or off for this
 * camera, 0.3.11-563): the camera's own default, its device profile's
 * "lens_fix_default" (1 on the JP2's 18 mm), else off. The CLI resolves it
 * once the camera is known (lensfix_load_model), so the app needs no
 * knowledge of it before the session; the event's default= tells it, for
 * the menu's green ring. */
static double mono_ms(void);
static void jw_quote_into(char *buf, size_t n, const char *s);
static int g_lensfix;                        /* the setting in force: 1 on     */
static int g_lensfix_by_default;             /* the setting is "default": g_lensfix follows the camera's */
static int g_lensfix_default;                /* the open camera's default (its device profile's lens_fix_default) */
static char g_lensfix_file[1024];            /* a file given: it, not the phone's */
static ld_model_t g_ldm;                     /* the model, from the engine     */
static int g_ldm_have;
static char g_ldm_looked[300];               /* what was looked for (the warning) */
static int g_ldm_any = 1;                    /* a profile for some camera of this phone (the menu shows the column) */
static char g_lensfix_cam[16];               /* the open camera's id (its device profile's distortion_file) */

static int lensfix_active(void) { return g_lensfix && g_ldm_have; }

/* The engine's photo field (indraw_photo_field), or NULL with an older one. */
static lensfix_field_fn lensfix_field(void)
{
    return g_bridge_for_vendor ? (lensfix_field_fn)a_dlsym(g_bridge_for_vendor, "indraw_photo_field") : NULL;
}

/* Appends `,"key":value` (value raw JSON) to the JSON object in out. */
static void json_append(char *out, size_t n, const char *key, const char *value)
{
    char *end = strrchr(out, '}');
    size_t k;
    if (!end) return;
    k = (size_t)(end - out);
    snprintf(out + k, n - k, ",\"%s\":%s}", key, value);
}

/* Loads the model for the open camera (the file given, else the phone's)
 * and applies the setting. Said in the log; a warning in the output when
 * the correction is asked and no model is found. */
static void lensfix_load_model(void)
{
    typedef int (*load_fn)(const char *, const char *, const char *, char *, size_t);
    typedef int (*get_fn)(ld_model_t *);
    static char rep[OUT_SIZE];
    load_fn lf = g_bridge_for_vendor ? (load_fn)a_dlsym(g_bridge_for_vendor, "indraw_lensdist_load") : NULL;
    get_fn gf = g_bridge_for_vendor ? (get_fn)a_dlsym(g_bridge_for_vendor, "indraw_lensdist_get") : NULL;
    char pdir[1024], udir[1100] = "";
    const char *lk;
    g_ldm_have = 0;
    g_ldm_looked[0] = '\0';
    {   /* this camera's default (lens_fix_default in its device profile; 0 if absent) */
        int d = 0;
        if (g_lensfix_cam[0]) ov_int(g_lensfix_cam, "lens_fix_default", &d);
        g_lensfix_default = d == 1;
        if (g_lensfix_by_default) g_lensfix = g_lensfix_default;
    }
    if (!lf || !gf) { snprintf(g_ldm_looked, sizeof g_ldm_looked, "(this engine has no lens correction)"); return; }
    if (profile_dir(pdir, sizeof pdir) == 0) {
        snprintf(udir, sizeof udir, "%s/lens-distortion", pdir);
        mkdir(udir, 0755);                       /* where a user's own file goes */
    }
    {   /* the file name the device profile gives this camera, if any (one
         * file for every model name of a camera module, as shading_file) */
        typedef int (*name_fn)(const char *);
        name_fn nf = (name_fn)a_dlsym(g_bridge_for_vendor, "indraw_lensdist_name");
        char nm[200] = "";
        if (g_lensfix_cam[0]) ov_string(g_lensfix_cam, "distortion_file", nm, sizeof nm);
        if (nf) nf(nm);
    }
    lf(udir, "/usr/share/rawfish-ir/lens-distortion", g_lensfix_file, rep, sizeof rep);
    log_line("# lensfix: ", rep);
    g_ldm_have = gf(&g_ldm) == 0;
    {   /* a profile for any camera of this phone: the built names in either
         * folder, or a distortion_file of any camera in the device profiles */
        typedef int (*any_fn)(const char *, const char *, const char *);
        any_fn af = (any_fn)a_dlsym(g_bridge_for_vendor, "indraw_lensdist_any");
        char names[1024] = "";
        int which;
        for (which = 0; which < 2; ++which) {
            const char *t = ov_source(which), *p = t;
            while (p && (p = strstr(p, "\"distortion_file\"")) != NULL) {
                const char *a = strchr(p + 17, ':'), *q1 = a ? strchr(a, '"') : NULL, *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
                p += 17;
                if (q2 && q2 - q1 - 1 > 0 && q2 - q1 < 200 && strlen(names) + (size_t)(q2 - q1) + 1 < sizeof names)
                    snprintf(names + strlen(names), sizeof names - strlen(names), "%.*s\n", (int)(q2 - q1 - 1), q1 + 1);
            }
        }
        g_ldm_any = g_ldm_have || g_lensfix_file[0] || !af || af(udir, "/usr/share/rawfish-ir/lens-distortion", names);
    }
    if ((lk = strstr(rep, "\"looked_for\":\"")) != NULL) {
        snprintf(g_ldm_looked, sizeof g_ldm_looked, "%s", lk + 14);
        g_ldm_looked[strcspn(g_ldm_looked, "\"")] = '\0';
    }
}

/* The setting to the engine (the viewfinder); the reply in out. */
static void lensfix_apply(char *out)
{
    typedef int (*set_fn)(int);
    set_fn sf = g_bridge_for_vendor ? (set_fn)a_dlsym(g_bridge_for_vendor, "indraw_lensdist_set") : NULL;
    indraw_emit_fn em = g_bridge_for_vendor ? (indraw_emit_fn)a_dlsym(g_bridge_for_vendor, "indraw_emit") : NULL;
    if (sf) sf(g_lensfix);
    if (em) {   /* for the interface, which draws the viewfinder corrected: with
                 * the model bound to the active array (lensdist.h's ld_model_t) */
        char ev[512];
        if (g_lensfix && g_ldm_have)
            snprintf(ev, sizeof ev, "lensfix state=on any=1 default=%d aw=%d ah=%d fx=%.6f fy=%.6f cx=%.6f cy=%.6f k=%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g,%.9g\n",
                     g_lensfix_default, g_ldm.aw, g_ldm.ah, g_ldm.fx, g_ldm.fy, g_ldm.cx, g_ldm.cy,
                     g_ldm.k[0], g_ldm.k[1], g_ldm.k[2], g_ldm.k[3], g_ldm.k[4], g_ldm.k[5], g_ldm.k[6], g_ldm.k[7]);
        else snprintf(ev, sizeof ev, "lensfix state=%s any=%d default=%d\n", g_lensfix ? "unavailable" : "off", g_ldm_any, g_lensfix_default);
        em(ev);
    }
    if (g_lensfix && !g_ldm_have) {
        char msg[480];
        snprintf(msg, sizeof msg, "no lens distortion profile for this camera (%s): the viewfinder and the photos are not corrected", g_ldm_looked);
        log_line("# lensfix: WARNING ", msg);
        fprintf(stderr, "rawfish-ir-cli: warning: %s\n", msg);
        snprintf(out, OUT_SIZE, "{\"ok\":true,\"lensfix\":\"unavailable\",\"warning\":");
        jw_quote_into(out, OUT_SIZE, msg);
        snprintf(out + strlen(out), OUT_SIZE - strlen(out), "}");
    } else
        snprintf(out, OUT_SIZE, "{\"ok\":true,\"lensfix\":\"%s\"}", g_lensfix ? "on" : "off");
}

/* --- The colour shading fix of our JPG ("colourfix", colourfix.h) --------
 * The open camera's device profile may describe a colour cast that changes
 * with the distance from the centre (the JP2's 26 mm: a red centre, green
 * edges), a warmth and the vignetting; our JPGs are corrected by
 * it, after the merge and the noise filters, before the lens correction
 * (the frame still has the sensor's geometry). The setting (rawfish-ir.conf jpgColourFix,
 * the "colourfix" command) is on by default; a camera whose profile has no
 * jpg_colour_fix is not changed by it. The viewfinder is drawn with the
 * same correction (the "colourfix" event, colourfix_emit), so that it
 * shows what the photo will. The camera's own JPEG is not corrected.
 *
 * The white of each camera: the user's warmth and tint (Settings page;
 * "colourfix base"), else the profile's, apply whatever the setting
 * (they are the user's choice of colour, not a fix of the lens): on our
 * JPG by the camera itself where the device profile allows it
 * (photo_white_in_camera; android/photowhite.h), else here with the
 * rest; on the viewfinder with the rest; and on the DNG as its as-shot
 * white (colourfix_gains -> indraw_neutral_scale), its pixels untouched.
 * The camera's automatic white balance keeps running: a shift in the
 * camera itself would stop it (indraw_wb_manual freezes its gains). */
static int g_cfix_wanted = 1;                /* the setting: on                */
static colourfix_t g_cfix;                   /* what is applied (rebuilt by colourfix_rebuild) */
static char g_cfix_profile[1024];            /* the open camera's jpg_colour_fix ("" none) */
static int g_cfix_prof_warmth, g_cfix_prof_tint;  /* the profile's warmth and tint */
static int g_cfix_base_on, g_cfix_base_warmth, g_cfix_base_tint;  /* the user's, when sent */
static int g_cfix_effect = 100;              /* the profile's photo_white_effect: drawn so in the viewfinder */
static char g_cfix_cam[32];                  /* the open camera's id, for "wbbase" */
static int g_film_animate;                 /* its profile's film_animate, told with it ("filterbase") */

static int colourfix_active(void) { return g_cfix.on; }

/* Tells the interface, which draws the viewfinder with the same correction
 * (it must show what the photo will): "colourfix state=on" and the
 * description's words (colourfix_words), or state=off (the setting off, or
 * nothing to correct on this camera). */
static void colourfix_emit(void)
{
    indraw_emit_fn em = g_bridge_for_vendor ? (indraw_emit_fn)a_dlsym(g_bridge_for_vendor, "indraw_emit") : NULL;
    char ev[700], words[600];
    if (!em) return;
    if (colourfix_active()) {
        colourfix_words(&g_cfix, words, sizeof words);
        snprintf(ev, sizeof ev, "colourfix state=on %s\n", words);
    } else snprintf(ev, sizeof ev, "colourfix state=off\n");
    em(ev);
}

/* The white given to the engine (indraw_neutral_scale), for the photos to
 * come: the warmth, minus `less`, and the tint, minus `less_tint` (an HDR photo's;
 * 0 for the others). */
static void white_send(int less, int less_tint) { white_dev(less, less_tint, 0, 0); }
/* The same for a photo developed again, with Develop's temperature and tint,
 * -100..100: at 100 the temperature brings a picture balanced for the lamps to
 * daylight, or back at -100 (red against blue, 1.2 % a step, 3.3 times in all; from
 * 5500 K to a 2850 K lamp the JP2's own colour matrix gives 2.8); the tint is a finer matter,
 * 0.2 % of green a step. */
static void white_dev(int less, int less_tint, int temperature, int tint)
{
    typedef int (*neutral_scale_fn)(double, double, double);
    neutral_scale_fn ns = g_bridge_for_vendor ? (neutral_scale_fn)a_dlsym(g_bridge_for_vendor, "indraw_neutral_scale") : NULL;
    colourfix_t w = g_cfix;
    double gr, gg, gb;
    w.warmth -= less; w.tint -= less_tint; w.on = 1;    /* past 50 too: colourfix_gains takes any */
    colourfix_gains(&w, &gr, &gg, &gb);
    if (ns) ns(gr * exp(0.006 * temperature), gg * exp(-0.002 * tint), gb * exp(-0.006 * temperature));
}

/* What is applied, from its parts: the profile's description when the
 * setting is on, then the white (the user's warmth and tint, else the
 * profile's) -- later words replace earlier ones. The DNG's as-shot white
 * follows (white_send: the warmth and the tint alone). */
static void colourfix_rebuild(void)
{
    char spec[1200], err[160];
    snprintf(spec, sizeof spec, "%s warmth=%d tint=%d effect=%d", g_cfix_wanted ? g_cfix_profile : "",
             g_cfix_base_on ? g_cfix_base_warmth : g_cfix_prof_warmth, g_cfix_base_on ? g_cfix_base_tint : g_cfix_prof_tint, g_cfix_effect);
    if (colourfix_parse(spec, &g_cfix, err, sizeof err)) memset(&g_cfix, 0, sizeof g_cfix);   /* checked at load: cannot fail */
    white_send(0, 0);
}

/* Tells the interface the open camera's default white ("wbbase camera=ID
 * warmth=W tint=T", the profile's), which it answers with the user's
 * ("colourfix base"). Sent again with every "colourfix on|off": the one
 * sent at the camera's open goes out before the interface reads the
 * stream (patch 0655: it was lost, and the user's white never sent). */
static void colourfix_emit_default(void)
{
    indraw_emit_fn em = g_bridge_for_vendor ? (indraw_emit_fn)a_dlsym(g_bridge_for_vendor, "indraw_emit") : NULL;
    char ev[160];
    if (!em || !g_cfix_cam[0]) return;
    /* the filters' default on this phone, by the same way (patch 0701) */
    snprintf(ev, sizeof ev, "filterbase film_animate=%d\n", g_film_animate);
    em(ev);
    snprintf(ev, sizeof ev, "wbbase camera=%s warmth=%d tint=%d\n", g_cfix_cam, g_cfix_prof_warmth, g_cfix_prof_tint);
    em(ev);
}

/* Reads the open camera's description from its device profile (logged),
 * forgets the previous camera's white, and tells the interface this
 * camera's default white (colourfix_emit_default). Tells the engine whether
 * this camera's profile lets our JPG's white be asked of the camera. */
static void colourfix_load(const char *id)
{
    typedef void (*photo_white_fn)(int);
    photo_white_fn pw = g_bridge_for_vendor ? (photo_white_fn)a_dlsym(g_bridge_for_vendor, "indraw_set_photo_white") : NULL;
    int in_camera = 0;
    char spec[1024] = "", err[160], msg[1400];
    colourfix_t cf;
    snprintf(g_cfix_cam, sizeof g_cfix_cam, "%s", id ? id : "");
    g_cfix_profile[0] = '\0';
    g_cfix_prof_warmth = g_cfix_prof_tint = 0;
    g_cfix_base_on = 0;
    if (id && ov_string(id, "jpg_colour_fix", spec, sizeof spec)) {
        if (colourfix_parse(spec, &cf, err, sizeof err)) {
            snprintf(msg, sizeof msg, "device profile: jpg_colour_fix for camera %s: %s -- not corrected", id, err);
            ov_log(msg);
        } else {
            snprintf(g_cfix_profile, sizeof g_cfix_profile, "%s", spec);
            g_cfix_prof_warmth = cf.warmth; g_cfix_prof_tint = cf.tint;
            snprintf(msg, sizeof msg, "colour fix (device profile) for camera %s: %s%s", id, spec,
                     g_cfix_wanted ? "" : " (the setting is off: the warmth and tint only)");
            log_line("# ", msg);
        }
    }
    g_film_animate = 0;
    if (id) ov_int(id, "film_animate", &g_film_animate);
    if (id) ov_int(id, "photo_white_in_camera", &in_camera);
    /* A camera that applies the white itself applies it before its colour
     * matrix: stronger in the picture than the same gains on the finished
     * one. The viewfinder, and a frame corrected afterwards, follow. */
    g_cfix_effect = 100;
    if (in_camera == 1) ov_int(id, "photo_white_effect", &g_cfix_effect);
    if (pw) pw(in_camera == 1);
    g_hdr_warmth_less = g_hdr_tint_less = 0;
    if (id) ov_int(id, "hdr_warmth_less", &g_hdr_warmth_less);
    if (id) ov_int(id, "hdr_tint_less", &g_hdr_tint_less);
    colourfix_rebuild();
    colourfix_emit_default();
}

/* "colourfix on|off|status", "colourfix base W T", "colourfix base off" */
static int cmd_colourfix(char **save, char *out)
{
    char *a = strtok_r(NULL, " \t\r\n", save);
    const int prof = g_cfix_profile[0] != '\0';
    if (a && (!strcmp(a, "on") || !strcmp(a, "off"))) {
        g_cfix_wanted = !strcmp(a, "on"); colourfix_rebuild(); colourfix_emit();
        colourfix_emit_default();                /* the interface's start sends this: it reads by now */
    }
    else if (a && !strcmp(a, "base")) {
        char *w = strtok_r(NULL, " \t\r\n", save), *t = strtok_r(NULL, " \t\r\n", save), *e1 = NULL, *e2 = NULL;
        long wv = 0, tv = 0;
        if (w && !strcmp(w, "off") && !t) g_cfix_base_on = 0;
        else {
            if (w) wv = strtol(w, &e1, 10);
            if (t) tv = strtol(t, &e2, 10);
            if (!w || !t || *e1 || *e2 || wv < -50 || wv > 50 || tv < -50 || tv > 50) {
                emit("{\"ok\":false,\"error\":\"colourfix base: W T (each -50..50) or off\"}");
                return 1;
            }
            g_cfix_base_on = 1; g_cfix_base_warmth = (int)wv; g_cfix_base_tint = (int)tv;
        }
        colourfix_rebuild();
        colourfix_emit();
    }
    else if (a && strcmp(a, "status")) { emit("{\"ok\":false,\"error\":\"colourfix: on, off, base or status\"}"); return 1; }
    snprintf(out, OUT_SIZE, "{\"ok\":true,\"colourfix\":\"%s\",\"profile\":%s,\"strength\":%d,\"warmth\":%d,\"tint\":%d,"
             "\"vignette\":%d,\"pivot\":%d,\"base\":%s,\"profile_warmth\":%d,\"profile_tint\":%d}",
             !g_cfix_wanted ? "off" : prof ? "on" : "unavailable", prof ? "true" : "false",
             g_cfix_wanted && prof ? g_cfix.strength : 0, g_cfix.warmth, g_cfix.tint,
             g_cfix_wanted && g_cfix.vig_rings > 0 ? g_cfix.vignette : 0, g_cfix_wanted && g_cfix.vig_rings > 0 ? g_cfix.pivot : 0,
             g_cfix_base_on ? "true" : "false", g_cfix_prof_warmth, g_cfix_prof_tint);
    emit(out);
    return 0;
}

/* "lensfix on|off|default|status|file=PATH|file=" (default: the camera's
 * own, see g_lensfix_by_default) */
static int cmd_lensfix(char **save, char *out)
{
    char *a = strtok_r(NULL, " \t\r\n", save);
    if (!a || !strcmp(a, "status")) {
        snprintf(out, OUT_SIZE, "{\"ok\":true,\"lensfix\":\"%s\",\"profile\":%s,\"default\":%s,\"by_default\":%s}",
                 g_lensfix ? (g_ldm_have ? "on" : "unavailable") : "off", g_ldm_have ? "true" : "false",
                 g_lensfix_default ? "true" : "false", g_lensfix_by_default ? "true" : "false");
        emit(out);
        return 0;
    }
    if (!strcmp(a, "on") || !strcmp(a, "off")) { g_lensfix = !strcmp(a, "on"); g_lensfix_by_default = 0; }
    else if (!strcmp(a, "default")) { g_lensfix_by_default = 1; g_lensfix = g_lensfix_default; }
    else if (!strncmp(a, "file=", 5)) {
        snprintf(g_lensfix_file, sizeof g_lensfix_file, "%s", a + 5);
        if (a[5]) { g_lensfix = 1; g_lensfix_by_default = 0; }
        lensfix_load_model();
    } else { emit("{\"ok\":false,\"error\":\"lensfix: on, off, default, status or file=PATH\"}"); return 1; }
    lensfix_apply(out);
    emit(out);
    return 0;
}

/* After the engine wrote a camera JPEG: corrected in place, when on. Adds
 * "lensfix" to the reply in out; the file's "written" event, held, goes. */
static void lensfix_camera_jpeg_now(const char *path, int quality, char *out, int ok)
{
    char msg[300];
    if (ok && lensfix_active()) {
        double t0 = mono_ms();
        typedef int (*rot_fn)(void);
        rot_fn rf = g_bridge_for_vendor ? (rot_fn)a_dlsym(g_bridge_for_vendor, "indraw_photo_rotation") : NULL;
        if (lensfix_jpeg_file(&g_ldm, lensfix_field(), rf ? rf() : -1, path, path, quality, msg, sizeof msg) == 0) {
            char v[64];
            snprintf(v, sizeof v, "{\"ms\":%.0f}", mono_ms() - t0);
            if (out) json_append(out, OUT_SIZE, "lensfix", v);
        } else {
            char line[1600], q[400] = "";
            snprintf(line, sizeof line, "%s not corrected: %s", path, msg);
            log_line("# lensfix: ", line);
            jw_quote_into(q, sizeof q, msg);
            if (out) { char v[440]; snprintf(v, sizeof v, "{\"error\":%s}", q); json_append(out, OUT_SIZE, "lensfix", v); }
        }
    }
    ctl_release_written(path);
}

/* A series from one shutter press (a bracket, JPG + DNG above all): its
 * camera JPEGs corrected once the whole series is taken, not between the
 * shots (about 0.2 s to 1 s each, which spaced the shots and delayed the
 * DNG series). Their "written" events stay held until then. */
#define LF_LATER_MAX 8
static struct { char path[1200]; int quality; } g_lf_later[LF_LATER_MAX];
static int g_lf_defer, g_lf_nlater;

static void lensfix_camera_jpeg(const char *path, int quality, char *out, int ok)
{
    if (ok && lensfix_active() && g_lf_defer && g_lf_nlater < LF_LATER_MAX && strlen(path) < sizeof g_lf_later[0].path) {
        snprintf(g_lf_later[g_lf_nlater].path, sizeof g_lf_later[0].path, "%s", path);
        g_lf_later[g_lf_nlater++].quality = quality;
        if (out) json_append(out, OUT_SIZE, "lensfix", "{\"later\":true}");
        return;
    }
    lensfix_camera_jpeg_now(path, quality, out, ok);
}

/* The series' JPEGs, corrected now (the end of the series). */
static void lensfix_later_flush(void)
{
    int k, n = g_lf_nlater;
    double t0 = mono_ms();
    g_lf_defer = 0;
    g_lf_nlater = 0;
    for (k = 0; k < n; ++k) lensfix_camera_jpeg_now(g_lf_later[k].path, g_lf_later[k].quality, NULL, access(g_lf_later[k].path, F_OK) == 0);
    if (n) {
        char line[96];
        snprintf(line, sizeof line, "%d JPEG(s) of the series corrected after it, %.0f ms", n, mono_ms() - t0);
        log_line("# lensfix: ", line);
    }
}

/* Handles one "jpeg ..." line (tokens after "jpeg" come from strtok_r). */
static int cmd_jpeg(indraw_jpeg_fn jpeg, char **save, char *out)
{
    char *prefix = strtok_r(NULL, " \t\r\n", save); /* filename prefix (1st)   */
    char file[1200];                                  /* built timestamped path  */
    char *tok;
    int quality = 95, nr = -1, edge = -1, iso = 0, variant = 0, v;
    int focus_mode = F_KEEP, easy = 0, force_ms = 0; /* default: keep the auto focus */
    float focus_diopters = 0.0f;
    int64_t exposure_ns = 0;
    struct timespec now;
    if (!prefix) { emit("{\"ok\":false,\"error\":\"jpeg: missing NAME\"}"); return 1; }
    if (!valid_name(prefix)) {
        emit("{\"ok\":false,\"error\":\"jpeg: invalid name (letters, digits, - _ only)\"}");
        return 1;
    }
    clock_gettime(CLOCK_REALTIME, &now);          /* one instant for the name     */
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {   /* key=value options    */
        if (!strcmp(tok, "ms=1")) force_ms = 1;   /* a bracket's: _mmm always    */
        else if (!strcmp(tok, "ms=0")) force_ms = 0;
        else if (!strncmp(tok, "q=", 2)) quality = atoi(tok + 2);
        else if (!strncmp(tok, "exp=", 4)) {
            if (!parse_exposure(tok + 4, &exposure_ns)) {
                emit("{\"ok\":false,\"error\":\"jpeg: bad exp\"}");
                return 1;
            }
        }
        else if (!strncmp(tok, "iso=", 4)) {
            if (!PARSE_ISO(tok, iso)) { emit("{\"ok\":false,\"error\":\"jpeg: bad iso\"}"); return 1; }
        }
        else if ((v = parse_variant(tok))) variant |= v;
        else if (lookup(k_noise, tok, &nr)) continue;   /* a *_noise name       */
        else if (lookup(k_edge, tok, &edge)) continue;  /* a *_edge name        */
        else if (!strncmp(tok, "focus=", 6)) {
            if (!parse_focus(tok + 6, &focus_mode, &focus_diopters)) {
                emit("{\"ok\":false,\"error\":\"jpeg: bad focus\"}");
                return 1;
            }
        }
        else if (!strcmp(tok, "easy")) easy = 1;   /* combined AF + AE (one call) */
        else { emit("{\"ok\":false,\"error\":\"jpeg: unknown option\"}"); return 1; }
    }
    /* The name once the options are read (ms=), at the instant taken above. */
    if (build_output_path_ms(prefix, "jpg", &now, force_ms, file, sizeof file)) {
        emit("{\"ok\":false,\"error\":\"jpeg: cannot build output path\"}");
        return 1;
    }
    if (quality < 1 || quality > 100) {
        emit("{\"ok\":false,\"error\":\"jpeg: bad value\"}");
        return 1;
    }
    /* "easy" = the combined convenience path: one-shot AF + AE precapture. It is
     * the only command allowed to combine; everything else stays atomic. Without
     * it, the default is all-auto (keep continuous focus; AE precapture when the
     * exposure is auto). */
    {
        int fmode = easy ? F_AUTO : focus_mode;
        int ae_precapture = easy || (exposure_ns <= 0 && iso <= 0);
        if (lensfix_active()) ctl_hold_written(file);   /* told once corrected */
        if (jpeg(file, quality, nr, edge, fmode, focus_diopters, ae_precapture,
                 exposure_ns, iso, variant, timeout_for(exposure_ns), out, OUT_SIZE)) {
            lensfix_camera_jpeg(file, quality, NULL, 0);
            emit(out);
            return 1;
        }
    }
    lensfix_camera_jpeg(file, quality, out, 1);
    emit(out);
    return 0;
}

static double mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
}
/* Appends s to buf as a JSON string (quotes, backslashes and control
 * characters escaped). */
static void jw_quote_into(char *buf, size_t n, const char *s)
{
    size_t k = strlen(buf);
    if (k + 1 >= n) return;
    buf[k++] = '"';
    for (; *s && k + 7 < n; ++s) {
        unsigned char ch = (unsigned char)*s;
        if (ch == '"' || ch == '\\') { buf[k++] = '\\'; buf[k++] = (char)ch; }
        else if (ch < 0x20) k += (size_t)snprintf(buf + k, n - k, "\\u%04x", ch);
        else buf[k++] = (char)ch;
    }
    buf[k++] = '"'; buf[k] = '\0';
}

/* Handles one "yuv NAME [q=Q] [n=N] [ev=..] [exp=SEC iso=N] [focus=...]
 * [save=yuv]" line: one or several full-resolution YUV frames from the
 * engine (the camera's noise reduction and sharpening off); the first is
 * compressed here with libjpeg, Exif added by exifwrite.c, and written like
 * a JPEG; save=yuv writes every frame as it is. */
/* Writes frame f as NAME-fK: the planes as they are (.yuv, planar 4:2:0, Y
 * then U then V) and a .json beside it. */
static int yuv_save_frame(const char *prefix, int k, const struct timespec *now, const ir_yuv_t *f, int64_t ts, float ev)
{
    char name[220], path[1200], jpath[1216], json[512];
    FILE *fp;
    snprintf(name, sizeof name, "%s-f%d", prefix, k + 1);
    if (build_output_path(name, "yuv", now, path, sizeof path)) return -1;
    fp = fopen(path, "wb");
    if (!fp) return -1;
    if (fwrite(f->y, 1, (size_t)f->w * f->h, fp) != (size_t)f->w * f->h ||
        fwrite(f->u, 1, (size_t)(f->w / 2) * (f->h / 2), fp) != (size_t)(f->w / 2) * (f->h / 2) ||
        fwrite(f->v, 1, (size_t)(f->w / 2) * (f->h / 2), fp) != (size_t)(f->w / 2) * (f->h / 2)) { fclose(fp); unlink(path); return -1; }
    if (fclose(fp)) { unlink(path); return -1; }
    if (snprintf(jpath, sizeof jpath, "%s.json", path) >= (int)sizeof jpath) return -1;
    snprintf(json, sizeof json, "{\"format\":\"yuv420p\",\"width\":%d,\"height\":%d,\"orientation_deg\":%d,"
             "\"exposure_ns\":%lld,\"iso\":%d,\"ev\":%.2f,\"timestamp_ns\":%lld,\"make\":\"%s\",\"model\":\"%s\"}\n",
             f->w, f->h, f->orientation_deg, (long long)f->exposure_ns, f->iso, (double)ev, (long long)ts, f->make, f->model);
    fp = fopen(jpath, "w");
    if (!fp) return -1;
    fputs(json, fp);
    return fclose(fp) ? -1 : 0;
}

/* Our JPG's luminance noise filter when a yuv command gives no luma= (the
 * app always sends one; for a command typed by hand): this camera's default
 * (jpg_default_csv: the device profile's "jpg_luma_nr", else 0), read at
 * the stream's start. */
static int g_luma_default = 0;

/* One integer of camera `id`'s device profile (the user's override-hal.json
 * first, then the shipped profile), when it is one of `allowed`; `def` when
 * the key is absent, and when it is not (said in the log). */
static int profile_choice(const char *id, const char *key, const int *allowed, int n, int def)
{
    long long v = read_override_i64(id, key, LLONG_MIN);
    char msg[200];
    int i;
    if (v == LLONG_MIN) return def;
    for (i = 0; i < n; ++i) if (v == allowed[i]) return (int)v;
    snprintf(msg, sizeof msg, "device profile: %s = %lld for camera %s is not one of its values -- ignored, %d kept", key, v, id, def);
    ov_log(msg);
    return def;
}

/* Our JPG's processing by default on camera `id` (0.3.11), into csv as
 * "frames,colour,moire,luma,sharpen": the device profile's per-camera keys
 * jpg_merge_frames (0: auto, by the ISO; 1 2 4 8), jpg_colour_nr (0..5), jpg_moire (0..4),
 * jpg_luma_nr (0..3) and jpg_sharpen (0..5); each absent, or not one of its
 * values, is the app's own default (JPG_DEFAULT_BUILTIN in the engine:
 * auto,2,0,0,3). The engine reports it in the caps line: the menu's defaults,
 * what "default" means for this camera in rawfish-ir.conf.
 * Returns the luma level (for g_luma_default). */
static int jpg_default_csv(const char *id, char *csv, size_t n)
{
    static const int k_frames[] = { 0, 1, 2, 4, 8 };
    static const int k_0_5[] = { 0, 1, 2, 3, 4, 5 };
    char fr[8] = "auto";
    int luma;
    const int frames = profile_choice(id, "jpg_merge_frames", k_frames, 5, 0);
    if (frames) snprintf(fr, sizeof fr, "%d", frames);
    luma = profile_choice(id, "jpg_luma_nr", k_0_5, 4, profile_choice(id, "luma_nr", k_0_5, 4, 0));
    snprintf(csv, n, "%s,%d,%d,%d,%d",
             fr,
             profile_choice(id, "jpg_colour_nr", k_0_5, 6, 2),
             profile_choice(id, "jpg_moire", k_0_5, 5, 0),
             luma,
             profile_choice(id, "jpg_sharpen", k_0_5, 6, 3));
    return luma;
}

/* --- The filters' effects ("fx", docs/FILTERS.md; patches 0581, 0583) -----
 * The bleach bypass, the vignette, the film grain and the soft focus, 0..100 %
 * each (0: off), applied just before our JPG is compressed (looks.h): not to
 * the camera's own JPEG, nor to a DNG. */
static int g_fx_bleach, g_fx_vignette, g_fx_grain, g_fx_soft;
/* The adjustments (adjust.h; patch 0671): set by the same command, but
 * applied early, on the merged frame, not with the effects above. */
static adjust_t g_adjust;
static int g_fx_super8;                       /* the Super 8 effect (patch 0584), 0..100 */
static int g_fx_super8_on;                    /* the film on even at 0: its gate (super8on=1, patch 0590) */
static int g_fx_rolapoid;                     /* the Rolapoid effect (patch 0695), 0..100 */
static int g_fx_rolapoid_on;                  /* on even at 0: the plain square in its card (rolapoidon=1) */
#define FX_ROLAPOID (g_fx_rolapoid > 0 || g_fx_rolapoid_on)
/* A Super 8 film and an instant photo each have their frame: the Rolapoid on,
 * the film is not drawn (the app turns one off with the other). */
#define FX_SUPER8 ((g_fx_super8 > 0 || g_fx_super8_on) && !FX_ROLAPOID)
static int g_fx_leaks;                        /* the light leaks (patch 0586), 0..100 */
/* patch 0589: the toning and its toner (sepia among them since patch 0611),
 * the split toning and its pair (tones.h), 0..100 % each; the toner and the
 * pair by index */
static int g_fx_tone, g_fx_toner, g_fx_split, g_fx_pair;
static int g_fx_grain_size = 1;               /* the grain's size (grain.h), "400" (patch 0611) */
/* The viewfinder's moment ("fx moment", patch 0588): the seeds of its
 * Super 8 film and light leaks and the frames it stepped them, sent by the
 * app before a shutter press so that the photo shows the very frame the
 * viewfinder showed (super8_replay, leaks_replay). Used by the photos of
 * the next press (or the next typed yuv), then forgotten: without it a
 * photo takes a moment chosen by chance. */
static int g_moment_s8, g_moment_lk;          /* given */
static uint32_t g_moment_s8_seed, g_moment_s8_steps, g_moment_lk_seed, g_moment_lk_steps;
#define MOMENT_MAX_STEPS 20000000u            /* about a week of viewfinder at 30 frames a second */

/* "fx [bleach=0..100] [vignette=0..100] [grain=0..100] [soft=0..100]
 * [super8=0..100] [leaks=0..100] [tone=0..100] [toner=NAME] [grainsize=NAME]
 * [split=0..100] [pair=NAME] [rolapoid=0..100] [rolapoidon=0|1] [haze=0..100] [contrast=-100..100]
 * [vibrance=-100..100] [saturation=-100..100]" | "fx off" | "fx status" |
 * "fx moment [s8=SEED:STEPS] [lk=SEED:STEPS]" (patch 0588) */
static int cmd_fx(char **save, char *out)
{
    char *tok, msg[460];
    int bleach = -1, vignette = -1, grain = -1, soft = -1, super8 = -1, leaks = -1, off = 0;
    int tone = -1, split = -1, toner = -1, pair = -1, super8on = -1, gsize = -1;
    int rolapoid = -1, rolapoidon = -1;
    adjust_t adj = g_adjust;                     /* the adjustments: taken only if the whole line is right */
    int adj_set = 0;
    tok = strtok_r(NULL, " \t\r\n", save);
    if (tok && !strcmp(tok, "moment")) {         /* fx moment [s8=SEED:STEPS] [lk=SEED:STEPS] */
        g_moment_s8 = g_moment_lk = 0;
        while ((tok = strtok_r(NULL, " \t\r\n", save))) {
            unsigned long sd, n;
            char *e;
            const int s8 = !strncmp(tok, "s8=", 3), lk = !strncmp(tok, "lk=", 3);
            if (!s8 && !lk) goto moment_bad;
            sd = strtoul(tok + 3, &e, 10);
            if (*e != ':') goto moment_bad;
            n = strtoul(e + 1, &e, 10);
            if (*e || sd > 0xffffffffUL || n > MOMENT_MAX_STEPS) goto moment_bad;
            if (s8) { g_moment_s8 = 1; g_moment_s8_seed = (uint32_t)sd; g_moment_s8_steps = (uint32_t)n; }
            else { g_moment_lk = 1; g_moment_lk_seed = (uint32_t)sd; g_moment_lk_steps = (uint32_t)n; }
        }
        snprintf(out, OUT_SIZE, "{\"ok\":true,\"moment\":{\"super8\":%s,\"leaks\":%s}}",
                 g_moment_s8 ? "true" : "false", g_moment_lk ? "true" : "false");
        emit(out);
        return 0;
moment_bad:
        g_moment_s8 = g_moment_lk = 0;
        emit("{\"ok\":false,\"error\":\"fx moment: [s8=SEED:STEPS] [lk=SEED:STEPS] (STEPS at most 20000000)\"}");
        return 1;
    }
    for (; tok; tok = strtok_r(NULL, " \t\r\n", save)) {
        int *dst = !strncmp(tok, "bleach=", 7) ? &bleach : !strncmp(tok, "vignette=", 9) ? &vignette
                 : !strncmp(tok, "grain=", 6) ? &grain : !strncmp(tok, "soft=", 5) ? &soft
                 : !strncmp(tok, "super8=", 7) ? &super8 : !strncmp(tok, "leaks=", 6) ? &leaks
                 : !strncmp(tok, "tone=", 5) ? &tone
                 : !strncmp(tok, "split=", 6) ? &split : !strncmp(tok, "super8on=", 9) ? &super8on
                 : !strncmp(tok, "rolapoid=", 9) ? &rolapoid : !strncmp(tok, "rolapoidon=", 11) ? &rolapoidon : NULL;
        if (!strcmp(tok, "off")) { off = 1; continue; }
        if (!strcmp(tok, "status")) continue;
        if (!strncmp(tok, "grainsize=", 10)) {          /* by name (grain.h) */
            gsize = grain_size_find(tok + 10);
            if (gsize < 0) { emit("{\"ok\":false,\"error\":\"fx: grainsize= 100, 400, 1600 or 3200\"}"); return 1; }
            continue;
        }
        if (!strncmp(tok, "toner=", 6) || !strncmp(tok, "pair=", 5)) {   /* by name (tones.h) */
            const int t = tok[0] == 't';
            const int k = t ? tones_find(tok + 6) : splits_find(tok + 5);
            if (k < 0) {
                emit(t ? "{\"ok\":false,\"error\":\"fx: toner= sepia, selenium, blue, copper, green or platinum\"}"
                       : "{\"ok\":false,\"error\":\"fx: pair= teal-orange, blue-yellow, purple-gold or green-magenta\"}");
                return 1;
            }
            if (t) toner = k; else pair = k;
            continue;
        }
        {   /* the adjustments: 0..100 for the haze, -100..100 for the others */
            int *ad = !strncmp(tok, "haze=", 5) ? &adj.haze : !strncmp(tok, "contrast=", 9) ? &adj.contrast
                    : !strncmp(tok, "vibrance=", 9) ? &adj.vibrance : !strncmp(tok, "saturation=", 11) ? &adj.saturation : NULL;
            if (ad) {
                char *e, *q = strchr(tok, '=') + 1;
                const long v = strtol(q, &e, 10);
                if (e == q || *e || v < (ad == &adj.haze ? 0 : -100) || v > 100) {
                    emit("{\"ok\":false,\"error\":\"fx: haze= takes 0..100; contrast=, vibrance= and saturation= take -100..100\"}");
                    return 1;
                }
                *ad = (int)v; adj_set = 1;
                continue;
            }
        }
        if (dst) {
            char *e;
            long v = strtol(strchr(tok, '=') + 1, &e, 10);
            if (*e || v < 0 || v > 100) { emit("{\"ok\":false,\"error\":\"fx: bleach=, vignette=, grain=, soft=, super8=, leaks=, tone=, split= and rolapoid= take 0..100\"}"); return 1; }
            *dst = (int)v;
            continue;
        }
        emit("{\"ok\":false,\"error\":\"fx: [bleach=0..100] [vignette=0..100] [grain=0..100] [soft=0..100] [super8=0..100] [leaks=0..100] [tone=0..100] [toner=NAME] [grainsize=NAME] [split=0..100] [pair=NAME] [rolapoid=0..100] [haze=0..100] [contrast=-100..100] [vibrance=-100..100] [saturation=-100..100], off, status or moment\"}");
        return 1;
    }
    if (super8on > 1) { emit("{\"ok\":false,\"error\":\"fx: super8on= takes 0 or 1\"}"); return 1; }
    if (rolapoidon > 1) { emit("{\"ok\":false,\"error\":\"fx: rolapoidon= takes 0 or 1\"}"); return 1; }
    if (off) g_fx_rolapoid = g_fx_rolapoid_on = 0;
    if (off) g_fx_bleach = g_fx_vignette = g_fx_grain = g_fx_soft = g_fx_super8 = g_fx_super8_on = g_fx_leaks = g_fx_tone = g_fx_split = 0;
    if (off) { adjust_t z = { 0, 0, 0, 0 }; if (!adj_set) adj = z; }
    g_adjust = adj;
    if (bleach >= 0) g_fx_bleach = bleach;
    if (vignette >= 0) g_fx_vignette = vignette;
    if (grain >= 0) g_fx_grain = grain;
    if (soft >= 0) g_fx_soft = soft;
    if (super8 >= 0) g_fx_super8 = super8;
    if (super8on >= 0) g_fx_super8_on = super8on;
    if (rolapoid >= 0) g_fx_rolapoid = rolapoid;
    if (rolapoidon >= 0) {
        char path[1200], bad[200] = "";
        rolapoid_set_t s;
        /* turned on: its settings file made if it is not there yet, and what
         * cannot be used in it said now */
        if (rolapoidon && !g_fx_rolapoid_on && rolapoid_path(path, sizeof path, 0) == 0) {
            const int wrong = rolapoid_load(path, &s, bad, sizeof bad);
            if (wrong < 0) log_line("# rolapoid: ", "rolapoid.conf cannot be read or made: its default values");
            else if (wrong > 0) { snprintf(msg, sizeof msg, "rolapoid.conf: not understood, the default instead: %s", bad); log_line("# rolapoid: ", msg); }
        }
        g_fx_rolapoid_on = rolapoidon;
    }
    if (leaks >= 0) g_fx_leaks = leaks;
    if (gsize >= 0) g_fx_grain_size = gsize;
    if (tone >= 0) g_fx_tone = tone;
    if (split >= 0) g_fx_split = split;
    if (toner >= 0) g_fx_toner = toner;
    if (pair >= 0) g_fx_pair = pair;
    if (off || adj_set || bleach >= 0 || vignette >= 0 || grain >= 0 || soft >= 0 || super8 >= 0 || leaks >= 0
        || gsize >= 0 || tone >= 0 || split >= 0 || toner >= 0 || pair >= 0 || super8on >= 0
        || rolapoid >= 0 || rolapoidon >= 0) {
        snprintf(msg, sizeof msg, "bleach bypass %d %%, vignette %d %%, grain %d %% (%s), soft focus %d %%, Super 8 %d %%%s, light leaks %d %%, "
                 "toning %s %d %%, split toning %s %d %%, Rolapoid %d %%%s; haze removal %d %%, contrast %+d, vibrance %+d, saturation %+d",
                 g_fx_bleach, g_fx_vignette, g_fx_grain, grain_size_name(g_fx_grain_size), g_fx_soft, g_fx_super8, g_fx_super8_on ? " (on)" : "", g_fx_leaks,
                 tones_name(g_fx_toner), g_fx_tone, splits_name(g_fx_pair), g_fx_split, g_fx_rolapoid, g_fx_rolapoid_on ? " (on)" : "",
                 g_adjust.haze, g_adjust.contrast, g_adjust.vibrance, g_adjust.saturation);
        log_line("# fx: ", msg);
    }
    snprintf(out, OUT_SIZE, "{\"ok\":true,\"bleach\":%d,\"vignette\":%d,\"grain\":%d,\"soft\":%d,\"super8\":%d,\"super8on\":%d,\"leaks\":%d,"
             "\"grainsize\":\"%s\",\"tone\":%d,\"toner\":\"%s\",\"split\":%d,\"pair\":\"%s\",\"rolapoid\":%d,\"rolapoidon\":%d,"
             "\"haze\":%d,\"contrast\":%d,\"vibrance\":%d,\"saturation\":%d}",
             g_fx_bleach, g_fx_vignette, g_fx_grain, g_fx_soft, g_fx_super8, g_fx_super8_on, g_fx_leaks,
             grain_size_name(g_fx_grain_size), g_fx_tone, tones_name(g_fx_toner), g_fx_split, splits_name(g_fx_pair), g_fx_rolapoid, g_fx_rolapoid_on,
             g_adjust.haze, g_adjust.contrast, g_adjust.vibrance, g_adjust.saturation);
    emit(out);
    return 0;
}

/* "hdrload off": the photo opened is dropped, and the pictures shown of it. */
static int hdr_unload(void *bridge)
{
    typedef void (*drop_fn)(void);
    static const char *const kind[2] = { "now", "start" };
    drop_fn drop = (drop_fn)a_dlsym(bridge, "indraw_hdr_drop");
    const char *home = getenv("HOME");
    char path[600];
    int i;
    if (!drop) { emit("{\"ok\":false,\"error\":\"hdrload: not in this engine\"}"); return 1; }
    drop();
    g_dev.on = 0;
    for (i = 0; i < 8 && home; ++i) {
        snprintf(path, sizeof path, "%s/.cache/com.rawfish/rawfish-ir/hdrpreview-%s-%d.jpg", home, kind[i / 4], i % 4);
        unlink(path);
    }
    emit("{\"ok\":true,\"hdrload\":\"off\"}");
    return 0;
}
/* The pictures the sliders show (HdrTuner.qml), as JPEGs in
 * the app's cache, and the event "hdrpreview kind=K full=0|1 path=P ms=T"
 * (P empty: it failed; the sliders wait for it). No lens fix, no noise filter,
 * no filter: the look alone. Several names in turn, so that a
 * picture still being read is not written over. */
static int hdr_show(void *bridge, const char *kind, int full, const ir_yuv_t *f, double t0)
{
    static unsigned turns[2];                    /* one count per kind: a new name each time */
    unsigned *turn = &turns[kind[0] == 's'];
    indraw_emit_fn em = (indraw_emit_fn)a_dlsym(bridge, "indraw_emit");
    const char *home = getenv("HOME");
    char path[600] = "", ev[760];
    uint8_t *jpg = NULL;
    unsigned long len = 0;
    exif_info_t ex;
    int rc = -1;
    if (f) {
        snprintf(path, sizeof path, "%s/.cache/com.rawfish/rawfish-ir/hdrpreview-%s-%u.jpg", home ? home : "", kind, ++*turn % 4);
        rc = yuv_encode_jpeg(f, 92, &jpg, &len);
        memset(&ex, 0, sizeof ex);
        ex.orientation = f->orientation_deg == 90 ? 6 : f->orientation_deg == 180 ? 3 : f->orientation_deg == 270 ? 8 : 1;
        if (!rc) rc = exif_write_jpeg(path, jpg, len, &ex);
        free(jpg);
    }
    if (em) {
        snprintf(ev, sizeof ev, "hdrpreview kind=%s full=%d path=%s ms=%.0f\n", kind, full, rc ? "" : path, mono_ms() - t0);
        em(ev);
    }
    return rc;
}
/* "hdrpreview [start] [full]": the photo of hdrload developed with the look of now,
 * small or whole; start: with the one it was opened with, to compare. */
static int cmd_hdrpreview(void *bridge, char **save, char *out)
{
    typedef int (*again_fn)(int, const adjust_t *, ir_yuv_t *, char *, size_t);
    typedef void (*yuvfree_fn)(ir_yuv_t *);
    again_fn fn = (again_fn)a_dlsym(bridge, "indraw_hdr_again");
    yuvfree_fn yfree = (yuvfree_fn)a_dlsym(bridge, "indraw_yuv_free");
    const double t0 = mono_ms();
    adjust_t adj;
    const char *tok;
    const int *v = g_hdr_said;
    ir_yuv_t f;
    int rc, start = 0, full = 0;
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strcmp(tok, "start")) start = 1;
        else if (!strcmp(tok, "full")) full = 1;
        else { emit("{\"ok\":false,\"error\":\"hdrpreview: start, full\"}"); return 1; }
    }
    if (!fn || !yfree) { emit("{\"ok\":false,\"error\":\"hdrpreview: not in this engine\"}"); return 1; }
    if (start) { v = g_dev.start; hdr_look_send(bridge, v); }
    memset(&adj, 0, sizeof adj);                 /* the filters chosen now are for other photos */
    white_dev(g_hdr_warmth_less, g_hdr_tint_less, v[DEVT_TEMPERATURE], v[DEVT_TINT]);
    rc = fn(!full, &adj, &f, out, OUT_SIZE);
    white_send(0, 0);
    if (start) hdr_look_send(bridge, g_hdr_said);
    emit(out);
    adj = hdr_haze(v, 0);
    if (!rc && adjust_active(&adj) && adjust_apply_yuv(&adj, &f, NULL)) log_line("# develop: ", "out of memory: the haze not removed");
    if (!rc) hdr_look_finish(v, &f, full ? 1 : 1 / 3.0);         /* the small copy: a third (HDR_KEEP_BIN) */
    rc = hdr_show(bridge, start ? "start" : "now", full, rc ? NULL : &f, t0) || rc;
    if (f.y) yfree(&f);
    return rc ? 1 : 0;
}
/* "hdrload DNG[<tab>JPG]": a photo of the gallery opened to be developed again:
 * "hdrlook", "hdrpreview" and "yuv NAME hdr=again" then work on it, until "hdrload
 * off". The event "hdrloaded ok=1 hdr=0|1 look=..." gives the values it
 * starts from, in hdrlook's order: those it was last saved with, else made of
 * the last hdrlook, which the app sends before, from rawfish-ir.conf. */
static int cmd_hdrload(void *bridge, char **save, char *out)
{
    typedef int (*load_fn)(const char *, const char *, char *, size_t);
    typedef void (*white_fn)(void);
    load_fn load = (load_fn)a_dlsym(bridge, "indraw_hdr_load");
    white_fn white = (white_fn)a_dlsym(bridge, "indraw_hdr_white");
    indraw_emit_fn em = (indraw_emit_fn)a_dlsym(bridge, "indraw_emit");
    const char *dng = strtok_r(NULL, "\t\r\n", save), *jpg = dng ? strtok_r(NULL, "\t\r\n", save) : NULL, *from, *own, *q;
    char ev[400], *dot;
    double x;
    FILE *values;
    int v[DEVT_N], i, k, w0 = 0, t0 = 0, temp0 = 0, old = 0;
    if (dng && !strcmp(dng, "off")) return hdr_unload(bridge);
    g_dev.on = 0;
    if (!load || !white) { emit("{\"ok\":false,\"error\":\"hdrload: not in this engine\"}"); return 1; }
    if (!dng || dng[0] != '/' || strlen(dng) < 5 || strcmp(dng + strlen(dng) - 4, ".dng")) { emit("{\"ok\":false,\"error\":\"hdrload: the path of a .dng, or off\"}"); return 1; }
    k = load(dng, jpg, out, OUT_SIZE);
    emit(out);
    if (k) {
        q = strstr(out, "\"error\":\"");
        k = snprintf(ev, sizeof ev, "hdrloaded ok=0 why=%.200s", q ? q + 9 : "?");
        for (i = 21; ev[i] && ev[i] != '"'; ++i) if (ev[i] == ' ') ev[i] = '_';
        ev[i] = '\0';
        snprintf(ev + strlen(ev), sizeof ev - strlen(ev), "\n");
        if (em) em(ev);
        return 1;
    }
    g_dev.on = 1;
    g_dev.hdr = strstr(out, "\"hdr\":true") != NULL;
    g_dev.same_camera = strstr(out, "\"same_camera\":true") != NULL;
    q = strstr(out, "\"date\":\"");
    snprintf(g_dev.date, sizeof g_dev.date, "%.19s", q ? q + 8 : "");
    if (strlen(g_dev.date) != 19 || g_dev.date[4] != ':') g_dev.date[0] = '\0';
    /* the new JPG's name: this one's, without the "_dev" or "_dev-2" of an earlier one */
    from = jpg ? jpg : dng;
    q = strrchr(from, '/');
    snprintf(g_dev.base, sizeof g_dev.base, "%s", q ? q + 1 : from);
    if ((dot = strrchr(g_dev.base, '.'))) *dot = '\0';
    for (dot = strstr(g_dev.base, "_dev"); dot; dot = strstr(dot + 4, "_dev"))
        if (!dot[4] || (dot[4] == '-' && dot[5] && strspn(dot + 5, "0123456789") == strlen(dot + 5))) { *dot = '\0'; break; }
    /* what the DNG says of its white */
    own = strstr(out, "\"dng_description\":\"");
    if (own && look_value(own, "exposure", &x)) {
        if (look_value(own, "tint", &x)) t0 = (int)x;
        if (look_value(own, "temperature", &x)) temp0 = (int)x;
        else if (look_value(own, "warmth", &x)) { w0 = (int)x; old = 1; }    /* until patch 0771: steps of 1 %, both */
    }
    /* The values it opens with: its own last Save's; with none, an HDR photo's are those the
     * next HDR photo would take (hdrlook mean); another's, the ones just given. */
    memcpy(v, g_hdr_said, sizeof v);
    memcpy(g_dev.start, g_hdr_said, sizeof g_dev.start);   /* "hdrpreview start", to compare with */
    if ((values = dev_values_open("r"))) {
        if (!devv_last(values, g_dev.base, v) && g_dev.hdr) { rewind(values); devv_mean(values, g_hdr_said, v); }
        fclose(values);
    }
    /* The white the DNG holds: what the photo was given then (0 when it does not
     * say: only the JPGs of `yuv NAME hdr=1` have more). The warmth the HDR
     * photos do without (g_hdr_warmth_less) is in an HDR one already; another photo of
     * this camera is to lose it here, one of another camera is left as it is. */
    if (g_dev.hdr || !g_dev.same_camera) white_dev(g_hdr_warmth_less - w0, g_hdr_tint_less - (old ? t0 : 0), temp0, old ? 0 : t0);
    white();
    white_send(0, 0);
    k = snprintf(ev, sizeof ev, "hdrloaded ok=1 hdr=%d look=", g_dev.hdr);
    for (i = 0; i < DEVT_N; ++i) k += snprintf(ev + k, sizeof ev - (size_t)k, "%s%d", i ? "," : "", v[i]);
    snprintf(ev + k, sizeof ev - (size_t)k, "\n");
    if (em) em(ev);
    return 0;
}
/* A Save's line in develop-values.txt (devvalues.h), which the look of the next HDR photos
 * and the same DNG opened again are taken from. */
static void hdr_look_saved(const char *rep, const char *file)
{
    static const char head[] = "# The values of each photo saved with Develop. The HDR photos to come take their mean (the HDR lines only, but for the exposure);\n"
                               "# a DNG opened again starts from its own last line. To forget some: delete their lines; all: this file.\n"
                               "# As the sliders say them: exposure(EV) contrast temperature tint saturation local sharpness haze,\n"
                               "# then for the blacks, shadows, mids, highlights, whites: luminosity contrast temperature tint saturation sharpness\n"
                               "# | HDR or photo, range (EV), shutter (s), ISO, file\n";
    const char *r = strstr(rep, "\"range_stops\":"), *t = strstr(rep, "\"exposure_ns\":"),
               *s = strstr(rep, "\"iso\":"), *base = strrchr(file, '/');
    FILE *f = dev_values_open("a+");
    if (!f) { log_line("# develop-values.txt: ", strerror(errno)); return; }
    fseek(f, 0, SEEK_END);
    if (ftell(f) == 0) fputs(head, f);
    devv_line(f, g_hdr_said, g_dev.hdr, r ? atof(r + 14) : 0, t ? atof(t + 14) / 1e9 : 0, s ? atoi(s + 6) : 0, base ? base + 1 : file);
    fclose(f);
}
static void captured_quiet(void *bridge, int on)
{
    typedef void (*quiet_fn)(int);
    quiet_fn fn = (quiet_fn)a_dlsym(bridge, "indraw_captured_quiet");
    if (fn) fn(on);
}
/* A press in HDR (`yuv NAME hdr=1`) gives two pictures: our ordinary JPG and the HDR
 * one, with its DNG if asked. All the frames of both are taken first, the phone has to
 * be held still for them; then yuv_photo runs twice on the same line, once to finish
 * each. What the first run hands to the second: */
typedef struct {
    int stage;                   /* 1: take them, finish the ordinary JPG; 2: the HDR frame waits here; 0: nothing left to do */
    struct timespec now;         /* the press: one time in the names of all the files */
    ir_yuv_t f;                  /* the HDR frame, merged and developed       */
    char dng[1200];              /* its DNG, "" none                          */
    char rep[OUT_SIZE];          /* the engine's report on it                 */
} hdr_shot_t;
static int yuv_photo(void *bridge, char **save, char *out, hdr_shot_t *hs)
{
    typedef int (*yuv_fn)(int, float, int64_t, int, int, ir_yuv_t *, char *, size_t);
    typedef int (*yuvburst_fn)(int, const float *, int64_t, int, int, ir_yuv_t *, int64_t *, char *, size_t);
    typedef void (*yuvfree_fn)(ir_yuv_t *);
    typedef int (*hdryuv_fn)(const char *, const char *, int64_t, int, const adjust_t *, ir_yuv_t *, char *, size_t);
    yuv_fn yf = (yuv_fn)a_dlsym(bridge, "indraw_yuv");
    yuvburst_fn yb = (yuvburst_fn)a_dlsym(bridge, "indraw_yuv_burst");
    yuvfree_fn yfree = (yuvfree_fn)a_dlsym(bridge, "indraw_yuv_free");
    char *prefix = strtok_r(NULL, " \t\r\n", save), *tok, hname[200];
    char file[1200];
    static char cap[OUT_SIZE];
    int quality = 95, iso = 0, focus_mode = F_KEEP, rc, n = 1, nev = 0, do_save = 0, k, saved = 0, denoise = 0, sharpen = 0, colour = -1, median = 0, want_dng = 0, plain = 0, burst = 0;
    int hdr = 0;                               /* the picture made here. 1, hdr=1: the HDR photo; 2, hdr=again: a DNG of the gallery developed (android/hdrrender.h) */
    typedef int (*hdragain_fn)(int, const adjust_t *, ir_yuv_t *, char *, size_t);
    adjust_t hadj;                             /* the HDR photo's adjustments */
    int luma = g_luma_default;                 /* our luminance filter, 0..3 (luma=; else the device profile's) */
    float luma_sigma_seen = 0.0f;              /* the noise it measured after the merge (0: not run) */
    double luma_ms = 0.0;
    int detail_scale = 1;                        /* the filters' scale for this photo (1, or 2 for an enlarged 50 MP) */
    char dngfile[1200] = "";
    ir_yuv_t dn, lfx; yuv_denoise_report_t rep;
    int lensfixed = 0;                           /* the lens correction applied */
    double lens_ms = 0;
    int colourfixed = 0;                         /* the colour shading fix applied */
    double cfix_ms = 0;
    colourfix_t cfix;                            /* the part of it left to do here ... */
    const char *white_by = "none";               /* ... and who did the user's white (the log) */
    int adjusted = 0;                            /* the adjustments applied (adjust.h) */
    float haze_seen = 1.0f; double adj_ms = 0;   /* the light the haze let through, on average */
    int fx_applied = 0;                          /* the filters' effects applied (looks.h) */
    double fx_ms = 0;
    ir_yuv_t rola;                               /* the Rolapoid made of the frame: a new one, upright */
    int rolapoided = 0; double rola_ms = 0;
    char rola_card[200] = "", rola_why[300] = "";
    uint8_t *pjpg = NULL; unsigned long plen = 0;  /* plain=1: the photo without the Rolapoid, compressed */
    memset(&dn, 0, sizeof dn); memset(&rep, 0, sizeof rep); memset(&lfx, 0, sizeof lfx); memset(&rola, 0, sizeof rola);
    float focus_diopters = 0.0f, ev[YUV_MERGE_MAX] = { 0 };
    int64_t exposure_ns = 0, ts[YUV_MERGE_MAX] = { -1, -1, -1, -1, -1, -1, -1, -1 };
    struct timespec now;
    ir_yuv_t frames[YUV_MERGE_MAX], f;
    uint8_t *jpg = NULL;
    unsigned long jlen = 0;
    double t0, t1;
    if (!yf || !yfree || !yb) { emit("{\"ok\":false,\"error\":\"yuv: bridge has no indraw_yuv\"}"); return 1; }
    if (!prefix || !valid_name(prefix)) { emit("{\"ok\":false,\"error\":\"yuv: missing or invalid NAME\"}"); return 1; }
    if (hs->stage == 2) now = hs->now; else clock_gettime(CLOCK_REALTIME, &now);
    if (build_output_path(prefix, "jpg", &now, file, sizeof file)) { emit("{\"ok\":false,\"error\":\"yuv: cannot build output path\"}"); return 1; }
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strncmp(tok, "q=", 2)) quality = atoi(tok + 2);
        else if (!strncmp(tok, "exp=", 4)) { if (!parse_exposure(tok + 4, &exposure_ns)) { emit("{\"ok\":false,\"error\":\"yuv: bad exp\"}"); return 1; } }
        else if (!strncmp(tok, "iso=", 4)) {
            if (!PARSE_ISO(tok, iso)) { emit("{\"ok\":false,\"error\":\"yuv: bad iso\"}"); return 1; }
        }
        else if (!strncmp(tok, "focus=", 6)) { if (!parse_focus(tok + 6, &focus_mode, &focus_diopters)) { emit("{\"ok\":false,\"error\":\"yuv: bad focus\"}"); return 1; } }
        else if (!strncmp(tok, "n=", 2)) { n = atoi(tok + 2); if (n < 1 || n > YUV_MERGE_MAX) { emit("{\"ok\":false,\"error\":\"yuv: n=1..8\"}"); return 1; } }
        else if (!strncmp(tok, "ev=", 3)) {         /* ev=0,-2,... one per frame */
            char *q = tok + 3, *endp;
            nev = 0;
            while (*q && nev < YUV_MERGE_MAX) {
                ev[nev] = (float)strtod(q, &endp);
                if (endp == q || !(ev[nev] >= -6 && ev[nev] <= 6)) { emit("{\"ok\":false,\"error\":\"yuv: bad ev (each -6..6)\"}"); return 1; }
                nev++; q = *endp == ',' ? endp + 1 : endp;
            }
            if (*q) { emit("{\"ok\":false,\"error\":\"yuv: ev= takes 8 values at most\"}"); return 1; }
        }
        else if (!strcmp(tok, "save=yuv")) do_save = 1;
        else if (!strcmp(tok, "hdr=1")) hdr = 1;
        else if (!strcmp(tok, "burst=1")) burst = 1;       /* its six frames asked at once */
        else if (!strcmp(tok, "burst=0")) burst = 0;
        else if (!strcmp(tok, "hdr=again")) hdr = 2;      /* the photo of hdrload, developed again */
        else if (!strcmp(tok, "dng=1")) want_dng = 1;     /* a DNG of the same instant, same name */
        else if (!strcmp(tok, "dng=0")) want_dng = 0;
        else if (!strcmp(tok, "plain=1")) plain = 1;      /* a Rolapoid: the photo without it too */
        else if (!strcmp(tok, "plain=0")) plain = 0;
        else if (!strcmp(tok, "denoise=on")) denoise = 1;
        else if (!strncmp(tok, "colour=", 7)) { colour = atoi(tok + 7); if (colour < 0 || colour > 5) { emit("{\"ok\":false,\"error\":\"yuv: colour=0..5\"}"); return 1; } denoise = 1; }
        else if (!strncmp(tok, "median=", 7)) { median = atoi(tok + 7); if (median < 0 || median > 4) { emit("{\"ok\":false,\"error\":\"yuv: median=0..4\"}"); return 1; } denoise = 1; }
        else if (!strncmp(tok, "sharpen=", 8)) { sharpen = atoi(tok + 8); if (sharpen < 0 || sharpen > 5) { emit("{\"ok\":false,\"error\":\"yuv: sharpen=0..5\"}"); return 1; } }
        else if (!strncmp(tok, "luma=", 5)) { luma = atoi(tok + 5); if (luma < 0 || luma > 3) { emit("{\"ok\":false,\"error\":\"yuv: luma=0..3\"}"); return 1; } }
        else { emit("{\"ok\":false,\"error\":\"yuv: unknown option\"}"); return 1; }
    }
    if (quality < 1 || quality > 100) { emit("{\"ok\":false,\"error\":\"yuv: bad quality\"}"); return 1; }
    if (nev > 0) { if (nev != n) { emit("{\"ok\":false,\"error\":\"yuv: ev= needs one value per frame (n=)\"}"); return 1; } }
    if (hdr == 2 && want_dng) { emit("{\"ok\":false,\"error\":\"yuv: hdr=again has its DNG already (no dng=1)\"}"); return 1; }
    if (hdr == 2 && !g_dev.on) { emit("{\"ok\":false,\"error\":\"yuv: hdr=again needs hdrload first\"}"); return 1; }
    const int dev = hdr == 2;       /* a photo of the gallery developed again (hdrload) */
    if (dev) {                  /* the gallery's: beside it, under its name */
        char *base = strrchr(file, '/');
        const size_t room = sizeof file - (size_t)((base ? base + 1 : file) - file);
        base = base ? base + 1 : file;
        snprintf(base, room, "%s_dev.jpg", g_dev.base);
        for (k = 2; k < 1000 && access(file, F_OK) == 0; ++k) snprintf(base, room, "%s_dev-%d.jpg", g_dev.base, k);
    }
    if ((hdr == 2 && n != 1) || (hdr && nev)) { emit("{\"ok\":false,\"error\":\"yuv: hdr=again takes no n=, hdr=1 and hdr=again no ev=\"}"); return 1; }
    /* The HDR JPG and its DNG: "hdr" after the prefix, the ordinary JPG has the name
     * without it. With the detailed log their settings, in the names, tell them apart. */
    snprintf(hname, sizeof hname, "%s", prefix);
    if (hdr == 1 && !g_log_detail) snprintf(hname, sizeof hname, "%s%shdr", name_prefix(prefix), name_prefix(prefix)[0] ? "_" : "");
    const int pair = hdr == 1 && hs->stage == 1;      /* the ordinary JPG first */
    int hdr_failed = 0;
    hdryuv_fn hf = (hdryuv_fn)a_dlsym(bridge, "indraw_hdr_yuv");
    if (hdr == 1 && hs->stage != 2) {
        hdr_burst(bridge, burst);
        if (!hf) { emit("{\"ok\":false,\"error\":\"yuv: bridge has no indraw_hdr_yuv\"}"); return 1; }
        hs->now = now;
        hs->dng[0] = '\0';
        if (want_dng && build_output_path(hname, "dng", &now, hs->dng, sizeof hs->dng)) {
            emit("{\"ok\":false,\"error\":\"yuv: cannot build output path\"}");
            return 1;
        }
        want_dng = 0;
    }
    if (pair) {
        indraw_emit_fn em = (indraw_emit_fn)a_dlsym(bridge, "indraw_emit");
        if (em) em("hdr_start n=6\n");          /* "don't move", from now on */
        captured_quiet(bridge, 1);               /* the white flash: once, after the last RAW frame */
        hdr = 0;
    }
    if (want_dng && !hdr) {
        /* JPG + DNG from one exposure: the burst path (one frame is a burst of
         * one), its last frame also read as RAW16 and written as the DNG. */
        typedef int (*dngnext_fn)(const char *, const char *);
        dngnext_fn dn_next = (dngnext_fn)a_dlsym(bridge, "indraw_yuv_dng_next");
        char ddt[24]; struct tm dtm;
        localtime_r(&now.tv_sec, &dtm);
        strftime(ddt, sizeof ddt, "%Y:%m:%d %H:%M:%S", &dtm);
        if (build_output_path(prefix, "dng", &now, dngfile, sizeof dngfile) || !dn_next || dn_next(dngfile, ddt)) {
            log_line("# ", "yuv: no DNG with this JPG (no RAW stream in this session)");
            dngfile[0] = '\0';
        } else if (n == 1 && nev == 0) { nev = 1; ev[0] = 0.0f; }
    }
    if (!hdr) {
        int failed;
        if (n == 1 && nev == 0)
            failed = yf(focus_mode, focus_diopters, exposure_ns, iso, timeout_for(exposure_ns), &f, out, OUT_SIZE);
        else
            failed = yb(n, nev ? ev : NULL, exposure_ns, iso, timeout_for(exposure_ns), frames, ts, out, OUT_SIZE);
        if (pair) captured_quiet(bridge, 0);
        if (failed && pair) { log_line("# hdr: no ordinary JPG beside it (one stream at a time on this phone?): ", out); hdr = 1; hs->stage = 0; }
        else if (failed) { emit(out); return 1; }
        if (!hdr && !(n == 1 && nev == 0)) f = frames[0];   /* the JPEG is the first frame */
    }
    if (pair && !hdr) {
        /* The HDR photo's six RAW frames, at once: merged, written as a DNG if asked, and
         * developed with the hdrlook of now, as Develop does. The second run finishes it. */
        char hdt[24];
        exif_from_ts(&now, hdt, sizeof hdt);
        white_dev(g_hdr_warmth_less, g_hdr_tint_less, g_hdr_said[DEVT_TEMPERATURE], g_hdr_said[DEVT_TINT]);
        hdr_failed = hf(hs->dng[0] ? hs->dng : NULL, hdt, exposure_ns, iso, &g_adjust, &hs->f, hs->rep, sizeof hs->rep);
        white_send(0, 0);
        hs->stage = hdr_failed ? 0 : 2;
        if (hdr_failed) log_line("# hdr: ", hs->rep);
    }
    if (hdr) { n = 1; sharpen = 0; }             /* one frame; its look says how sharp: never both */
    if (hdr == 1) {
        prefix = hname;
        if (build_output_path(prefix, "jpg", &now, file, sizeof file)) { emit("{\"ok\":false,\"error\":\"yuv: cannot build output path\"}"); return 1; }
        snprintf(dngfile, sizeof dngfile, "%s", hs->dng);
    }
    if (hdr == 1 && hs->stage == 2) {            /* the second run: the frame is here */
        f = hs->f;
        memset(&hs->f, 0, sizeof hs->f);
        hs->stage = 0;
        memcpy(out, hs->rep, OUT_SIZE);
        adjusted = adjust_active(&g_adjust);
    } else if (hdr) {
        /* A DNG of the gallery, or an HDR photo alone (no ordinary JPG could be taken).
         * The rest of this function finishes the picture as any other. */
        char hdt[24];
        exif_from_ts(&now, hdt, sizeof hdt);
        hadj = g_adjust;
        if (dev) memset(&hadj, 0, sizeof hadj);  /* the filters chosen now are for other photos */
        white_dev(g_hdr_warmth_less, g_hdr_tint_less, g_hdr_said[DEVT_TEMPERATURE], g_hdr_said[DEVT_TINT]);
        if (hdr == 2) {                          /* hdr=again: with the look of now */
            hdragain_fn ha = (hdragain_fn)a_dlsym(bridge, "indraw_hdr_again");
            k = ha ? ha(0, &hadj, &f, out, OUT_SIZE) : -1;
            if (!ha) snprintf(out, OUT_SIZE, "{\"ok\":false,\"error\":\"yuv: bridge has no indraw_hdr_again\"}");
        } else k = hf(dngfile[0] ? dngfile : NULL, hdt, exposure_ns, iso, &hadj, &f, out, OUT_SIZE);
        white_send(0, 0);
        if (k) { emit(out); return 1; }
        adjusted = !dev && adjust_active(&g_adjust);
    }
    if (do_save) {
        for (k = 0; k < (n == 1 && nev == 0 ? 1 : n); ++k)
            if (yuv_save_frame(prefix, k, &now, n == 1 && nev == 0 ? &f : &frames[k], ts[k], nev ? ev[k] : 0.0f) == 0) saved++;
    }
    memcpy(cap, out, OUT_SIZE);                          /* the engine's report      */
    /* The user's white: in the frames when the camera took it (white_done,
     * android/photowhite.h). A frame of the same photo without it gets it
     * here, so that all are alike before the merge; the rest of the fix
     * (the red centre, the vignetting) then comes after it as usual. With no
     * frame having it, the whole fix comes there. */
    cfix = g_cfix;
    if (!hdr && colourfix_active()) {
        const int nf = (n == 1 && nev == 0) ? 1 : n;
        ir_yuv_t *all = (n == 1 && nev == 0) ? &f : frames;
        int with = 0;
        for (k = 0; k < nf; ++k) with += all[k].white_done;
        if (with) {
            colourfix_t white, rest;
            colourfix_split(&g_cfix, &white, &rest);
            for (k = 0; k < nf; ++k) if (!all[k].white_done) colourfix_apply_yuv(&white, all[k].field, &all[k]);
            cfix = rest;
        }
        white_by = !(g_cfix.warmth || g_cfix.tint) ? "none" : !with ? "afterwards" : with < nf ? "camera, some frames afterwards" : "camera";
    }
    cap[OUT_SIZE - 1] = '\0';
    if (colour < 0) colour = denoise ? 2 : 0;                /* denoise=on alone: the normal colour filter */
    {   /* The filters' scale: 2 for a photo enlarged twice from the sensor's
         * reading (the JP2's 50 MP), else 1 (see yuv_set_detail_scale). */
        typedef int (*scale_fn)(int);
        scale_fn sf = (scale_fn)a_dlsym(bridge, "indraw_detail_scale");
        detail_scale = sf ? sf(f.w) : 1;
        yuv_set_detail_scale(detail_scale);
    }
    if (denoise) {                                        /* our own: colour, and the frames merged */
        const ir_yuv_t *in = (n == 1 && nev == 0) ? &f : frames;
        int nin = (n == 1 && nev == 0) ? 1 : n;
        yuv_set_pick_sharpest(nev == 0);                  /* frames of different exposures (ev=): always the first */
        if (yuv_denoise(in, nin, colour, median, &dn, &rep)) { if (n == 1 && nev == 0) yfree(&f); else for (k = 0; k < n; ++k) yfree(&frames[k]); emit("{\"ok\":false,\"stage\":\"yuv\",\"error\":\"denoise failed (memory)\"}"); return 1; }
    }
    if (luma > 0) {                                       /* ours on the luminance: after the merge, before the sharpening */
        double tl = mono_ms();
        if (!denoise) {                                    /* no merge asked: on the frame as it is */
            const ir_yuv_t *in = (n == 1 && nev == 0) ? &f : frames;
            if (yuv_denoise(in, 1, 0, 0, &dn, &rep)) { if (n == 1 && nev == 0) yfree(&f); else for (k = 0; k < n; ++k) yfree(&frames[k]); emit("{\"ok\":false,\"stage\":\"yuv\",\"error\":\"luma filter failed (memory)\"}"); return 1; }
            denoise = -1;                                  /* dn holds a plain copy */
        }
        luma_sigma_seen = yuv_luma_nr(&dn, luma);
        if (luma_sigma_seen < 0) { yfree(&dn); if (n == 1 && nev == 0) yfree(&f); else for (k = 0; k < n; ++k) yfree(&frames[k]); emit("{\"ok\":false,\"stage\":\"yuv\",\"error\":\"luma filter failed (memory)\"}"); return 1; }
        luma_ms = mono_ms() - tl;
    }
    if (sharpen && !denoise) {                            /* no merge asked: a plain copy to sharpen, */
        const ir_yuv_t *in = (n == 1 && nev == 0) ? &f : frames;   /* the noise measured on it (rep.sigma) */
        if (yuv_denoise(in, 1, 0, 0, &dn, &rep)) { if (n == 1 && nev == 0) yfree(&f); else for (k = 0; k < n; ++k) yfree(&frames[k]); emit("{\"ok\":false,\"stage\":\"yuv\",\"error\":\"sharpen failed (memory)\"}"); return 1; }
        denoise = -1;                                      /* dn holds a plain copy */
    }
    /* The colour shading fix (colourfix.h), on the merged and filtered
     * frame while it still has the sensor's geometry (before the lens
     * correction resamples it): the cast is round about the sensor's middle
     * (f.field: where the frame's pixels were on it). */
    if (!hdr && cfix.on) {                       /* HDR: from the RAW, its shading already evened out */
        double tc = mono_ms();
        colourfix_light(&cfix, f.light_k, f.sun);    /* light=, sun=: how much of the cast this light gives */
        if (colourfix_apply_yuv(&cfix, f.field, denoise ? &dn : &f) == 0) colourfixed = 1;
        else log_line("# colourfix: ", "the frame cannot take the correction: not corrected");
        cfix_ms = mono_ms() - tc;
    }
    /* The adjustments (adjust.h): as early as the picture allows. After the
     * noise filters (haze removal amplifies the noise left) and after the
     * colour shading fix (saturation would amplify the cast it removes);
     * before the sharpening, the table and the effects. */
    hadj = g_adjust;
    if (hdr) hadj = hdr_haze(g_hdr_said, dev ? 0 : g_adjust.haze);   /* the rest is in already, before the 8 bits (hdrrender.h) */
    if (adjust_active(&hadj)) {
        double ta = mono_ms();
        if (adjust_apply_yuv(&hadj, denoise ? &dn : &f, &haze_seen)) log_line("# adjust: ", "the frame cannot take the adjustments: not applied");
        else if (!hdr) adjusted = 1;
        adj_ms = mono_ms() - ta;
    }
    /* The lens correction after the merge and the noise filters, BEFORE the
     * sharpening: the resampling softens a little, the sharpening then works
     * on the final geometry (the noise it must exceed was measured above,
     * on the frame as the sensor gave it). */
    if (lensfix_active() && !(dev && !g_dev.same_camera)) {
        double fld[4] = { f.field[0], f.field[1], f.field[2], f.field[3] }, tl = mono_ms();
        int lr = lensfix_yuv(&g_ldm, f.field[2] > 0 ? fld : NULL, denoise ? &dn : &f, &lfx);
        if (lr == 0) lensfixed = 1;
        else log_line("# lensfix: ", lr == -2 ? "the lens model cannot correct this frame: not corrected" : "out of memory: not corrected");
        lens_ms = mono_ms() - tl;
    }
    if (sharpen) {                                        /* ours, on the merged (and corrected) frame */
        double ts = mono_ms();
        yuv_sharpen(lensfixed ? &lfx : &dn, sharpen, rep.sigma);
        rep.ms_sharpen = mono_ms() - ts;
    }
    if (hdr) hdr_look_finish(g_hdr_said, lensfixed ? &lfx : denoise ? &dn : &f, 1);
    /* The filters' effects, last, on the frame as it will be compressed
     * (after the sharpening, so that the look is the photo's final colour),
     * in one pass (looks.h; patch 0581): our JPG only. Not on a photo of the
     * gallery: the filters chosen now are for the photos to come. */
    if (!dev) {
        looks_t lk;
        memset(&lk, 0, sizeof lk);
        lk.bleach = g_fx_bleach; lk.vignette = g_fx_vignette;
        lk.grain = g_fx_grain; lk.soft = g_fx_soft;
        lk.seed = (unsigned)now.tv_nsec ^ (unsigned)now.tv_sec;   /* each photo its own grain */
        lk.super8 = FX_SUPER8 ? g_fx_super8 : 0;
        lk.super8_on = FX_SUPER8 && g_fx_super8_on;
        lk.leaks = g_fx_leaks;
        lk.grain_size = g_fx_grain_size;
        lk.tone = g_fx_tone; lk.tone_kind = g_fx_toner;
        lk.split = g_fx_split; lk.split_kind = g_fx_pair;
        if (FX_SUPER8 || g_fx_leaks > 0) {  /* the viewfinder's moment (fx moment), or one chosen by chance */
            const ir_yuv_t *tf = lensfixed ? &lfx : denoise ? &dn : &f;
            const float asp = tf->h > 0 ? (float)tf->w / (float)tf->h : 4.0f / 3.0f;
            if (FX_SUPER8) {
                /* the quarter turns the photo is shown at (its Exif
                 * orientation): up as seen, for the scratches (vertical,
                 * leaving upwards) and the hair (patches 0587, 0591) */
                const int quarter = ((f.orientation_deg % 360 + 360) % 360) / 90;
                if (g_moment_s8) super8_replay(g_moment_s8_seed, asp, g_moment_s8_steps, quarter, &lk.s8);
                else super8_moment(lk.seed * 2654435761u + 1u, asp, quarter, &lk.s8);
            }
            if (g_fx_leaks > 0) {
                if (g_moment_lk) leaks_replay(g_moment_lk_seed, asp, g_moment_lk_steps, &lk.lf);
                else leaks_moment(lk.seed * 2246822519u + 7u, asp, &lk.lf);
            }
        }
        if (looks_active(&lk)) {
            double tl = mono_ms();
            if (looks_apply_yuv(&lk, lensfixed ? &lfx : denoise ? &dn : &f) == 0) fx_applied = 1;
            else log_line("# fx: ", "the frame cannot take the filters: not applied");
            fx_ms = mono_ms() - tl;
        }
    }
    /* The Rolapoid, over whatever other effects are on: the square in the
     * middle of the frame, its colours, its card. Its settings are read again
     * for each photo (rolapoid.conf), and one of the user's own cards taken, else
     * one of those shipped (docs/FILTERS.md). */
    if (FX_ROLAPOID && !dev) {
        char path[1200], cards[1200], bad[200] = "", say[640];
        rolapoid_set_t rs;
        double tr = mono_ms();
        rolapoid_defaults(&rs);
        if (rolapoid_path(path, sizeof path, 0) == 0 && rolapoid_load(path, &rs, bad, sizeof bad) > 0) {
            snprintf(say, sizeof say, "rolapoid.conf: not understood, the default instead: %s", bad);
            log_line("# rolapoid: ", say);
        }
        if (rolapoid_path(cards, sizeof cards, 1)) cards[0] = '\0';
        if (rolapoid_photo(&rs, g_fx_rolapoid, (uint32_t)now.tv_nsec ^ (uint32_t)now.tv_sec, cards[0] ? cards : NULL, "/usr/share/rawfish-ir/rolapoid",
                           lensfixed ? &lfx : denoise ? &dn : &f, &rola, rola_card, sizeof rola_card, rola_why, sizeof rola_why) == 0) rolapoided = 1;
        else log_line("# rolapoid: ", "out of memory: the photo without it");
        if (rola_why[0]) log_line("# rolapoid: ", rola_why);
        rola_ms = mono_ms() - tr;
    }
    t0 = mono_ms();
    rc = yuv_encode_jpeg(rolapoided ? &rola : lensfixed ? &lfx : denoise ? &dn : &f, quality, &jpg, &jlen);
    t1 = mono_ms();
    if (plain && rolapoided && rc == 0 && yuv_encode_jpeg(lensfixed ? &lfx : denoise ? &dn : &f, 100, &pjpg, &plen))
        log_line("# rolapoid: ", "the photo without it could not be compressed: not saved");
    free(lfx.y); free(lfx.u); free(lfx.v);
    free(rola.y); free(rola.u); free(rola.v);
    if (rc == 0) {
        exif_info_t ex;
        char dt[24];
        struct tm tm;
        int o = rolapoided ? 0 : f.orientation_deg % 360;   /* a Rolapoid is upright already */
        memset(&ex, 0, sizeof ex);
        localtime_r(&now.tv_sec, &tm);
        strftime(dt, sizeof dt, "%Y:%m:%d %H:%M:%S", &tm);
        if (dev && g_dev.date[0]) snprintf(dt, sizeof dt, "%s", g_dev.date);
        const int merged = hdr && !(dev && !g_dev.hdr);      /* an HDR photo; a plain one of the gallery is not */
        char sw[240], desc[1500], et[24], evs[64] = "", fxd[920] = "";
        int nm = (n == 1 && nev == 0) ? 1 : n;          /* the frames merged */
        if (hdr) { const char *q = strstr(cap, "\"frames\":"); nm = q ? atoi(q + 9) : 1; }   /* the engine's */
        const int in_burst = hdr == 1 && strstr(cap, "\"given\":true") != NULL;       /* its six frames came at once */
        ex.make = f.make[0] ? f.make : NULL;
        ex.model = f.model[0] ? f.model : NULL;
        /* Software says which JPEG this is and how it was made, so that a HAL
         * JPEG ("RAWfish-ir x.y.z (HAL JPEG)") and ours tell apart in any
         * viewer's Exif panel: frames merged, colour filter, false-colour
         * median and sharpening levels. */
        snprintf(sw, sizeof sw, "RAWfish-ir " IR_VERSION " (%s: frames %d%s, colour %d, moire %d, luma %d, sharpen %d%s%s%s)",
                 merged ? "JPG from RAW, HDR" : hdr ? "JPG from RAW" : "JPG from YUV", nm, nm > 1 && !hdr ? " tiles" : "",
                 denoise == 1 ? colour : 0, denoise == 1 ? median : 0, luma, sharpen,
                 colourfixed ? ", colour shading fixed" : "", lensfixed ? ", lens corrected" : "", fx_applied || rolapoided ? ", filter" : "");
        /* the filter, by its name and strength, and its effects
         * (description, UserComment, XMP) */
        if (fx_applied && g_fx_bleach > 0) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; bleach bypass %d %%", g_fx_bleach);
        if (fx_applied && g_fx_vignette > 0) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; vignette %d %%", g_fx_vignette);
        if (fx_applied && g_fx_grain > 0) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; grain %s %d %%", grain_size_name(g_fx_grain_size), g_fx_grain);
        if (fx_applied && g_fx_soft > 0) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; soft focus %d %%", g_fx_soft);
        if (fx_applied && FX_SUPER8) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; Super 8 %d %%", g_fx_super8);
        if (fx_applied && g_fx_leaks > 0) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; light leaks %d %%", g_fx_leaks);
        if (fx_applied && g_fx_tone > 0) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; toning %s %d %%", tones_name(g_fx_toner), g_fx_tone);
        if (fx_applied && g_fx_split > 0) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; split toning %s %d %%", splits_name(g_fx_pair), g_fx_split);
        if (rolapoided) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; Rolapoid %d %%", g_fx_rolapoid);
        if (adjusted) {                          /* the adjustments, those in use */
            if (g_adjust.haze) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; haze removal %d %%", g_adjust.haze);
            if (g_adjust.contrast) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; contrast %+d", g_adjust.contrast);
            if (g_adjust.vibrance) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; vibrance %+d", g_adjust.vibrance);
            if (g_adjust.saturation) snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; saturation %+d", g_adjust.saturation);
        }
        if (hdr)                                 /* the look, to find again what pleased (patch 0769) */
            snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd),
                     "; %slook: exposure %+.1f, contrast %+d, temperature %+d, tint %+d, saturation %+d, local contrast %d, sharpness %d, haze %d",
                     merged ? "HDR " : "", g_hdr_said[0] / 10.0, g_hdr_said[1], g_hdr_said[2], g_hdr_said[3], g_hdr_said[4], g_hdr_said[5], g_hdr_said[6], g_hdr_said[7]);
        for (k = 0; hdr && k < DEVT_ZONES; ++k) {        /* the zones that have settings of their own */
            const int *t = g_hdr_said + DEVT_GLOBALS + k * DEVT_Z_VALUES;
            if (t[0] || t[1] || t[2] || t[3] || t[4] || t[5])
                snprintf(fxd + strlen(fxd), sizeof fxd - strlen(fxd), "; %s: luminosity %+d contrast %+d temperature %+d tint %+d saturation %+d sharpness %+d",
                         g_hdr_zone[k], t[0], t[1], t[2], t[3], t[4], t[5]);
        }
        ex.software = sw;
        /* The description: the same in words, with the exposure of each frame
         * (ImageDescription, UserComment and XMP: what desktop viewers show;
         * the Sailfish gallery shows none of them). */
        exposure_text(f.exposure_ns, et, sizeof et);
        if (nev > 0 && nm > 1) {
            size_t el = 0;
            for (k = 0; k < nm && el + 8 < sizeof evs; ++k)
                el += (size_t)snprintf(evs + el, sizeof evs - el, "%s%+g", k ? "," : " at EV ", ev[k]);
        }
        snprintf(desc, sizeof desc, "RAWfish-ir %s: %d frame%s %s %s at ISO %d%s%s%s; colour NR %d, moire %d, luma NR %d, sharpen %d%s%s%s",
                 merged ? "HDR JPG from RAW" : hdr ? "JPG from RAW" : "JPG from YUV", nm, nm > 1 ? "s" : "",
                 merged ? in_burst ? "in one burst, merged and brought to the viewfinder's" : "merged and brought to the viewfinder's" : "of", et, f.iso, evs,
                 nm > 1 && !hdr ? ", merged by tiles" : "",
                 nm > 1 && nev > 0 ? " (the first frame's exposure)" : "",
                 denoise == 1 ? colour : 0, denoise == 1 ? median : 0, luma, sharpen,
                 colourfixed ? "; colour shading fixed" : "",
                 lensfixed ? "; lens distortion corrected" : "",   /* as the Software tag (0563) */
                 fxd);
        ex.description = desc;
        ex.datetime = dt;
        ex.exposure_ns = f.exposure_ns; ex.iso = f.iso;
        ex.focal_mm = f.focal_mm; ex.focal_eq_mm = f.focal_eq_mm; ex.f_number = f.f_number;
        ex.orientation = o == 90 ? 6 : o == 180 ? 3 : o == 270 ? 8 : 1;   /* our pixels are as read */
        /* ExposureMode: manual when the pair was ours (exp=), auto otherwise --
         * a burst sets each frame's pair itself, which is not a manual choice */
        ex.wb_manual = f.wb_manual; ex.exposure_manual = exposure_ns > 0 && !hdr && !pair;   /* HDR: the pair always comes along, automatic or not */
        ex.flash = f.flash; ex.digital_zoom = f.digital_zoom;
        /* Detailed log ("checks on"): the settings in the file name too, the
         * only free text the Sailfish gallery shows (its "File path") --
         * photo_tiles4_1-48s_iso4428_col2_moire0_sharp3_20261115_175005.jpg:
         * after the prefix, so that the name still ends in the time
         * (_<HHMMSS>[_<mmm>].jpg), the pattern the app's gallery and cover
         * look for (put at the end, in 0446, the photos were on the disk and
         * in no gallery) */
        if (g_log_detail && !dev) {
            char tag[320], es[24], ltag[170] = "", *dot = strrchr(file, '.');
            if (f.exposure_ns >= 1000000000LL) snprintf(es, sizeof es, "%.3gs", f.exposure_ns / 1e9);
            else if (f.exposure_ns > 0) snprintf(es, sizeof es, "1-%ds", (int)(1e9 / (double)f.exposure_ns + 0.5));
            else snprintf(es, sizeof es, "exp0");
            char kind[24];
            if (hdr) snprintf(kind, sizeof kind, "hdr%d", nm);
            else if (nm == 1) snprintf(kind, sizeof kind, "single");
            else snprintf(kind, sizeof kind, "%s%d", nev > 0 ? "ev" : "tiles", nm);
            /* "_luma<N>" only when the filter ran: the names of before stay as they were */
            /* "_bb<N>" and "_vig<N>", the bleach bypass and the vignette */
            if (fx_applied && g_fx_bleach > 0) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_bb%d", g_fx_bleach);
            if (fx_applied && g_fx_vignette > 0) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_vig%d", g_fx_vignette);
            if (fx_applied && g_fx_grain > 0) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_gr%s-%d", grain_size_name(g_fx_grain_size), g_fx_grain);
            if (fx_applied && g_fx_soft > 0) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_soft%d", g_fx_soft);
            if (fx_applied && FX_SUPER8) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_s8-%d", g_fx_super8);
            if (fx_applied && g_fx_leaks > 0) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_leak%d", g_fx_leaks);
            if (fx_applied && g_fx_tone > 0) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_tone-%s%d", tones_name(g_fx_toner), g_fx_tone);
            if (fx_applied && g_fx_split > 0) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_split-%s%d", splits_name(g_fx_pair), g_fx_split);
            if (rolapoided) snprintf(ltag + strlen(ltag), sizeof ltag - strlen(ltag), "_rola%d", g_fx_rolapoid);
            snprintf(tag, sizeof tag, "_%s_%s_iso%d_col%d_moire%d%s%.0d_sharp%d%s", kind, es, f.iso,
                     denoise == 1 ? colour : 0, denoise == 1 ? median : 0, luma > 0 ? "_luma" : "", luma, sharpen, ltag);
            {
                char *base = strrchr(file, '/');
                const char *pfx = name_prefix(prefix);
                size_t pl = strlen(pfx);
                base = base ? base + 1 : file;
                if (dot && !strncmp(base, pfx, pl) && strlen(file) + strlen(tag) < sizeof file) {
                    char rest[256];
                    snprintf(rest, sizeof rest, "%s", base + pl);              /* _<date>_<time>_<ms>.jpg */
                    /* without a prefix: <tag without its _>_<date>... */
                    snprintf(base + pl, sizeof file - (size_t)(base + pl - file), "%s%s%s",
                             pl ? tag : tag + 1, pl ? "" : "_", rest);
                }
            }
        }
        /* The Rolapoid's photo without it, to compare (plain=1): the whole picture
         * as it was given to the Rolapoid, "original" after the prefix so that
         * the name still ends in the time. Written first: the Rolapoid
         * is the newest. */
        if (pjpg) {
            const char *pfx = name_prefix(prefix);
            const size_t pl = strlen(pfx);
            char other[1200], pdesc[1600], *base;
            snprintf(other, sizeof other, "%s", file);
            base = strrchr(other, '/'); base = base ? base + 1 : other;
            if (!strncmp(base, pfx, pl) && strlen(other) + 11 < sizeof other) {
                exif_info_t px = ex;
                const int po = f.orientation_deg % 360;
                int perr;
                memmove(base + pl + 9, base + pl, strlen(base + pl) + 1);
                memcpy(base + pl, pl ? "_original" : "original_", 9);
                snprintf(pdesc, sizeof pdesc, "%s (this file: without the Rolapoid)", desc);
                px.description = pdesc;
                px.orientation = po == 90 ? 6 : po == 180 ? 3 : po == 270 ? 8 : 1;
                if ((perr = exif_write_jpeg(other, pjpg, plen, &px))) log_line("# rolapoid: the photo without it not saved: ", perr > 0 ? strerror(perr) : "write failed");
                else file_event(bridge, NULL, other);
            }
            free(pjpg);
        }
        rc = exif_write_jpeg(file, jpg, jlen, &ex);
        /* The DNG of the same exposure: the JPG's description, and its name
         * (which differs only with the detailed log's settings in it). Its JPG
         * failed: it stays as the engine wrote it. */
        if (!rc && dngfile[0] && access(dngfile, F_OK) == 0) {
            char to[1200];
            int de = dng_describe(dngfile, desc);
            if (de) log_line("# dng: its description could not be written: ", de > 0 ? strerror(de) : "no place for it in the file");
            if (dng_pair_name(dngfile, file, to, sizeof to) == 0 && strcmp(to, dngfile)) {
                if ((de = dng_rename(dngfile, to, 1500))) log_line("# dng: not named as its JPG: ", strerror(de));
                else { file_event(bridge, dngfile, to); snprintf(dngfile, sizeof dngfile, "%s", to); log_line("# dng: named as its JPG: ", dngfile); }
            }
        }
    }
    free(jpg);
    free(dn.y); free(dn.u); free(dn.v);
    if (n == 1 && nev == 0) yfree(&f); else for (k = 0; k < n; ++k) yfree(&frames[k]);
    /* rc: an errno from the write (ENOSPC: the storage full), else a
     * compression failure; the reason is said, shot_failed_event reads it */
    if (rc) { snprintf(out, OUT_SIZE, "{\"ok\":false,\"stage\":\"yuv\",\"error\":\"%s\",\"status\":%d}",
                       rc > 0 ? strerror(rc) : "compress or write failed", rc); emit(out); return 1; }
    {
        char *end = strrchr(cap, '}');
        if (end) *end = '\0';
        size_t k = strlen(cap);
        if (k + 8 >= OUT_SIZE) k = OUT_SIZE - 9;
        memcpy(out, cap, k);
        memcpy(out + k, ",\"path\":", 8);
        out[k + 8] = '\0';
        jw_quote_into(out, OUT_SIZE, file);
        snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"bytes\":%lu,\"quality\":%d,\"compress_ms\":%.1f", jlen, quality, t1 - t0);
        if (do_save) snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"saved_frames\":%d", saved);
        if (denoise == 1) {
            /* Per frame, in the order taken (frame 1 first): its shift onto
             * the reference, the share it added, its sharpness (% of the
             * sharpest); "ref" is the reference's number (1-based), the
             * sharpest frame since 0.3.8 (the first before). */
            int nf = (n == 1 && nev == 0) ? 1 : n, j;
            char sh[200] = "", mp[64] = "", sp[64] = "", tm[96] = "";
            for (j = 0; j < nf && j < YUV_MERGE_MAX; ++j) {
                snprintf(sh + strlen(sh), sizeof sh - strlen(sh), "%s[%d,%d]", j ? "," : "", rep.shift_dy[j], rep.shift_dx[j]);
                snprintf(mp + strlen(mp), sizeof mp - strlen(mp), "%s%.0f", j ? "," : "", rep.merged_pct[j]);
                snprintf(sp + strlen(sp), sizeof sp - strlen(sp), "%s%.0f", j ? "," : "", rep.sharp_pct[j]);
                snprintf(tm + strlen(tm), sizeof tm - strlen(tm), "%s%.0f", j ? "," : "", rep.tiles_moved_pct[j]);
            }
            snprintf(out + strlen(out), OUT_SIZE - strlen(out),
                     ",\"denoise\":{\"frames\":%d,\"scale\":%d,\"colour\":%d,\"median\":%d,\"sigma\":%.2f,\"sigma_pair\":%.2f,\"sigma_merge\":%.2f,"
                     "\"ms\":{\"align\":%.0f,\"merge\":%.0f,\"colour\":%.0f},"
                     "\"ref\":%d,\"sharpness_pct\":[%s],\"shifts\":[%s],\"merged_pct\":[%s]%s%s%s}",
                     nf, detail_scale, colour, median, rep.sigma, rep.sigma_pair, rep.sigma_merge,
                     rep.ms_align, rep.ms_merge, rep.ms_colour, rep.ref + 1, sp, sh, mp,
                     /* each frame's share of tiles aligned apart from its global shift */
                     nf > 1 ? ",\"tiles_moved_pct\":[" : "", nf > 1 ? tm : "", nf > 1 ? "]" : "");
        }
        if (luma > 0) snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"luma\":{\"level\":%d,\"sigma\":%.2f,\"ms\":%.0f}", luma, luma_sigma_seen, luma_ms);
        if (sharpen) snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"sharpen\":{\"level\":%d,\"ms\":%.0f}", sharpen, rep.ms_sharpen);
        if (colourfixed) snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"colourfix\":{\"ms\":%.0f,\"light\":%d,\"sun\":%.2f,\"red_part\":%.2f}", cfix_ms, f.light_k, f.sun, colourfix_share(&cfix, f.light_k, f.sun));
        if (!hdr) snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"white_by\":\"%s\"", white_by);
        if (adjusted) snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"adjust\":{\"haze\":%d,\"contrast\":%d,\"vibrance\":%d,\"saturation\":%d,\"haze_t\":%.2f,\"ms\":%.0f}",
                               g_adjust.haze, g_adjust.contrast, g_adjust.vibrance, g_adjust.saturation, haze_seen, adj_ms);
        if (lensfixed) snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"lensfix\":{\"ms\":%.0f}", lens_ms);
        if (fx_applied && (g_fx_bleach > 0 || g_fx_vignette > 0 || g_fx_grain > 0 || g_fx_soft > 0 || FX_SUPER8 || g_fx_leaks > 0
                           || g_fx_tone > 0 || g_fx_split > 0))
            snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"fx\":{\"bleach\":%d,\"vignette\":%d,\"grain\":%d,\"soft\":%d,\"super8\":%d,\"leaks\":%d,"
                     "\"grainsize\":\"%s\",\"tone\":%d,\"toner\":\"%s\",\"split\":%d,\"pair\":\"%s\",\"ms\":%.0f}",
                     g_fx_bleach, g_fx_vignette, g_fx_grain, g_fx_soft, FX_SUPER8 ? g_fx_super8 : 0, g_fx_leaks,
                     grain_size_name(g_fx_grain_size), g_fx_tone, tones_name(g_fx_toner), g_fx_split, splits_name(g_fx_pair), fx_ms);
        if (rolapoided) {
            snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"rolapoid\":{\"strength\":%d,\"size\":[%d,%d],\"card\":", g_fx_rolapoid, rola.w, rola.h);
            jw_quote_into(out, OUT_SIZE, rola_card[0] ? rola_card : "plain");
            snprintf(out + strlen(out), OUT_SIZE - strlen(out), ",\"ms\":%.0f}", rola_ms);
        }
        snprintf(out + strlen(out), OUT_SIZE - strlen(out), "}");
    }
    emit(out);
    if (dev) hdr_look_saved(cap, file);
    file_event(bridge, NULL, file);
    if (hdr_failed) { emit(hs->rep); return 1; }  /* the ordinary JPG is saved, the HDR photo is lost: said */
    return 0;
}
/* Handles one "yuv NAME ..." line: one picture, or in HDR (hdr=1) the two of it. The
 * second is finished whatever became of the first. */
static int cmd_yuv(void *bridge, char **save, char *out)
{
    static hdr_shot_t hs;
    char line[600], *again = line;
    int rc;
    snprintf(line, sizeof line, "%s", *save && **save ? *save : "");
    hs.stage = 1;
    rc = yuv_photo(bridge, save, out, &hs);
    if (hs.stage != 2) return rc;
    return yuv_photo(bridge, &again, out, &hs) || rc;
}

/* Handles one "burst NAME [n=N] [q=Q] [NOISE] [EDGE] [exp=SEC iso=N]" line:
 * N JPEGs (2..8, default 3) back to back at one exposure (the given manual
 * pair, or the live automatic one frozen). Each file gets its own name, the
 * timestamp's milliseconds advanced by one per frame and always written
 * (the first one's too: the series is named alike). */
static int cmd_burst(indraw_burst_fn bf, char **save, char *out)
{
    char *prefix = strtok_r(NULL, " \t\r\n", save), *tok;
    static char files[8][1200];
    const char *paths[8];
    int n = 3, quality = 95, nr = -1, edge = -1, iso = 0, k;
    int64_t exposure_ns = 0;
    struct timespec now;
    if (!prefix || !valid_name(prefix)) { emit("{\"ok\":false,\"error\":\"burst: missing or invalid NAME\"}"); return 1; }
    while ((tok = strtok_r(NULL, " \t\r\n", save))) {
        if (!strncmp(tok, "n=", 2)) n = atoi(tok + 2);
        else if (!strncmp(tok, "q=", 2)) quality = atoi(tok + 2);
        else if (!strncmp(tok, "exp=", 4)) { if (!parse_exposure(tok + 4, &exposure_ns)) { emit("{\"ok\":false,\"error\":\"burst: bad exp\"}"); return 1; } }
        else if (!strncmp(tok, "iso=", 4)) {
            if (!PARSE_ISO(tok, iso)) { emit("{\"ok\":false,\"error\":\"burst: bad iso\"}"); return 1; }
        }
        else if (lookup(k_noise, tok, &nr) || lookup(k_edge, tok, &edge)) continue;
        else { emit("{\"ok\":false,\"error\":\"burst: unknown option\"}"); return 1; }
    }
    if (n < 2 || n > 8 || quality < 1 || quality > 100) { emit("{\"ok\":false,\"error\":\"burst: n 2..8, q 1..100\"}"); return 1; }
    clock_gettime(CLOCK_REALTIME, &now);
    for (k = 0; k < n; ++k) {
        struct timespec t = now;
        t.tv_nsec += (long)k * 1000000L;              /* one ms apart: unique names  */
        if (t.tv_nsec >= 1000000000L) { t.tv_sec += 1; t.tv_nsec -= 1000000000L; }
        if (build_output_path_ms(prefix, "jpg", &t, 1, files[k], sizeof files[k])) {
            emit("{\"ok\":false,\"error\":\"burst: cannot build output path\"}"); return 1;
        }
        paths[k] = files[k];
    }
    if (!bf) { emit("{\"ok\":false,\"error\":\"burst: bridge has no indraw_burst\"}"); return 1; }
    if (lensfix_active()) for (k = 0; k < n; ++k) ctl_hold_written(paths[k]);
    {
        int failed = bf(paths, n, quality, nr, edge, exposure_ns, iso, timeout_for(exposure_ns), out, OUT_SIZE) != 0;
        /* each file that is there is corrected (a failed burst may have written some) */
        for (k = 0; k < n; ++k) lensfix_camera_jpeg(paths[k], quality, k == 0 ? out : NULL, access(paths[k], F_OK) == 0);
        if (failed) { emit(out); return 1; }
    }
    emit(out);
    return 0;
}

/* Handles one "loupe FACTOR [CX CY]" line: the focus loupe on the preview
 * only (CX, CY: its centre in the sensor's active array, 0..1; default the
 * middle). FACTOR 1 closes it. */
static int cmd_loupe(indraw_loupe_fn fn, char **save, char *out)
{
    char *a = strtok_r(NULL, " \t\r\n", save), *b = strtok_r(NULL, " \t\r\n", save), *c = strtok_r(NULL, " \t\r\n", save), extra;
    float f, cx = 0.5f, cy = 0.5f;
    if (!a || sscanf(a, "%f%c", &f, &extra) != 1 || f < 1.0f ||
        (b && sscanf(b, "%f%c", &cx, &extra) != 1) || (c && sscanf(c, "%f%c", &cy, &extra) != 1)) {
        emit("{\"ok\":false,\"error\":\"loupe: FACTOR >= 1 [CX CY 0..1]\"}"); return 1;
    }
    if (!fn) { emit("{\"ok\":false,\"error\":\"loupe: bridge has no indraw_loupe\"}"); return 1; }
    if (fn(f, cx, cy, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "orient DEG" line: the phone's physical rotation (0/90/180/270
 * clockwise from its natural portrait), read at each shot for the photo's
 * orientation. */
static int cmd_orient(indraw_orient_fn fn, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save), extra;
    int d;
    if (!v || sscanf(v, "%d%c", &d, &extra) != 1) { emit("{\"ok\":false,\"error\":\"orient: DEG (0, 90, 180, 270)\"}"); return 1; }
    if (!fn) { emit("{\"ok\":false,\"error\":\"orient: bridge has no indraw_orient\"}"); return 1; }
    if (fn(d, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* "shading balance=B strength=S maxgain=M": the user's dosing of the measured
 * lens-shading map (pivot and strength 0..100, maximum gain >= 1); any field
 * left out keeps its value. */
static indraw_shading_calibrate_fn g_shading_calibrate;
/* "shading calibrate full lens=D1,D2,... [cct=K] [shots=N]" measures a whole
 * calibration (luminance at the given HAL lens values, colour at this light);
 * "shading calibrate light [cct=K] [shots=N]" adds this light to the existing
 * file. Without cct= its temperature is the one the camera sees. The file goes to device-profiles/lens-shading/. Otherwise the dosing
 * (balance / strength / maxgain). */
static int cmd_shading(char **save, char *out)
{
    static double bal = 50, str = 100, mg = 5;
    char *tok, *first = strtok_r(NULL, " \t\r\n", save);
    if (first && (!strcmp(first, "calibrate"))) {
        char *mode = strtok_r(NULL, " \t\r\n", save);
        double cct = 0;
        int shots = 3, nlens = 0, full;
        float lens[16];
        char pdir[1024], udir[1100];
        if (!mode || (strcmp(mode, "full") && strcmp(mode, "light"))) { emit("{\"ok\":false,\"error\":\"shading calibrate full|light ...\"}"); return 1; }
        full = !strcmp(mode, "full");
        while ((tok = strtok_r(NULL, " \t\r\n", save)) != NULL) {
            if (!strncmp(tok, "cct=", 4)) cct = atof(tok + 4);
            else if (!strncmp(tok, "shots=", 6)) shots = atoi(tok + 6);
            else if (!strncmp(tok, "lens=", 5)) {
                char *p = tok + 5, *e;
                while (nlens < 16 && *p) { double d = strtod(p, &e); if (e == p) break; lens[nlens++] = (float)d; p = (*e == ',') ? e + 1 : e; }
            }
        }
        if (cct != 0 && (cct < 1000 || cct > 20000)) { emit("{\"ok\":false,\"error\":\"shading calibrate: cct=K (1000..20000), the light's colour temperature\"}"); return 1; }
        if (full && nlens < 1) { emit("{\"ok\":false,\"error\":\"shading calibrate full: lens=D1,D2,... (HAL lens values)\"}"); return 1; }
        if (!g_shading_calibrate) { emit("{\"ok\":false,\"error\":\"shading: bridge has no indraw_shading_calibrate\"}"); return 1; }
        if (profile_dir(pdir, sizeof pdir) != 0) { emit("{\"ok\":false,\"error\":\"shading: no profile dir\"}"); return 1; }
        snprintf(udir, sizeof udir, "%s/lens-shading", pdir);
        mkdir(udir, 0755);
        ctl_engine_busy(1);
        {
            int bad = g_shading_calibrate(udir, full, cct, lens, nlens, shots, out, OUT_SIZE);
            ctl_engine_busy(0);
            emit(out);
            return bad ? 1 : 0;
        }
    }
    /* not "calibrate": the dosing. `first` may be the first field. */
    for (tok = first; tok; tok = strtok_r(NULL, " \t\r\n", save)) {
        if (!strncmp(tok, "balance=", 8)) bal = atof(tok + 8);
        else if (!strncmp(tok, "strength=", 9)) str = atof(tok + 9);
        else if (!strncmp(tok, "maxgain=", 8)) mg = atof(tok + 8);
    }
    if (!g_shading_params) { emit("{\"ok\":false,\"error\":\"shading: bridge has no indraw_shading_params\"}"); return 1; }
    if (g_shading_params(bal, str, mg, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* "wb pick": measure the white on the spot (or the middle of what is shown)
 * and fix it; "wb fixed R,GE,GO,B": fix a white measured before (kept across
 * restarts by the interface); "wb fixed off": back to the AWB as the base.
 * The outcome of a pick also goes to the interface as a "wbpick" event. */
static int cmd_wb_fixed(indraw_wb_pick_fn pick, indraw_wb_fixed_fn fixed, const char *arg, char *out)
{
    float gv[4];
    if (!strcmp(arg, "pick")) {
        if (!pick) { emit("{\"ok\":false,\"error\":\"wb: bridge has no indraw_wb_pick\"}"); return 1; }
        if (pick(out, OUT_SIZE)) { emit(out); return 1; }
        emit(out);
        return 0;
    }
    if (!fixed) { emit("{\"ok\":false,\"error\":\"wb: bridge has no indraw_wb_fixed\"}"); return 1; }
    if (!strcmp(arg, "off")) { if (fixed(NULL, out, OUT_SIZE)) { emit(out); return 1; } emit(out); return 0; }
    if (sscanf(arg, "%f,%f,%f,%f", &gv[0], &gv[1], &gv[2], &gv[3]) != 4) { emit("{\"ok\":false,\"error\":\"wb fixed: R,GE,GO,B or off\"}"); return 1; }
    if (fixed(gv, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "viewwin X Y W H" line: the window the interface shows,
 * normalised in the active array, which the histograms cover. */
static int cmd_viewwin(indraw_view_window_fn fn, char **save, char *out)
{
    char *a = strtok_r(NULL, " \t\r\n", save), *b = strtok_r(NULL, " \t\r\n", save);
    char *c = strtok_r(NULL, " \t\r\n", save), *d = strtok_r(NULL, " \t\r\n", save);
    if (!a || !b || !c || !d) { emit("{\"ok\":false,\"error\":\"viewwin: X Y W H\"}"); return 1; }
    if (!fn) { emit("{\"ok\":false,\"error\":\"viewwin: bridge has no indraw_view_window\"}"); return 1; }
    if (fn(atof(a), atof(b), atof(c), atof(d), out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "aelock on|off" line: hold or free the automatic exposure. */
static int cmd_aelock(indraw_ae_lock_fn fn, char **save, char *out)
{
    char *v = strtok_r(NULL, " \t\r\n", save);
    if (!v || (strcmp(v, "on") && strcmp(v, "off"))) { emit("{\"ok\":false,\"error\":\"aelock: on or off\"}"); return 1; }
    if (!fn) { emit("{\"ok\":false,\"error\":\"aelock: bridge has no indraw_ae_lock\"}"); return 1; }
    if (fn(!strcmp(v, "on"), out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* Handles one "flash off|auto|on|torch" line. */
static int cmd_flash(indraw_flash_fn ff, char **save, char *out)
{
    static const name_value_t k_flash[] = { { "off", 0 }, { "auto", 1 }, { "on", 2 }, { "torch", 3 }, { NULL, 0 } };
    char *v = strtok_r(NULL, " \t\r\n", save);
    int mode;
    if (!v || !lookup(k_flash, v, &mode)) { emit("{\"ok\":false,\"error\":\"flash: off, auto, on or torch\"}"); return 1; }
    if (!ff) { emit("{\"ok\":false,\"error\":\"flash: bridge has no indraw_flash\"}"); return 1; }
    if (ff(mode, out, OUT_SIZE)) { emit(out); return 1; }
    emit(out);
    return 0;
}

/* The three engine commands the controller issues itself (exposure, ev,
 * meter), run exactly like a stdin line; the controller calls this under
 * its lock, possibly from its reader thread. Logged with a "c> " prefix so
 * the log tells the controller's commands from the interface's. */
static indraw_preview_exposure_fn g_pe;
static indraw_ev_fn g_evfn;
static indraw_meter_fn g_mt;
static indraw_tap_fn g_tf;
static indraw_focus_fn g_focusfn;
static indraw_zoom_fn g_zf;
static indraw_loupe_fn g_lf;
static indraw_view_window_fn g_vwf;
/* The controller's diagnostics (ctl_set_log): a "# " line in the log. */
static void controller_log(const char *text) { log_line("# ", text); }

static void controller_engine_line(const char *text)
{
    static char out[OUT_SIZE];
    char line[256], *save = NULL, *cmd;
    snprintf(line, sizeof line, "%s", text);
    line[strcspn(line, "\r\n")] = '\0';
    log_command("c> ", line);                   /* the reader thread's own class (thread-local) */
    cmd = strtok_r(line, " \t", &save);
    if (!cmd) return;
    if (!strcmp(cmd, "exposure")) cmd_exposure(g_pe, &save, out);
    else if (!strcmp(cmd, "ev")) cmd_ev(g_evfn, &save, out);
    else if (!strcmp(cmd, "meter")) cmd_meter(g_mt, &save, out);
    else if (!strcmp(cmd, "tap")) cmd_tap(g_tf, &save, out);
    else if (!strcmp(cmd, "focus")) cmd_focus(g_focusfn, &save, out);
    else if (!strcmp(cmd, "zoom")) cmd_zoom(g_zf, &save, out);
    else if (!strcmp(cmd, "loupe")) cmd_loupe(g_lf, &save, out);
    else if (!strcmp(cmd, "viewwin")) cmd_viewwin(g_vwf, &save, out);
}

int main(int argc, char **argv)
{
    /* If the interface dies between two reads, a camera thread writing a
     * frame or an event would be killed by SIGPIPE before close_all():
     * ignore it, the writes then fail with EPIPE (handled: write_all returns
     * -1, emit_event stops) and the engine closes the camera on its way out. */
    signal(SIGPIPE, SIG_IGN);
    static char out[OUT_SIZE];                 /* JSON from the bridge          */
    /* Another library to load: a developer's build only (-DIR_DEV_ENV). A
     * distributed binary loads its own library and nothing else. */
#ifdef IR_DEV_ENV
    const char *lib = getenv("INDRAW_LIB");
#else
    const char *lib = NULL;
#endif
    char cmdline[512] = "";
    void *bridge;
    int jw, jh, pw = 1280, ph = 960, rw = 0, rh = 0, rc, i, type_raw = 0;  /* viewfinder-grade default */

    /* Options before the command, in any order: --log FILE, --jpgdir DIR,
     * --dngdir DIR ("~/" = HOME). A folder that cannot be used is an error
     * now, not a lost photo later. */
    while (argc > 2 && argv[1][0] == '-' && argv[1][1] == '-') {
        if (!strcmp(argv[1], "--log")) {
            g_log = fopen(argv[2], "a");
            if (!g_log) { perror(argv[2]); return EXIT_USAGE; }
        } else if (!strcmp(argv[1], "--lensfix")) {     /* on | off | default | a lens distortion file */
            if (!strcmp(argv[2], "on") || !strcmp(argv[2], "off")) g_lensfix = !strcmp(argv[2], "on");
            else if (!strcmp(argv[2], "default")) g_lensfix_by_default = 1;   /* resolved once the camera is known */
            else { snprintf(g_lensfix_file, sizeof g_lensfix_file, "%s", argv[2]); g_lensfix = 1; }
        } else if (!strcmp(argv[1], "--jpgdir") || !strcmp(argv[1], "--dngdir")) {
            char *dst = argv[1][2] == 'j' ? g_jpgdir : g_dngdir;
            if (expand_home(argv[2], dst, 1024) != 0 || mkdir_p(dst) != 0) {
                fprintf(stderr, "rawfish-ir-cli: cannot use folder %s\n", argv[2]); return EXIT_USAGE;
            }
        } else { usage(); return EXIT_USAGE; }
        argv += 2;
        argc -= 2;
    }
    /* "probe" and "cameras" take no ID; everything else needs at least one. */
    if (argc < 2 || (argc < 3 && strcmp(argv[1], "probe") && strcmp(argv[1], "cameras"))) {
        usage(); return EXIT_USAGE;
    }
    for (i = 1; i < argc; ++i) {               /* record how we were called     */
        size_t len = strlen(cmdline);          /* bytes already in the buffer   */
        size_t room;                           /* free bytes minus the NUL      */
        if (len + 2 >= sizeof cmdline) break;  /* full: stop (no size_t wrap)   */
        room = sizeof cmdline - len - 2;       /* leave room for ' ' + NUL      */
        strncat(cmdline, argv[i], room);       /* append the argument           */
        len = strlen(cmdline);                 /* its new length                */
        cmdline[len] = ' ';                    /* a separating space            */
        cmdline[len + 1] = '\0';               /* keep it a valid string        */
    }
    log_line("$ rawfish-ir-cli ", cmdline);

    /* "lensfix PROFILE IN OUT [q=Q]": a JPEG file corrected with a lens
     * distortion file, no camera (and no phone: a PC will do). The JPEG is
     * taken as the profile's camera's full frame, or a centred crop of it
     * (a 16:9 photo, zoom 1). */
    if (!strcmp(argv[1], "lensfix")) {
        ld_model_t m;
        char err[300];
        int q = 95;
        double t0;
        if (argc < 5) { usage(); return EXIT_USAGE; }
        int rot = -1;
        for (i = 5; i < argc; ++i) {
            if (!strncmp(argv[i], "q=", 2)) q = atoi(argv[i] + 2);
            else if (!strncmp(argv[i], "rot=", 4)) rot = atoi(argv[i] + 4);   /* the driver turned the pixels by it */
            else { usage(); return EXIT_USAGE; }
        }
        if (q < 1 || q > 100 || (rot != -1 && (rot < 0 || rot > 270 || rot % 90))) { usage(); return EXIT_USAGE; }
        if (lensfix_load(argv[2], &m, err, sizeof err)) { snprintf(out, sizeof out, "{\"ok\":false,\"error\":"); jw_quote_into(out, sizeof out, err); strcat(out, "}"); puts(out); return EXIT_FAILED; }
        ld_bind(&m, 0, 0);
        t0 = mono_ms();
        if (lensfix_jpeg_file(&m, NULL, rot, argv[3], argv[4], q, err, sizeof err)) {
            /* a JPEG turned upright with no Exif orientation (a camera
             * driver's, or one whose Exif was stripped, e.g. by a forum):
             * say how to give its rotation */
            if (rot < 0 && strstr(err, "unknown rotation"))
                snprintf(err + strlen(err), sizeof err - strlen(err),
                         "; give its rotation: rot=90 (a back camera held upright), rot=270 (upside down or the front camera), rot=180");
            snprintf(out, sizeof out, "{\"ok\":false,\"error\":"); jw_quote_into(out, sizeof out, err); strcat(out, "}"); puts(out); return EXIT_FAILED;
        }
        snprintf(out, sizeof out, "{\"ok\":true,\"path\":"); jw_quote_into(out, sizeof out, argv[4]);
        snprintf(out + strlen(out), sizeof out - strlen(out), ",\"ms\":%.0f}", mono_ms() - t0);
        puts(out);
        return 0;
    }

    if (!lib) lib = "librawfish-ir.so";
    if (!load_hybris()) return EXIT_HYBRIS;

    /* `run` opens the camera: start the binder pool BEFORE loading the bridge. */
    if ((!strcmp(argv[1], "run") || !strcmp(argv[1], "stream") || !strcmp(argv[1], "streamtest")) && !start_binder_pool())
        return EXIT_DROIDMEDIA;   /* the binder pool is needed by run, stream and streamtest: they open a camera */

    bridge = a_dlopen(lib, RTLD_NOW);
    if (!bridge) { fprintf(stderr, "rawfish-ir-cli: cannot load %s\n", lib); return EXIT_BRIDGE; }
    {
        indraw_version_fn ver = (indraw_version_fn)a_dlsym(bridge, "indraw_version");
        const char *vs = ver ? ver() : "rawfish-ir (version symbol missing)";
        fprintf(stderr, "rawfish-ir-cli: %s\n", vs);    /* report the loaded library     */
        log_line("# ", vs);
        /* The library and this CLI are built and installed separately; a
         * mismatch used to fail silently (an old library refusing new sizes).
         * Refuse to go on and say so, in the log and on stderr. */
        if (strcmp(vs, "rawfish-ir " IR_VERSION) != 0) {
            char msg[160];
            snprintf(msg, sizeof msg, "version mismatch: CLI %s, library '%s' -- reinstall rawfish-ir-cli",
                     IR_VERSION, vs);
            fprintf(stderr, "rawfish-ir-cli: %s\n", msg);
            log_line("# ", msg);
            return EXIT_BRIDGE;
        }
    }

    if (!strcmp(argv[1], "caps")) {
        indraw_caps_fn caps = (indraw_caps_fn)a_dlsym(bridge, "indraw_caps");
        if (!caps) return EXIT_BRIDGE;
        rc = caps(argv[2], out, sizeof out);
        emit(out);
        return rc ? EXIT_FAILED : 0;
    }

    if (!strcmp(argv[1], "cameras")) {              /* enumerate camera ids       */
        indraw_cameras_fn cams = (indraw_cameras_fn)a_dlsym(bridge, "indraw_cameras");
        if (!cams) return EXIT_BRIDGE;
        rc = cams(out, sizeof out);
        emit(out);
        return rc ? EXIT_FAILED : 0;
    }

    if (!strcmp(argv[1], "streamtest")) {
        /* Which combinations of streams this camera's driver survives: the
         * app's (JPEG max + preview + RAW), then without RAW, then RAW with a
         * small JPEG, then RAW with an 8 MP JPEG. One open each, closed at
         * once; after a failure, the camera service is given up to 10 s to
         * come back. Ends with the override-hal.json lines to use, if any.
         * For a phone where the app shows "engine stopped" (Xperia 10 III). */
        indraw_open_fn op = (indraw_open_fn)a_dlsym(bridge, "indraw_open");
        indraw_close_fn cl = (indraw_close_fn)a_dlsym(bridge, "indraw_close");
        indraw_cameras_fn cams = (indraw_cameras_fn)a_dlsym(bridge, "indraw_cameras");
        typedef int (*lim_fn)(int, int, int);
        lim_fn lf = (lim_fn)a_dlsym(bridge, "indraw_set_stream_limits");
        typedef int (*flag_fn)(int);
        flag_fn jsf = (flag_fn)a_dlsym(bridge, "indraw_set_jpeg_stream");
        struct { const char *name; int jw, jh, rw, rh, raw_off, lim_jw, lim_jh, no_jpeg; } tests[] = {
            { "jpeg max + preview + raw max (what the app asks)", -1, -1, -1, -1, 0, 0, 0, 0 },
            { "jpeg max + preview, no raw",                        -1, -1,  0,  0, 1, 0, 0, 0 },
            { "jpeg 640x480 + preview + raw max",                 640, 480, -1, -1, 0, 0, 0, 0 },
            { "jpeg within 3264x2448 + preview + raw max",         -1, -1, -1, -1, 0, 3264, 2448, 0 },
            { "preview + raw max, no jpeg stream",                 -1, -1, -1, -1, 0, 0, 0, 1 },
        };
        enum { NTESTS = 5 };
        int ok[NTESTS] = { 0 }, untested[NTESTS] = { 0 }, i, needle_len, back = 1;
        char needle[40];
        if (argc < 3) { usage(); return EXIT_USAGE; }
        if (!op || !cl || !cams || !lf) return EXIT_BRIDGE;
        needle_len = snprintf(needle, sizeof needle, "\"%s\"", argv[2]);
        (void)needle_len;
        emit("{\"streamtest\":\"start\",\"note\":\"five opens, a few seconds each; nothing is written\"}");
        for (i = 0; i < NTESTS; ++i) {
            int rc;
            if (!back) {                        /* the service never came back: this one is untested */
                untested[i] = 1;
                snprintf(out, sizeof out, "{\"streamtest\":\"untested\",\"test\":\"%s\",\"reason\":\"camera service not back\"}", tests[i].name);
                emit(out);
                continue;
            }
            lf(tests[i].raw_off, tests[i].lim_jw, tests[i].lim_jh);
            if (jsf) jsf(!tests[i].no_jpeg);
            rc = op(argv[2], tests[i].jw, tests[i].jh, -1, -1, tests[i].rw, tests[i].rh, out, sizeof out);
            ok[i] = rc == 0;
            log_line("# streamtest ", tests[i].name);
            emit(out);
            cl(out, sizeof out);
            if (!ok[i]) {                       /* let the camera service come back (up to 20 s) */
                int t;
                back = 0;
                for (t = 0; t < 20 && !back; ++t) {
                    sleep(1);
                    if (cams(out, sizeof out) == 0 && strstr(out, needle)) back = 1;
                }
            }
        }
        lf(0, 0, 0);
        if (jsf) jsf(1);
        if (ok[0])
            snprintf(out, sizeof out, "{\"streamtest\":\"done\",\"camera_id\":\"%s\",\"verdict\":\"the app's streams work on this camera: no override needed\"}", argv[2]);
        else if (ok[1] && ok[4])
            snprintf(out, sizeof out, "{\"streamtest\":\"done\",\"camera_id\":\"%s\",\"verdict\":\"JPEG and RAW each work alone, not together: one session per type\","
                     "\"override\":{\"camera_id\":\"%s\",\"overrides\":{\"streams\":\"exclusive\"}}}", argv[2], argv[2]);
        else if (ok[1] && (ok[2] || ok[3]))
            snprintf(out, sizeof out, "{\"streamtest\":\"done\",\"camera_id\":\"%s\",\"verdict\":\"RAW fails with the largest JPEG, not with a smaller one\","
                     "\"override\":{\"camera_id\":\"%s\",\"overrides\":{\"jpeg_max\":\"3264x2448\"}}}", argv[2], argv[2]);
        else if (ok[1])
            snprintf(out, sizeof out, "{\"streamtest\":\"done\",\"camera_id\":\"%s\",\"verdict\":\"the RAW stream kills the camera driver; JPEG works\","
                     "\"override\":{\"camera_id\":\"%s\",\"overrides\":{\"raw_stream\":false}}}", argv[2], argv[2]);
        else
            snprintf(out, sizeof out, "{\"streamtest\":\"done\",\"camera_id\":\"%s\",\"verdict\":\"even JPEG + preview fails: not a matter of streams; the log says at which stage\"}", argv[2]);
        if (untested[1] || untested[4]) {
            size_t k = strlen(out);
            if (k > 0 && out[k - 1] == '}') out[--k] = '\0';
            snprintf(out + k, sizeof out - k, ",\"note\":\"a test was skipped: the camera service did not come back; run streamtest again after a minute\"}");
        }
        emit(out);
        return 0;
    }

    if (!strcmp(argv[1], "probe")) {
        /* Snapshot what the HAL claims into generated-hal.json, read-only
         * reference per the device-profiles design (nature 1). The file lists
         * the cameras and, for each, the full caps JSON. It is NEVER edited by
         * indraw; corrections go in override-hal.json (nature 2). */
        indraw_cameras_fn cams = (indraw_cameras_fn)a_dlsym(bridge, "indraw_cameras");
        indraw_caps_fn caps = (indraw_caps_fn)a_dlsym(bridge, "indraw_caps");
        char dir[1024], file[1100];
        FILE *jf;
        int err, i, ncam = 0;
        char ids[16][16];                          /* up to 16 camera ids        */
        if (!cams || !caps) return EXIT_BRIDGE;
        if (profile_dir(dir, sizeof dir) != 0) {
            emit("{\"ok\":false,\"error\":\"probe: cannot resolve profile dir\"}");
            return EXIT_FAILED;
        }
        if ((err = mkdir_p(dir)) != 0) {
            fprintf(stderr, "rawfish-ir-cli: mkdir %s: %s\n", dir, strerror(err));
            emit("{\"ok\":false,\"error\":\"probe: cannot create profile dir\"}");
            return EXIT_FAILED;
        }
        if (snprintf(file, sizeof file, "%s/generated-hal.json", dir) >= (int)sizeof file)
            return EXIT_FAILED;
        /* Parse the camera ids out of the cameras JSON (simple, quoted strings
         * inside the "cameras":[...] array). */
        if (cams(out, sizeof out)) { emit(out); return EXIT_FAILED; }
        {
            char *pb = strstr(out, "\"cameras\":[");
            if (pb) {
                pb += 11;
                while (*pb && *pb != ']' && ncam < 16) {
                    char *q1 = strchr(pb, '"');
                    char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
                    if (!q1 || !q2) break;
                    { size_t l = (size_t)(q2 - q1 - 1);
                      if (l >= sizeof ids[0]) l = sizeof ids[0] - 1;
                      memcpy(ids[ncam], q1 + 1, l); ids[ncam][l] = '\0'; }
                    ++ncam;
                    pb = q2 + 1;
                }
            }
        }
        jf = fopen(file, "w");
        if (!jf) { emit("{\"ok\":false,\"error\":\"probe: cannot write generated-hal.json\"}"); return EXIT_FAILED; }
        fprintf(jf, "{\n  \"generated_by\": \"%s\",\n  \"cameras\": [",
                ((indraw_version_fn)a_dlsym(bridge, "indraw_version"))());
        {
            /* While writing generated-hal.json, keep each camera's HAL values
             * that the override fields correct, to put them next to those
             * fields in the starter below (as "_hal_..." references). */
            long long hal_exp_max[16], hal_frame_min[16];
            int ok_cam[16];
            for (i = 0; i < ncam; ++i) {
                char *e;
                ok_cam[i] = 0; hal_exp_max[i] = -1; hal_frame_min[i] = -1;
                if (caps(ids[i], out, sizeof out)) continue;   /* skip a bad camera   */
                fprintf(jf, "%s\n    %s", i ? "," : "", out);  /* caps is a JSON obj  */
                ok_cam[i] = 1;
                if ((e = strstr(out, "\"exposure_ns_range\":["))) {
                    e = strchr(e, ',');
                    if (e) hal_exp_max[i] = strtoll(e + 1, NULL, 10);
                }
                if ((e = strstr(out, "\"min_frame_ns\":{\"jpeg\":"))) hal_frame_min[i] = strtoll(e + 23, NULL, 10);
            }
            fprintf(jf, "\n  ]\n}\n");
            if (fclose(jf) != 0) { emit("{\"ok\":false,\"error\":\"probe: write failed\"}"); return EXIT_FAILED; }
            /* A starter override-hal.json, only if there is none: one block per
             * camera, every field the engine reads with the value in force now
             * -- the shipped device profile's where it has one, else the
             * built-in default -- and the HAL's own value alongside ("_hal_...",
             * never read) so the correction is made knowingly. The user's file
             * is read before the shipped profile: writing the built-in default
             * here would hide a measured value of the profile (the XA2's
             * longest shutter, 0.61 s, fell back to 1/2 s). The engine checks
             * the file at each open and logs unknown keys and out-of-range
             * values. */
            {
                /* The values in force, per camera: observed_shutter_max_ns,
                 * min_frame_ns, peak_edge, peak_width, zebra_jpeg, zebra_raw
                 * (k_starter, with their built-in defaults). Read before the
                 * file is created, while there is no user file to read. */
                static const struct { const char *key; long long dflt; } k_starter[6] = {
                    { "observed_shutter_max_ns", 500000000LL }, { "min_frame_ns", 33333333LL },
                    { "peak_edge", 40 }, { "peak_width", 2 }, { "zebra_jpeg", 250 }, { "zebra_raw", 992 } };
                long long sv[16][6];
                char ov[1100];
                FILE *of = NULL;
                int first = 1, k;
                snprintf(ov, sizeof ov, "%s/override-hal.json", dir);
                if (access(ov, F_OK) != 0) {
                    for (i = 0; i < ncam; ++i) {
                        if (!ok_cam[i]) continue;
                        /* This camera's shipped profile (matched by model, or
                         * by its RAW size), read afresh. */
                        find_shipped_profile(bridge, ids[i]);
                        for (k = 0; k < 6; ++k) sv[i][k] = read_override_i64(ids[i], k_starter[k].key, k_starter[k].dflt);
                    }
                    of = fopen(ov, "w");
                }
                if (of) {
                    fprintf(of, "{\n  \"_comment\": \"Measured corrections to what the HAL claims (docs/DEVICE-PROFILES.md). "
                                "Values are those in force when it was written (the shipped device profile's, else the built-in defaults); "
                                "_hal_ fields are the HAL's claims, for reference only. "
                                "Delete a camera block or a field to use the shipped profile, else the defaults.\",\n  \"cameras\": [");
                    for (i = 0; i < ncam; ++i) {
                        if (!ok_cam[i]) continue;
                        fprintf(of, "%s\n    {\n      \"camera_id\": \"%s\",\n      \"overrides\": {\n"
                                    "        \"_hal_exposure_max_ns\": %lld,\n"
                                    "        \"observed_shutter_max_ns\": %lld,\n"
                                    "        \"_hal_min_frame_ns\": %lld,\n"
                                    "        \"min_frame_ns\": %lld,\n"
                                    "        \"peak_edge\": %lld,\n        \"peak_width\": %lld,\n"
                                    "        \"zebra_jpeg\": %lld,\n        \"zebra_raw\": %lld\n"
                                    "      },\n      \"focus_calibration\": []\n    }",
                                first ? "" : ",", ids[i], hal_exp_max[i], sv[i][0],
                                hal_frame_min[i], sv[i][1], sv[i][2], sv[i][3], sv[i][4], sv[i][5]);
                        first = 0;
                    }
                    fprintf(of, "\n  ]\n}\n");
                    fclose(of);
                    log_line("# ", "probe: wrote a starter override-hal.json, one block per camera (edit it; the Focus cal. menu fills focus-calibration.json)");
                }
            }
        }
        snprintf(out, sizeof out, "{\"ok\":true,\"path\":\"%s\",\"cameras\":%d}", file, ncam);
        emit(out);
        return 0;
    }

    if (!strcmp(argv[1], "run") || !strcmp(argv[1], "stream")) {
        int streaming = !strcmp(argv[1], "stream");  /* stdout = frames if so    */
        indraw_open_fn op = (indraw_open_fn)a_dlsym(bridge, "indraw_open");
        indraw_jpeg_fn jpeg = (indraw_jpeg_fn)a_dlsym(bridge, "indraw_jpeg");
        indraw_close_fn cl = (indraw_close_fn)a_dlsym(bridge, "indraw_close");
        indraw_raw_fn raw = (indraw_raw_fn)a_dlsym(bridge, "indraw_raw");
        indraw_stack_fn stack = (indraw_stack_fn)a_dlsym(bridge, "indraw_stack");
        indraw_hdr_fn hdrfn = (indraw_hdr_fn)a_dlsym(bridge, "indraw_hdr");
        indraw_noiseprofile_fn np = (indraw_noiseprofile_fn)a_dlsym(bridge, "indraw_noiseprofile");
        indraw_focus_fn focusfn = (indraw_focus_fn)a_dlsym(bridge, "indraw_focus");
        indraw_preview_frame_fn pf = (indraw_preview_frame_fn)a_dlsym(bridge, "indraw_preview_frame");
        indraw_preview_settings_fn ps = (indraw_preview_settings_fn)a_dlsym(bridge, "indraw_preview_settings");
        indraw_preview_exposure_fn pe = (indraw_preview_exposure_fn)a_dlsym(bridge, "indraw_preview_exposure");
        indraw_ev_fn evfn = (indraw_ev_fn)a_dlsym(bridge, "indraw_ev");
        indraw_meter_fn mt = (indraw_meter_fn)a_dlsym(bridge, "indraw_meter");
        indraw_zoom_fn zf = (indraw_zoom_fn)a_dlsym(bridge, "indraw_zoom");
        indraw_tap_fn tf = (indraw_tap_fn)a_dlsym(bridge, "indraw_tap");
        indraw_wb_fn wf = (indraw_wb_fn)a_dlsym(bridge, "indraw_wb");
        indraw_scene_fn sf = (indraw_scene_fn)a_dlsym(bridge, "indraw_scene");
        indraw_wb_manual_fn wm = (indraw_wb_manual_fn)a_dlsym(bridge, "indraw_wb_manual");
        indraw_set_af_wait_fn aw = (indraw_set_af_wait_fn)a_dlsym(bridge, "indraw_set_af_wait");
        indraw_lens_position_fn lp = (indraw_lens_position_fn)a_dlsym(bridge, "indraw_lens_position");
        indraw_burst_fn bf = (indraw_burst_fn)a_dlsym(bridge, "indraw_burst");
        indraw_flash_fn ff = (indraw_flash_fn)a_dlsym(bridge, "indraw_flash");
        indraw_ae_lock_fn al = (indraw_ae_lock_fn)a_dlsym(bridge, "indraw_ae_lock");
        indraw_orient_fn orf = (indraw_orient_fn)a_dlsym(bridge, "indraw_orient");
        indraw_view_window_fn vwf = (indraw_view_window_fn)a_dlsym(bridge, "indraw_view_window");
        indraw_wb_pick_fn wbp = (indraw_wb_pick_fn)a_dlsym(bridge, "indraw_wb_pick");
        indraw_wb_fixed_fn wbx = (indraw_wb_fixed_fn)a_dlsym(bridge, "indraw_wb_fixed");
        indraw_wb_fixed_fn wbo = (indraw_wb_fixed_fn)a_dlsym(bridge, "indraw_wb_offset");   /* same shape: floats or NULL */
        indraw_loupe_fn lf = (indraw_loupe_fn)a_dlsym(bridge, "indraw_loupe");
        indraw_set_focus_cal_fn setcal_cmd = (indraw_set_focus_cal_fn)a_dlsym(bridge, "indraw_set_focus_calibration");
        {   /* abort paths: SIGUSR1 from the app, stdin hang-up (app gone).
             * The hang-up watcher (eof_watch) is started only once the
             * session is open, below: a start that fails leaves no thread. */
            struct sigaction sa;
            g_abort_fn = (indraw_request_abort_fn)a_dlsym(bridge, "indraw_request_abort");
            memset(&sa, 0, sizeof sa);
            sa.sa_handler = on_sigusr1;
            sigaction(SIGUSR1, &sa, NULL);
        }
        char *line = NULL;                      /* getline() buffer              */
        size_t cap = 0;
        int failures = 0;

        if (!op || !jpeg || !cl) return EXIT_BRIDGE;
        if (argc < 4 || !parse_size(argv[3], &jw, &jh)) { usage(); return EXIT_USAGE; }
        int want_jpeg = 1, want_raw = 1, want_yuv = 1, have_streams = 0;
        for (i = 4; i < argc; ++i) {            /* [PREVIEW_WxH] [raw=WxH] [yuv=WxH|max|jpeg] [type=raw|jpeg] [streams=LIST] */
            if (!strncmp(argv[i], "streams=", 8)) {
                /* The streams this session needs, besides the viewfinder: a
                 * comma list of jpeg, raw, yuv. Fewer streams is a lighter
                 * session (on the JP2 a 12-megapixel YUV stream beside the
                 * JPEG one slows the viewfinder down by a second). */
                const char *l = argv[i] + 8;
                have_streams = 1;
                want_jpeg = strstr(l, "jpeg") != NULL;
                want_raw = strstr(l, "raw") != NULL;
                want_yuv = strstr(l, "yuv") != NULL;
            } else if (!strncmp(argv[i], "raw=", 4)) {
                if (!parse_size(argv[i] + 4, &rw, &rh)) { usage(); return EXIT_USAGE; }
            } else if (!strncmp(argv[i], "yuv=", 4)) {
                int yw, yh;
                typedef int (*yuvsize_fn)(int, int);
                yuvsize_fn ys = (yuvsize_fn)a_dlsym(bridge, "indraw_set_yuv_size");
                if (!strcmp(argv[i] + 4, "jpeg")) { yw = yh = -2; }          /* as the JPEG: the chosen size */
                else if (!strcmp(argv[i] + 4, "jpeg+largest")) { yw = yh = -3; }   /* ... and, with no exact multiple, the largest stream averaged down */
                else if (!parse_size(argv[i] + 4, &yw, &yh)) { usage(); return EXIT_USAGE; }
                if (!ys || ys(yw, yh)) { usage(); return EXIT_USAGE; }
            } else if (!strncmp(argv[i], "type=", 5)) {
                if (!strcmp(argv[i] + 5, "raw")) type_raw = 1;
                else if (!strcmp(argv[i] + 5, "jpeg")) type_raw = 0;
                else { usage(); return EXIT_USAGE; }
            } else if (!parse_size(argv[i], &pw, &ph)) { usage(); return EXIT_USAGE; }
        }

        /* In stream mode, stdout is the binary frame channel from the very start:
         * route ALL JSON (open report, overrides, errors) to the log only, so
         * stdout contains nothing but SF2P frames. */
        if (streaming) g_streaming = 1;

        /* A camera service still busy with the previous session (the
         * Xperia 10 III after a JPEG stream): wait for the camera first. */
        wait_camera_listed(bridge, argv[2]);
        /* The shipped device profile for this phone, and the user's override
         * checked, BEFORE open: some corrections apply to the session's setup. */
        find_shipped_profile(bridge, argv[2]);
        g_ov_user_ok = check_override(argv[2]);
        apply_session_requests(bridge, argv[2]);   /* session parameters, before open */
        apply_stream_limits(bridge, argv[2], type_raw);   /* raw_stream / jpeg_max / streams, before open */
        apply_fps_max(bridge, argv[2]);                   /* fps_max, before open */
        apply_camera_list(bridge);                        /* camera_order / hidden: the cameras offered */
        if (have_streams) {                        /* streams=: only what this session needs */
            typedef int (*flag_fn)(int);
            typedef int (*yuvsize_fn)(int, int);
            flag_fn jsf = (flag_fn)a_dlsym(bridge, "indraw_set_jpeg_stream");
            yuvsize_fn ys = (yuvsize_fn)a_dlsym(bridge, "indraw_set_yuv_size");
            char msg[160];
            if (!want_jpeg && jsf) jsf(0);
            if (!want_raw) rw = rh = 0;
            if (!want_yuv && ys) ys(0, 0);
            snprintf(msg, sizeof msg, "streams asked: viewfinder%s%s%s", want_jpeg ? " + JPEG" : "", want_raw ? " + RAW" : "", want_yuv ? " + YUV" : "");
            log_line("# ", msg);
        }
        {   /* device-profile switch, read BEFORE open: the photo/RAW template */
            typedef int (*set_tpl_fn)(int);
            set_tpl_fn stp = (set_tpl_fn)a_dlsym(bridge, "indraw_set_still_template");
            int tpl = read_override_still_template(argv[2]);
            if (stp) stp(tpl);
            if (tpl) log_line("# still_template: ", "preview (override)");
        }
        rc = op(argv[2], jw, jh, pw, ph, rw, rh, out, sizeof out);
        emit(out);
        if (rc) {
            /* The session did not start (e.g. a RAW size the camera does
             * not list): the engine has closed what it opened, or never
             * opened the camera. Leave at once with _exit(), as
             * close_watchdog does. A normal exit() first runs the clean-up
             * of every library loaded, the Android ones (libhybris) among
             * them, and a failed start with --log was seen to crash there
             * or around it (exit 139, 27 Nov 2026; the cause not found).
             * Either way the system frees all of the process: its memory,
             * threads and libraries. _exit() does not flush the buffered
             * output: the reply and the log are flushed first. */
            log_line("# ", "the session did not start: the engine exits");
            fflush(NULL);
            _exit(EXIT_FAILED);
        }
        /* The stdin hang-up watcher (eof_watch), now that the session is
         * open: from here on a command can run long (a stack), and the app
         * gone must stop it. */
        if (g_abort_fn) {
            pthread_t t;
            if (pthread_create(&t, NULL, eof_watch, NULL) == 0) pthread_detach(t);
        }

        /* Apply device corrections (nature 2): read override-hal.json for this
         * camera and pass the typed values to the bridge. Today: the real
         * single-exposure ceiling, which replaces the built-in stacking max. */
        {
            indraw_set_override_fn setov =
                (indraw_set_override_fn)a_dlsym(bridge, "indraw_set_override");
            /* (The user's file was checked before open: a broken one is not
             * read, the shipped profile still is -- ov_source.) */
            long long shutter_max = read_override_checked(argv[2], "observed_shutter_max_ns");
            long long min_frame = read_override_checked(argv[2], "min_frame_ns");
            if (setov && (shutter_max > 0 || min_frame > 0)) {
                setov((int64_t)shutter_max, (int64_t)min_frame, out, sizeof out);
                emit(out);                         /* report what was applied      */
            }
            {   /* a manual ISO ceiling above the declared range (device profile; absent: the declared one) */
                typedef int (*set_iso_fn)(int, char *, size_t);
                set_iso_fn si = (set_iso_fn)a_dlsym(bridge, "indraw_set_iso_max");
                long long im = read_override_checked(argv[2], "observed_iso_max");
                if (si && im > 0) { si((int)im, out, sizeof out); emit(out); }
            }
            {   /* the lens' real closest stop and "no focus by touch" (device profile;
                 * absent: the declared stop, and the touch as usual) */
                typedef int (*sfp_fn)(float, int, int, char *, size_t);
                sfp_fn sf = (sfp_fn)a_dlsym(bridge, "indraw_set_focus_profile");
                long long fm = read_override_checked(argv[2], "focus_max_diopters");
                long long tf = read_override_checked(argv[2], "touch_focus_off");
                long long sp = read_override_checked(argv[2], "focus_step_percent");
                if (sf && (fm > 0 || tf == 1 || sp > 0)) { sf((float)fm, tf == 1 ? 0 : 1, (int)sp, out, sizeof out); emit(out); }
            }
            {   /* a longest exposure above the declared range (device profile; absent: the declared one) */
                typedef int (*set_exp_fn)(int64_t, char *, size_t);
                set_exp_fn se = (set_exp_fn)a_dlsym(bridge, "indraw_set_exposure_max");
                long long em = read_override_checked(argv[2], "observed_exposure_max_ns");
                if (se && em > 0) { se((int64_t)em, out, sizeof out); emit(out); }
            }
            {   /* our JPG's processing by default on this camera (device profile
                 * jpg_*; absent: the app's own), told to the engine for the
                 * caps line (the menu's defaults) -- jpg_default_csv */
                typedef int (*set_jd_fn)(const char *);
                set_jd_fn sj = (set_jd_fn)a_dlsym(bridge, "indraw_set_jpg_default");
                char csv[48], m[200];
                const long long noise = read_override_checked(argv[2], "jpg_frame_noise");
                ctl_set_frame_noise(noise > 0 ? (int)noise : 100);
                g_luma_default = jpg_default_csv(argv[2], csv, sizeof csv);
                if (sj) sj(csv);
                snprintf(m, sizeof m, "jpg defaults for camera %s (method,frames,tile_frames,colour,moire,luma,sharpen): %s", argv[2], csv);
                log_line("# ", m);
            }
            {   /* a pause before each capture (device profile; absent: none) */
                typedef int (*set_delay_fn)(int);
                set_delay_fn sd = (set_delay_fn)a_dlsym(bridge, "indraw_set_capture_delay");
                long long cd = read_override_checked(argv[2], "capture_delay_ms");
                if (sd && cd > 0) {
                    char m[64];
                    sd((int)cd);
                    snprintf(m, sizeof m, "%lld ms (override)", cd);
                    log_line("# capture_delay: ", m);
                }
            }
            /* Preview-aid thresholds (peaking/zebra), also tunable per device. */
            {
                indraw_set_aids_override_fn setaids =
                    (indraw_set_aids_override_fn)a_dlsym(bridge, "indraw_set_aids_override");
                long long pe = read_override_checked(argv[2], "peak_edge");
                long long zj = read_override_checked(argv[2], "zebra_jpeg");
                long long zr = read_override_checked(argv[2], "zebra_raw");
                long long pw = read_override_checked(argv[2], "peak_width");
                if (setaids && (pe > 0 || zj > 0 || zr > 0 || pw > 0)) {
                    setaids((int64_t)pe, (int64_t)zj, (int64_t)zr, (int64_t)pw, out, sizeof out);
                    emit(out);
                }
            }
            /* The measured lens-shading calibration for this phone and camera
             * (shading_<maker>-<model>_cam<ID>_<W>x<H>.json): the user's
             * device-profiles/lens-shading/ first, then the one shipped with
             * the engine in /usr/share/rawfish-ir (visible in the app's sandbox);
             * unless the override says "hal" or "none". */
            {
                indraw_shading_load_fn sl = (indraw_shading_load_fn)a_dlsym(bridge, "indraw_shading_load");
                char pdir[1024], udir[1100];
                g_shading_params = (indraw_shading_params_fn)a_dlsym(bridge, "indraw_shading_params");
                g_shading_calibrate = (indraw_shading_calibrate_fn)a_dlsym(bridge, "indraw_shading_calibrate");
                if (sl && profile_dir(pdir, sizeof pdir) == 0) {
                    snprintf(udir, sizeof udir, "%s/lens-shading", pdir);
                    mkdir(udir, 0755);                   /* where to drop a calibration */
                    {   /* the calibration file name the device profile gives, if any */
                        typedef int (*sname_fn)(const char *);
                        sname_fn sn = (sname_fn)a_dlsym(bridge, "indraw_shading_name");
                        char nm[200] = "";
                        ov_string(argv[2], "shading_file", nm, sizeof nm);
                        if (sn) sn(nm);
                    }
                    sl(udir, "/usr/share/rawfish-ir/lens-shading", read_override_shading(argv[2]), out, sizeof out);
                    log_line("# shading: ", out);
                }
            }
            /* The lens distortion model of this camera; the correction as set */
            g_bridge_for_vendor = bridge;
            snprintf(g_lensfix_cam, sizeof g_lensfix_cam, "%s", argv[2]);
            lensfix_load_model();
            lensfix_apply(out);
            colourfix_load(argv[2]);                /* the colour shading fix of our JPGs ... */
            colourfix_emit();                       /* ... and of the viewfinder */
            if (g_lensfix) emit(out);
            {   /* the camera's zones, one line at each start (see indraw_region_report) */
                typedef int (*rr_fn)(char *, size_t);
                rr_fn rr = (rr_fn)a_dlsym(bridge, "indraw_region_report");
                if (rr && rr(out, sizeof out) == 0) log_line("# regions: ", out);
            }
            {   /* read-only: what the preview / photo / RAW requests carry
                 * (AF mode, intent, vendor keys with type and value) */
                typedef int (*tpl_rep_fn)(char *, size_t);
                tpl_rep_fn tr = (tpl_rep_fn)a_dlsym(bridge, "indraw_template_report");
                /* Detailed log only: held until "checks on" (sent after the
                 * start) writes it, dropped otherwise. */
                if (tr && tr(out, sizeof out) == 0) { free(g_templates); g_templates = strdup(out); }
            }
            /* Vendor (chipset) request keys the device profile asks for. */
            g_bridge_for_vendor = bridge;
            apply_vendor_requests((indraw_vendor_set_fn)a_dlsym(bridge, "indraw_vendor_set"), argv[2], out);
            /* Focus calibration table (maps real metres -> HAL diopters). */
            {
                indraw_set_focus_cal_fn setcal =
                    (indraw_set_focus_cal_fn)a_dlsym(bridge, "indraw_set_focus_calibration");
                float real_d[16], hal_d[16];
                int ncal = read_focus_calibration(argv[2], real_d, hal_d, 16);
                if (setcal && ncal > 0) {
                    /* The table is the shipped one with the user's files laid
                     * over it. If that mix is refused (a calibration whose lens
                     * values go down as the distance shortens: an autofocus
                     * that missed at some distances), the user's points are
                     * left out and the shipped table is used alone, rather
                     * than no table at all; the log says so, with the reason. */
                    if (setcal(real_d, hal_d, ncal, out, sizeof out) != 0) {
                        int nship = read_focus_calibration_text(ov_source(1), argv[2], real_d, hal_d, 16);
                        emit(out);                                   /* the refusal, as the engine words it */
                        log_line("# ", "focus: the calibration in override-hal.json / focus-calibration.json is not usable (see the line above); "
                                       "it is left out. Run the calibration again, or delete focus-calibration.json");
                        if (nship > 0 && setcal(real_d, hal_d, nship, out, sizeof out) == 0)
                            log_line("# ", "focus: the profile's own table is used");
                        else
                            log_line("# ", "focus: no calibration table; manual distances are uncalibrated (1:1)");
                    }
                    emit(out);
                } else {
                    /* No table: manual focus distances use the uncalibrated 1:1
                     * mapping. Warn in the log so test results are interpreted
                     * correctly (the device reports focus as uncalibrated). */
                    log_line("# ", "focus: no calibration table; manual distances are uncalibrated (1:1)");
                }
            }
        }

        /* In stream mode, stdout becomes the binary SF2P frame channel: route all
         * JSON (reports, errors) to the log only, and start streaming to fd 1. */
        if (streaming) {
            indraw_stream_start_fn sstart =
                (indraw_stream_start_fn)a_dlsym(bridge, "indraw_stream_start");
            /* The controller (docs/ARCHITECTURE.md) takes the engine's state
             * events through a pipe and forwards what the interface sees;
             * started before the stream so the first events (caps) go through
             * it too. Without it (older library) the engine streams them itself. */
            g_pe = pe; g_evfn = evfn; g_mt = mt; g_tf = tf; g_focusfn = focusfn; g_zf = zf; g_lf = lf; g_vwf = vwf;
            g_focus_opt = (indraw_focus_opt_fn)a_dlsym(bridge, "indraw_focus_opt");
            ctl_set_log(controller_log);         /* its diagnostics into our log */
            ctl_start((indraw_emit_fn)a_dlsym(bridge, "indraw_emit"),
                      (indraw_set_event_fd_fn)a_dlsym(bridge, "indraw_set_event_fd"),
                      controller_engine_line);
            if (sstart) { sstart(1, out, sizeof out); emit(out); }  /* fd 1 = stdout */
        } else {
            /* run mode: no controller, so send the engine's events (progress,
             * diagnostics) to stdout, where they appear in the terminal. */
            indraw_set_event_fd_fn sef = (indraw_set_event_fd_fn)a_dlsym(bridge, "indraw_set_event_fd");
            indraw_set_state_events_fn sse = (indraw_set_state_events_fn)a_dlsym(bridge, "indraw_set_state_events");
            if (sef) sef(1);                     /* events to stdout */
            if (sse) sse(0);                     /* but not the continuous "ae" line */
        }

        /* Command loop: the camera stays open (and the preview running) between photos. */
        while (getline(&line, &cap, stdin) > 0) {
            char *save = NULL, *cmd;
            line[strcspn(line, "\r\n")] = '\0'; /* drop the newline for the log  */
            /* "checks on|off" decides the log's detail before it is classed */
            if (!strncmp(line, "checks ", 7)) {
                __atomic_store_n(&g_log_detail, !strcmp(line + 7, "on"), __ATOMIC_RELAXED);
                ctl_set_detail(log_detailed());  /* the controller's own detailed diagnostics (the focus and exposure traces) */
                if (log_detailed() && g_templates) { log_line("# templates (at the start): ", g_templates); free(g_templates); g_templates = NULL; }
            }
            log_command("> ", line);             /* written now, or held for an error (log_class) */
            if (!strncmp(line, "xp ", 3) || !strncmp(line, "fc ", 3) || !strncmp(line, "vw ", 3) ||
                !strncmp(line, "sh ", 3)) {       /* the controller's own commands */
                char cap[256];
                const int press = !strncmp(line, "sh ", 3);
                if (press) shot_event(bridge, "shotstart\n");
                ctl_lock(); ctl_command(line); ctl_unlock();
                /* a series: its camera JPEGs lens-corrected after it */
                g_lf_defer = ctl_capture_count() > 1;
                /* a shutter press: the capture lines the controller decided, run
                 * here like typed ones (long: without the lock) */
                while (ctl_pop_capture(cap, sizeof cap)) {
                    char *csave = NULL, *ccmd;
                    log_command("c> ", cap);
                    ccmd = strtok_r(cap, " \t", &csave);
                    if (!ccmd) continue;
                    int failed;
                    ctl_engine_busy(1);
                    if (!strcmp(ccmd, "jpeg")) failed = cmd_jpeg(jpeg, &csave, out);
                    else if (!strcmp(ccmd, "raw")) failed = cmd_raw(bridge, raw, &csave, out);
                    else if (!strcmp(ccmd, "stack")) failed = cmd_stack(stack, &csave, out);
                    else if (!strcmp(ccmd, "hdr")) failed = cmd_hdr(bridge, hdrfn, &csave, out);
                    else if (!strcmp(ccmd, "burst")) failed = cmd_burst(bf, &csave, out);
                    else if (!strcmp(ccmd, "yuv")) failed = cmd_yuv(bridge, &csave, out);
                    else { log_line("# ", "controller: unknown capture line (not run)"); failed = 1; }
                    failures += failed;
                    if (failed) shot_failed_event(bridge);   /* said on the screen, not only in the log */
                    ctl_engine_busy(0);
                }
                if (g_lf_nlater) { ctl_engine_busy(1); lensfix_later_flush(); ctl_engine_busy(0); }
                g_lf_defer = 0;
                g_moment_s8 = g_moment_lk = 0;    /* the viewfinder's moment: for this press only */
                if (press) shot_event(bridge, "shotend\n");
                continue;
            }
            cmd = strtok_r(line, " \t", &save); /* first word                    */
            if (!cmd) continue;                 /* empty line                    */
            if (cmd[0] == '#') continue;        /* comment: logged above, ignored (UI diagnostics) */
            if (!strcmp(cmd, "quit")) break;
            /* Long commands (a photo, a burst, a stack) run with the lock
             * released and the controller told: its events keep flowing and
             * its own engine commands are deferred until the capture is over
             * (held, the lock would have stalled the stack's progress events,
             * then the engine's event writes). Short ones run under the lock:
             * one engine caller at a time. */
            /* A white-balance pick or restore waits for a RAW frame or the
             * AWB's first result (up to 2.5 s): run like a capture, without
             * the controller's lock, so the events keep flowing. */
            if (!strcmp(cmd, "shading") && save && !strncmp(save, "calibrate", 9)) {
                failures += cmd_shading(&save, out);   /* drives captures; ctl_engine_busy inside */
                continue;
            }
            /* "wb offset R,B | off": a white measured on another camera, carried
             * here as red and blue factors on this camera's automatic white
             * (indraw_wb_offset); it may also wait for the AWB's first result. */
            if (!strcmp(cmd, "wb") && save && !strncmp(save, "offset", 6)) {
                char *a1 = strtok_r(NULL, " \t\r\n", &save), *a2 = strtok_r(NULL, " \t\r\n", &save);
                float fv[2];
                (void)a1;
                ctl_engine_busy(1);
                if (!wbo) { emit("{\"ok\":false,\"error\":\"wb: bridge has no indraw_wb_offset\"}"); failures++; }
                else if (a2 && !strcmp(a2, "off")) { failures += wbo(NULL, out, OUT_SIZE) != 0; emit(out); }
                else if (!a2 || sscanf(a2, "%f,%f", &fv[0], &fv[1]) != 2) { emit("{\"ok\":false,\"error\":\"wb offset: R,B or off\"}"); failures++; }
                else { failures += wbo(fv, out, OUT_SIZE) != 0; emit(out); }
                ctl_engine_busy(0);
                continue;
            }
            if (!strcmp(cmd, "wb") && save && (!strncmp(save, "pick", 4) || !strncmp(save, "fixed", 5))) {
                char *a1 = strtok_r(NULL, " \t\r\n", &save), *a2 = strtok_r(NULL, " \t\r\n", &save);
                ctl_engine_busy(1);
                failures += cmd_wb_fixed(wbp, wbx, !strcmp(a1, "pick") ? "pick" : (a2 ? a2 : ""), out);
                ctl_engine_busy(0);
                continue;
            }
            if (!strcmp(cmd, "jpeg") || !strcmp(cmd, "raw") || !strcmp(cmd, "stack") || !strcmp(cmd, "hdr") ||
                !strcmp(cmd, "noiseprofile") || !strcmp(cmd, "burst")) {
                ctl_engine_busy(1);
                if (!strcmp(cmd, "jpeg")) failures += cmd_jpeg(jpeg, &save, out);
                else if (!strcmp(cmd, "raw")) failures += cmd_raw(bridge, raw, &save, out);
                else if (!strcmp(cmd, "stack")) failures += cmd_stack(stack, &save, out);
                else if (!strcmp(cmd, "hdr")) failures += cmd_hdr(bridge, hdrfn, &save, out);
                else if (!strcmp(cmd, "noiseprofile")) failures += cmd_noiseprofile(np, &save, out);
                else failures += cmd_burst(bf, &save, out);
                ctl_engine_busy(0);
                continue;
            }
            ctl_lock();                         /* one engine caller at a time   */
            if (!strcmp(cmd, "focus")) failures += cmd_focus(focusfn, &save, out);
            else if (!strcmp(cmd, "preview-frame")) failures += cmd_preview_frame(pf, &save, out);
            else if (!strcmp(cmd, "preview")) failures += cmd_preview(ps, &save, out);
            else if (!strcmp(cmd, "exposure")) failures += cmd_exposure(pe, &save, out);
            else if (!strcmp(cmd, "ev")) failures += cmd_ev(evfn, &save, out);
            else if (!strcmp(cmd, "meter")) failures += cmd_meter(mt, &save, out);
            else if (!strcmp(cmd, "checks")) failures += cmd_checks(bridge, &save, out);
            else if (!strcmp(cmd, "focuswait")) failures += cmd_focuswait(bridge, &save, out);
            else if (!strcmp(cmd, "aestate")) {               /* the HAL's live exposure, for the log */
                typedef int (*aes_fn)(char *, size_t);
                aes_fn af = (aes_fn)a_dlsym(bridge, "indraw_ae_state");
                if (af) { af(out, OUT_SIZE); emit(out); } else { emit("{\"ok\":false,\"error\":\"aestate: not in this engine\"}"); failures++; }
            }
            else if (!strcmp(cmd, "zoom")) failures += cmd_zoom(zf, &save, out);
            else if (!strcmp(cmd, "tap")) failures += cmd_tap(tf, &save, out);
            else if (!strcmp(cmd, "wb")) failures += cmd_wb(wf, wm, &save, out);
            else if (!strcmp(cmd, "yuv")) { failures += cmd_yuv(bridge, &save, out); g_moment_s8 = g_moment_lk = 0; }
            else if (!strcmp(cmd, "scene")) failures += cmd_scene(sf, &save, out);
            else if (!strcmp(cmd, "afwait")) failures += cmd_afwait(aw, &save, out);
            else if (!strcmp(cmd, "calib")) failures += cmd_calib(lp, setcal_cmd, argv[2], &save, out);
            else if (!strcmp(cmd, "flash")) failures += cmd_flash(ff, &save, out);
            else if (!strcmp(cmd, "aelock")) failures += cmd_aelock(al, &save, out);
            else if (!strcmp(cmd, "orient")) failures += cmd_orient(orf, &save, out);
            else if (!strcmp(cmd, "viewwin")) failures += cmd_viewwin(vwf, &save, out);
            else if (!strcmp(cmd, "loupe")) failures += cmd_loupe(lf, &save, out);
            else if (!strcmp(cmd, "shading")) failures += cmd_shading(&save, out);
            else if (!strcmp(cmd, "vf")) {                    /* "vf yuv|rgb": the viewfinder frames' format (SF2Y | SF2P) */
                typedef int (*vf_fn)(const char *, char *, size_t);
                vf_fn vff = (vf_fn)a_dlsym(bridge, "indraw_stream_format");
                char *a = strtok_r(NULL, " \t\r\n", &save);
                if (a && !strcmp(a, "aids")) {                 /* "vf aids N": the aids' maps with SF2H (SF2A) */
                    typedef int (*aids_fn)(int, int, char *, size_t);
                    aids_fn af = (aids_fn)a_dlsym(bridge, "indraw_stream_aids");
                    char *num = strtok_r(NULL, " \t\r\n", &save), *ev = strtok_r(NULL, " \t\r\n", &save);
                    if (!af) { emit("{\"ok\":false,\"error\":\"vf aids: not in this engine\"}"); failures++; }
                    else { failures += af(num ? atoi(num) : -1, ev ? atoi(ev) : 1, out, OUT_SIZE) != 0; emit(out); }
                }
                else if (a && !strcmp(a, "hwb")) {             /* "vf hwb PATH": zero copy (SF2H) */
                    typedef int (*hwb_fn)(const char *, char *, size_t);
                    hwb_fn hf = (hwb_fn)a_dlsym(bridge, "indraw_stream_hwb");
                    char *pth = strtok_r(NULL, " \t\r\n", &save);
                    if (!hf) { emit("{\"ok\":false,\"error\":\"vf hwb: not in this engine\"}"); failures++; }
                    else { failures += hf(pth, out, OUT_SIZE) != 0; emit(out); }
                }
                else if (!vff) { emit("{\"ok\":false,\"error\":\"vf: not in this engine (frames stay SF2P)\"}"); failures++; }
                else { failures += vff(a, out, OUT_SIZE) != 0; emit(out); }
            }
            else if (!strcmp(cmd, "lensfix")) failures += cmd_lensfix(&save, out);
            else if (!strcmp(cmd, "colourfix")) failures += cmd_colourfix(&save, out);
            else if (!strcmp(cmd, "fx")) failures += cmd_fx(&save, out);
            else if (!strcmp(cmd, "hdrlook")) failures += cmd_hdrlook(bridge, &save);
            else if (!strcmp(cmd, "hdrload")) failures += cmd_hdrload(bridge, &save, out);
            else if (!strcmp(cmd, "hdrpreview")) failures += cmd_hdrpreview(bridge, &save, out);
            else emit("{\"ok\":false,\"error\":\"unknown command\"}");
            ctl_unlock();
        }
        free(line);
        /* Always release the camera -- under the controller's lock, and
         * within CLOSE_WATCHDOG_S. The controller's reader thread sends the
         * engine commands of its own (the caps' view and focus: zoom, loupe,
         * focus) under that lock; the close ran beside them: a "quit" 1.2 s
         * after the start met the caps' commands, the zoom failed on the
         * closing session (-10007) and the close never returned, the process
         * left alive (log of 14 Nov, 15:32:25). Held, the lock lets the
         * reader finish its line first; after the close its commands find
         * the camera closed and fail harmlessly. */
        signal(SIGALRM, close_watchdog);
        alarm(CLOSE_WATCHDOG_S);
        ctl_lock();
        cl(out, sizeof out);
        ctl_unlock();
        emit(out);
        ctl_stop();                             /* after close: the last events are through */
        alarm(0);
        return failures ? EXIT_FAILED : 0;
    }

    usage();
    return EXIT_USAGE;
}
