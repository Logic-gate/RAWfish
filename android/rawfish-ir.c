/*
 * rawfish-ir.c -- Android side of indraw (built with the NDK, loaded through libhybris).
 *
 * This library owns ONE camera session that stays open between photos:
 *   - a small YUV preview stream runs continuously (repeating request), so
 *     auto-exposure, auto-white-balance and autofocus keep converging;
 *   - a JPEG stream is attached to the same session, so a photo is a single
 *     capture request on an already running pipeline ("warm" capture).
 *
 * Every exported function writes a JSON object into a caller-provided buffer
 * and returns 0 on success, or one of the RF_E* codes below on failure.
 * No callback ever crosses the libhybris boundary: the Sailfish side only
 * calls functions and reads the JSON they produce.
 *
 * Threads and locks (the contract; scripts/lockcheck.awk checks the parts a
 * line-by-line reading can, docs/ARCHITECTURE.md "Threads and locks"):
 *   - the caller's thread: the exported functions (the CLI's commands, one at
 *     a time under the controller's lock);
 *   - Camera2's threads: the image listeners (on_*_image) and the capture
 *     callbacks (on_preview_result, on_capture_completed/failed,
 *     on_meter_result/failed), which the HAL calls on threads of its own;
 *   - meter_main: the RAW exposure meter's thread, when the meter is on.
 * Two mutexes. g.lock guards the session state in g (everything but the
 * output descriptors); it is NOT recursive: never taken twice on one path.
 * g.out_lock guards the output: g.stream_fd, g.stream_yuv, g.event_fd, the
 * order of the SF2P/SF2Y frames and SF2M lines on the stream, events_dropped. The only
 * nesting order is g.lock -> out_lock (emit_event may be called with g.lock
 * held); never out_lock -> g.lock. No callback blocks on the controller:
 * events go into a non-blocking pipe (state lines dropped when it is full,
 * one-off events wait at most 300 ms). ThreadSanitizer cannot run this file
 * (it needs the HAL); the controller, which can, runs under TSan and
 * Helgrind in check-host.sh.
 */

#include <camera/NdkCameraCaptureSession.h> /* ACameraCaptureSession_*          */
#include <camera/NdkCameraDevice.h>         /* ACameraDevice_*                  */
#include <camera/NdkCameraManager.h>        /* ACameraManager_*                 */
#include <camera/NdkCameraMetadata.h>       /* ACameraMetadata_getConstEntry    */
#include <camera/NdkCameraMetadataTags.h>   /* ACAMERA_* tag numbers and values */
#include <camera/NdkCaptureRequest.h>       /* ACaptureRequest_*                */

#include "dngwrite.h"
#include "exifwrite.h"  /* our Exif APP1 for the HAL's JPEG       */
#include <sys/system_properties.h> /* __system_property_get: ro.product.* (make, model) */
#include <media/NdkImage.h>                 /* AImage_*                         */
#include <media/NdkImageReader.h>           /* AImageReader_*                   */

#include <errno.h>    /* errno after a failed write/rename        */
#include <fcntl.h>    /* open() flags                             */
#include <pthread.h>  /* mutex + condition variable               */
#include <dlfcn.h>    /* dlsym: NDK functions newer than the base   */
#include <dirent.h>   /* the lens profiles of this phone (lensdist_any) */
#include <poll.h>     /* waiting for room on the event pipe       */
#include <sys/socket.h> /* zero copy: buffer handles to the interface  */
#include <sys/un.h>
#include <signal.h>   /* sig_atomic_t for the abort flag          */
#include <sys/stat.h> /* mkdir for the previews folder             */
#include <stdarg.h>   /* va_list for the JSON writer              */
#include <stdint.h>   /* fixed-size integer types                 */
#include <stdio.h>    /* vsnprintf, snprintf, FILE (RAW sidecar)  */
#include <stdlib.h>   /* calloc, free (stacking accumulator)      */
#include <string.h>   /* memset, strerror                         */
#include <time.h>     /* clock_gettime                            */
#include <math.h>     /* isfinite: never emit nan/inf in JSON     */
#include <unistd.h>   /* write, close, unlink                     */

/* The exported entry points. On 32-bit ARM, Android (armeabi-v7a) passes
 * float / double arguments in the core registers ("softfp") while the caller,
 * the indraw CLI built for Sailfish armv7hl, passes them in the VFP registers
 * ("hard-float"): every exported function taking or returning a float read
 * its arguments from the wrong place (on the Xperia XA2 "focus continuous"
 * took the buffer's size for its address: SIGSEGV). The entry points are
 * therefore declared with the hard-float convention there; the library's
 * inside and its calls into Android keep the platform's. 64-bit ARM has one
 * convention only: unchanged. */
#if defined(__arm__) && !defined(__aarch64__)
#define IR_API __attribute__((visibility("default"), pcs("aapcs-vfp")))
#else
#define IR_API __attribute__((visibility("default"))) /* exported symbol */
#endif
#include "../rawfish-ir-version.h"   /* IR_VERSION, shared with the CLI */
#include "yuvframe.h"            /* the full-resolution YUV frame for the CLI's JPEG */
IR_API void indraw_yuv_free(ir_yuv_t *f);
#include "colortemp.h"           /* the white balance as a colour temperature */
#include "yuvsize.h"             /* the YUV stream a photo is averaged down from */
#include "sunlight.h"            /* is the scene lit by the sun? (the shading map, our JPG's fix) */
#include "shading.h"             /* the measured lens-shading calibration     */
#include "lensdist.h"            /* the lens distortion model and its remap   */
#include "shading_build.h"       /* building one from flat-field captures     */
#include "yuv.h"                 /* the preview's YUV -> RGB conversion       */
#include "viewfield.h"           /* what a viewfinder frame shows of its crop (16:9 on 4:3) */
#include "rawcheck.h"            /* a RAW16 frame the HAL left partly unwritten */
#include "focal35.h"             /* the 35 mm-equivalent focal length, by the diagonal */
#include "hdrmerge.h"            /* the HDR photo's alignment and merge            */
#include "rawseries.h"           /* its frames asked at once, matched with their results */
#include "photowhite.h"          /* the user's white asked of the camera for our JPG */
#include "hdrrender.h"           /* and its development into a JPG's frame         */
#include "dngread.h"             /* a DNG of ours read back, to develop it again   */
#include "mapsmooth.h"           /* a shading map without a grid */

/* Our JPG's processing when the device profile gives no default (see
 * indraw_set_jpg_default): the app's own, the same in the CLI and the menu. */
#define JPG_DEFAULT_BUILTIN "auto,2,0,0,3"

static int g_screen_notch = -1;   /* the screen's top cutout, from the device profile (-1 unknown) */

/* Return codes shared by every exported function. */
enum {
    IR_OK = 0,
    IR_EARG = 1,      /* invalid argument (size, quality, mode...)     */
    IR_ESTATE = 2,    /* camera not open / already open                */
    IR_ESETUP = 3,    /* a Camera2 or ImageReader setup call failed    */
    IR_ECAPTURE = 4,  /* capture failed, device error or timeout       */
    IR_EFILE = 5,     /* the JPEG could not be written                 */
};

/* Capture variants (bit flags), to find what lets long exposures through.
 * Each one is set or restored on every capture, so none of them sticks. */
/* Focus modes, kept close to Camera2 (the UI renames for display). */
enum {
    IR_FOCUS_KEEP = 0,      /* leave focus as the request has it (default = auto) */
    IR_FOCUS_AUTO,          /* AF_MODE_AUTO: one scan, then hold                   */
    IR_FOCUS_CONTINUOUS,    /* AF_MODE_CONTINUOUS_PICTURE                          */
    IR_FOCUS_CONTINUOUS_VIDEO, /* AF_MODE_CONTINUOUS_VIDEO                         */
    IR_FOCUS_MACRO,         /* AF_MODE_MACRO                                       */
    IR_FOCUS_EDOF,          /* AF_MODE_EDOF (extended depth of field)              */
    IR_FOCUS_MANUAL,        /* AF_MODE_OFF + LENS_FOCUS_DISTANCE (real distance,
                             * through the focus calibration)                     */
    IR_FOCUS_HOLD,          /* AF_MODE_OFF at the lens position the HAL reports now */
    IR_FOCUS_RAW,           /* AF_MODE_OFF + LENS_FOCUS_DISTANCE set to the HAL's
                             * OWN value, no focus calibration (the lens-shading
                             * assistant walks lens positions this way)           */
};

enum {
    IR_V_PAUSE = 1,        /* stop the repeating preview during the capture      */
    IR_V_FPS_LOW = 2,      /* AE target FPS range = the lowest one listed        */
    IR_V_CONTROL_OFF = 4,  /* CONTROL_MODE OFF: no 3A at all for that request    */
};

/* ------------------------------------------------------------------------- */
/* Small helpers                                                             */
/* ------------------------------------------------------------------------- */

/* Fills `buf` with the current local wall-clock time as an EXIF datetime
 * string, "YYYY:MM:DD HH:MM:SS". Uses the system clock (not the sensor's
 * monotonic timestamp, which is not calendar time). buf must hold >= 20 bytes. */
static void exif_datetime(char *buf, size_t n)
{
    time_t t = time(NULL);                /* calendar time now                 */
    struct tm tm;
    localtime_r(&t, &tm);                 /* broken down, local zone           */
    strftime(buf, n, "%Y:%m:%d %H:%M:%S", &tm); /* EXIF format                 */
}

/* Monotonic clock in milliseconds (never jumps with wall-clock changes). */
static double now_ms(void)
{
    struct timespec ts;                                  /* seconds + nanoseconds  */
    clock_gettime(CLOCK_MONOTONIC, &ts);                 /* read monotonic clock   */
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;  /* convert to ms          */
}

/* Absolute deadline "now + ms" on CLOCK_MONOTONIC, for pthread_cond_timedwait. */
static struct timespec deadline_in(int ms)
{
    struct timespec ts;                        /* result                            */
    clock_gettime(CLOCK_MONOTONIC, &ts);       /* start from now                    */
    ts.tv_sec += ms / 1000;                    /* add whole seconds                 */
    ts.tv_nsec += (long)(ms % 1000) * 1000000; /* add the remaining milliseconds    */
    if (ts.tv_nsec >= 1000000000L) {           /* carry nanoseconds into seconds    */
        ts.tv_sec += 1;
        ts.tv_nsec -= 1000000000L;
    }
    return ts;
}

/* JSON writer into a fixed buffer: never overflows, remembers truncation. */
typedef struct {
    char *buf;      /* caller's buffer              */
    size_t size;    /* its capacity                 */
    size_t limit;   /* usable size (= size - tail reserve) */
    size_t len;     /* bytes written so far         */
    int truncated;  /* set once the buffer overflowed */
} jw_t;

#define JW_TAIL 24             /* bytes kept free for a closing marker */
static void jw_init(jw_t *w, char *buf, size_t size)
{
    w->buf = buf;              /* where to write                     */
    w->size = size;            /* total capacity                     */
    w->limit = size > JW_TAIL ? size - JW_TAIL : size; /* reserve a tail */
    w->len = 0;                /* nothing written yet                */
    w->truncated = 0;          /* nothing dropped yet                */
    if (buf && size) buf[0] = '\0'; /* start with an empty string    */
}

/* printf-style append; silently truncates when the buffer is full. */
static void jw_add(jw_t *w, const char *fmt, ...)
{
    va_list ap;                                       /* the "..." arguments          */
    int n;                                            /* chars vsnprintf wanted       */
    if (!w->buf || w->len + 1 >= w->limit) { w->truncated = 1; return; } /* no room: drop */
    va_start(ap, fmt);
    n = vsnprintf(w->buf + w->len, w->limit - w->len, fmt, ap); /* append             */
    va_end(ap);
    if (n < 0) return;                                /* formatting error: ignore     */
    if ((size_t)n >= w->limit - w->len) { w->len = w->limit - 1; w->truncated = 1; } /* full */
    else w->len += (size_t)n;                         /* normal case                  */
}

/* Appends a JSON string VALUE (with surrounding quotes), escaping the
 * characters JSON requires, so a path with a quote, backslash or control
 * character can never break the report. */
static void jw_str(jw_t *w, const char *s)
{
    jw_add(w, "\"");                      /* opening quote                     */
    for (; s && *s; ++s) {
        unsigned char c = (unsigned char)*s;
        if (c == '"' || c == '\\') jw_add(w, "\\%c", c);  /* escape " and \   */
        else if (c == '\n') jw_add(w, "\\n");               /* newline          */
        else if (c == '\r') jw_add(w, "\\r");               /* carriage return  */
        else if (c == '\t') jw_add(w, "\\t");               /* tab              */
        else if (c < 0x20) jw_add(w, "\\u%04x", c);          /* other controls   */
        else jw_add(w, "%c", c);                              /* plain byte       */
    }
    jw_add(w, "\"");                      /* closing quote                     */
}

/* Appends a closing ,"truncated":true/false} using the reserved tail, so the
 * flag is always present even when the body filled the buffer. */
static void jw_finish(jw_t *w)
{
    const char *tail = ",\"truncated\":false}";
    size_t need = strlen(tail);
    if (!w->buf || w->size < 96) return;
    if (w->truncated) {
        /* A body cut anywhere (inside a string, a number...) is not JSON
         * whatever flag follows it: replace it by a valid error reply that
         * says so (0.47.62). The caller's buffer is what it is; a caps on a
         * very talkative HAL would hit this. */
        snprintf(w->buf, w->size, "{\"ok\":false,\"stage\":\"json\",\"error\":\"reply too long for the %zu-byte buffer\",\"status\":0,\"truncated\":true}", w->size);
        w->len = strlen(w->buf);
        return;
    }
    if (w->len > w->size - need - 1) w->len = w->size - need - 1; /* make room    */
    memcpy(w->buf + w->len, tail, need + 1);          /* includes the NUL         */
    w->len += need;
}

/* Writes {"ok":false,"stage":...,"error":...,"status":N} and returns code. */
static int fail(char *out, size_t out_size, int code, const char *stage,
                const char *error, int status)
{
    jw_t w;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":false,\"stage\":\"%s\",\"error\":", stage);
    jw_str(&w, error);                       /* quoted: a path or a quote in the text stays valid JSON */
    jw_add(&w, ",\"status\":%d}", status);
    return code;
}

/* Name <-> value table for noise-reduction modes (used on both directions). */
static const struct { const char *name; int value; } k_nr_modes[] = {
    { "off_noise", ACAMERA_NOISE_REDUCTION_MODE_OFF },
    { "fast_noise", ACAMERA_NOISE_REDUCTION_MODE_FAST },
    { "hq_noise", ACAMERA_NOISE_REDUCTION_MODE_HIGH_QUALITY },
    { "minimal_noise", ACAMERA_NOISE_REDUCTION_MODE_MINIMAL },
    { "zsl_noise", ACAMERA_NOISE_REDUCTION_MODE_ZERO_SHUTTER_LAG },
};

/* Edge (sharpening) mode value -> name. Values: OFF 0, FAST 1, HIGH_QUALITY 2, ZSL 3. */
static const char *edge_name(int value)
{
    switch (value) {
    case ACAMERA_EDGE_MODE_OFF:              return "off_edge";
    case ACAMERA_EDGE_MODE_FAST:             return "fast_edge";
    case ACAMERA_EDGE_MODE_HIGH_QUALITY:     return "hq_edge";
    case ACAMERA_EDGE_MODE_ZERO_SHUTTER_LAG: return "zsl_edge";
    default:                                 return "unknown";
    }
}

/* Value -> short name (or "unknown"). */
static const char *nr_name(int value)
{
    size_t i;
    for (i = 0; i < sizeof k_nr_modes / sizeof k_nr_modes[0]; ++i)
        if (k_nr_modes[i].value == value) return k_nr_modes[i].name;
    return "unknown";
}

/* Scene-mode value -> name. Camera2 defines these; what each DOES is left to
 * the vendor, so we only list what the device declares (no interpretation). */
static const char *scene_name(int v)
{
    switch (v) {
    case ACAMERA_CONTROL_SCENE_MODE_DISABLED:       return "disabled";
    case ACAMERA_CONTROL_SCENE_MODE_FACE_PRIORITY:  return "face_priority";
    case ACAMERA_CONTROL_SCENE_MODE_ACTION:         return "action";
    case ACAMERA_CONTROL_SCENE_MODE_PORTRAIT:       return "portrait";
    case ACAMERA_CONTROL_SCENE_MODE_LANDSCAPE:      return "landscape";
    case ACAMERA_CONTROL_SCENE_MODE_NIGHT:          return "night";
    case ACAMERA_CONTROL_SCENE_MODE_NIGHT_PORTRAIT: return "night_portrait";
    case ACAMERA_CONTROL_SCENE_MODE_THEATRE:        return "theatre";
    case ACAMERA_CONTROL_SCENE_MODE_BEACH:          return "beach";
    case ACAMERA_CONTROL_SCENE_MODE_SNOW:           return "snow";
    case ACAMERA_CONTROL_SCENE_MODE_SUNSET:         return "sunset";
    case ACAMERA_CONTROL_SCENE_MODE_STEADYPHOTO:    return "steadyphoto";
    case ACAMERA_CONTROL_SCENE_MODE_FIREWORKS:      return "fireworks";
    case ACAMERA_CONTROL_SCENE_MODE_SPORTS:         return "sports";
    case ACAMERA_CONTROL_SCENE_MODE_PARTY:          return "party";
    case ACAMERA_CONTROL_SCENE_MODE_CANDLELIGHT:    return "candlelight";
    case ACAMERA_CONTROL_SCENE_MODE_BARCODE:        return "barcode";
    case ACAMERA_CONTROL_SCENE_MODE_HDR:            return "hdr";
    default:                                        return "unknown";
    }
}

/* Effect-mode value -> name (colour effects; cosmetic, vendor-rendered). */
static const char *effect_name(int v)
{
    switch (v) {
    case ACAMERA_CONTROL_EFFECT_MODE_OFF:        return "off";
    case ACAMERA_CONTROL_EFFECT_MODE_MONO:       return "mono";
    case ACAMERA_CONTROL_EFFECT_MODE_NEGATIVE:   return "negative";
    case ACAMERA_CONTROL_EFFECT_MODE_SOLARIZE:   return "solarize";
    case ACAMERA_CONTROL_EFFECT_MODE_SEPIA:      return "sepia";
    case ACAMERA_CONTROL_EFFECT_MODE_POSTERIZE:  return "posterize";
    case ACAMERA_CONTROL_EFFECT_MODE_AQUA:       return "aqua";
    case ACAMERA_CONTROL_EFFECT_MODE_BLACKBOARD: return "blackboard";
    case ACAMERA_CONTROL_EFFECT_MODE_WHITEBOARD: return "whiteboard";
    default:                                     return "unknown";
    }
}

/* AF-mode value -> name (the modes indraw exposes; the UI renames for display). */
static const char *af_mode_name(int v)
{
    switch (v) {
    case ACAMERA_CONTROL_AF_MODE_OFF:                return "off";
    case ACAMERA_CONTROL_AF_MODE_AUTO:               return "auto";
    case ACAMERA_CONTROL_AF_MODE_MACRO:              return "macro";
    case ACAMERA_CONTROL_AF_MODE_CONTINUOUS_VIDEO:   return "continuous_video";
    case ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE: return "continuous";
    case ACAMERA_CONTROL_AF_MODE_EDOF:               return "edof";
    default:                                         return "unknown";
    }
}

/* AF state value -> name, so reports are readable without the NDK headers. */
static const char *af_state_name(int s)
{
    switch (s) {
    case ACAMERA_CONTROL_AF_STATE_INACTIVE:           return "inactive";
    case ACAMERA_CONTROL_AF_STATE_PASSIVE_SCAN:       return "passive_scan";
    case ACAMERA_CONTROL_AF_STATE_PASSIVE_FOCUSED:    return "passive_focused";
    case ACAMERA_CONTROL_AF_STATE_ACTIVE_SCAN:        return "active_scan";
    case ACAMERA_CONTROL_AF_STATE_FOCUSED_LOCKED:     return "focused_locked";
    case ACAMERA_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED: return "not_focused_locked";
    case ACAMERA_CONTROL_AF_STATE_PASSIVE_UNFOCUSED:  return "passive_unfocused";
    default:                                          return "unknown";
    }
}

/* AE state value -> name. */
static const char *ae_state_name(int s)
{
    switch (s) {
    case ACAMERA_CONTROL_AE_STATE_INACTIVE:        return "inactive";
    case ACAMERA_CONTROL_AE_STATE_SEARCHING:       return "searching";
    case ACAMERA_CONTROL_AE_STATE_CONVERGED:       return "converged";
    case ACAMERA_CONTROL_AE_STATE_LOCKED:          return "locked";
    case ACAMERA_CONTROL_AE_STATE_FLASH_REQUIRED:  return "flash_required";
    case ACAMERA_CONTROL_AE_STATE_PRECAPTURE:      return "precapture";
    default:                                       return "unknown";
    }
}

/* True if the u8 list `tag` of `meta` contains `value`. */
static int u8_list_has(const ACameraMetadata *meta, uint32_t tag, int value)
{
    ACameraMetadata_const_entry e;                         /* the list            */
    uint32_t i;
    if (ACameraMetadata_getConstEntry(meta, tag, &e) != ACAMERA_OK) return 0; /* absent */
    if (e.type != ACAMERA_TYPE_BYTE) return 0;             /* unexpected type     */
    for (i = 0; i < e.count; ++i)
        if (e.data.u8[i] == value) return 1;               /* found               */
    return 0;
}

/* True if the camera lists an OUTPUT stream of `format` at exactly w x h. */
static int has_output_size(const ACameraMetadata *chars, int format, int w, int h)
{
    ACameraMetadata_const_entry e;   /* flat int32 list: format, width, height, isInput */
    uint32_t i;
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                                      &e) != ACAMERA_OK || e.type != ACAMERA_TYPE_INT32)
        return 0;
    for (i = 0; i + 3 < e.count; i += 4)                    /* one entry = 4 ints */
        if (e.data.i32[i] == format && e.data.i32[i + 1] == w &&
            e.data.i32[i + 2] == h && e.data.i32[i + 3] == 0) /* 0 = output         */
            return 1;
    return 0;
}

/* Largest OUTPUT size of `format` by pixel count, with width <= max_w when
 * max_w > 0 (preview pick). Returns 1 if one was found. */
static int largest_output_size_within(const ACameraMetadata *chars, int format, int max_w, int max_h, int *w, int *h)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    long best = 0;
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                                      &e) != ACAMERA_OK || e.type != ACAMERA_TYPE_INT32)
        return 0;
    for (i = 0; i + 3 < e.count; i += 4) {
        long px = (long)e.data.i32[i + 1] * e.data.i32[i + 2];
        if (e.data.i32[i] != format || e.data.i32[i + 3] != 0) continue;
        if (e.data.i32[i + 1] > max_w || e.data.i32[i + 2] > max_h) continue;
        if (px > best) { best = px; *w = e.data.i32[i + 1]; *h = e.data.i32[i + 2]; }
    }
    return best > 0;
}
/* The app's default JPEG size ("default"): among the sizes in the shape of
 * the largest one (within 2 %) whose width divides the largest's by 1, 2 or
 * 4 (the sensor's own scales), the largest of at most 13 megapixels: on the
 * JP2, 4096x3072 out of 8192x6144. The same rule as the menu's (SettingsMenu
 * defaultSize), so that the engine starts at the size the menu shows even
 * before the menu has seen the camera's sizes. 0 if none fits. */
static int largest_output_size(const ACameraMetadata *chars, int format, int max_w, int *w, int *h);
static int default_jpeg_size(const ACameraMetadata *chars, int *w, int *h)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    int lw = 0, lh = 0;
    long best = 0;
    if (!largest_output_size(chars, AIMAGE_FORMAT_JPEG, 0, &lw, &lh) || lw <= 0 || lh <= 0) return 0;
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                                      &e) != ACAMERA_OK || e.type != ACAMERA_TYPE_INT32)
        return 0;
    for (i = 0; i + 3 < e.count; i += 4) {
        int cw = e.data.i32[i + 1], ch = e.data.i32[i + 2];
        long px = (long)cw * ch;
        double ratio;
        if (e.data.i32[i] != AIMAGE_FORMAT_JPEG || e.data.i32[i + 3] != 0 || cw <= 0 || ch <= 0) continue;
        if (fabs((double)cw / ch - (double)lw / lh) > 0.02 * (double)lw / lh) continue;       /* the largest's shape */
        ratio = (double)lw / cw;
        if (fabs(ratio - floor(ratio + 0.5)) > 0.02) continue;
        if (floor(ratio + 0.5) != 1 && floor(ratio + 0.5) != 2 && floor(ratio + 0.5) != 4) continue;
        if (px > 13000000L) continue;
        if (px > best) { best = px; *w = cw; *h = ch; }
    }
    return best > 0;
}
static int largest_output_size(const ACameraMetadata *chars, int format, int max_w, int *w, int *h)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    long best = 0;
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                                      &e) != ACAMERA_OK || e.type != ACAMERA_TYPE_INT32)
        return 0;
    for (i = 0; i + 3 < e.count; i += 4) {
        long px = (long)e.data.i32[i + 1] * e.data.i32[i + 2];
        if (e.data.i32[i] != format || e.data.i32[i + 3] != 0) continue;
        if (max_w > 0 && e.data.i32[i + 1] > max_w) continue;
        if (px > best) { best = px; *w = e.data.i32[i + 1]; *h = e.data.i32[i + 2]; }
    }
    return best > 0;
}

/* The preview size: the largest output of `format` no wider than max_w whose
 * proportions are the photo's (jw x jh, within 2 %), so that the viewfinder
 * shows the photo's frame; if none matches, the largest no wider than max_w.
 * (The largest alone picked a square 1200x1200 on the Xperia XA2, whose
 * photos are 16:9.) */
static int preview_output_size(const ACameraMetadata *chars, int format, int max_w, int jw, int jh, int *w, int *h)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    long best = 0;
    double want = jh > 0 ? (double)jw / jh : 0;
    if (want > 0 && ACameraMetadata_getConstEntry(chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_INT32)
        for (i = 0; i + 3 < e.count; i += 4) {
            int cw = e.data.i32[i + 1], ch = e.data.i32[i + 2];
            long px = (long)cw * ch;
            if (e.data.i32[i] != format || e.data.i32[i + 3] != 0 || ch <= 0) continue;
            if (max_w > 0 && cw > max_w) continue;
            if (fabs((double)cw / ch / want - 1.0) > 0.02) continue;
            if (px > best) { best = px; *w = cw; *h = ch; }
        }
    if (best > 0) return 1;
    return largest_output_size(chars, format, max_w, w, h);
}

/* Appends "[[w,h],...]" for every OUTPUT size of `format`. */
static void add_sizes(jw_t *w, const ACameraMetadata *chars, int format)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    int first = 1;                                           /* comma management */
    jw_add(w, "[");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS,
                                      &e) == ACAMERA_OK && e.type == ACAMERA_TYPE_INT32) {
        for (i = 0; i + 3 < e.count; i += 4) {
            if (e.data.i32[i] != format || e.data.i32[i + 3] != 0) continue; /* skip */
            jw_add(w, "%s[%d,%d]", first ? "" : ",", e.data.i32[i + 1], e.data.i32[i + 2]);
            first = 0;
        }
    }
    jw_add(w, "]");
}

/* Appends "[[w,h,ns],...]" from a per-stream duration table (min frame
 * duration or stall duration: int64 format, width, height, ns). */
static void add_durations(jw_t *w, const ACameraMetadata *chars, uint32_t tag, int format)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    int first = 1;
    jw_add(w, "[");
    if (ACameraMetadata_getConstEntry(chars, tag, &e) == ACAMERA_OK && e.type == ACAMERA_TYPE_INT64)
        for (i = 0; i + 3 < e.count; i += 4) {
            if (e.data.i64[i] != format) continue;
            jw_add(w, "%s[%lld,%lld,%lld]", first ? "" : ",", (long long)e.data.i64[i + 1],
                   (long long)e.data.i64[i + 2], (long long)e.data.i64[i + 3]);
            first = 0;
        }
    jw_add(w, "]");
}

/* ------------------------------------------------------------------------- */
/* Session state (one camera at a time)                                      */
/* ------------------------------------------------------------------------- */

static struct {
    pthread_mutex_t lock;   /* protects every field written by callbacks      */
    pthread_cond_t cond;    /* signalled whenever such a field changes        */
    int sync_ready;         /* lock/cond initialised                          */

    /* Camera2 objects, created by indraw_open, released by close_all(). */
    ACameraManager *manager;
    ACameraMetadata *chars;                 /* static characteristics           */
    ACameraDevice *device;
    ACameraCaptureSession *session;
    ACaptureSessionOutputContainer *outputs;
    ACaptureSessionOutput *preview_output, *jpeg_output, *raw_output, *yuv_output;
    ACameraOutputTarget *preview_target, *jpeg_target, *raw_target, *yuv_target;
    ACaptureRequest *preview_request;       /* repeating request (viewfinder)   */
    ACaptureRequest *still_request;         /* reused for every photo           */
    ACaptureRequest *trigger_request;       /* one-shot AF/AE triggers (preview) */
    ACaptureRequest *raw_request;           /* RAW16 + preview, reused per RAW   */
    AImageReader *preview_reader, *jpeg_reader, *raw_reader, *yuv_reader;
    /* The viewfinder frame in RGB (yuv_to_rgb): one buffer, grown when a
     * frame is larger, reused for every frame -- it was a fresh 3.7 MB
     * malloc and free per frame (1280x960), 30 times a second. Touched by
     * the preview listener only; freed at close, after its reader. */
    uint8_t *pv_rgb;
    size_t pv_rgb_cap;
    /* The same frame packed as I420 (yuv_to_i420) when it goes out as SF2Y:
     * the same rules (preview listener only, freed at close). */
    uint8_t *pv_yuv;
    size_t pv_yuv_cap;
    /* The aids' maps (SF2A, aid_maps) and their scratch planes: the same
     * rules; freed too while no aid asks for them. */
    uint8_t *pv_aid, *pv_aid_tmp, *pv_aid_src;
    size_t pv_aid_cap, pv_aid_tmp_cap, pv_aid_src_cap;
    ANativeWindow *preview_window, *jpeg_window, *raw_window, *yuv_window; /* owned by readers */
    int af_continuous;                      /* CONTINUOUS_PICTURE is available  */
    int tpl_nr, tpl_edge;                   /* STILL_CAPTURE template values    */
    int tpl_control;                        /* template CONTROL_MODE, or -1     */
    int pv_nr, pv_edge;                     /* the PREVIEW's noise/edge (-1 = untouched); photos
                                             * never inherit them: each shot says its own, or the
                                             * template default applies */
    int32_t tpl_fps[2];                     /* template AE FPS range, or {-1,-1} */
    int fps_max;                            /* device profile "fps_max" (0: none; indraw_set_fps_max) */
    char cam_list[64];                      /* the cameras the app offers, in order ("" : the HAL's list; indraw_set_camera_list) */
    int32_t cap_fps[2];                     /* the AE range it gives, on every request and the session, or {-1,-1} */
    int32_t low_fps[2];                     /* lowest listed AE FPS range       */
    char camera_id[16];
    char make[64], model[64];               /* ro.product.manufacturer / .model  */
    int64_t override_shutter_max_ns;        /* 0 = none; else the tested ceiling */
    uint32_t raw_vres[8];                   /* diagnosis: vendor result keys the next RAW reports (indraw_set_raw_vres) */
    int raw_vres_n;
    int override_iso_max;                   /* 0 = none; else the highest ISO found to work in manual (above the declared range) */
    float override_focus_max_d;             /* 0 = none; else the lens' real closest stop, HAL units (below the declared one) */
    int no_touch_focus;                     /* 1: the device profile says a touch cannot focus this camera */
    /* Our JPG's processing by default on this camera, for the caps line
     * (jpg_default=): "frames,colour,moire,luma,sharpen",
     * set by the CLI from the device profile (indraw_set_jpg_default);
     * "" = the app's own defaults. The engine only reports it. */
    char jpg_default[48];
    int focus_step_pct;                     /* device profile: volume steps above 1 D as a % of the value (0 = constant) */
    int64_t override_exp_max_ns;            /* 0 = none; else the longest exposure found to work (above the declared range) */
    int lim_raw_off;                        /* device profile: no RAW stream      */
    int lim_jw, lim_jh;                     /* device profile: largest JPEG asked (0 = none) */
    int lim_no_jpeg;                        /* this session: no JPEG stream (RAW + preview) */
    int lim_exclusive;                      /* device profile: JPEG or RAW, one session each */
    int64_t override_min_frame_ns;          /* 0 = default 1/30 s floor; else set */
    int64_t override_peak_edge;             /* 0 = default 40; peaking gradient threshold */
    int64_t override_zebra_jpeg;            /* 0 = default 250; zebra level, jpg (0..255) */
    int64_t override_zebra_raw;             /* 0 = default 992; zebra level, raw (per-mille of white) */
    int64_t override_peak_width;            /* 0 = default 2; peaking line width (px) */
    /* Focus calibration: maps a REAL focus diopter (1/metres, 0 = infinity) to
     * the diopter to SEND the HAL, since LENS_FOCUS_DISTANCE is uncalibrated.
     * Points are kept sorted by real_d; 0 points = no table (use 1:1). */
    int focus_cal_n;                        /* number of points (0 = none)       */
    float focus_cal_real[16];              /* real diopters, ascending          */
    float focus_cal_hal[16];               /* HAL diopters to send              */
    float max_diopters;                    /* physical max (min focus distance) */
    int jpeg_w, jpeg_h;
    int preview_w, preview_h;               /* preview stream size (for SF2P)    */
    int sensor_orientation;                 /* SENSOR_ORIENTATION degrees (JP2: 90) */
    int lens_front;                         /* LENS_FACING_FRONT: the rotation adds the other way */
    int device_rot;                         /* the phone's physical rotation, clockwise from its
                                             * natural portrait (indraw_orient): 0/90/180/270 */
    int raw_w, raw_h;                       /* 0 x 0 = no RAW stream             */
    int shading_map;                        /* lens shading map can be reported  */
    /* Vendor keys set by vendor_request: their value as the preview RESULTS
     * report it (does the HAL apply what we send?), read on each result. */
    /* The measured lens-shading calibration (shading.h), when one is loaded
     * for this camera, and how a DNG's gain map is chosen: 1 the measured
     * one (when loaded, else the HAL's), 0 the HAL's, 2 none. The user's
     * dosing (pivot, strength, maximum gain) comes from the app. */
    shading_cal_t shade;
    int shade_have, shade_mode;
    double shade_last_d, shade_last_k;      /* the last photo's lens pos / light (preview) */
    int shade_last_measured;                /* the last DNG used the measured map */
    double shade_last_sun;                  /* the last DNG's light: the sun's share (sunlight.h) */
    int light_k;                            /* the last RAW's light, K (light_cct; 0: unknown) */
    double shade_balance, shade_strength, shade_max_gain;
    float *shade_buf;                       /* the composed map of the photo in progress */
    char shade_path[600];
    uint32_t vw_tag[8];
    char vw_value[8][64];
    int vw_n;

    /* Written by callbacks (under lock). */
    long preview_frames;                    /* frames seen on the preview stream */
    char pf_path_buf[1100];                 /* the path of a requested frame save: the engine's
                                             * OWN copy (the caller's buffer may be gone by the
                                             * time the listener writes, after a timeout) */
    const char *pf_path;                    /* non-NULL = save next preview frame here */
    int pf_done;                            /* set by the listener when written  */
    int pf_w, pf_h;                         /* size it wrote                     */
    int pf_err;                             /* 0 ok, else an error occurred      */
    int stream_fd;                          /* >=0 = stream SF2P frames to this fd */
    int stream_yuv;                         /* 1: frames go out as SF2Y (I420) instead,
                                             * 2: as SF2H, buffer handles (zero copy) (out_lock) */
    char hwb_path[108];                     /* SF2H: the unix socket the handles go to (out_lock) */
    int vf_buffers;                         /* the viewfinder reader's buffers (RAWFISH_VF_BUFFERS) */
    int aids_mask;                          /* SF2A maps asked ("vf aids N [EVERY]", AID_*), out_lock */
    int aids_every;                         /* ... with one frame in aids_every (1-4; 0 = 1), out_lock */
    int state_events;                       /* the continuous "ae" line is emitted (1) */
    unsigned events_dropped;                /* event lines dropped on a full pipe (out_lock) */
    int event_fd;                           /* >=0 = state events go to the controller
                                             * through this pipe (plain lines) instead
                                             * of the stream (indraw_set_event_fd)   */
    pthread_mutex_t out_lock;               /* serialises SF2P frames and SF2M events */

    long live_results;                      /* preview results seen since trigger */
    int trigger_seen;                       /* a result echoed our trigger       */
    int live_ae, live_af;                   /* 3A states of the latest result    */
    int live_lens_state;                    /* LENS_STATE: 0 stationary, 1 moving */
    float live_focus;                       /* LENS_FOCUS_DISTANCE in the preview  */
    float prev_live_focus;                  /* the same, one preview result earlier: a lens that
                                             * reports the same position twice in a row has stopped */
    /* The last wait for a manual distance (set_preview_focus_opt), for the
     * "lens" line of the log: lens_settle -1 no wait made, 1 settled, 0 not
     * settled when the wait ran out; lens_target the HAL value aimed at;
     * lens_wait_ms how long it waited. */
    int lens_settle, lens_wait_ms;
    float lens_target;
    /* The focus held for a long exposure (focus_freeze): the preview's own
     * continuous AF mode, put back by focus_thaw. */
    int focus_frozen;
    uint8_t frozen_af_mode;
    /* A YUV burst: results still to come before its "captured" (the
     * flash): sent with the LAST frame's result, when the sensor has
     * exposed every frame, not once they are all copied (on the JP2 the
     * copies of 8 frames take 0.9 s after a 0.3 s burst). 0: none. */
    int burst_results_left;
    int device_error;                       /* 0, or the onError code / -1       */
    AImage *jpeg_image;                     /* latest JPEG waiting to be saved   */
    AImage *yuv_image;                      /* latest full-resolution YUV frame  */
    ACaptureRequest *yuv_request;           /* YUV + preview, the HAL's NR/edge off */
#define YUV_BURST_MAX 8
    ACaptureRequest *yuv_burst_req[YUV_BURST_MAX]; /* the same, one per frame of a burst (own exposure each) */
    AImage *yuv_q[YUV_BURST_MAX]; int yuv_qn, yuv_burst_on;   /* a burst's frames, in order */
    char yuv_dng_path[1100], yuv_dng_dt[24];     /* the next burst also writes this DNG ("" none) */
    int yuv_down;                                /* the YUV stream is this many times the photo's size: averaged down on copy (1 = none) */
    int32_t ae_region[5]; int ae_region_on;      /* the exposure point in force (a long press), kept across focus taps */
    int ae_whole_on;                             /* since a sun was removed: the AE zone is the whole image, weight 1000 */
    int ts_realtime;                             /* the camera stamps frames with the boot clock (vf_pace) */
    int checks;                                  /* reports carry the viewfinder-vs-photo "check" (off by default: ~2 KB per shot) */
    double vf_last_mean, vf_last_clip_hi;        /* the viewfinder's last measure (vf_meter) */
    long vf_last_hist[3][64];                    /* and its histogram (bins of 4 levels, r;g;b) */
    long meter_last_hist[3][64];                 /* the RAW meter's last histogram (k_hist_edge bins) */
    int yuv_w, yuv_h;                       /* the YUV stream asked for (-1 max, -2 as the JPEG, -3 as the JPEG
                                             * with the largest-stream rule, 0 none) */
    int yuv_from_largest;                   /* -3 was asked (the interface's default): see yuvsize.h; 0 = the rule off */
    AImage *raw_image;                      /* latest RAW16 waiting to be saved  */
    ACameraMetadata *r_meta;                /* full copy of the last still result */
    /* "captured kind=..." still owed for the photo in progress (NULL: none).
     * It tells the interface the exposure is over (its white flash: "you may
     * move"). Sent at the FIRST of: the capture result (the sensor has read
     * the frame -- before any encoding) or the image itself (should the
     * result come late or never); once. (Before 0.47.32 only at the image:
     * a JPEG's flash waited for the encoding, 0.3-0.4 s after the pose.) */
    const char *captured_owed;
    int capture_failed;                     /* still request reported failure    */
    int capture_fail_reason;
    int result_ready;                       /* capture result copied below       */
    int64_t r_timestamp, r_exposure_ns;     /* from the capture result           */
    int64_t r_frame_ns;                     /* frame duration really used        */
    int32_t r_fps[2];                       /* AE target FPS range in the result */
    int r_control;                          /* CONTROL_MODE in the result        */
    int scene_mode;                         /* the scene in force (0 none): captures keep USE_SCENE_MODE */
    int32_t r_iso;
    int r_flash_fired;                      /* the last still result: flash fired */
    int r_ae_state, r_af_state;
    int r_nr, r_edge;                       /* modes the camera reports applied  */
    float r_focus_diopters;
    int32_t r_crop[4];                      /* the last still result's crop (SCALER_CROP_REGION); r_crop[2] 0 = not given */

    /* Live exposure of the preview (UI-facing, see indraw_preview_exposure):
     * what the repeating request asks for, mirrored on the meter request. */
    int64_t pv_exposure_ns;                 /* 0 = AE on; else manual exposure   */
    int pv_iso;                             /* manual ISO (with pv_exposure_ns)  */
    int ev_steps;                           /* AE compensation, in HAL steps     */
    long ae_results;                        /* preview results seen (for throttling) */
    int ae_sent_ae, ae_sent_af;             /* the 3A states of the last "ae" line sent (-2: none yet) */

    /* Exposure meter: periodic RAW16 frames measured in place (never written),
     * so the UI can run its own AE loop on linear sensor data. */
    ACaptureRequest *meter_request;         /* RAW16 + preview, preview template  */
    pthread_t meter_thread;
    int meter_thread_up;                    /* thread created                    */
    int meter_on;                           /* 1 = periodic captures running     */
    int meter_stop;                         /* ask the thread to exit            */
    int meter_interval_ms;                  /* period between measure captures   */
    int meter_inflight;                     /* measure captures not yet returned */
    int capture_busy;                       /* a photo is using the RAW stream   */
    int64_t meter_ts, meter_exposure_ns;    /* result of the latest meter frame  */
    int meter_iso;
    float zoom;                             /* digital zoom factor (1 = none)    */
    /* The focus area while zoomed (0.47.31). Without a region of ours the
     * JP2's HAL focuses on a default area of the WHOLE sensor, wider than a
     * zoomed view: it took an object just outside the frame, its sharp zone
     * sat low in the image. So, zoomed and no point tapped for focus, the AF
     * region is the middle third of the zoom window; at zoom 1 the entry is
     * removed again (the HAL's own default, as before). */
    int af_tapped;                          /* a tap set the AF region (until cleared) */
    /* Which Camera2 template the photo and RAW requests are built from: 0
     * (default, every phone so far) TEMPLATE_STILL_CAPTURE; 1 TEMPLATE_PREVIEW.
     * Set by a device profile only (override 'still_template': 'preview'), to
     * test whether a HAL's still template carries something of its own -- on
     * the Xperia XA2 the lens moved at the shutter although the capture asked
     * for AF off at the preview's distance. Read at open; JP2 untouched. */
    int still_template_preview;
    /* A fixed pause before every capture, after the focus has been set on
     * the preview and the capture request (ms; 0 = none, the default).
     * From a device profile only ("capture_delay_ms"): for a HAL whose lens
     * is still travelling when the capture is sent (the XA2). */
    int capture_delay_ms;
    /* Session parameters a device profile asks for ("session_request"):
     * keys the HAL reads only when the session is configured (the JP2's
     * MediaTek HDR mode 0x80030000, EIS...). Set before indraw_open; the
     * session is then created with
     * ACameraDevice_createCaptureSessionWithSessionParameters (API 28,
     * resolved at run time: absent on an Android 8.1 base such as the XA2's,
     * where they are reported unsupported and the session is plain). */
    struct { uint32_t tag; int type; double value; } session_req[8];
    int n_session_req;
    int session_params_used;                /* -1 unsupported, 0 none, 1 applied */
    int trigger_pending;                    /* an AF scan / AE precapture was started */
    int af_zoom_on;                         /* our zoom AF region is on the requests */
    int spot_on;                            /* the meter measures the tap's spot */
    float spot_hw, spot_hh;                 /* the spot half-size, sensor-normalised (follows the loupe) */
    int32_t tpl_ae_regions[5], tpl_af_regions[5];   /* the preview template's own zones (or "none": weight 0) */
    int64_t live_exp_ns;                    /* the preview's exposure and ISO, last result */
    int live_iso_v;
    int burst_on;                           /* JPEG callback queues instead of replacing */
    AImage *jpeg_q[8];                      /* the burst's images, in arrival order */
    int jpeg_qn;
    int awb_here;                           /* awb_gains read since THIS camera was opened (awb_seen outlives a change of camera) */
    int awb_hold;                           /* results still to skip before the AWB's neutral is read again (after a photo with the user's white) */
    double photo_dim;                       /* the photo's exposure x this (pw_gains; 1 or 0: unchanged) */
    int photo_white_ok;                     /* this camera takes a photo's own white: 1 yes, 0 not seen yet, -N: the last N did not */
    int flash_mode;                         /* 0 off, 1 auto, 2 on, 3 torch (indraw_flash) */
    int ae_lock;                            /* automatic exposure held (indraw_ae_lock)    */
    struct {
        int64_t ts; int32_t crop[4]; int iso; int64_t exp_ns;
        /* The white balance this frame was rendered with, from its result:
         * the gains (R, G even, G odd, B) and the 3x3 colour transform
         * (row-major). A white measured on the viewfinder's image (a camera
         * without RAW, see wbpick_from_view) must undo exactly these. */
        int has_wb; float gains[4]; double tr[9];
    } crop_ring[8];
                                            /* preview results by timestamp: crop and pair */
    int crop_ring_pos;
    int32_t sent_crop[4];                   /* the last crop announced with a frame (fcrop) */
    double view_win[4];                     /* what the interface shows (x, y, w, h, normalised in
                                             * the active array; the controller sets it): the
                                             * histograms cover it, not the HAL's frame */
    int have_view_win;
    float loupe;                            /* the focus loupe on the PREVIEW only (1 = off) */
    float loupe_cx, loupe_cy;               /* its centre, normalised in the active array    */
    float spot_x, spot_y;                   /* its centre, sensor-normalised 0..1 */
    int awb_mode;                           /* CONTROL_AWB_MODE set by indraw_wb (0 = auto default) */
    float awb_gains[4];                     /* last gains the HAL's AWB applied (R, Geven, Godd, B) */
    float wb_base_gains[4];                 /* the manual white's base, frozen when a shift begins */
    ACameraMetadata_rational wb_base_transform[9];
    int wb_base_frozen;                     /* 1 while a shift or tint is in force */
    int awb_auto_results;                   /* results since the AWB was (re)enabled: it must settle before its gains count */
    double ct_m1[9], ct_m2[9];              /* the sensor's two XYZ->camera calibration matrices */
    double ct_t1, ct_t2;                    /* their illuminants' temperatures (K); t2 0 = one only */
    int have_ct;                            /* (colortemp.h: the white balance in kelvin) */
    ACameraMetadata_rational awb_transform[9]; /* and its colour transform; for manual WB */
    int awb_seen;                           /* 1 once gains/transform were captured  */
    /* A white balance measured on a neutral object ("wb pick"): fixed gains
     * that replace the AWB's as the base of the manual white balance (the
     * shifts apply on top), until cleared ("wb fixed off"). */
    int wb_fixed;
    /* A white measured on ANOTHER camera, carried here as an offset from this
     * camera's automatic white (0.3.8, see indraw_wb_offset): the AWB's
     * gains with red and blue multiplied by these two factors. */
    int wb_offset_on;
    float wb_offset_r, wb_offset_b;
    float wb_fixed_gains[4];                /* R, Ge, Go, B */
    int wb_shift, wb_tint;                  /* the last manual shift / tint applied */
    int wbpick_pending, wbpick_done, wbpick_status;   /* status 0 ok, 1 clipped, 2 dark */
    double wbpick_rgb[3];                   /* the measured white, camera RGB (black-subtracted) */
    /* A camera without RAW: the white is measured on the viewfinder's image
     * instead, and the result is directly the gains to set (see
     * wbpick_from_view). wbpick_from_vf says which of the two answered. */
    int wbpick_from_vf;
    float wbpick_gains[4];
    int af_wait_ms;                         /* how long a capture waits for 3A (0 = 1500) */
    int af_scan_wait_ms;                    /* continuous AF scanning at the release: wait up to this for it to settle (0 = never) */
    int last_scan_wait_ms;                  /* how long the last capture waited for that (for its report; -1 = it did not need to) */
} g = { .lock = PTHREAD_MUTEX_INITIALIZER, .out_lock = PTHREAD_MUTEX_INITIALIZER, .stream_fd = -1, .event_fd = -1, .state_events = 1 };

/* Initialise the condition variable on CLOCK_MONOTONIC, once. */
static void sync_init(void)
{
    pthread_condattr_t a;
    if (g.sync_ready) return;                       /* already done              */
    pthread_condattr_init(&a);
    pthread_condattr_setclock(&a, CLOCK_MONOTONIC); /* match deadline_in()       */
    pthread_cond_init(&g.cond, &a);
    pthread_condattr_destroy(&a);
    g.sync_ready = 1;
}

/* ------------------------------------------------------------------------- */
/* Callbacks (run on Android threads owned by the camera framework)          */
/* ------------------------------------------------------------------------- */

/* Device lost (another app took it, or the service died). */
static void on_disconnected(void *ctx, ACameraDevice *dev)
{
    (void)ctx; (void)dev;
    pthread_mutex_lock(&g.lock);
    g.device_error = -1;                 /* -1 = disconnected               */
    pthread_cond_broadcast(&g.cond);     /* wake any waiting photo          */
    pthread_mutex_unlock(&g.lock);
}

/* Fatal device error; `err` is an ERROR_CAMERA_* code. */
static void on_device_error(void *ctx, ACameraDevice *dev, int err)
{
    (void)ctx; (void)dev;
    pthread_mutex_lock(&g.lock);
    g.device_error = err ? err : -2;     /* keep it non-zero                */
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

/* Session state changes: nothing to do yet, but non-NULL to be safe. */
static void on_session_noop(void *ctx, ACameraCaptureSession *s) { (void)ctx; (void)s; }

/* Preview frame available: count it and release it at once.
 * If nobody drained this reader it would fill up and stall the pipeline. */
static int ae_done(int s);   /* defined later; used by the preview listener */
static int af_done(int s);

/* Writes exactly `len` bytes to fd, retrying short writes; returns 0 on success
 * or -1 if the pipe broke (reader gone). */
static int write_all(int fd, const void *buf, size_t len)
{
    const uint8_t *p = buf;
    while (len) {
        ssize_t n = write(fd, p, len);
        if (n <= 0) { if (n < 0 && errno == EINTR) continue; return -1; }
        p += n; len -= (size_t)n;
    }
    return 0;
}

/* Writes one RGB frame to the stream fd in the SF2P framing (RAWfish-compatible):
 * a 16-byte little-endian header "SF2P" + width + height + byte count, then the
 * width*height*3 RGB bytes. Returns 0, or -1 if the pipe broke. */
static int write_sf2p(int fd, const uint8_t *rgb, int w, int h)
{
    uint8_t hdr[16];
    uint32_t bytes;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return -1;   /* a false header never goes out */
    bytes = (uint32_t)w * (uint32_t)h * 3u;
    hdr[0]='S'; hdr[1]='F'; hdr[2]='2'; hdr[3]='P';
    hdr[4]=(uint8_t)w; hdr[5]=(uint8_t)(w>>8); hdr[6]=(uint8_t)(w>>16); hdr[7]=(uint8_t)(w>>24);
    hdr[8]=(uint8_t)h; hdr[9]=(uint8_t)(h>>8); hdr[10]=(uint8_t)(h>>16); hdr[11]=(uint8_t)(h>>24);
    hdr[12]=(uint8_t)bytes; hdr[13]=(uint8_t)(bytes>>8); hdr[14]=(uint8_t)(bytes>>16); hdr[15]=(uint8_t)(bytes>>24);
    if (write_all(fd, hdr, sizeof hdr) != 0) return -1;
    return write_all(fd, rgb, bytes);
}

/* Writes one I420 frame in the SF2Y framing: the same 16-byte header with
 * the magic "SF2Y", then Y (w*h), U and V ((w+1)/2 * (h+1)/2 each) --
 * i420_size(w, h) bytes. The interface converts it on its GPU (0.3.11;
 * docs/ARCHITECTURE.md, rule 5). Returns 0, or -1 if the pipe broke. */
static int write_sf2y(int fd, const uint8_t *i420, int w, int h)
{
    uint8_t hdr[16];
    uint32_t bytes;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return -1;
    bytes = (uint32_t)i420_size(w, h);
    hdr[0]='S'; hdr[1]='F'; hdr[2]='2'; hdr[3]='Y';
    hdr[4]=(uint8_t)w; hdr[5]=(uint8_t)(w>>8); hdr[6]=(uint8_t)(w>>16); hdr[7]=(uint8_t)(w>>24);
    hdr[8]=(uint8_t)h; hdr[9]=(uint8_t)(h>>8); hdr[10]=(uint8_t)(h>>16); hdr[11]=(uint8_t)(h>>24);
    hdr[12]=(uint8_t)bytes; hdr[13]=(uint8_t)(bytes>>8); hdr[14]=(uint8_t)(bytes>>16); hdr[15]=(uint8_t)(bytes>>24);
    if (write_all(fd, hdr, sizeof hdr) != 0) return -1;
    return write_all(fd, i420, bytes);
}

/* Writes one SF2M metadata/event packet: an 8-byte header "SF2M" + little-endian
 * byte count, then `len` bytes of text (one line). Same channel as the frames,
 * distinguished by the magic, so the reader never confuses the two. */
static int write_sf2m(int fd, const char *text, int len)
{
    uint8_t hdr[8];
    hdr[0]='S'; hdr[1]='F'; hdr[2]='2'; hdr[3]='M';
    hdr[4]=(uint8_t)len; hdr[5]=(uint8_t)(len>>8); hdr[6]=(uint8_t)(len>>16); hdr[7]=(uint8_t)(len>>24);
    if (write_all(fd, hdr, sizeof hdr) != 0) return -1;
    return write_all(fd, text, (size_t)len);
}

/* Emits an SF2M event line to the stream, if streaming. Thread-safe: takes the
 * output lock so it never interleaves with a frame written by the preview
 * thread. No-op when not streaming. */
/* A state event (caps, ae, meter, captured, written, progress, stack_done).
 * With a controller attached (indraw_set_event_fd) it goes to the controller
 * through its pipe, as a plain line: the controller decides what the
 * interface sees and forwards with indraw_emit(). Without one, straight to
 * the stream as SF2M (the CLI used alone, older interfaces). Frame-bound
 * events ("fcrop") never come here: they are written with their frame.
 * Camera2 calls this on Android threads; a write() on a pipe is safe there. */
/* Events go to the controller's pipe from the CAMERA threads (preview
 * results, images, capture completions), under out_lock. The pipe's write
 * end is non-blocking (the controller sets it so): the reader thread may
 * be held up a while (an engine command it sent) while 'ae' lines (10/s,
 * more on 3A changes) and 'vfmeter' lines (2.5 KB, 10/s) keep coming, and a
 * blocking write here would stall the preview and every writer behind
 * out_lock. When the pipe is full: a STATE line (ae, vfmeter, meter -- the
 * next one supersedes it) is dropped; a one-off EVENT (captured, written,
 * wbpick, cal_*) waits up to 300 ms for room, then is dropped and counted
 * (0.47.58). A blocking fd (run mode: the terminal) never returns EAGAIN. */
static int event_is_state(const char *text)
{
    return !strncmp(text, "ae ", 3) || !strncmp(text, "vfmeter ", 8) || !strncmp(text, "meter ", 6)
        || !strncmp(text, "vfpace ", 7)             /* diagnostics: never worth a wait */
        || !strncmp(text, "zerocopy ", 9);
}
static void emit_event(const char *text)
{
    int fd, len = (int)strlen(text);
    pthread_mutex_lock(&g.out_lock);
    fd = g.event_fd;
    if (fd >= 0) {
        const char *p = text;
        int state = event_is_state(text), waited_ms = 0;
        while (len > 0) {
            ssize_t n = write(fd, p, (size_t)len);
            if (n < 0) {
                if (errno == EINTR) continue;
                if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    if (state || waited_ms >= 300) { g.events_dropped++; break; }
                    { struct pollfd pf; pf.fd = fd; pf.events = POLLOUT; poll(&pf, 1, 50); }
                    waited_ms += 50;
                    continue;
                }
                break;                                   /* EPIPE and the rest: the reader is gone */
            }
            p += n; len -= (int)n;
        }
    } else if (g.stream_fd >= 0)
        write_sf2m(g.stream_fd, text, len);
    pthread_mutex_unlock(&g.out_lock);
}

/* Is a stream attached? stream_fd and event_fd live under out_lock (the
 * writers' lock); g.lock may be held when this is called (g -> out is the
 * only nesting order in this file, never out -> g). */
static int streaming(void)
{
    int on;
    pthread_mutex_lock(&g.out_lock);
    on = g.stream_fd >= 0;
    pthread_mutex_unlock(&g.out_lock);
    return on;
}

/* The controller's way to the interface: one SF2M line on the stream, in
 * order with the frames (same lock, same writer). */
IR_API int indraw_emit(const char *text)
{
    int fd;
    if (!text) return IR_EARG;
    pthread_mutex_lock(&g.out_lock);
    fd = g.stream_fd;
    if (fd >= 0) write_sf2m(fd, text, (int)strlen(text));
    pthread_mutex_unlock(&g.out_lock);
    return fd >= 0 ? IR_OK : IR_ESTATE;
}

/* Attaches the controller: state events go to fd (a pipe the controller
 * reads on its own thread); -1 detaches (events back to the stream). */
IR_API int indraw_set_event_fd(int fd)
{
    pthread_mutex_lock(&g.out_lock);
    g.event_fd = fd;
    pthread_mutex_unlock(&g.out_lock);
    return IR_OK;
}
/* In run mode the CLI routes events to the terminal but does not want the
 * continuous preview-state ("ae ...") lines, only one-off events. It sets
 * this to 0; a controller (stream mode) leaves it 1. */
IR_API int indraw_set_state_events(int on)
{
    pthread_mutex_lock(&g.out_lock);
    g.state_events = on ? 1 : 0;
    pthread_mutex_unlock(&g.out_lock);
    return IR_OK;
}

/* "written kind=KIND path=PATH": the file is on disk (paths never contain
 * spaces: names are validated by the CLI). The UI uses it to save a preview
 * next to a DNG, and to refresh its gallery. */
/* The Exif Flash value: bit 0 fired; bits 3-4 the mode (01 compulsory firing,
 * 10 compulsory suppression, 11 auto). Our flash modes: 0 off, 1 auto, 2 on,
 * 3 torch (a light, written as fired). */
static int exif_flash_value(int fired)
{
    int mode = g.flash_mode == 1 ? 0x18 : g.flash_mode == 2 ? 0x08 : g.flash_mode == 3 ? 0x08 : 0x10;
    return mode | ((fired || g.flash_mode == 3) ? 1 : 0);
}

static void emit_written(const char *kind, const char *path)
{
    char line[1200];
    snprintf(line, sizeof line, "written kind=%s path=%s\n", kind, path);
    emit_event(line);
}

/* Converts one viewfinder YUV_420_888 image to RGB888 (width by height by
 * 3 bytes, row-major) in g.pv_rgb: the planes are read here, the
 * arithmetic is yuv420_to_rgb in yuv.h (bounds once per row, chroma terms
 * once per pair of pixels, pixel-exact with the former per-pixel loop and
 * tested against it on the host). Returns the buffer and fills out_w and
 * out_h, or NULL on any error. The buffer is the listener's own, valid
 * until its next call: never freed by the caller. Preview listener only. */
static uint8_t *yuv_to_rgb(AImage *img, int *out_w, int *out_h)
{
    uint8_t *py = NULL, *pu = NULL, *pv = NULL;
    int ly = 0, lu = 0, lv = 0, ry = 0, ru = 0, rv = 0, xy = 0, xu = 0, xv = 0;
    int w = 0, h = 0, fmt = 0, planes = 0;
    uint8_t *rgb;
    if (AImage_getWidth(img, &w) != AMEDIA_OK || AImage_getHeight(img, &h) != AMEDIA_OK ||
        AImage_getFormat(img, &fmt) != AMEDIA_OK || fmt != AIMAGE_FORMAT_YUV_420_888 ||
        AImage_getNumberOfPlanes(img, &planes) != AMEDIA_OK || planes < 3 ||
        AImage_getPlaneData(img, 0, &py, &ly) != AMEDIA_OK ||
        AImage_getPlaneData(img, 1, &pu, &lu) != AMEDIA_OK ||
        AImage_getPlaneData(img, 2, &pv, &lv) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 0, &ry) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 1, &ru) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 2, &rv) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 0, &xy) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 1, &xu) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 2, &xv) != AMEDIA_OK || w <= 0 || h <= 0)
        return NULL;
    if ((size_t)w * h * 3 > g.pv_rgb_cap) {
        uint8_t *grown = realloc(g.pv_rgb, (size_t)w * h * 3);
        if (!grown) return NULL;
        g.pv_rgb = grown; g.pv_rgb_cap = (size_t)w * h * 3;
    }
    rgb = g.pv_rgb;
    yuv420_to_rgb(py, ly, ry, xy, pu, lu, ru, xu, pv, lv, rv, xv, w, h, rgb);
    *out_w = w;
    *out_h = h;
    return rgb;
}

/* The same frame packed as I420 in g.pv_yuv (yuv420_to_i420 in yuv.h: a
 * copy of the planes, no arithmetic), for an SF2Y stream. Same contract as
 * yuv_to_rgb: the listener's own buffer, NULL on any error. */
static uint8_t *yuv_to_i420(AImage *img, int *out_w, int *out_h)
{
    uint8_t *py = NULL, *pu = NULL, *pv = NULL;
    int ly = 0, lu = 0, lv = 0, ry = 0, ru = 0, rv = 0, xy = 0, xu = 0, xv = 0;
    int w = 0, h = 0, fmt = 0, planes = 0;
    size_t need;
    if (AImage_getWidth(img, &w) != AMEDIA_OK || AImage_getHeight(img, &h) != AMEDIA_OK ||
        AImage_getFormat(img, &fmt) != AMEDIA_OK || fmt != AIMAGE_FORMAT_YUV_420_888 ||
        AImage_getNumberOfPlanes(img, &planes) != AMEDIA_OK || planes < 3 ||
        AImage_getPlaneData(img, 0, &py, &ly) != AMEDIA_OK ||
        AImage_getPlaneData(img, 1, &pu, &lu) != AMEDIA_OK ||
        AImage_getPlaneData(img, 2, &pv, &lv) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 0, &ry) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 1, &ru) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 2, &rv) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 0, &xy) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 1, &xu) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 2, &xv) != AMEDIA_OK || w <= 0 || h <= 0 || w > 16384 || h > 16384)
        return NULL;
    need = i420_size(w, h);
    if (need > g.pv_yuv_cap) {
        uint8_t *grown = realloc(g.pv_yuv, need);
        if (!grown) return NULL;
        g.pv_yuv = grown; g.pv_yuv_cap = need;
    }
    yuv420_to_i420(py, ly, ry, xy, pu, lu, ru, xu, pv, lv, rv, xv, w, h, g.pv_yuv);
    *out_w = w;
    *out_h = h;
    return g.pv_yuv;
}

/* A viewfinder frame as the meter reads it: RGB888 or I420 (one of the
 * two set), sampled one pixel at a time. */
typedef struct {
    const uint8_t *rgb, *i420; int w, h;
    /* or the camera's own planes, read where they lie (SF2H: no copy) */
    const uint8_t *py, *pu, *pv; int ry, ru, rv, xy, xu, xv;
} vf_img_t;
static inline void vf_get(const vf_img_t *im, int x, int y, uint8_t px[3])
{
    if (im->rgb) memcpy(px, im->rgb + ((size_t)y * im->w + x) * 3, 3);
    else if (im->i420) i420_px(im->i420, im->w, im->h, x, y, px);
    else {                                  /* yuv420_to_rgb's arithmetic */
        const int Y = im->py[(size_t)y * im->ry + (size_t)x * im->xy];
        const int U = im->pu[(size_t)(y / 2) * im->ru + (size_t)(x / 2) * im->xu] - 128;
        const int V = im->pv[(size_t)(y / 2) * im->rv + (size_t)(x / 2) * im->xv] - 128;
        px[0] = yuv_clip8(Y + ((91881 * V) >> 16));
        px[1] = yuv_clip8(Y - ((22554 * U + 46802 * V) >> 16));
        px[2] = yuv_clip8(Y + ((116130 * U) >> 16));
    }
}
/* The planes of a YUV_420_888 image for vf_get, checked against the
 * plane lengths (the corners of each plane); 0, or -1. */
static int vf_planes(AImage *img, vf_img_t *im)
{
    uint8_t *py = NULL, *pu = NULL, *pv = NULL;
    int ly = 0, lu = 0, lv = 0, w = 0, h = 0, fmt = 0;
    memset(im, 0, sizeof *im);
    if (AImage_getWidth(img, &w) != AMEDIA_OK || AImage_getHeight(img, &h) != AMEDIA_OK ||
        AImage_getFormat(img, &fmt) != AMEDIA_OK || fmt != AIMAGE_FORMAT_YUV_420_888 || w < 2 || h < 2 ||
        AImage_getPlaneData(img, 0, &py, &ly) != AMEDIA_OK || AImage_getPlaneData(img, 1, &pu, &lu) != AMEDIA_OK ||
        AImage_getPlaneData(img, 2, &pv, &lv) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 0, &im->ry) != AMEDIA_OK || AImage_getPlaneRowStride(img, 1, &im->ru) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 2, &im->rv) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 0, &im->xy) != AMEDIA_OK || AImage_getPlanePixelStride(img, 1, &im->xu) != AMEDIA_OK ||
        AImage_getPlanePixelStride(img, 2, &im->xv) != AMEDIA_OK)
        return -1;
    if ((long)(h - 1) * im->ry + (long)(w - 1) * im->xy >= ly ||
        (long)((h - 1) / 2) * im->ru + (long)((w - 1) / 2) * im->xu >= lu ||
        (long)((h - 1) / 2) * im->rv + (long)((w - 1) / 2) * im->xv >= lv)
        return -1;
    im->py = py; im->pu = pu; im->pv = pv; im->w = w; im->h = h;
    return 0;
}

/* ---- SF2A: the aids' values for a zero-copy viewfinder ----
 *
 * With SF2H the interface never sees the pixels, yet the zebra and the
 * peaking compare pixel values with thresholds. So the engine works those
 * values out here, on the full frame and with the interface's own
 * arithmetic (app/rawfish-ir-preview.cpp, overlayFrom), and sends one value
 * per 2x2 cell -- the cell of one chroma sample -- keeping the one that
 * decides: a cell compares with a threshold as its strongest pixel would.
 * Exact in value, coarser in place (the user's choice, 15 Nov 2026). Only
 * the maps asked for are computed and sent, in this order:
 *   AID_LAP   the peaking: |Laplacian| of the 2x2-smoothed green, max of
 *             the cell, sent as q = min(255, (a - 1) / 3) (0 for 0), so
 *             that q >= edge exactly when a > 3 * edge (the interface's
 *             test, edge 1-255); 0 within 2 pixels of the border
 *   AID_YMAX  the zebra on the luma: max Y of the cell
 *   AID_CMAX  the zebra on channels: max of R, G, B over the cell
 *   AID_LUM   the RAW zebra: (sum of the 4 Y + 2) / 4, which is the 2x2
 *             smoothed luma the interface sampled every other pixel
 * Each map is cw x ch bytes, cw = (w + 1) / 2, ch = (h + 1) / 2. */
enum { AID_LAP = 1, AID_YMAX = 2, AID_CMAX = 4, AID_LUM = 8, AID_ALL = 15 };

/* The frame's planes copied, row by row and in one block each, into the
 * listener's memory (g.pv_aid_src): Y with pixel stride 1, U and V apart.
 * The camera's buffer is slow to read byte by byte (not cached for the
 * CPU: the luma maximum alone took 5.5 ms a frame on the JP2, 0.7 ms on a
 * desktop -- log of 15 Nov 2026, 13:24); a block copy reads it at full
 * speed, then the work runs on the copy. 0, or -1 (no memory). */
static int aid_copy(const vf_img_t *im, vf_img_t *lc)
{
    const int w = im->w, h = im->h, cw = (w + 1) / 2, ch = (h + 1) / 2;
    const int inter = im->xu == 2 && im->xv == 2 && (im->pv == im->pu + 1 || im->pu == im->pv + 1);
    const size_t row = inter ? (size_t)2 * cw : (size_t)(cw - 1) * (im->xu > im->xv ? im->xu : im->xv) + 1;
    const size_t need = (size_t)w * h + (size_t)2 * cw * ch + row;
    uint8_t *y, *u, *v, *t;
    int r, x;
    if (need > g.pv_aid_src_cap) {
        uint8_t *grown = realloc(g.pv_aid_src, need);
        if (!grown) return -1;
        g.pv_aid_src = grown; g.pv_aid_src_cap = need;
    }
    y = g.pv_aid_src; u = y + (size_t)w * h; v = u + (size_t)cw * ch; t = v + (size_t)cw * ch;
    for (r = 0; r < h; ++r) {
        const uint8_t *src = im->py + (size_t)r * im->ry;
        if (im->xy == 1) memcpy(y + (size_t)r * w, src, (size_t)w);
        else for (x = 0; x < w; ++x) y[(size_t)r * w + x] = src[(size_t)x * im->xy];
    }
    for (r = 0; r < ch; ++r) {
        uint8_t *uo = u + (size_t)r * cw, *vo = v + (size_t)r * cw;
        if (inter) {                          /* NV12 / NV21: one span holds both */
            const uint8_t *pu = im->pu + (size_t)r * im->ru, *pv = im->pv + (size_t)r * im->rv;
            const uint8_t *base = pu < pv ? pu : pv;
            const int uo1 = pu < pv ? 0 : 1;
            memcpy(t, base, (size_t)2 * cw);
            for (x = 0; x < cw; ++x) { uo[x] = t[2 * x + uo1]; vo[x] = t[2 * x + 1 - uo1]; }
        } else {
            const uint8_t *pu = im->pu + (size_t)r * im->ru, *pv = im->pv + (size_t)r * im->rv;
            if (im->xu == 1) memcpy(uo, pu, (size_t)cw);
            else { memcpy(t, pu, (size_t)(cw - 1) * im->xu + 1); for (x = 0; x < cw; ++x) uo[x] = t[(size_t)x * im->xu]; }
            if (im->xv == 1) memcpy(vo, pv, (size_t)cw);
            else { memcpy(t, pv, (size_t)(cw - 1) * im->xv + 1); for (x = 0; x < cw; ++x) vo[x] = t[(size_t)x * im->xv]; }
        }
    }
    memset(lc, 0, sizeof *lc);
    lc->w = w; lc->h = h;
    lc->py = y; lc->ry = w; lc->xy = 1;
    lc->pu = u; lc->ru = cw; lc->xu = 1;
    lc->pv = v; lc->rv = cw; lc->xv = 1;
    return 0;
}

/* The payload into g.pv_aid: 16 bytes (mask, source w, h, 0; little
 * endian), then the maps. Returns its size, 0 on any error. */
static size_t aid_maps(const vf_img_t *src, int mask)
{
    vf_img_t copy;
    const vf_img_t *im = &copy;
    if (!src->py || aid_copy(src, &copy) != 0) return 0;
    const int w = im->w, h = im->h, cw = (w + 1) / 2, ch = (h + 1) / 2;
    const size_t n = (size_t)cw * ch;
    int k = 0, b, cx, cy, x, y;
    size_t need;
    uint8_t *o, *lap = NULL, *ymax = NULL, *cmax = NULL, *lum = NULL;
    mask &= AID_ALL;
    for (b = 1; b <= 8; b <<= 1) if (mask & b) ++k;
    if (!k || !im->py || w < 6 || h < 6) return 0;
    need = 16 + (size_t)k * n;
    if (need > g.pv_aid_cap) {
        uint8_t *grown = realloc(g.pv_aid, need);
        if (!grown) return 0;
        g.pv_aid = grown; g.pv_aid_cap = need;
    }
    o = g.pv_aid;
    {
        const uint32_t hd[4] = { (uint32_t)mask, (uint32_t)w, (uint32_t)h, 0 };
        for (b = 0; b < 4; ++b) { o[4*b] = (uint8_t)hd[b]; o[4*b+1] = (uint8_t)(hd[b] >> 8); o[4*b+2] = (uint8_t)(hd[b] >> 16); o[4*b+3] = (uint8_t)(hd[b] >> 24); }
    }
    o += 16;
    if (mask & AID_LAP)  { lap = o;  o += n; }
    if (mask & AID_YMAX) { ymax = o; o += n; }
    if (mask & AID_CMAX) { cmax = o; o += n; }
    if (mask & AID_LUM)  { lum = o;  o += n; }

#define AY(px, py_) im->py[(size_t)(py_) * im->ry + (size_t)(px) * im->xy]
    if (ymax || cmax || lum)
        for (cy = 0; cy < ch; ++cy) {
            const int y0 = 2 * cy, y1 = y0 + 1 < h ? y0 + 1 : y0;
            for (cx = 0; cx < cw; ++cx) {
                const int x0 = 2 * cx, x1 = x0 + 1 < w ? x0 + 1 : x0;
                const int a = AY(x0, y0), bq = AY(x1, y0), c = AY(x0, y1), d = AY(x1, y1);
                int m = a > bq ? a : bq;
                m = m > c ? m : c; m = m > d ? m : d;
                if (ymax) ymax[(size_t)cy * cw + cx] = (uint8_t)m;
                if (lum) lum[(size_t)cy * cw + cx] = (uint8_t)((a + bq + c + d + 2) >> 2);
                if (cmax) {
                    /* the cell shares one chroma sample: max(R,G,B) is the
                     * brightest Y plus the largest of the three offsets */
                    const int U = im->pu[(size_t)cy * im->ru + (size_t)cx * im->xu] - 128;
                    const int V = im->pv[(size_t)cy * im->rv + (size_t)cx * im->xv] - 128;
                    const int dr = (91881 * V) >> 16, dg = -((22554 * U + 46802 * V) >> 16), db = (116130 * U) >> 16;
                    int dm = dr > dg ? dr : dg;
                    dm = dm > db ? dm : db;
                    cmax[(size_t)cy * cw + cx] = yuv_clip8(m + dm);
                }
            }
        }
    if (lap) {
        /* Row by row, a few rows kept (they stay in the cache: the little
         * cores' L2 holds a few hundred KB, not the 2.4 MB of two whole
         * planes), in loops of plain arithmetic the compiler turns into
         * vector code (8 to 16 pixels an instruction):
         *   te   the chroma row's green offset t, one per pixel
         *   g    the green of two Y rows: clamp(Y - t)
         *   s    the 2x2 box of the green, three rows (y-1, y, y+1)
         *   row  |Laplacian| of row y (0 at the borders), 16-bit
         *   vm   the cell row's maxima so far
         * The same values as the interface's arithmetic (overlayFrom), and
         * the same as before 0441 (aid_maps' test). */
        const int ww = w + 2;                         /* rows padded by 2 */
        int16_t *te;
        uint8_t *gA, *gB, *sr[3];
        uint16_t *row, *vm;
        int ly, have_g = -1;                          /* the Y row held in gB (-1 none) */
        const size_t tmp = sizeof(int16_t) * (size_t)ww + 5 * (size_t)ww + sizeof(uint16_t) * ((size_t)ww + (size_t)cw + 1);
        if (tmp > g.pv_aid_tmp_cap) {
            uint8_t *grown = realloc(g.pv_aid_tmp, tmp);
            if (!grown) return 0;
            g.pv_aid_tmp = grown; g.pv_aid_tmp_cap = tmp;
        }
        te = (int16_t *)(void *)g.pv_aid_tmp;
        row = (uint16_t *)(void *)(te + ww);
        vm = row + ww;
        gA = (uint8_t *)(void *)(vm + cw + 1);
        gB = gA + ww; sr[0] = gB + ww; sr[1] = sr[0] + ww; sr[2] = sr[1] + ww;
        memset(lap, 0, n);
        memset(row, 0, sizeof *row * (size_t)ww);

        /* the green of Y row yy into out (te for its chroma row) */
#define AID_GREEN_ROW(out, yy) do {                                              \
            const uint8_t *yr_ = im->py + (size_t)(yy) * im->ry;                  \
            const uint8_t *ur_ = im->pu + (size_t)((yy) / 2) * im->ru;            \
            const uint8_t *vr_ = im->pv + (size_t)((yy) / 2) * im->rv;            \
            int x_;                                                               \
            for (x_ = 0; x_ < cw; ++x_) {                                         \
                const int16_t t_ = (int16_t)((22554 * (ur_[x_] - 128) + 46802 * (vr_[x_] - 128)) >> 16); \
                te[2 * x_] = t_; te[2 * x_ + 1] = t_;                             \
            }                                                                     \
            for (x_ = 0; x_ < w; ++x_) {                                          \
                int v_ = yr_[x_] - te[x_];                                        \
                v_ = v_ < 0 ? 0 : v_; v_ = v_ > 255 ? 255 : v_;                   \
                (out)[x_] = (uint8_t)v_;                                          \
            }                                                                     \
        } while (0)
        /* s(yy): the box of green rows yy and yy+1 (the last row doubled) */
        for (y = 0; y < h; ++y) {
            uint8_t *s = sr[y % 3], *g0, *g1;
            const int y1 = y + 1 < h ? y + 1 : y;
            /* g0 = green(y): kept from the previous row's g1 */
            if (have_g == y) { uint8_t *k = gA; gA = gB; gB = k; }
            else AID_GREEN_ROW(gA, y);
            g0 = gA;
            if (y1 != y) { AID_GREEN_ROW(gB, y1); have_g = y1; g1 = gB; }
            else g1 = gA;
            for (x = 0; x < w - 1; ++x) s[x] = (uint8_t)((g0[x] + g0[x + 1] + g1[x] + g1[x + 1]) >> 2);
            s[w - 1] = (uint8_t)((2 * g0[w - 1] + 2 * g1[w - 1]) >> 2);
            /* the Laplacian of row ly = y - 1 (rows 2 .. h-3), from s(ly-1), s(ly), s(ly+1) */
            ly = y - 1;
            if (ly >= 2 && ly <= h - 3) {
                const uint8_t *u = sr[(ly - 1) % 3], *c = sr[ly % 3], *d = sr[(ly + 1) % 3];
                const int cr = ly / 2;
                uint8_t *lo = lap + (size_t)cr * cw;
                for (x = 2; x < w - 2; ++x) {
                    const int v = 8 * c[x] - (u[x - 1] + u[x] + u[x + 1] + c[x - 1] + c[x + 1] + d[x - 1] + d[x] + d[x + 1]);
                    row[x] = (uint16_t)(v < 0 ? -v : v);
                }
                /* row[0..1], row[w-2..w+1] stay 0 */
                if (!(ly & 1)) {                        /* first row of the cell row */
                    for (cx = 0; cx < cw; ++cx) {
                        const uint16_t a0 = row[2 * cx], a1 = row[2 * cx + 1];
                        vm[cx] = a0 > a1 ? a0 : a1;
                    }
                } else {
                    for (cx = 0; cx < cw; ++cx) {
                        const uint16_t a0 = row[2 * cx], a1 = row[2 * cx + 1];
                        const uint16_t m = a0 > a1 ? a0 : a1;
                        vm[cx] = vm[cx] > m ? vm[cx] : m;
                    }
                }
                /* the cell row complete (its second row, or the last row):
                 * coded, q = floor((v - 1) / 3) as (v - 1) * 21846 >> 16 --
                 * exact for v - 1 < 2^15 / 3 * 3 (v <= 2040 here) */
                if ((ly & 1) || ly == h - 3)
                    for (cx = 0; cx < cw; ++cx) {
                        const int v = vm[cx];
                        int q = v > 0 ? ((v - 1) * 21846) >> 16 : 0;
                        lo[cx] = (uint8_t)(q > 255 ? 255 : q);
                    }
            }
        }
#undef AID_GREEN_ROW
    }
#undef AY
    return need;
}

/* The SF2A packet: the usual 16-byte header ("SF2A", cells w, h, bytes),
 * then the payload of aid_maps. */
static int write_sf2a(int fd, const uint8_t *payload, size_t bytes, int src_w, int src_h)
{
    uint8_t hdr[16];
    const int cw = (src_w + 1) / 2, ch = (src_h + 1) / 2;
    if (bytes < 16 || bytes > 0x7fffffff) return -1;
    hdr[0]='S'; hdr[1]='F'; hdr[2]='2'; hdr[3]='A';
    hdr[4]=(uint8_t)cw; hdr[5]=(uint8_t)(cw>>8); hdr[6]=(uint8_t)(cw>>16); hdr[7]=(uint8_t)(cw>>24);
    hdr[8]=(uint8_t)ch; hdr[9]=(uint8_t)(ch>>8); hdr[10]=(uint8_t)(ch>>16); hdr[11]=(uint8_t)(ch>>24);
    hdr[12]=(uint8_t)bytes; hdr[13]=(uint8_t)(bytes>>8); hdr[14]=(uint8_t)(bytes>>16); hdr[15]=(uint8_t)(bytes>>24);
    if (write_all(fd, hdr, sizeof hdr) != 0) return -1;
    return write_all(fd, payload, bytes);
}

static int photo_orientation_deg(void);     /* with indraw_orient, below */
static int apply_session_request(ACaptureRequest *req);   /* session parameters, below */
/* The device profile's AE frame-rate cap (g.cap_fps) on a request just made
 * from a template: a no-op without "fps_max". */
static void apply_fps_cap(ACaptureRequest *req)
{
    if (req && g.cap_fps[0] > 0)
        ACaptureRequest_setEntry_i32(req, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, g.cap_fps);
}
static int photo_orientation_tiff(void);
static int active_array(int32_t *ax, int32_t *ay, int32_t *aw, int32_t *ah, float *max_zoom);
/* What a viewfinder frame of w x h pixels shows of the crop region it was
 * taken with (viewfield.h: Camera2 crops each stream to its own shape),
 * in active-array pixels. */
static void frame_field(const int32_t crop[4], int w, int h, int32_t out[4])
{
    vf_rect_t r = { crop[0], crop[1], crop[2], crop[3] }, f = vf_field(r, w, h);
    out[0] = (int32_t)lround(f.x); out[1] = (int32_t)lround(f.y);
    out[2] = (int32_t)lround(f.w); out[3] = (int32_t)lround(f.h);
}
/* The band (viewfield.h) of a viewfinder of w x h pixels: the fractions of
 * the sensor the controller's and the interface's "sensor fractions" are
 * taken in. The whole sensor when the shapes agree or the size is unknown. */
static vf_rect_t view_band(int w, int h)
{
    int32_t ax, ay, aw, ah;
    vf_rect_t whole = { 0, 0, 1, 1 };
    if (active_array(&ax, &ay, &aw, &ah, NULL)) return whole;
    return vf_band(aw, ah, w, h);
}

/* --- Lens distortion: the model of the open camera (lensdist.h) ----------
 * Loaded by indraw_lensdist_load (the CLI gives the folders), switched by
 * indraw_lensdist_set, handed to the CLI by indraw_lensdist_get: the CLI
 * corrects the photos and gives the model to the interface, whose GPU
 * draws the viewfinder corrected (any transport: SF2H, SF2Y, SF2P; the
 * frames leave here as the camera made them, and are measured so). Here,
 * only: a tap on the corrected picture is mapped back to the lens' point
 * (indraw_tap). have / on / gen and the model: under g.lock. */
static struct {
    ld_model_t m;
    int have, on, gen;
    char path[600];
} g_ld;

/* The viewfinder meter (step 2 of docs/ARCHITECTURE.md): what the app's C++
 * item used to measure on the RGB frame it received, now measured here on
 * the same frame before it leaves, and sent as one event:
 *   vfmeter mean=0.xxxx clip_lo=PCT clip_hi=PCT hist=r0..r63;g0..g63;b0..b63
 * - mean: linear (gamma 2.2 undone) green; centre-weighted (x3 in the middle
 *   quarter), or, with a light reference, only the spot -- the tap's box on
 *   the scene (sensor-normalised), mapped into THIS frame through the crop it
 *   was taken with, sampled densely enough for ~1000 points;
 * - histogram: 64 bins per channel over every 4th pixel, peak 1000; clipping
 *   percentages at 0 and 255.
 * At most every 100 ms. The same measure for every interface. */
static void vf_meter(const vf_img_t *im, const int32_t crop[4], int iso, int64_t exp_ns)
{
    const int w = im->w, h = im->h;
    static double lut[256];
    static int lut_ready = 0;
    static double last_ms = 0;
    long hist[3][64] = {{0}}, n = 0, lo = 0, hi = 0, peak = 1;
    long shist[3][64] = {{0}}, speak = 1;              /* the spot's own histogram */
    /* How much of the METERED area (the spot, or else the window) is clipped
     * white (green >= 250) or crushed black (green <= 5): with much of it
     * clipped, the mean is a floor, not a measure (the controller's "stops",
     * 0.3.8). */
    long m_n = 0, m_hi = 0, m_lo = 0;
    double sum = 0, wsum = 0, now = now_ms();
    int x, y, c, i, spot_on;
    int hx0, hy0, hx1, hy1, hstep;
    double sx, sy, shw, shh;
    char line[2600], *p, *end;
    int32_t ax, ay, aw, ah;
    int32_t fld[4];
    if (now - last_ms < 100) return;
    last_ms = now;
    if (!lut_ready) { for (i = 0; i < 256; ++i) lut[i] = pow(i / 255.0, 2.2); lut_ready = 1; }
    /* the part of the crop this frame shows (a 16:9 frame of a 4:3 crop:
     * its middle band, viewfield.h); the boxes below map through it */
    if (crop) { frame_field(crop, w, h, fld); crop = fld; }
    pthread_mutex_lock(&g.lock);
    spot_on = g.spot_on; sx = g.spot_x; sy = g.spot_y;
    shw = g.spot_hw > 0 ? g.spot_hw : 0.06; shh = g.spot_hh > 0 ? g.spot_hh : 0.06;
    pthread_mutex_unlock(&g.lock);
    if (spot_on && crop && crop[2] > 0 && crop[3] > 0 && !active_array(&ax, &ay, &aw, &ah, NULL)) {
        /* the spot's box, scene -> this frame */
        double fx0 = ((sx - shw) * aw + ax - crop[0]) / crop[2], fx1 = ((sx + shw) * aw + ax - crop[0]) / crop[2];
        double fy0 = ((sy - shh) * ah + ay - crop[1]) / crop[3], fy1 = ((sy + shh) * ah + ay - crop[1]) / crop[3];
        int bx0 = (int)(fx0 * w), bx1 = (int)(fx1 * w), by0 = (int)(fy0 * h), by1 = (int)(fy1 * h), bstep;
        if (bx0 < 0) bx0 = 0;
        if (by0 < 0) by0 = 0;
        if (bx1 > w) bx1 = w;
        if (by1 > h) by1 = h;
        if (bx1 - bx0 >= 2 && by1 - by0 >= 2) {
            bstep = (int)sqrt((double)(bx1 - bx0) * (by1 - by0) / 1000.0);
            if (bstep < 1) bstep = 1;
            for (y = by0; y < by1; y += bstep)
                for (x = bx0; x < bx1; x += bstep) {
                    uint8_t px[3];
                    vf_get(im, x, y, px);
                    sum += lut[px[1]]; wsum += 1.0;
                    m_n++; m_hi += px[1] >= 250; m_lo += px[1] <= 5;
                    for (c = 0; c < 3; ++c) shist[c][px[c] >> 2]++;
                }
        } else spot_on = 0;                          /* the spot is out of this frame: centre-weighted */
    } else spot_on = 0;
    /* The histogram (and the centre-weighted mean) over what the interface
     * shows: the display window mapped into this frame through its crop. */
    {
        double vw[4];
        int have;
        pthread_mutex_lock(&g.lock);
        have = g.have_view_win;
        memcpy(vw, g.view_win, sizeof vw);
        pthread_mutex_unlock(&g.lock);
        hx0 = 0; hy0 = 0; hx1 = w; hy1 = h;
        if (have && crop && crop[2] > 0 && crop[3] > 0 && !active_array(&ax, &ay, &aw, &ah, NULL)) {
            hx0 = (int)((vw[0] * aw + ax - crop[0]) / crop[2] * w);
            hy0 = (int)((vw[1] * ah + ay - crop[1]) / crop[3] * h);
            hx1 = (int)(((vw[0] + vw[2]) * aw + ax - crop[0]) / crop[2] * w);
            hy1 = (int)(((vw[1] + vw[3]) * ah + ay - crop[1]) / crop[3] * h);
            if (hx0 < 0) hx0 = 0;
            if (hy0 < 0) hy0 = 0;
            if (hx1 > w) hx1 = w;
            if (hy1 > h) hy1 = h;
            if (hx1 - hx0 < 4 || hy1 - hy0 < 4) { hx0 = 0; hy0 = 0; hx1 = w; hy1 = h; }
        }
        hstep = (int)sqrt((double)(hx1 - hx0) * (hy1 - hy0) / 80000.0);   /* ~80k samples */
        if (hstep < 1) hstep = 1;
    }
    for (y = hy0; y < hy1; y += hstep) {
        int cy = y >= hy0 + (hy1 - hy0) / 4 && y < hy0 + 3 * (hy1 - hy0) / 4;
        for (x = hx0; x < hx1; x += hstep) {
            uint8_t px[3];
            vf_get(im, x, y, px);
            if (!spot_on) {
                double weight = (cy && x >= hx0 + (hx1 - hx0) / 4 && x < hx0 + 3 * (hx1 - hx0) / 4) ? 3.0 : 1.0;
                sum += weight * lut[px[1]];
                wsum += weight;
                m_n++; m_hi += px[1] >= 250; m_lo += px[1] <= 5;
            }
            for (c = 0; c < 3; ++c) {
                hist[c][px[c] >> 2]++;
                if (px[c] == 0) lo++; else if (px[c] == 255) hi++;
                n++;
            }
        }
    }
    if (wsum <= 0 || n == 0) return;
    for (c = 0; c < 3; ++c) for (i = 0; i < 64; ++i) if (hist[c][i] > peak) peak = hist[c][i];
    for (c = 0; c < 3; ++c) for (i = 0; i < 64; ++i) if (shist[c][i] > speak) speak = shist[c][i];
    p = line; end = line + sizeof line;
    /* iso / exp_ns: the pair THIS frame was exposed with when its result
     * is known (looked up by timestamp), else 0 -- the reader then uses the
     * live values. Tagging the measure with its own pair lets the exposure
     * loop know at once whether a frame already shows the pair it sent. */
    pthread_mutex_lock(&g.lock);                 /* read by a capture's report (yuv_check_json) */
    g.vf_last_mean = sum / wsum; g.vf_last_clip_hi = 100.0 * hi / n;   /* for a capture's report: viewfinder vs photo */
    memcpy(g.vf_last_hist, hist, sizeof g.vf_last_hist);
    pthread_mutex_unlock(&g.lock);
    p += snprintf(p, (size_t)(end - p), "vfmeter mean=%.5f clip_lo=%.3f clip_hi=%.3f mclip_lo=%.1f mclip_hi=%.1f iso=%d exp_ns=%lld hist=",
                  sum / wsum, 100.0 * lo / n, 100.0 * hi / n,
                  m_n ? 100.0 * m_lo / m_n : 0.0, m_n ? 100.0 * m_hi / m_n : 0.0, iso, (long long)exp_ns);
    for (c = 0; c < 3 && p < end; ++c) {
        for (i = 0; i < 64 && p < end; ++i)
            p += snprintf(p, (size_t)(end - p), "%s%ld", i ? "," : "", hist[c][i] * 1000 / peak);
        if (c < 2 && p < end) p += snprintf(p, (size_t)(end - p), ";");
    }
    if (spot_on && p < end) {                        /* the spot's tones, to highlight */
        p += snprintf(p, (size_t)(end - p), " shist=");
        for (c = 0; c < 3 && p < end; ++c) {
            for (i = 0; i < 64 && p < end; ++i)
                p += snprintf(p, (size_t)(end - p), "%s%ld", i ? "," : "", shist[c][i] * 1000 / speak);
            if (c < 2 && p < end) p += snprintf(p, (size_t)(end - p), ";");
        }
    }
    if (p < end - 1) { *p++ = '\n'; *p = '\0'; emit_event(line); }
}

/* ---- Measuring the white on the viewfinder's image (cameras without RAW) ----
 *
 * The usual white pick (the long press) reads the camera's RAW data: there
 * the colour of a white object is the sensor's own, untouched, and the gains
 * that make it neutral follow directly (G/R and G/B). The JP2's front and
 * wide cameras give no RAW at all, so until 0.3.8 the pick just failed there
 * ("no RAW stream"). This is the fallback: the same measure, on the
 * viewfinder's image -- the YUV frame the camera has already processed.
 *
 * That image has gone through three steps, which are undone in turn:
 *   1. the white-balance gains G (one per colour), multiplied in;
 *   2. the colour transform T (a 3x3 matrix, camera colours -> sRGB);
 *   3. the tone curve (the camera's own, close to sRGB's gamma).
 * So, for the measured patch:
 *   - step 3 is undone with the 2.2 power the viewfinder meter already uses
 *     (an approximation: the camera's curve is not exactly that one);
 *   - step 2 is undone exactly with T's inverse, T taken from THIS frame's
 *     result (the ring of results, record_result_crop): c = inverse(T) . rgb;
 *   - c is then the patch's colour after the gains: if the patch is white,
 *     c should be grey (equal values). The new gains are the old ones
 *     corrected by how far c is from grey: R' = R . c_g / c_r and
 *     B' = B . c_g / c_b (green stays the reference).
 *
 * Precision: as good as the tone-curve approximation, which matters little
 * near grey (the three values are close, and the same curve bends them alike)
 * and more for a strongly coloured patch. A second pick on the same white
 * starts from the corrected gains and comes closer still. Same refusals as
 * the RAW pick: a patch with clipped values has lost its colour; a too-dark
 * one is mostly noise. */
static int invert3(const double m[9], double inv[9])
{
    /* The inverse of a 3x3 matrix by its cofactors (adjugate / determinant).
     * Returns 0 if the matrix cannot be inverted (determinant ~ 0). */
    double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (fabs(det) < 1e-9) return 0;
    inv[0] =  (m[4] * m[8] - m[5] * m[7]) / det; inv[1] = -(m[1] * m[8] - m[2] * m[7]) / det; inv[2] =  (m[1] * m[5] - m[2] * m[4]) / det;
    inv[3] = -(m[3] * m[8] - m[5] * m[6]) / det; inv[4] =  (m[0] * m[8] - m[2] * m[6]) / det; inv[5] = -(m[0] * m[5] - m[2] * m[3]) / det;
    inv[6] =  (m[3] * m[7] - m[4] * m[6]) / det; inv[7] = -(m[0] * m[7] - m[1] * m[6]) / det; inv[8] =  (m[0] * m[4] - m[1] * m[3]) / det;
    return 1;
}
/* Called by the viewfinder's listener on each frame while a pick waits and
 * the session has no RAW (g.meter_request NULL). rgb: the frame, 8-bit RGB,
 * w x h; crop: the sensor area it shows; gains / tr: the white balance it
 * was rendered with (has_wb 0: its result did not say, and the pick fails
 * with status 3). Sets wbpick_status (0 ok, 1 clipped, 2 dark, 3 no white
 * balance known), wbpick_gains, and wakes indraw_wb_pick.
 *
 * A worked example, with T the identity for simplicity: the frame was
 * rendered with gains R 2.0, B 1.5, and a white sheet reads (linear)
 * 0.50, 0.40, 0.20 -- too red, too little blue. c = (0.50, 0.40, 0.20);
 * R' = 2.0 x 0.40 / 0.50 = 1.6 (less red), B' = 1.5 x 0.40 / 0.20 = 3.0
 * (more blue): with these the sheet reads 0.40, 0.40, 0.40, grey. */
static void wbpick_from_view(const uint8_t *rgb, int w, int h, const int32_t crop[4],
                             int has_wb, const float gains[4], const double tr[9])
{
    double cx, cy, hw, hh, lin[3] = { 0, 0, 0 }, n = 0, clipped = 0, inv[9], c[3];
    int32_t ax, ay, aw, ah;
    int spot_on, x0, x1, y0, y1, x, y, step, status = 0, k;
    float out_g[4] = { 1, 1, 1, 1 };
    /* Where: the light spot if one is set, else the middle of what the
     * interface shows (12 % of its width and height), exactly as the RAW pick. */
    pthread_mutex_lock(&g.lock);
    spot_on = g.spot_on; cx = g.spot_x; cy = g.spot_y;
    hw = g.spot_hw > 0 ? g.spot_hw : 0.06; hh = g.spot_hh > 0 ? g.spot_hh : 0.06;
    if (!spot_on) {
        if (g.have_view_win) { cx = g.view_win[0] + g.view_win[2] / 2; cy = g.view_win[1] + g.view_win[3] / 2;
                               hw = 0.06 * g.view_win[2]; hh = 0.06 * g.view_win[3]; }
        else { cx = 0.5; cy = 0.5; hw = 0.06; hh = 0.06; }
    }
    pthread_mutex_unlock(&g.lock);
    /* That box is in sensor coordinates (0..1 of the active array); this
     * frame shows only the crop -- its part of the frame's shape
     * (viewfield.h): map the box into the frame's pixels. */
    int32_t fld[4];
    if (crop) { frame_field(crop, w, h, fld); crop = fld; }
    if (crop && crop[2] > 0 && crop[3] > 0 && !active_array(&ax, &ay, &aw, &ah, NULL)) {
        x0 = (int)(((cx - hw) * aw + ax - crop[0]) / crop[2] * w); x1 = (int)(((cx + hw) * aw + ax - crop[0]) / crop[2] * w);
        y0 = (int)(((cy - hh) * ah + ay - crop[1]) / crop[3] * h); y1 = (int)(((cy + hh) * ah + ay - crop[1]) / crop[3] * h);
    } else {
        x0 = (int)((cx - hw) * w); x1 = (int)((cx + hw) * w); y0 = (int)((cy - hh) * h); y1 = (int)((cy + hh) * h);
    }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > w) x1 = w;
    if (y1 > h) y1 = h;
    /* The mean colour of the box, each value linearised (undoing the tone
     * curve, step 3) BEFORE averaging, as light adds up linearly. About 4000
     * samples; a value of 250 or more counts as clipped. */
    step = (int)sqrt((double)(x1 - x0 + 1) * (y1 - y0 + 1) / 4000.0);
    if (step < 1) step = 1;
    for (y = y0; y < y1; y += step)
        for (x = x0; x < x1; x += step) {
            const uint8_t *px = rgb + ((size_t)y * w + x) * 3;
            if (px[0] >= 250 || px[1] >= 250 || px[2] >= 250) clipped += 1;
            for (k = 0; k < 3; ++k) lin[k] += pow(px[k] / 255.0, 2.2);
            n += 1;
        }
    if (n < 1 || clipped > 0.02 * n) status = 1;                    /* no colour left in a clipped white */
    else {
        for (k = 0; k < 3; ++k) lin[k] /= n;
        if (lin[1] < 0.004) status = 2;                              /* darker than ~1/16 of white: noise */
        else if (!has_wb || !invert3(tr, inv)) status = 3;           /* the frame's white balance is unknown */
        else {
            /* Step 2 undone: c = inverse(T) . lin, the patch's colour right
             * after the gains. Then the gains corrected so that c is grey. */
            for (k = 0; k < 3; ++k) c[k] = inv[3 * k] * lin[0] + inv[3 * k + 1] * lin[1] + inv[3 * k + 2] * lin[2];
            if (c[0] <= 0 || c[1] <= 0 || c[2] <= 0) status = 2;    /* a patch too dark or too far from grey */
            else {
                out_g[0] = (float)(gains[0] * c[1] / c[0]);
                out_g[1] = gains[1]; out_g[2] = gains[2];
                out_g[3] = (float)(gains[3] * c[1] / c[2]);
            }
        }
    }
    pthread_mutex_lock(&g.lock);
    g.wbpick_status = status;
    memcpy(g.wbpick_gains, out_g, sizeof g.wbpick_gains);
    g.wbpick_from_vf = 1;
    g.wbpick_pending = 0;
    g.wbpick_done = 1;
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

/* ---- The viewfinder's pace, for the detailed log (0.3.8) ----
 *
 * A viewfinder that "lags" can mean two different things, with two different
 * causes: few frames per second (the camera delivers slowly), or frames that
 * arrive late (each image shows the scene as it was some time ago). Seen on
 * the JP2's selfie camera (13 Nov): the image follows a movement late. To
 * tell where the time goes, every 2 s, with the detailed log on, one line:
 *   fps      frames that reached us per second;
 *   lat_ms   the age of a frame when we receive it: now minus the moment
 *            the sensor exposed it (its timestamp), mean and worst. This is
 *            the camera's own delay (exposure, ISP, buffers), before us. It
 *            can only be measured when the camera stamps its frames with the
 *            system's boot clock (SENSOR_INFO_TIMESTAMP_SOURCE = REALTIME);
 *            otherwise the line says lat=unknown.
 *   ours_ms  the time WE spend on a frame (conversion to RGB, the meter,
 *            sending it to the interface), mean and worst.
 * What the interface then takes to draw the frame is not counted.
 * The line goes to the controller as "vfpace ..." (a state event: dropped,
 * never waited for) and from there to the log only. */
static const char *hwb_pace_note(void);
/* The aids' maps' own time (SF2A, after the frame went), for the same line. */
static double aid_sum_ms, aid_max_ms;
static int aid_n;
static void vf_pace_aids(double ms)
{
    aid_sum_ms += ms; if (ms > aid_max_ms) aid_max_ms = ms;
    aid_n++;
}
static void vf_pace(int64_t sensor_ts, double ours_ms)
{
    static double win_start = 0, lat_sum = 0, lat_max = 0, ours_sum = 0, ours_max = 0;
    static int frames = 0, lat_n = 0;
    double now = now_ms();
    if (!g.checks) { win_start = 0; return; }
    if (win_start == 0) { win_start = now; frames = 0; lat_n = 0; lat_sum = lat_max = ours_sum = ours_max = 0; }
    frames++;
    ours_sum += ours_ms; if (ours_ms > ours_max) ours_max = ours_ms;
    if (g.ts_realtime && sensor_ts > 0) {
        struct timespec bt;
        double lat;
        clock_gettime(CLOCK_BOOTTIME, &bt);         /* the clock REALTIME timestamps use */
        lat = ((double)bt.tv_sec * 1e9 + bt.tv_nsec - (double)sensor_ts) / 1e6;
        if (lat >= 0 && lat < 10000) { lat_sum += lat; if (lat > lat_max) lat_max = lat; lat_n++; }
    }
    if (now - win_start >= 2000) {
        char line[300], aids[80] = "";
        double secs = (now - win_start) / 1000.0;
        if (aid_n > 0)                       /* the aids' maps: ms each, maps a second */
            snprintf(aids, sizeof aids, " aids_ms=%.1f aids_max_ms=%.1f aids_fps=%.1f", aid_sum_ms / aid_n, aid_max_ms, aid_n / secs);
        aid_sum_ms = aid_max_ms = 0; aid_n = 0;
        if (lat_n > 0)
            snprintf(line, sizeof line, "vfpace fps=%.1f lat_ms=%.0f lat_max_ms=%.0f ours_ms=%.1f ours_max_ms=%.1f%s%s\n",
                     frames / secs, lat_sum / lat_n, lat_max, ours_sum / frames, ours_max, hwb_pace_note(), aids);
        else
            snprintf(line, sizeof line, "vfpace fps=%.1f lat=unknown ours_ms=%.1f ours_max_ms=%.1f\n",
                     frames / secs, ours_sum / frames, ours_max);
        emit_event(line);
        win_start = now; frames = 0; lat_n = 0; lat_sum = lat_max = ours_sum = ours_max = 0;
    }
}

/* ---- SF2H: the viewfinder without a copy (zero copy, 0.3.11 branch
 * zero_copy) ----
 *
 * The frame stays in the camera's buffer. Each buffer's gralloc handle goes
 * once over a unix socket to the interface (fds with SCM_RIGHTS: "HWB2"
 * with the buffer's id, its size, stride, format and usage), which imports
 * it with libhybris and keeps it; then every frame is a small SF2H packet
 * on the stream naming the buffer (its id). The image is held here until
 * the interface has drawn a newer one and answers "REL1" + the id; then it
 * goes back to the camera. Works on the JP2
 * (15 Nov 2026). Listener thread only, but for hwb_release_all at close
 * (hwb_mu). Any failure: the stream falls back to SF2Y, said in the log. */
/* AHardwareBuffer_Desc and native_handle_t, as the NDK (API 26) has them */
typedef struct { uint32_t width, height, layers, format; uint64_t usage; uint32_t stride, rfu0; uint64_t rfu1; } ahb_desc_t;
typedef struct { int version, numFds, numInts; int data[]; } ahb_native_handle_t;
typedef struct {
    char magic[4];                     /* "HWB2" */
    uint32_t width, height, stride, format, layers;
    uint64_t usage, id;
    int32_t nfds, nints;
    int32_t ints[64];
} hwb_msg_t;
#define HWB_HELD_MAX 12
static pthread_mutex_t hwb_mu = PTHREAD_MUTEX_INITIALIZER;
static struct { uint64_t id; AImage *img; } hwb_held[HWB_HELD_MAX];
static int hwb_nheld;
static uint64_t hwb_known[16];         /* buffers whose handle went (this connection) */
static int hwb_nknown;
static int hwb_sock = -1;
static int hwb_forced;                 /* images taken back before the interface released them */
static void hwb_release_all_locked(int delete_images)
{
    int k;
    for (k = 0; k < hwb_nheld; ++k) if (delete_images) AImage_delete(hwb_held[k].img);
    hwb_nheld = 0;
}
/* At close, before the reader goes; when the stream leaves SF2H. */
static void hwb_release_all(int close_socket)
{
    pthread_mutex_lock(&hwb_mu);
    hwb_release_all_locked(1);
    if (close_socket && hwb_sock >= 0) { close(hwb_sock); hwb_sock = -1; hwb_nknown = 0; }
    pthread_mutex_unlock(&hwb_mu);
}
/* The interface's releases waiting on the socket (non-blocking). */
static void hwb_drain_releases_locked(void)
{
    char m[16];
    for (;;) {
        ssize_t n = recv(hwb_sock, m, sizeof m, MSG_DONTWAIT | MSG_WAITALL);
        uint64_t id;
        int k;
        if (n != (ssize_t)sizeof m || memcmp(m, "REL1", 4)) break;
        memcpy(&id, m + 8, sizeof id);
        for (k = 0; k < hwb_nheld; ++k)
            if (hwb_held[k].id == id) {
                AImage_delete(hwb_held[k].img);
                memmove(&hwb_held[k], &hwb_held[k + 1], (size_t)(hwb_nheld - k - 1) * sizeof hwb_held[0]);
                hwb_nheld--;
                break;
            }
    }
}
/* Sends this frame's buffer (its handle the first time) and keeps the
 * image; *id is what the SF2H packet names. 0, or -1 with `err` (the
 * caller falls back to SF2Y; the image is then still the caller's). */
static int hwb_take(AImage *img, const char *path, uint64_t *id, char *err, size_t errn)
{
    typedef media_status_t (*gethb_fn)(const AImage *, void **);
    typedef void (*desc_fn)(const void *, ahb_desc_t *);
    typedef const ahb_native_handle_t *(*nh_fn)(const void *);
    static gethb_fn gethb; static desc_fn describe; static nh_fn native; static int looked;
    void *ahb = NULL;
    int k, known = 0, rc = -1;
    if (!looked) {
        void *nw = dlopen("libnativewindow.so", RTLD_NOW);
        looked = 1;
        gethb = (gethb_fn)dlsym(RTLD_DEFAULT, "AImage_getHardwareBuffer");
        describe = (desc_fn)dlsym(nw ? nw : RTLD_DEFAULT, "AHardwareBuffer_describe");
        native = (nh_fn)dlsym(nw ? nw : RTLD_DEFAULT, "AHardwareBuffer_getNativeHandle");
    }
    if (!gethb || !describe || !native) { snprintf(err, errn, "missing AHardwareBuffer functions"); return -1; }
    if (gethb(img, &ahb) != AMEDIA_OK || !ahb) { snprintf(err, errn, "AImage_getHardwareBuffer"); return -1; }
    *id = (uint64_t)(uintptr_t)ahb;
    pthread_mutex_lock(&hwb_mu);
    if (hwb_sock < 0) {
        struct sockaddr_un a;
        struct timeval tv = { 0, 300000 };
        memset(&a, 0, sizeof a);
        a.sun_family = AF_UNIX;
        snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
        hwb_sock = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        if (hwb_sock >= 0) setsockopt(hwb_sock, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        if (hwb_sock < 0 || connect(hwb_sock, (struct sockaddr *)&a, sizeof a) != 0) {
            snprintf(err, errn, "connect errno=%d", errno);
            if (hwb_sock >= 0) close(hwb_sock);
            hwb_sock = -1;
            goto out;
        }
        hwb_nknown = 0;
    }
    hwb_drain_releases_locked();
    /* never all the buffers held: the camera needs two to fill */
    while (hwb_nheld > 0 && hwb_nheld >= g.vf_buffers - 2) {
        AImage_delete(hwb_held[0].img);
        memmove(&hwb_held[0], &hwb_held[1], (size_t)(hwb_nheld - 1) * sizeof hwb_held[0]);
        hwb_nheld--;
        hwb_forced++;
    }
    for (k = 0; k < hwb_nknown; ++k) if (hwb_known[k] == *id) { known = 1; break; }
    if (!known) {
        ahb_desc_t d;
        const ahb_native_handle_t *nh;
        hwb_msg_t m;
        struct msghdr mh;
        struct iovec iov;
        char cbuf[CMSG_SPACE(sizeof(int) * 16)];
        memset(&d, 0, sizeof d);
        describe(ahb, &d);
        nh = native(ahb);
        if (!nh || nh->numFds < 0 || nh->numFds > 16 || nh->numInts < 0 || nh->numInts > 64) {
            snprintf(err, errn, "native handle"); goto out;
        }
        memset(&m, 0, sizeof m);
        memcpy(m.magic, "HWB2", 4);
        m.width = d.width; m.height = d.height; m.stride = d.stride; m.format = d.format; m.layers = d.layers;
        m.usage = d.usage; m.id = *id; m.nfds = nh->numFds; m.nints = nh->numInts;
        for (k = 0; k < nh->numInts; ++k) m.ints[k] = nh->data[nh->numFds + k];
        memset(&mh, 0, sizeof mh);
        iov.iov_base = &m; iov.iov_len = sizeof m;
        mh.msg_iov = &iov; mh.msg_iovlen = 1;
        if (nh->numFds > 0) {
            struct cmsghdr *c;
            memset(cbuf, 0, sizeof cbuf);
            mh.msg_control = cbuf; mh.msg_controllen = CMSG_SPACE(sizeof(int) * nh->numFds);
            c = CMSG_FIRSTHDR(&mh);
            c->cmsg_level = SOL_SOCKET; c->cmsg_type = SCM_RIGHTS;
            c->cmsg_len = CMSG_LEN(sizeof(int) * nh->numFds);
            memcpy(CMSG_DATA(c), nh->data, sizeof(int) * nh->numFds);
        }
        if (sendmsg(hwb_sock, &mh, MSG_NOSIGNAL) != (ssize_t)sizeof m) {
            snprintf(err, errn, "sendmsg errno=%d", errno);
            close(hwb_sock); hwb_sock = -1; hwb_nknown = 0;
            goto out;
        }
        if (hwb_nknown == 16) hwb_nknown = 0;           /* a reader changed its buffers: start again */
        hwb_known[hwb_nknown++] = *id;
    }
    if (hwb_nheld < HWB_HELD_MAX) { hwb_held[hwb_nheld].id = *id; hwb_held[hwb_nheld].img = img; hwb_nheld++; }
    else { snprintf(err, errn, "held table full"); goto out; }
    rc = 0;
out:
    pthread_mutex_unlock(&hwb_mu);
    return rc;
}
/* For the "viewfinder pace" line: the buffers, how many are held, how many
 * were taken back from the interface (0 when it keeps up). */
static const char *hwb_pace_note(void)
{
    static char t[64];
    pthread_mutex_lock(&hwb_mu);
    if (hwb_sock >= 0) snprintf(t, sizeof t, " buffers=%d held=%d forced=%d", g.vf_buffers, hwb_nheld, hwb_forced);
    else t[0] = '\0';
    pthread_mutex_unlock(&hwb_mu);
    return t;
}
/* The SF2H packet: the usual 16-byte header ("SF2H", w, h, 16), then the
 * buffer's id (8 bytes) and a frame counter (4) and 4 spare. */
static int write_sf2h(int fd, uint64_t id, uint32_t seq, int w, int h)
{
    uint8_t b[32];
    const uint32_t bytes = 16;
    memcpy(b, "SF2H", 4);
    b[4]=(uint8_t)w; b[5]=(uint8_t)(w>>8); b[6]=(uint8_t)(w>>16); b[7]=(uint8_t)(w>>24);
    b[8]=(uint8_t)h; b[9]=(uint8_t)(h>>8); b[10]=(uint8_t)(h>>16); b[11]=(uint8_t)(h>>24);
    b[12]=(uint8_t)bytes; b[13]=0; b[14]=0; b[15]=0;
    memcpy(b + 16, &id, 8);
    memcpy(b + 24, &seq, 4);
    memset(b + 28, 0, 4);
    return write_all(fd, b, sizeof b);
}

/* The viewfinder reader's listener (a Camera2 thread), one call per frame:
 * the latest frame only (older ones dropped). A diagnostic save pending
 * (indraw_preview_frame) writes it as a PPM; streaming on, it goes out as
 * SF2P, with its fcrop, the viewfinder meter and a white pick on the way.
 * Then the frame count, which indraw_open waits on. */
static void on_preview_image(void *ctx, AImageReader *reader)
{
    AImage *img = NULL;
    const char *want_path;
    (void)ctx;
    if (AImageReader_acquireLatestImage(reader, &img) != AMEDIA_OK || !img)
        return;

    /* Is a diagnostic frame save pending? Read the request under the lock;
     * the path is the engine's copy (pf_path_buf), valid whatever the
     * requesting call did meanwhile. */
    char want_buf[sizeof g.pf_path_buf];
    pthread_mutex_lock(&g.lock);
    want_path = NULL;
    if (g.pf_path) { snprintf(want_buf, sizeof want_buf, "%s", g.pf_path_buf); want_path = want_buf; }
    pthread_mutex_unlock(&g.lock);

    if (want_path) {
        /* Convert this frame and write it as a PPM, then signal completion.
         * Doing it HERE (in the listener that owns the image) avoids fighting
         * the listener for buffers, which is why a parallel acquire failed. */
        int w = 0, h = 0, err = 0;
        uint8_t *rgb = yuv_to_rgb(img, &w, &h);
        if (!rgb) {
            err = 1;
        } else {
            FILE *f = fopen(want_path, "wb");
            if (!f) {
                err = 1;
            } else {
                fprintf(f, "P6\n%d %d\n255\n", w, h);
                if (fwrite(rgb, 1, (size_t)w * h * 3, f) != (size_t)w * h * 3) err = 1;
                if (fclose(f) != 0) err = 1;
            }
        }
        pthread_mutex_lock(&g.lock);
        g.pf_path = NULL;                /* request consumed                 */
        g.pf_w = w; g.pf_h = h; g.pf_err = err;
        g.pf_done = 1;
        pthread_cond_broadcast(&g.cond); /* wake the waiting indraw_preview_frame */
        pthread_mutex_unlock(&g.lock);
    }

    /* Streaming on: this frame goes out as SF2P (or SF2Y), from the very first one
     * (early frames are mid-convergence, but an image at once reads better
     * than a blank viewfinder; it settles within about 1 s). Before it: its
     * fcrop when the crop changed, the viewfinder meter, a white pick
     * waiting. A broken pipe (reader gone) stops streaming. */
    {
        int fd, as_yuv, as_hwb, aids, aids_every;
        static int was_hwb;
        char hwb_path[sizeof g.hwb_path];
        pthread_mutex_lock(&g.out_lock);        /* stream_fd lives under out_lock */
        fd = g.stream_fd;
        as_yuv = g.stream_yuv == 1;
        as_hwb = g.stream_yuv == 2;
        aids = g.aids_mask;
        aids_every = g.aids_every > 0 ? g.aids_every : 1;
        memcpy(hwb_path, g.hwb_path, sizeof hwb_path);
        pthread_mutex_unlock(&g.out_lock);
        if (was_hwb && (!as_hwb || fd < 0)) { hwb_release_all(1); as_hwb = 0; }   /* left SF2H, or stopped: the held images go back */
        was_hwb = as_hwb;
        if (fd >= 0) {
            int w = 0, h = 0;
            double t_ours = now_ms();                   /* our share of the frame's time (vf_pace) */
            vf_img_t vim;
            uint8_t *pix = NULL;
            uint64_t hwb_id = 0;
            /* SF2H: the frame stays in the camera's buffer, the meter reads
             * its planes where they lie; SF2Y: the planes packed as they
             * are, the interface's GPU converts them; SF2P: converted here,
             * as before 0.3.11. */
            if (as_hwb) {
                char err[96];
                if (vf_planes(img, &vim) == 0 && hwb_take(img, hwb_path, &hwb_id, err, sizeof err) == 0) {
                    w = vim.w; h = vim.h;
                    pix = (uint8_t *)vim.py;            /* non-NULL: there is a frame */
                } else {
                    char ev[160];
                    if (vim.py == NULL) snprintf(err, sizeof err, "planes");
                    snprintf(ev, sizeof ev, "zerocopy error=%s fallback=yuv\n", err);
                    emit_event(ev);
                    pthread_mutex_lock(&g.out_lock);
                    if (g.stream_yuv == 2) g.stream_yuv = 1;
                    pthread_mutex_unlock(&g.out_lock);
                    as_hwb = 0; as_yuv = 1; was_hwb = 0;
                    hwb_release_all(1);
                }
            }
            if (!as_hwb) {
                pix = as_yuv ? yuv_to_i420(img, &w, &h) : yuv_to_rgb(img, &w, &h);
                memset(&vim, 0, sizeof vim);
                vim.rgb = as_yuv ? NULL : pix; vim.i420 = as_yuv ? pix : NULL; vim.w = w; vim.h = h;
            }
            if (pix) {
                int broke, k, found = 0;
                int32_t crop[4];
                int64_t ts = 0;
                char line[96];
                /* The crop this frame was taken with (its capture result, found
                 * by timestamp): announced as "fcrop" right BEFORE the frame when
                 * it changes, so the interface maps the frame exactly -- the
                 * HAL applies a new crop some frames after it is asked to, and
                 * a display computed from the request would jump meanwhile. */
                AImage_getTimestamp(img, &ts);
                int f_iso = 0, f_has_wb = 0, vf_pick;
                int64_t f_exp = 0;
                float f_gains[4] = { 1, 1, 1, 1 };
                double f_tr[9] = { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
                pthread_mutex_lock(&g.lock);
                for (k = 0; k < 8; ++k)
                    if (g.crop_ring[k].ts == ts) {
                        memcpy(crop, g.crop_ring[k].crop, sizeof crop);
                        f_iso = g.crop_ring[k].iso; f_exp = g.crop_ring[k].exp_ns;
                        f_has_wb = g.crop_ring[k].has_wb;
                        memcpy(f_gains, g.crop_ring[k].gains, sizeof f_gains);
                        memcpy(f_tr, g.crop_ring[k].tr, sizeof f_tr);
                        found = 1;
                        break;
                    }
                /* a white pick waiting, and no RAW to measure it on: this frame */
                vf_pick = g.wbpick_pending && !g.meter_request;
                pthread_mutex_unlock(&g.lock);
                line[0] = '\0';
                /* g.sent_crop is read and written by this listener thread
                 * only (no lock needed, although it lives in g). */
                if (found && memcmp(crop, g.sent_crop, sizeof crop)) {
                    int32_t ax, ay, aw, ah;
                    memcpy(g.sent_crop, crop, sizeof crop);
                    /* What this frame shows (its part of the crop, of the
                     * frame's shape), in fractions of the band: the
                     * interface's and the controller's sensor fractions
                     * (viewfield.h). With the sensor's own shape, the crop. */
                    if (!active_array(&ax, &ay, &aw, &ah, NULL) && aw > 0 && ah > 0) {
                        int32_t fld[4];
                        vf_rect_t f, b = view_band(w, h);
                        frame_field(crop, w, h, fld);
                        f.x = (double)(fld[0] - ax) / aw; f.y = (double)(fld[1] - ay) / ah;
                        f.w = (double)fld[2] / aw;        f.h = (double)fld[3] / ah;
                        f = vf_to_band(b, f);
                        snprintf(line, sizeof line, "fcrop x=%.5f y=%.5f w=%.5f h=%.5f\n", f.x, f.y, f.w, f.h);
                    }
                }
                vf_meter(&vim, found ? crop : g.sent_crop, f_iso, f_exp);   /* the viewfinder meter */
                /* Only a frame whose result was found: its white balance must
                 * be the one it was rendered with, not a guess. (An SF2Y
                 * stream: this one frame converted to RGB for it; a pick is
                 * rare, the RGB buffer is the listener's own.) */
                if (vf_pick && found) {
                    int rw = 0, rh = 0;
                    const uint8_t *rgb = (as_yuv || as_hwb) ? yuv_to_rgb(img, &rw, &rh) : pix;
                    if (rgb) wbpick_from_view(rgb, w, h, crop, f_has_wb, f_gains, f_tr);
                }
                /* An SF2Y stream keeps no RGB buffer: the first frames went
                 * out as SF2P (before the interface asked for YUV) and left
                 * 3.7 MB allocated beside the I420 one -- 1.8 MB more than
                 * an RGB stream (VmRSS, 15 Nov 2026). A later pick converts
                 * its frame again (yuv_to_rgb grows it back). */
                if ((as_yuv || as_hwb) && g.pv_rgb && !vf_pick) { free(g.pv_rgb); g.pv_rgb = NULL; g.pv_rgb_cap = 0; }
                /* SF2A's buffers go while no aid asks */
                if (!(as_hwb && aids) && g.pv_aid) {
                    free(g.pv_aid); g.pv_aid = NULL; g.pv_aid_cap = 0;
                    free(g.pv_aid_tmp); g.pv_aid_tmp = NULL; g.pv_aid_tmp_cap = 0;
                    free(g.pv_aid_src); g.pv_aid_src = NULL; g.pv_aid_src_cap = 0;
                }
                pthread_mutex_lock(&g.out_lock);        /* serialise with SF2M     */
                fd = g.stream_fd;                       /* re-read: a stop may have landed */
                broke = 0;
                if (fd >= 0) {
                    if (line[0]) write_sf2m(fd, line, (int)strlen(line));
                    /* the format read above: a switch in between takes the next frame */
                    {
                        static uint32_t hwb_seq;
                        broke = (as_hwb ? write_sf2h(fd, hwb_id, ++hwb_seq, w, h)
                                 : as_yuv ? write_sf2y(fd, pix, w, h) : write_sf2p(fd, pix, w, h)) != 0;
                    }
                    if (broke) g.stream_fd = -1;        /* pipe broke: stop        */
                }
                pthread_mutex_unlock(&g.out_lock);
                vf_pace(ts, now_ms() - t_ours);         /* detailed log only */
                /* SF2A: the aids' values, for a zero-copy frame only (the
                 * other streams carry the pixels), one frame in aids_every;
                 * worked out AFTER the frame went (it no longer waits for
                 * them: +17 ms of latency with both aids, log of 15 Nov,
                 * 13:26) -- the interface draws them over the frame they
                 * belong to, a few ms later. The image is held for the
                 * interface meanwhile (hwb_take); only this thread lets it
                 * go. */
                if (as_hwb && aids && !broke) {
                    static unsigned aid_tick;
                    if (aid_tick++ % (unsigned)aids_every == 0) {
                        const double t_aid = now_ms();
                        const size_t aid_bytes = aid_maps(&vim, aids);
                        if (aid_bytes) {
                            pthread_mutex_lock(&g.out_lock);
                            fd = g.stream_fd;
                            if (fd >= 0 && write_sf2a(fd, g.pv_aid, aid_bytes, w, h) != 0) g.stream_fd = -1;
                            pthread_mutex_unlock(&g.out_lock);
                        }
                        vf_pace_aids(now_ms() - t_aid);
                    }
                }
                if (as_hwb) img = NULL;                 /* held until the interface releases it */
            }
        }
    }

    if (img) AImage_delete(img);         /* done with this frame             */
    pthread_mutex_lock(&g.lock);
    g.preview_frames++;                  /* proves the stream is alive       */
    pthread_cond_broadcast(&g.cond);     /* indraw_open waits for the first one  */
    pthread_mutex_unlock(&g.lock);
}

/* A full-resolution YUV frame (the photo stream our JPG is made from): kept
 * for indraw_yuv() (the latest one; every one, in order, during a burst),
 * which encodes it from its own thread. */
static void on_yuv_image(void *ctx, AImageReader *reader)
{
    AImage *img = NULL;
    (void)ctx;
    if (AImageReader_acquireNextImage(reader, &img) != AMEDIA_OK || !img) return;
    pthread_mutex_lock(&g.lock);
    if (g.yuv_burst_on) {                          /* a burst: keep every frame, in order */
        if (g.yuv_qn < YUV_BURST_MAX) g.yuv_q[g.yuv_qn++] = img; else AImage_delete(img);
        pthread_cond_broadcast(&g.cond);
        pthread_mutex_unlock(&g.lock);
        return;
    }
    if (g.yuv_image) AImage_delete(g.yuv_image);  /* stale one: drop              */
    g.yuv_image = img;                             /* hand over to indraw_yuv()    */
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

static void on_jpeg_image(void *ctx, AImageReader *reader)
{
    AImage *img = NULL;
    (void)ctx;
    if (AImageReader_acquireNextImage(reader, &img) != AMEDIA_OK || !img) return;
    pthread_mutex_lock(&g.lock);
    if (g.burst_on) {                              /* a burst: keep every image, in order */
        if (g.jpeg_qn < 8) g.jpeg_q[g.jpeg_qn++] = img; else AImage_delete(img);
        pthread_cond_broadcast(&g.cond);
        pthread_mutex_unlock(&g.lock);
        return;
    }
    if (g.jpeg_image) AImage_delete(g.jpeg_image); /* stale one (late photo): drop */
    g.jpeg_image = img;                            /* hand over to indraw_jpeg()       */
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

/* Measures one RAW16 frame for the exposure meter and emits the SF2M line:
 *   meter ts=NS iso=N exp_ns=NS mean=0.xxxx clip_lo=PCT clip_hi=PCT
 *         hist=r0,..,r63;g0,..,g63;b0,..,b63
 * mean   = centre-weighted (central quarter x3) green mean, black-subtracted
 *          and normalised to the white level (0 = black, 1 = saturation),
 *          LINEAR -- this is what the UI's own AE loop regulates.
 * clip_* = percentage of samples at/under black (lo) or at/over white (hi).
 * hist   = 64 bins per colour on a 1/2.2 power of the normalised value (so it
 *          reads like a usual histogram), counts scaled so the peak is 1000.
 * Sampling: 2x2 CFA quads on a grid, so every colour is read at every sample;
 * ~50k quads per frame, cheap enough to run in the callback. */
/* Histogram bin edges on the 1/2.2 power scale: edge[k] = (k/64)^2.2 of the
 * normalised linear value. A fixed table so the hot loop (and the library)
 * (a table, older than the libm link of 0.47.1; kept: it is also faster). */
static const float k_hist_edge[65] = {
    0.0000000f, 0.0001063f, 0.0004883f, 0.0011914f, 0.0022436f,
    0.0036655f, 0.0054744f, 0.0076846f, 0.0103087f, 0.0133579f,
    0.0168424f, 0.0207715f, 0.0251538f, 0.0299971f, 0.0353090f,
    0.0410965f, 0.0473661f, 0.0541242f, 0.0613767f, 0.0691293f,
    0.0773874f, 0.0861562f, 0.0954408f, 0.1052459f, 0.1155763f,
    0.1264364f, 0.1378305f, 0.1497629f, 0.1622377f, 0.1752587f,
    0.1888299f, 0.2029550f, 0.2176376f, 0.2328814f, 0.2486896f,
    0.2650658f, 0.2820133f, 0.2995352f, 0.3176347f, 0.3363150f,
    0.3555789f, 0.3754296f, 0.3958699f, 0.4169027f, 0.4385306f,
    0.4607566f, 0.4835833f, 0.5070133f, 0.5310492f, 0.5556936f,
    0.5809491f, 0.6068180f, 0.6333028f, 0.6604059f, 0.6881297f,
    0.7164765f, 0.7454486f, 0.7750482f, 0.8052776f, 0.8361390f,
    0.8676345f, 0.8997662f, 0.9325364f, 0.9659469f, 1.0000000f
};

/* Bin (0..63) of a normalised value in (0,1): binary search in k_hist_edge. */
static int hist_bin(double nv)
{
    int lo = 0, hi = 64;                 /* invariant: edge[lo] <= nv < edge[hi] */
    while (hi - lo > 1) {
        int mid = (lo + hi) / 2;
        if (nv >= k_hist_edge[mid]) lo = mid; else hi = mid;
    }
    return lo;
}

static void meter_frame(AImage *img, int64_t ts, int iso, int64_t exposure_ns)
{
    int spot_on;                                   /* read once per frame, under the lock */
    double spot_x, spot_y, spot_hw, spot_hh;
    pthread_mutex_lock(&g.lock);
    spot_on = g.spot_on; spot_x = g.spot_x; spot_y = g.spot_y;
    spot_hw = g.spot_hw > 0 ? g.spot_hw : 0.06; spot_hh = g.spot_hh > 0 ? g.spot_hh : 0.06;
    pthread_mutex_unlock(&g.lock);
    ACameraMetadata_const_entry e;
    uint8_t *data = NULL;
    int len = 0, w = 0, h = 0, stride = 0, cfa = 3, step, x, y, c;
    int black = 64, white = 1023;
    double range, sum_g = 0, wsum = 0;
    long hist[3][64], peak = 1, n = 0, lo = 0, hi = 0;
    long shist[3][64] = {{0}}, speak = 1;              /* the spot's own histogram */
    long m_n = 0, m_hi = 0, m_lo = 0;                  /* the metered area's clipped / crushed share (0.3.8) */
    long z_n = 0, z_hi = 0, z_lost = 0;                /* the displayed area's quads at the zebra level: any channel (zclip), two or more (zlost) */
    int zthr;
    int vx0 = 0, vy0 = 0, vx1 = 0, vy1 = 0;            /* the DISPLAYED area, for the histogram */
    char line[2400], *p = line, *end = line + sizeof line;

    AImage_getWidth(img, &w);
    AImage_getHeight(img, &h);
    if (AImage_getPlaneData(img, 0, &data, &len) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 0, &stride) != AMEDIA_OK ||
        w < 4 || h < 4 || stride < w * 2) return;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &e) == ACAMERA_OK && e.count == 4)
        black = (e.data.i32[0] + e.data.i32[1] + e.data.i32[2] + e.data.i32[3]) / 4;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_WHITE_LEVEL, &e) == ACAMERA_OK && e.count)
        white = e.data.i32[0];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT, &e) == ACAMERA_OK && e.count)
        cfa = e.data.u8[0];
    range = (double)(white - black);
    if (range <= 0) return;
    memset(hist, 0, sizeof hist);

    /* A white-balance pick: the camera RGB of the spot (a light reference) or
     * of the middle of what is shown, on the RAW data itself. Refused when
     * clipped (a white that saturates has no colour left) or too dark. */
    {
        int pick, meter_on;
        pthread_mutex_lock(&g.lock);
        pick = g.wbpick_pending;
        meter_on = g.meter_on;
        pthread_mutex_unlock(&g.lock);
        if (pick) {
            double cx = spot_on ? spot_x : 0.5, cy = spot_on ? spot_y : 0.5, hw = spot_on ? spot_hw : 0.06, hh = spot_on ? spot_hh : 0.06;
            double sr = 0, sg = 0, sb = 0, cnt = 0, clipped = 0;
            int x0, x1, y0, y1, pstep, status = 0;
            if (!spot_on) {                              /* the middle of the displayed window */
                double vw[4];
                int have;
                pthread_mutex_lock(&g.lock);
                have = g.have_view_win;
                memcpy(vw, g.view_win, sizeof vw);
                pthread_mutex_unlock(&g.lock);
                if (have) { cx = vw[0] + vw[2] / 2; cy = vw[1] + vw[3] / 2; hw = 0.06 * vw[2]; hh = 0.06 * vw[3]; }
            }
            x0 = (int)((cx - hw) * w) & ~1; x1 = (int)((cx + hw) * w);
            y0 = (int)((cy - hh) * h) & ~1; y1 = (int)((cy + hh) * h);
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 > w - 1) x1 = w - 1;
            if (y1 > h - 1) y1 = h - 1;
            pstep = (int)sqrt((double)(x1 - x0 + 2) * (y1 - y0 + 2) / 16000.0);   /* ~4000 quads */
            if (pstep < 2) pstep = 2;
            pstep &= ~1;
            for (y = y0; y + 1 < y1; y += pstep) {
                const uint16_t *r0 = (const uint16_t *)(data + (size_t)y * stride);
                const uint16_t *r1 = (const uint16_t *)(data + (size_t)(y + 1) * stride);
                for (x = x0; x + 1 < x1; x += pstep) {
                    int q[4] = { r0[x], r0[x + 1], r1[x], r1[x + 1] }, rv, gv, bv;
                    switch (cfa) {
                    case 0:  rv = q[0]; gv = q[1] + q[2]; bv = q[3]; break;
                    case 1:  rv = q[1]; gv = q[0] + q[3]; bv = q[2]; break;
                    case 2:  rv = q[2]; gv = q[0] + q[3]; bv = q[1]; break;
                    default: rv = q[3]; gv = q[1] + q[2]; bv = q[0]; break;
                    }
                    if (rv >= white - 16 || gv / 2 >= white - 16 || bv >= white - 16) clipped += 1;
                    sr += rv - black; sg += gv / 2.0 - black; sb += bv - black; cnt += 1;
                }
            }
            if (cnt < 1 || clipped > 0.02 * cnt) status = 1;
            else if (sg / cnt < 0.03 * range || sr <= 0 || sb <= 0) status = 2;
            pthread_mutex_lock(&g.lock);
            g.wbpick_status = status;
            if (cnt > 0) { g.wbpick_rgb[0] = sr / cnt; g.wbpick_rgb[1] = sg / cnt; g.wbpick_rgb[2] = sb / cnt; }
            g.wbpick_pending = 0;
            g.wbpick_done = 1;
            pthread_cond_broadcast(&g.cond);
            pthread_mutex_unlock(&g.lock);
            if (!meter_on) return;                       /* a frame for the pick only: no meter line */
        }
    }

    /* The spot, when a light reference is set: its own dense pass over the
     * box (the RAW frame is the whole active array), with a step chosen for
     * about a thousand quads however small the loupe made the spot. The
     * whole-frame pass below then only builds the histogram. */
    if (spot_on) {
        int x0 = (int)((spot_x - spot_hw) * w) & ~1, x1 = (int)((spot_x + spot_hw) * w);
        int y0 = (int)((spot_y - spot_hh) * h) & ~1, y1 = (int)((spot_y + spot_hh) * h);
        int sstep;
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 > w - 1) x1 = w - 1;
        if (y1 > h - 1) y1 = h - 1;
        sstep = (int)sqrt((double)(x1 - x0) * (y1 - y0) / 4000.0);   /* ~1000 quads */
        if (sstep < 2) sstep = 2;
        sstep &= ~1;
        for (y = y0; y + 1 < y1; y += sstep) {
            const uint16_t *r0 = (const uint16_t *)(data + (size_t)y * stride);
            const uint16_t *r1 = (const uint16_t *)(data + (size_t)(y + 1) * stride);
            for (x = x0; x + 1 < x1; x += sstep) {
                int q[4] = { r0[x], r0[x + 1], r1[x], r1[x + 1] }, gsum, rv, bv, v[3];
                /* the two greens of the quad, whatever the CFA order */
                gsum = (cfa == 0 || cfa == 3) ? q[1] + q[2] : q[0] + q[3];
                sum_g += gsum / 2.0 - black;
                wsum += 1.0;
                {   /* the metered area's clipped / crushed share (as vf_meter) */
                    double gn = (gsum / 2.0 - black) / range;
                    m_n++; m_hi += gn >= 0.98; m_lo += gn <= 0.002;
                }
                /* ... and the spot's own histogram (R, G, B of the quad) */
                switch (cfa) {
                case 0:  rv = q[0]; bv = q[3]; break;
                case 1:  rv = q[1]; bv = q[2]; break;
                case 2:  rv = q[2]; bv = q[1]; break;
                default: rv = q[3]; bv = q[0]; break;
                }
                v[0] = rv; v[1] = gsum / 2; v[2] = bv;
                for (c = 0; c < 3; ++c) {
                    double nv = (v[c] - black) / range;
                    shist[c][nv <= 0 ? 0 : nv >= 1 ? 63 : hist_bin(nv)]++;
                }
            }
        }
    }

    /* The histogram covers what the interface SHOWS (the controller's display
     * window, indraw_view_window: zoom, loupe, pan), not the whole sensor and
     * not the HAL's frame either: what you see is what is measured. The RAW
     * frame ignores crops, so the window is applied here, in frame pixels
     * (the frame taken as the active array). */
    {
        double vw[4];
        int have;
        pthread_mutex_lock(&g.lock);
        have = g.have_view_win;
        memcpy(vw, g.view_win, sizeof vw);
        pthread_mutex_unlock(&g.lock);
        vx0 = 0; vy0 = 0; vx1 = w; vy1 = h;
        if (have) {
            vx0 = (int)(vw[0] * w) & ~1; vy0 = (int)(vw[1] * h) & ~1;
            vx1 = (int)((vw[0] + vw[2]) * w); vy1 = (int)((vw[1] + vw[3]) * h);
            if (vx0 < 0) vx0 = 0;
            if (vy0 < 0) vy0 = 0;
            if (vx1 > w) vx1 = w;
            if (vy1 > h) vy1 = h;
            if (vx1 - vx0 < 4 || vy1 - vy0 < 4) { vx0 = 0; vy0 = 0; vx1 = w; vy1 = h; }
        }
        /* keep ~256 columns of samples across the displayed area */
        step = (vx1 - vx0) / 256; if (step < 2) step = 2; step &= ~1;
    }
    /* The RAW zebra's measure (0.3.8): the share of the displayed area whose
     * photosites reach the zebra level (zebra_raw, per-mille of the range
     * from black to white; default 992) in ANY of a quad's four values --
     * the RAW's own clipping, which the 8-bit viewfinder cannot show (its
     * tone curve puts 255 well below the RAW's white). The interface stripes
     * that share of the viewfinder's brightest pixels. And zlost, the share
     * where two or three of red, green, blue reach it: one channel alone
     * (mostly the green, the strongest) leaves the other two to rebuild it
     * from -- the camera's own JPG does (photos of 14 Nov: green alone 4 %
     * of the frame, near white in the JPG) and a RAW developer can; two lost
     * leave the hue to guesswork. Striped fully, the rest lightly. */
    zthr = black + (int)lround((g.override_zebra_raw > 0 ? g.override_zebra_raw : 992) / 1000.0 * range);

    for (y = vy0; y + 1 < vy1; y += step) {
        const uint16_t *r0 = (const uint16_t *)(data + (size_t)y * stride);
        const uint16_t *r1 = (const uint16_t *)(data + (size_t)(y + 1) * stride);
        int centre_y = y >= h / 4 && y < 3 * h / 4;
        for (x = vx0; x + 1 < vx1; x += step) {
            /* The quad's four values, mapped to R, G, G, B by the CFA order:
             * 0 RGGB, 1 GRBG, 2 GBRG, 3 BGGR. */
            int q[4] = { r0[x], r0[x + 1], r1[x], r1[x + 1] };
            int rv, g1, g2, bv, v[3], k;
            /* Centre-weighted (x3 in the central quarter) when there is no
             * light reference; with one, the mean comes from the spot pass
             * above and this pass only feeds the histogram. */
            double weight = spot_on ? 0.0 : ((centre_y && x >= w / 4 && x < 3 * w / 4) ? 3.0 : 1.0);
            switch (cfa) {
            case 0:  rv = q[0]; g1 = q[1]; g2 = q[2]; bv = q[3]; break;
            case 1:  g1 = q[0]; rv = q[1]; bv = q[2]; g2 = q[3]; break;
            case 2:  g1 = q[0]; bv = q[1]; rv = q[2]; g2 = q[3]; break;
            default: bv = q[0]; g1 = q[1]; g2 = q[2]; rv = q[3]; break;
            }
            v[0] = rv; v[1] = (g1 + g2) / 2; v[2] = bv;
            {
                int zc = (rv >= zthr) + (g1 >= zthr || g2 >= zthr) + (bv >= zthr);
                z_n++; z_hi += zc > 0; z_lost += zc > 1;
            }
            sum_g += weight * (v[1] - black);
            wsum += weight;
            if (!spot_on) {                           /* metered here: count its clipping */
                double gn = (v[1] - black) / range;
                m_n++; m_hi += gn >= 0.98; m_lo += gn <= 0.002;
            }
            for (c = 0; c < 3; ++c) {
                double nv = (v[c] - black) / range;
                if (nv <= 0) { lo++; k = 0; }
                else if (nv >= 1) { hi++; k = 63; }
                else k = hist_bin(nv);
                hist[c][k]++;
                n++;
            }
        }
    }
    if (wsum <= 0 || n == 0) return;
    for (c = 0; c < 3; ++c) for (x = 0; x < 64; ++x) if (hist[c][x] > peak) peak = hist[c][x];
    for (c = 0; c < 3; ++c) for (x = 0; x < 64; ++x) if (shist[c][x] > speak) speak = shist[c][x];
    pthread_mutex_lock(&g.lock);                 /* read by the RAW's report (indraw_raw_impl) */
    memcpy(g.meter_last_hist, hist, sizeof g.meter_last_hist);   /* for a DNG's report: meter vs photo */
    pthread_mutex_unlock(&g.lock);

    p += snprintf(p, (size_t)(end - p),
                  "meter ts=%lld iso=%d exp_ns=%lld mean=%.5f clip_lo=%.3f clip_hi=%.3f mclip_lo=%.1f mclip_hi=%.1f zclip=%.3f zlost=%.3f hist=",
                  (long long)ts, iso, (long long)exposure_ns,
                  sum_g / wsum / range, 100.0 * lo / n, 100.0 * hi / n,
                  m_n ? 100.0 * m_lo / m_n : 0.0, m_n ? 100.0 * m_hi / m_n : 0.0,
                  z_n ? 100.0 * z_hi / z_n : 0.0, z_n ? 100.0 * z_lost / z_n : 0.0);
    for (c = 0; c < 3 && p < end; ++c) {
        for (x = 0; x < 64 && p < end; ++x)
            p += snprintf(p, (size_t)(end - p), "%s%ld", x ? "," : "", hist[c][x] * 1000 / peak);
        if (c < 2 && p < end) p += snprintf(p, (size_t)(end - p), ";");
    }
    /* the spot's histogram (its own scale: its tones, highlighted on the main one) */
    if (spot_on && p < end) {
        p += snprintf(p, (size_t)(end - p), " shist=");
        for (c = 0; c < 3 && p < end; ++c) {
            for (x = 0; x < 64 && p < end; ++x)
                p += snprintf(p, (size_t)(end - p), "%s%ld", x ? "," : "", shist[c][x] * 1000 / speak);
            if (c < 2 && p < end) p += snprintf(p, (size_t)(end - p), ";");
        }
    }
    if (p < end - 1) { *p++ = '\n'; *p = '\0'; }
    emit_event(line);
}

/* The automatic white of a photo's result: red's gain over blue's; 0: not told. */
static double result_white(const ACameraMetadata *res)
{
    ACameraMetadata_const_entry e;
    if (!res || ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_NEUTRAL_COLOR_POINT, &e) != ACAMERA_OK || e.type != ACAMERA_TYPE_RATIONAL ||
        e.count != 3 || e.data.r[0].numerator <= 0 || e.data.r[2].denominator <= 0 || e.data.r[0].denominator <= 0) return 0;
    return ((double)e.data.r[2].numerator / e.data.r[2].denominator) / ((double)e.data.r[0].numerator / e.data.r[0].denominator);
}
/* What a result says of its RAW frame besides the exposure: its black, its noise, the
 * automatic white. */
static void raw_shot_meta(const ACameraMetadata *meta, raw_shot_t *s)
{
    ACameraMetadata_const_entry e;
    int k;
    /* its black: the HAL's per-frame measure when it gives one (as a Σ
     * stack takes it), else the static pattern */
    if (meta && ACameraMetadata_getConstEntry(meta, ACAMERA_SENSOR_DYNAMIC_BLACK_LEVEL, &e) == ACAMERA_OK && e.count == 4) {
        for (k = 0; k < 4; ++k) s->black[k] = e.data.f[k];
    } else if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &e) == ACAMERA_OK && e.count == 4) {
        for (k = 0; k < 4; ++k) s->black[k] = e.data.i32[k];
    } else {
        for (k = 0; k < 4; ++k) s->black[k] = 64.0;
    }
    /* its noise: Camera2 gives (S, O) per colour channel; their order is
     * not the same on every HAL, and they differ little: averaged */
    if (meta && ACameraMetadata_getConstEntry(meta, ACAMERA_SENSOR_NOISE_PROFILE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_DOUBLE && e.count >= 2) {
        int np = (int)e.count / 2;
        for (k = 0; k < np; ++k) { s->ns += e.data.d[2 * k]; s->no += e.data.d[2 * k + 1]; }
        s->ns /= np; s->no /= np;
        s->have_noise = s->ns > 0 || s->no > 0;
    }
    s->white_rb = result_white(meta);
}

/* The HDR photo's burst (rawseries.h): its images come in on_raw_image, its results in
 * on_capture_completed. */
static raw_series_t g_series;
static void series_image(AImage *img)            /* one image of it: copied, given back to the camera */
{
    uint8_t *data = NULL;
    int len = 0, stride = 0, w = 0, h = 0;
    int64_t ts = -1;
    AImage_getTimestamp(img, &ts);
    AImage_getWidth(img, &w);
    AImage_getHeight(img, &h);
    if (AImage_getPlaneData(img, 0, &data, &len) != AMEDIA_OK || AImage_getPlaneRowStride(img, 0, &stride) != AMEDIA_OK) data = NULL;
    rs_image(&g_series, data, len, stride, w, h, ts);
    AImage_delete(img);
}

/* RAW16 available: a photo's frame is handed over to indraw_raw() (when a
 * capture is in progress); otherwise it is a meter frame, measured here and
 * released at once (never stored, never written). */
static void on_raw_image(void *ctx, AImageReader *reader)
{
    AImage *img = NULL;
    int busy, iso;
    int64_t ts = -1, mts, mexp;
    (void)ctx;
    if (AImageReader_acquireNextImage(reader, &img) != AMEDIA_OK || !img) return;
    pthread_mutex_lock(&g.lock);
    busy = g.capture_busy;
    if (busy && g.meter_inflight > 0) {
        /* A photo is waiting for the RAW stream (meter_quiesce) and this is
         * the meter frame still in flight: it frees the slot. Up to 0.47.71
         * it was taken for the photo's image and the slot never freed, so
         * meter_quiesce ran into its 1 s timeout before EVERY RAW with the
         * meter on: the RAW flashed ~1 s later than the JPEG (log, 26 Oct:
         * command to reply 1511 ms, the capture itself 511 ms). The photo's
         * own capture is sent only after meter_quiesce returns. */
        g.meter_inflight--;
        pthread_cond_broadcast(&g.cond);
        pthread_mutex_unlock(&g.lock);
        AImage_delete(img);
        return;
    }
    if (busy && g_series.on) {
        pthread_mutex_unlock(&g.lock);
        series_image(img);
        return;
    }
    if (busy) {
        if (g.raw_image) AImage_delete(g.raw_image);   /* stale one: drop          */
        g.raw_image = img;
        pthread_cond_broadcast(&g.cond);
        pthread_mutex_unlock(&g.lock);
        return;
    }
    if (g.meter_inflight > 0) g.meter_inflight--;
    mts = g.meter_ts; iso = g.meter_iso; mexp = g.meter_exposure_ns;
    pthread_mutex_unlock(&g.lock);
    AImage_getTimestamp(img, &ts);
    /* The result normally lands before the image; if not, report its values as
     * unknown (-1) rather than pair the frame with an older result. */
    if (mts != ts) { iso = -1; mexp = -1; }
    meter_frame(img, ts, iso, mexp);
    AImage_delete(img);
    pthread_mutex_lock(&g.lock);
    pthread_cond_broadcast(&g.cond);                   /* wake meter_quiesce()      */
    pthread_mutex_unlock(&g.lock);
}

/* The next photo is not announced to the interface ("captured", the white flash),
 * until 0: the JPG taken just before an HDR photo's frames, which announce the
 * end of both. */
static volatile int g_captured_quiet;
IR_API void indraw_captured_quiet(int on) { g_captured_quiet = on != 0; }
/* Sends the "captured" event still owed for the photo in progress, if any:
 * called on its result and on its image, the first one sends it. */
static void captured_now(void)
{
    const char *ev;
    pthread_mutex_lock(&g.lock);
    ev = g_captured_quiet ? NULL : g.captured_owed;
    g.captured_owed = NULL;
    pthread_mutex_unlock(&g.lock);
    if (ev) emit_event(ev);
}

/* Still capture finished: copy what the camera really applied.
 * The result object is only valid during this callback. */
static void on_capture_completed(void *ctx, ACameraCaptureSession *s,
                                 ACaptureRequest *req, const ACameraMetadata *res)
{
    ACameraMetadata_const_entry e;
    (void)ctx; (void)s; (void)req;
    pthread_mutex_lock(&g.lock);
    g.r_timestamp = g.r_exposure_ns = g.r_frame_ns = -1;
    g.r_fps[0] = g.r_fps[1] = -1;
    g.r_control = -1;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_INT32 && e.count == 2) {
        g.r_fps[0] = e.data.i32[0];
        g.r_fps[1] = e.data.i32[1];
    }
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_MODE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE && e.count)
        g.r_control = e.data.u8[0];      /* -1 / NaN = "not provided"     */
    g.r_iso = -1;
    g.r_ae_state = g.r_af_state = -1;
    g.r_nr = g.r_edge = -1;
    g.r_focus_diopters = -1.0f;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_TIMESTAMP, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_INT64 && e.count)
        g.r_timestamp = e.data.i64[0];         /* matches AImage_getTimestamp   */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_EXPOSURE_TIME, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_INT64 && e.count)
        g.r_exposure_ns = e.data.i64[0];       /* shutter time in ns            */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_FRAME_DURATION, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_INT64 && e.count)
        g.r_frame_ns = e.data.i64[0];          /* >= exposure                   */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_SENSITIVITY, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_INT32 && e.count)
        g.r_iso = e.data.i32[0];               /* ISO                           */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_STATE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE && e.count)
        g.r_ae_state = e.data.u8[0];
    g.r_flash_fired = 0;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_FLASH_STATE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE && e.count)
        g.r_flash_fired = e.data.u8[0] == ACAMERA_FLASH_STATE_FIRED;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AF_STATE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE && e.count)
        g.r_af_state = e.data.u8[0];
    if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_FLOAT && e.count)
        g.r_focus_diopters = isfinite(e.data.f[0]) ? e.data.f[0] : -1.0f; /* no nan/inf */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_NOISE_REDUCTION_MODE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE && e.count)
        g.r_nr = e.data.u8[0];                 /* NR really used                */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_EDGE_MODE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE && e.count)
        g.r_edge = e.data.u8[0];               /* sharpening really used        */
    memset(g.r_crop, 0, sizeof g.r_crop);
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SCALER_CROP_REGION, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_INT32 && e.count == 4)
        memcpy(g.r_crop, e.data.i32, sizeof g.r_crop);   /* the crop really used (detailed log) */
    if (g.r_meta) ACameraMetadata_free(g.r_meta);
    g.r_meta = ACameraMetadata_copy(res);      /* whole result, for the RAW sidecar */
    g.result_ready = 1;                        /* publish                       */
    if (g_series.on) {                         /* a burst: each frame's result kept */
        raw_shot_t q;
        memset(&q, 0, sizeof q);
        q.ts = g.r_timestamp; q.t = g.r_exposure_ns; q.iso = g.r_iso;
        raw_shot_meta(res, &q);
        rs_result(&g_series, &q);
    }
    /* a burst: its last frame's result, every frame exposed: the flash owed */
    if (g.burst_results_left > 0 && --g.burst_results_left == 0)
        g.captured_owed = "captured kind=yuv\n";
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
    captured_now();                            /* the frame is read: "you may move" */
}

/* Still capture failed: wake indraw_jpeg() instead of letting it time out. */
static void on_capture_failed(void *ctx, ACameraCaptureSession *s,
                              ACaptureRequest *req, ACameraCaptureFailure *f)
{
    (void)ctx; (void)s; (void)req;
    pthread_mutex_lock(&g.lock);
    g.capture_failed = 1;
    g.capture_fail_reason = f ? f->reason : -1; /* CAPTURE_FAILURE_REASON_*      */
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

/* Result of a preview (or trigger) frame: track live AE/AF states.
 * A result echoes the controls of its request, so the frame that carried our
 * trigger is recognised by its AF_TRIGGER / AE_PRECAPTURE_TRIGGER = START. */
static float focus_untranslate(float hal_d);   /* below: calibration inverse */

/* --- The white balance as a colour temperature -----------------------------
 * The HAL's colour correction gains make a neutral surface neutral: that
 * surface's camera RGB is therefore proportional to 1/gains. Its correlated
 * colour temperature and Duv come from the sensor's two calibration
 * matrices, the DNG SDK's way (colortemp.h, host-tested): what the
 * interface shows as "5200K" and the tint, for the automatic white balance
 * and for the manual shifts alike (the result's gains are the ones applied). */
/* (colortemp.h is included near the top, with shading.h) */
static int ct_read_matrix(uint32_t tag, double m[9])
{
    ACameraMetadata_const_entry e;
    int i;
    if (ACameraMetadata_getConstEntry(g.chars, tag, &e) != ACAMERA_OK || e.count != 9) return -1;
    for (i = 0; i < 9; ++i) m[i] = e.data.r[i].denominator ? (double)e.data.r[i].numerator / e.data.r[i].denominator : 0;
    return 0;
}
static void setup_colour_temperature(void)
{
    ACameraMetadata_const_entry e;
    g.have_ct = 0; g.ct_t1 = g.ct_t2 = 0;
    if (ct_read_matrix(ACAMERA_SENSOR_COLOR_TRANSFORM1, g.ct_m1)) return;
    g.ct_t1 = 6504;                                  /* an unknown illuminant: assume D65 */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_REFERENCE_ILLUMINANT1, &e) == ACAMERA_OK && e.count)
        g.ct_t1 = ct_illuminant_k(e.data.u8[0]) > 0 ? ct_illuminant_k(e.data.u8[0]) : 6504;
    if (ct_read_matrix(ACAMERA_SENSOR_COLOR_TRANSFORM2, g.ct_m2) == 0 &&
        ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_REFERENCE_ILLUMINANT2, &e) == ACAMERA_OK && e.count)
        g.ct_t2 = ct_illuminant_k(e.data.u8[0]);
    g.have_ct = 1;
}
static void colour_temperature(const float gains[4], int *cct, double *duv)
{
    double n[3];
    *cct = 0; *duv = 0;
    if (!g.have_ct || gains[0] <= 0 || gains[3] <= 0 || gains[1] + gains[2] <= 0) return;
    n[0] = 1.0 / gains[0]; n[1] = 2.0 / (gains[1] + gains[2]); n[2] = 1.0 / gains[3];
    ct_estimate(g.ct_m1, g.ct_t1, g.ct_t2 > 0 ? g.ct_m2 : NULL, g.ct_t2, n, cct, duv);
}

/* 1: this camera was asked a burst and did not give it: not asked again until a camera is
 * opened, for each try costs the wait for frames that do not come (5.5 s and more). */
static int g_hdr_no_burst;

/* The scene's brightness (scene_ev100) while the viewfinder's exposure is automatic,
 * else NAN; smoothed, for the AE's searches. Its own lock, a leaf: read around a DNG's
 * writing, where g.lock may be held or not. */
static pthread_mutex_t g_scene_lock = PTHREAD_MUTEX_INITIALIZER;
static double g_scene_ev = NAN;
static void scene_ev_seen(double ev)
{
    pthread_mutex_lock(&g_scene_lock);
    g_scene_ev = isnan(ev) || isnan(g_scene_ev) ? ev : g_scene_ev + 0.2 * (ev - g_scene_ev);
    pthread_mutex_unlock(&g_scene_lock);
}
/* The sun's share in a light of k kelvins, 0..1 (sunlight.h). */
static double sun_seen(double k)
{
    double ev;
    pthread_mutex_lock(&g_scene_lock); ev = g_scene_ev; pthread_mutex_unlock(&g_scene_lock);
    return sun_share(ev, k);
}

/* The light's colour temperature (K) as the automatic white of the viewfinder last
 * saw it, without the user's warmth and tint; with a white set by hand, that of the
 * white it starts from. 0: none seen yet. Under g.lock. The one number our JPG and
 * the viewfinder both choose the strength of the colour fix by (colourfix.h, light=). */
static int light_seen(void)
{
    int cct;
    double duv;
    if (!g.wb_base_frozen && !g.wb_fixed && !g.awb_here) return 0;
    colour_temperature(g.wb_fixed ? g.wb_fixed_gains : g.wb_base_frozen ? g.wb_base_gains : g.awb_gains, &cct, &duv);
    return cct > 0 ? cct : 0;
}

/* Remembers the crop a result's frame was taken with, by its sensor
 * timestamp (called under g.lock), so the frame can be announced with it
 * ("fcrop"). Every request that produces a viewfinder frame must record
 * here: the preview request AND the meter request (its preview frame, one
 * in a few, used to reach the UI with no crop, which made the view beat). */
static void record_result_crop(const ACameraMetadata *res)
{
    ACameraMetadata_const_entry te, ce;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_TIMESTAMP, &te) == ACAMERA_OK && te.count &&
        ACameraMetadata_getConstEntry(res, ACAMERA_SCALER_CROP_REGION, &ce) == ACAMERA_OK && ce.count == 4) {
        ACameraMetadata_const_entry ie, xe;
        int k = g.crop_ring_pos++ & 7;
        g.crop_ring[k].ts = te.data.i64[0];
        memcpy(g.crop_ring[k].crop, ce.data.i32, sizeof g.crop_ring[k].crop);
        /* ... and the pair the frame was exposed with, so its measure can be
         * tagged with it (the loop's settle check then needs no guessing) */
        g.crop_ring[k].iso = (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_SENSITIVITY, &ie) == ACAMERA_OK && ie.count) ? ie.data.i32[0] : 0;
        g.crop_ring[k].exp_ns = (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_EXPOSURE_TIME, &xe) == ACAMERA_OK && xe.count) ? xe.data.i64[0] : 0;
        {   /* ... and its white balance (gains and colour transform), for a
             * white measured on this very frame (wbpick_from_view) */
            ACameraMetadata_const_entry ge, tre;
            int j;
            g.crop_ring[k].has_wb = 0;
            if (ACameraMetadata_getConstEntry(res, ACAMERA_COLOR_CORRECTION_GAINS, &ge) == ACAMERA_OK && ge.count == 4 &&
                ACameraMetadata_getConstEntry(res, ACAMERA_COLOR_CORRECTION_TRANSFORM, &tre) == ACAMERA_OK && tre.count == 9) {
                for (j = 0; j < 4; ++j) g.crop_ring[k].gains[j] = ge.data.f[j];
                for (j = 0; j < 9; ++j)
                    g.crop_ring[k].tr[j] = tre.data.r[j].denominator ? (double)tre.data.r[j].numerator / tre.data.r[j].denominator : 0.0;
                g.crop_ring[k].has_wb = 1;
            }
        }
    }
}

/* The viewfinder request's result (a Camera2 thread), one per frame: the
 * live 3A states, the lens, the crop of that frame (for its fcrop), the
 * AWB's neutral (the base of a manual white), the watched vendor keys,
 * under g.lock; then, outside it, the "ae" line (every 3rd result, and at
 * once on a 3A state change). Wakes everything waiting on g.cond for a
 * state (a trigger's outcome, the lens reaching a distance). */
static void on_preview_result(void *ctx, ACameraCaptureSession *s,
                              ACaptureRequest *req, const ACameraMetadata *res)
{
    ACameraMetadata_const_entry e;
    int started = 0, send_ae;
    (void)ctx; (void)s; (void)req;
    pthread_mutex_lock(&g.lock);
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AF_TRIGGER, &e) == ACAMERA_OK &&
        e.count && e.data.u8[0] == ACAMERA_CONTROL_AF_TRIGGER_START)
        started = 1;                                   /* our AF trigger frame   */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER, &e) ==
            ACAMERA_OK && e.count && e.data.u8[0] == ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_START)
        started = 1;                                   /* our AE trigger frame   */
    if (started) g.trigger_seen = 1;
    if (g.trigger_seen) g.live_results++;              /* counts from the trigger */
    g.live_ae = g.live_af = -1;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_STATE, &e) == ACAMERA_OK && e.count)
        g.live_ae = e.data.u8[0];
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AF_STATE, &e) == ACAMERA_OK && e.count)
        g.live_af = e.data.u8[0];
    g.live_lens_state = -1;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_STATE, &e) == ACAMERA_OK && e.count)
        g.live_lens_state = e.data.u8[0];           /* 0 stationary, 1 moving     */
    g.prev_live_focus = g.live_focus;            /* to tell a lens that has stopped */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK && e.count)
        g.live_focus = e.data.f[0];
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_EXPOSURE_TIME, &e) == ACAMERA_OK && e.count)
        g.live_exp_ns = e.data.i64[0];          /* for a burst in auto: freeze this */
    record_result_crop(res);                   /* for "fcrop" with this frame      */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_SENSITIVITY, &e) == ACAMERA_OK && e.count)
        g.live_iso_v = e.data.i32[0];
    /* How bright the scene is: only while the camera chooses the exposure. With
     * one set by hand it says nothing of the scene, and nobody guesses the sun. */
    if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_MODE, &e) == ACAMERA_OK && e.count) {
        double ev = NAN, comp = 0, n = 0;
        if (e.data.u8[0] != ACAMERA_CONTROL_AE_MODE_OFF) {
            if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_APERTURE, &e) == ACAMERA_OK && e.count) n = e.data.f[0];
            else if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_APERTURES, &e) == ACAMERA_OK && e.count) n = e.data.f[0];
            if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION, &e) == ACAMERA_OK && e.count) {
                const int32_t steps = e.data.i32[0];
                if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AE_COMPENSATION_STEP, &e) == ACAMERA_OK && e.count && e.data.r[0].denominator)
                    comp = (double)steps * e.data.r[0].numerator / e.data.r[0].denominator;
            }
            ev = scene_ev100(n, g.live_exp_ns / 1e9, g.live_iso_v, comp);
        }
        scene_ev_seen(ev);
    }
    /* Remember the AWB's own gains and transform while it runs: manual white
     * balance (indraw_wb_manual) starts from them, so a temperature/tint
     * setting is a controlled shift from the HAL's neutral, not a guess. */
    {
        ACameraMetadata_const_entry ge, te, me;
        /* The AWB's neutral (gains and transform), the base of a manual
         * white. It is taken only:
         *  - while the AWB really runs: with a manual white in force the
         *    gains in the results are OURS (and a HAL may still say AUTO on
         *    frames in flight); read then, they fed the next step (gains of
         *    17 and 42 were seen at the end of the range);
         *  - once the AWB has SETTLED: just re-enabled, it walks away from
         *    our last gains for a few frames, and at a start it has not
         *    found the white yet. Settled = it says CONVERGED or LOCKED, or,
         *    for a HAL that never says so, 12 results after it was enabled.
         * Until then the previous neutral stays: going back to zero and off
         * again at once uses the same base as before. */
        if (g.wb_shift || g.wb_tint || g.wb_fixed || g.wb_offset_on) {
            g.awb_auto_results = 0;                     /* manual: the AWB will have to settle again */
        } else if (g.awb_hold > 0) {
            g.awb_hold--;                               /* a photo has just been taken with gains of ours */
        } else if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AWB_MODE, &me) == ACAMERA_OK && me.count &&
                   me.data.u8[0] != ACAMERA_CONTROL_AWB_MODE_OFF &&
                   ACameraMetadata_getConstEntry(res, ACAMERA_COLOR_CORRECTION_GAINS, &ge) == ACAMERA_OK && ge.count == 4 &&
                   ACameraMetadata_getConstEntry(res, ACAMERA_COLOR_CORRECTION_TRANSFORM, &te) == ACAMERA_OK && te.count == 9) {
            ACameraMetadata_const_entry se;
            int settled, k;
            if (g.awb_auto_results < 1000) g.awb_auto_results++;
            settled = g.awb_auto_results >= 12 ||
                      (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AWB_STATE, &se) == ACAMERA_OK && se.count &&
                       (se.data.u8[0] == ACAMERA_CONTROL_AWB_STATE_CONVERGED || se.data.u8[0] == ACAMERA_CONTROL_AWB_STATE_LOCKED));
            if (settled) {
                for (k = 0; k < 4; ++k) g.awb_gains[k] = ge.data.f[k];
                for (k = 0; k < 9; ++k) g.awb_transform[k] = te.data.r[k];
                g.awb_seen = 1; g.awb_here = 1;
            }
        }
        {   /* the watched vendor keys, as this result reports them (g.lock held) */
            int vi;
            for (vi = 0; vi < g.vw_n; ++vi) {
                ACameraMetadata_const_entry ve;
                if (ACameraMetadata_getConstEntry(res, g.vw_tag[vi], &ve) != ACAMERA_OK || !ve.count) {
                    snprintf(g.vw_value[vi], sizeof g.vw_value[vi], "absent");
                    continue;
                }
                switch (ve.type) {
                case ACAMERA_TYPE_BYTE:  snprintf(g.vw_value[vi], sizeof g.vw_value[vi], "%u", ve.data.u8[0]); break;
                case ACAMERA_TYPE_INT32: snprintf(g.vw_value[vi], sizeof g.vw_value[vi], "%d", ve.data.i32[0]); break;
                case ACAMERA_TYPE_FLOAT: snprintf(g.vw_value[vi], sizeof g.vw_value[vi], "%g", ve.data.f[0]); break;
                case ACAMERA_TYPE_INT64: snprintf(g.vw_value[vi], sizeof g.vw_value[vi], "%lld", (long long)ve.data.i64[0]); break;
                default:                 snprintf(g.vw_value[vi], sizeof g.vw_value[vi], "type %d", ve.type); break;
                }
            }
        }
    }
    g.ae_results++;
    /* Live exposure for the UI (SF2M "ae" line), every 3rd result (~10 Hz at
     * 30 fps), and at once on any change of the AF or AE state: a focus
     * search's lock or failure used to wait up to two frames (66 ms) for the
     * next line, and a state that lasted one or two frames (the INACTIVE of
     * a touch's CANCEL) could be missed by the controller. */
    send_ae = g.ae_results % 3 == 0 || g.live_af != g.ae_sent_af || g.live_ae != g.ae_sent_ae;
    if (send_ae) { g.ae_sent_af = g.live_af; g.ae_sent_ae = g.live_ae; }
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);

    /* The line: the ISO/exposure the preview really used (the HAL's choice
     * in auto, ours in manual), the 3A states and the lens position. Emitted
     * outside g.lock: emit_event takes out_lock, which the preview image
     * thread holds while writing a frame. */
    if (send_ae) {
        char line[256];
        long long iso = -1, exp_ns = -1;
        int ae_mode = -1, ae_state = -1, af_state = -1, ev = 0;
        float focus = -1.0f;
        if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_SENSITIVITY, &e) == ACAMERA_OK && e.count)
            iso = e.data.i32[0];
        if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_EXPOSURE_TIME, &e) == ACAMERA_OK && e.count)
            exp_ns = e.data.i64[0];
        if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_MODE, &e) == ACAMERA_OK && e.count)
            ae_mode = e.data.u8[0];
        if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_STATE, &e) == ACAMERA_OK && e.count)
            ae_state = e.data.u8[0];
        if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AF_STATE, &e) == ACAMERA_OK && e.count)
            af_state = e.data.u8[0];
        if (ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION, &e) == ACAMERA_OK && e.count)
            ev = e.data.i32[0];
        if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK && e.count &&
            isfinite(e.data.f[0]))
            focus = e.data.f[0];
        {   /* the lens value as a real distance (calibration inverted), and
             * the white balance in force (automatic or shifted) as a
             * temperature and tint -- computed here, for the lines sent only
             * (it ran on every result), under the lock as the matrices and
             * the calibration are the session's */
            float focus_real = -1.0f;
            int cct = 0, light;
            double duv = 0, sun;
            int have_gains = ACameraMetadata_getConstEntry(res, ACAMERA_COLOR_CORRECTION_GAINS, &e) == ACAMERA_OK && e.count == 4;
            pthread_mutex_lock(&g.lock);
            if (focus >= 0.0f) focus_real = focus_untranslate(focus);
            if (have_gains) colour_temperature(e.data.f, &cct, &duv);
            light = light_seen(); sun = sun_seen(light);
            pthread_mutex_unlock(&g.lock);
            snprintf(line, sizeof line,
                     "ae iso=%lld exp_ns=%lld ae_mode=%d ae_state=%d af_state=%d ev=%d focus=%.3f focus_real=%.3f cct=%d duv=%.4f light=%d sun=%.2f\n",
                     iso, exp_ns, ae_mode, ae_state, af_state, ev, focus, focus_real, cct, duv, light, sun);
        }
        if (g.state_events) emit_event(line);     /* off in run mode: too noisy (read
                                                   * without out_lock: a flag set once
                                                   * at start, a stale read is harmless) */
    }
}

/* Result of a meter capture: remember ISO/exposure for the frame that follows
 * (paired by SENSOR_TIMESTAMP in on_raw_image). */
static void on_meter_result(void *ctx, ACameraCaptureSession *s,
                            ACaptureRequest *req, const ACameraMetadata *res)
{
    ACameraMetadata_const_entry e;
    (void)ctx; (void)s; (void)req;
    pthread_mutex_lock(&g.lock);
    record_result_crop(res);
    g.meter_ts = -1; g.meter_iso = -1; g.meter_exposure_ns = -1;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_TIMESTAMP, &e) == ACAMERA_OK && e.count)
        g.meter_ts = e.data.i64[0];
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_SENSITIVITY, &e) == ACAMERA_OK && e.count)
        g.meter_iso = e.data.i32[0];
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_EXPOSURE_TIME, &e) == ACAMERA_OK && e.count)
        g.meter_exposure_ns = e.data.i64[0];
    pthread_mutex_unlock(&g.lock);
}

/* A meter capture failed: its image will never come, free the slot. */
static void on_meter_failed(void *ctx, ACameraCaptureSession *s,
                            ACaptureRequest *req, ACameraCaptureFailure *f)
{
    (void)ctx; (void)s; (void)req; (void)f;
    pthread_mutex_lock(&g.lock);
    if (g.meter_inflight > 0) g.meter_inflight--;
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

/* Callback tables, static so they outlive any single call. */
static ACameraCaptureSession_captureCallbacks g_preview_cbs = {
    .onCaptureCompleted = on_preview_result,
};
static ACameraCaptureSession_captureCallbacks g_meter_cbs = {
    .onCaptureCompleted = on_meter_result,
    .onCaptureFailed = on_meter_failed,
};
static ACameraCaptureSession_captureCallbacks g_still_cbs = {
    .onCaptureCompleted = on_capture_completed,
    .onCaptureFailed = on_capture_failed,
};

/* ------------------------------------------------------------------------- */
/* DNG preview (a true thumbnail of the raw data)                            */
/* ------------------------------------------------------------------------- */

/* What takes a DNG's pixels to sRGB, for its thumbnail and for the HDR's JPG:
 * the white balance (red's and blue's gains, green 1) and the matrix m, which
 * acts on the balanced colours and takes white to white. 1; 0: no matrix, the
 * gains alone (1 when the as-shot neutral is unknown too). */
static int dng_colour(const dng_params_t *p, double *gr, double *gb, double m[9])
{
    int have = 0;
    *gr = *gb = 1.0;
    /* White balance from the as-shot neutral (R, G, B of a neutral grey, as
     * the camera saw it): multiply R and B so grey comes out grey. */
    if (p->have_neutral && p->neutral_num[0] > 0 && p->neutral_num[2] > 0 && p->neutral_num[1] > 0) {
        double nr = (double)p->neutral_num[0] / p->neutral_den[0], ng = (double)p->neutral_num[1] / p->neutral_den[1],
               nb = (double)p->neutral_num[2] / p->neutral_den[2];
        if (nr > 0 && nb > 0) { *gr = ng / nr; *gb = ng / nb; }
    }
    /* Sensor RGB -> sRGB of a DNG's pixels: invert ColorMatrix1 (XYZ->camera)
     * to camera->XYZ, compose with XYZ(D65)->sRGB, scale each row so the
     * as-shot neutral comes out white, then fold the neutral in so the matrix
     * takes WHITE-BALANCED camera RGB (the pixel loop applies gr/gb and clips
     * before it). The fallback when the forward matrices are missing: one
     * matrix, right only near its own illuminant (D65). */
    /* The DNG way first (0.47.69), when the HAL gives both colour and both
     * forward matrices: the light's temperature from the as-shot neutral
     * through the two ColorMatrices (ct_estimate), the ForwardMatrix
     * interpolated at it (white-balanced camera RGB -> XYZ D50), then XYZ D50
     * -> sRGB (Bradford-adapted). The one-matrix path below used the D65
     * matrix alone whatever the light: under a 3500 K LED the thumbnail came
     * out yellow-green where darktable shows the scene neutral. */
    if (p->color1.have && p->color2.have && p->forward1.have && p->forward2.have && p->have_neutral &&
        p->neutral_num[0] > 0 && p->neutral_num[1] > 0 && p->neutral_num[2] > 0 &&
        ct_illuminant_k(p->illuminant1) > 0 && ct_illuminant_k(p->illuminant2) > 0) {
        static const double xyzd50_to_srgb[9] = {
            3.1338561, -1.6168667, -0.4906146, -0.9787684, 1.9161415, 0.0334540, 0.0719453, -0.2289914, 1.4052427 };
        double c1[9], c2[9], f1[9], f2[9], fm[9], neutral[3], wn[3];
        double t1 = ct_illuminant_k(p->illuminant1), t2 = ct_illuminant_k(p->illuminant2), duv;
        int i, r, cc, kk, cct = 0;
        for (i = 0; i < 9; ++i) {
            c1[i] = p->color1.den[i] ? (double)p->color1.num[i] / p->color1.den[i] : 0;
            c2[i] = p->color2.den[i] ? (double)p->color2.num[i] / p->color2.den[i] : 0;
            f1[i] = p->forward1.den[i] ? (double)p->forward1.num[i] / p->forward1.den[i] : 0;
            f2[i] = p->forward2.den[i] ? (double)p->forward2.num[i] / p->forward2.den[i] : 0;
        }
        for (i = 0; i < 3; ++i) neutral[i] = (double)p->neutral_num[i] / p->neutral_den[i];
        if (ct_estimate(c1, t1, c2, t2, neutral, &cct, &duv) == 0 && cct > 0) {
            ct_matrix_at(f1, t1, f2, t2, (double)cct, fm);
            for (r = 0; r < 3; ++r)
                for (cc = 0; cc < 3; ++cc) {
                    double a = 0;
                    for (kk = 0; kk < 3; ++kk) a += xyzd50_to_srgb[r * 3 + kk] * fm[kk * 3 + cc];
                    m[r * 3 + cc] = a;
                }
            /* white-balanced white (1,1,1) -> exactly white */
            for (r = 0; r < 3; ++r) wn[r] = m[r * 3] + m[r * 3 + 1] + m[r * 3 + 2];
            if (wn[0] > 1e-6 && wn[1] > 1e-6 && wn[2] > 1e-6) {
                for (r = 0; r < 3; ++r) for (cc = 0; cc < 3; ++cc) m[r * 3 + cc] /= wn[r];
                *gr = neutral[1] / neutral[0];        /* the white balance, applied below */
                *gb = neutral[1] / neutral[2];
                have = 1;
            }
        }
    }
    if (!have && p->color1.have && p->have_neutral && p->neutral_num[0] > 0 && p->neutral_num[1] > 0 && p->neutral_num[2] > 0) {
        double cm[9], inv[9], neutral[3], wn[3];
        int i, r, cc, kk;
        static const double xyz2srgb[9] = {
            3.2406, -1.5372, -0.4986, -0.9689, 1.8758, 0.0415, 0.0557, -0.2040, 1.0570 };
        for (i = 0; i < 9; ++i) cm[i] = p->color1.den[i] ? (double)p->color1.num[i] / p->color1.den[i] : 0;
        neutral[0] = (double)p->neutral_num[0] / p->neutral_den[0];
        neutral[1] = (double)p->neutral_num[1] / p->neutral_den[1];
        neutral[2] = (double)p->neutral_num[2] / p->neutral_den[2];
        if (ct_invert3(cm, inv) == 0) {
            for (r = 0; r < 3; ++r)
                for (cc = 0; cc < 3; ++cc) {
                    double a = 0;
                    for (kk = 0; kk < 3; ++kk) a += xyz2srgb[r * 3 + kk] * inv[kk * 3 + cc];
                    m[r * 3 + cc] = a;
                }
            for (r = 0; r < 3; ++r) wn[r] = m[r * 3] * neutral[0] + m[r * 3 + 1] * neutral[1] + m[r * 3 + 2] * neutral[2];
            if (wn[0] > 1e-6 && wn[1] > 1e-6 && wn[2] > 1e-6) {
                for (r = 0; r < 3; ++r) for (cc = 0; cc < 3; ++cc) m[r * 3 + cc] /= wn[r];
                /* Make it act on WHITE-BALANCED camera RGB: the pixels get the
                 * white balance first and are clipped at 1 (below), so a pixel
                 * the sensor saturated -- all channels at white, which for the
                 * sensor is NOT neutral (green dominates a grey) -- becomes
                 * (1,1,1) and renders white instead of pink (0.47.49). The
                 * white-balanced neutral (1,1,1) is the camera's (nr,1,nb). */
                for (r = 0; r < 3; ++r) {
                    m[r * 3 + 0] *= neutral[0];
                    m[r * 3 + 2] *= neutral[2];
                }
                *gr = neutral[1] / neutral[0];        /* the white balance, applied below */
                *gb = neutral[1] / neutral[2];
                have = 1;
            }
        }
    }
    return have;
}

/* The full shading correction of a DNG's pixels: *mr x *mc points of 4 gains
 * (R, Ge, Go, B), finer than the camera's (mapsmooth.h), to be freed; NULL:
 * none. */
static float *dng_full_shading(const dng_params_t *p, int *mr, int *mc)
{
    float *map = NULL;
    *mr = *mc = 0;
    /* The shading map, UNDOSED (balance 0, strength 100): the picture shows
     * the corrected brightness, not darkened for darktable. The measured map
     * is recomposed here at the photo's lens position and light; the HAL's is
     * used as it is. */
    if (g.shade_last_measured && g.shade_have) {
        *mr = g.shade.rows; *mc = g.shade.cols;
        map = malloc(sizeof(float) * 4 * (size_t)(*mr * *mc));
        if (map) shading_compose(&g.shade, g.shade_last_d, g.shade_last_k, g.shade_last_sun, 0, 100, g.shade_max_gain, map);
    } else if (p->shading.have && p->shading.cols >= 2 && p->shading.rows >= 2) {
        *mr = p->shading.rows; *mc = p->shading.cols;
        map = malloc(sizeof(float) * 4 * (size_t)(*mr * *mc));
        if (map) memcpy(map, p->shading.gains, sizeof(float) * 4 * (size_t)(*mr * *mc));
    }
    if (map) {
        float *fine = mapsmooth(map, mr, mc);
        if (fine) { free(map); map = fine; }
    }
    return map;
}

/* Writes "<dng path without .dng>_vf.ppm": a half-size RGB picture of the
 * DNG's own pixels (one RGB pixel per 2x2 Bayer quad: R, mean of the two
 * greens, B), black-subtracted, corrected for vignetting with the same gain
 * map as the DNG (undosed, so the thumbnail is not darkened for darktable),
 * white-balanced with the as-shot neutral, its highlights rebuilt where the
 * sensor clipped (preview_highlights), taken to sRGB through the colour
 * matrix (normalised so the balanced neutral is white), through a tone
 * curve with a shoulder (preview_tone) and gamma-encoded (1/2.2 through a
 * table). Without a matrix: the same, minus the matrix. The app turns it into the
 * NAME_vf.jpg the galleries show, rotated by the DNG's orientation, and
 * deletes the .ppm. Unlike the viewfinder-frame preview it replaces, it shows
 * what the DNG holds -- a stack's real exposure included. Binary PPM: the
 * simplest format Qt reads natively; ~9 MB for a 4096x3072 sensor, briefly. */
/* The highlights of one white-balanced pixel c[] (R, G, B, vignetting
 * included), whose sensor values reached the white in the channels flagged
 * in clip (bit 0 R, 1 G, 2 B). A clipped value is a lower bound of the
 * light, and it differs per channel once balanced (the green's white stays
 * 1, the red's and the blue's become their gains, ~2): left as is, a pixel
 * clipped in green and blue came out blue, and clipping everything at 1
 * (until 0.3.8) whitened what the sensor still held -- the red and blue
 * reach 1 at half their range once balanced (photo of 14 Nov: 2.5 % of the
 * frame white while no channel had clipped). So: the clipped channels all
 * take the highest of their bounds, and at least the mean of the channels
 * that did not clip (a neutral guess, as the camera's JPG and RAW
 * developers do); all three clipped: white. */
static void preview_highlights(double *c, int clip)
{
    double bound = 0, kept = 0;
    int k, nkept = 0;
    if (!clip) return;
    for (k = 0; k < 3; ++k) {
        if (clip & (1 << k)) { if (c[k] > bound) bound = c[k]; }
        else { kept += c[k]; nkept++; }
    }
    if (nkept == 0) { c[0] = c[1] = c[2] = bound; return; }
    if (kept / nkept > bound) bound = kept / nkept;
    for (k = 0; k < 3; ++k)
        if (clip & (1 << k)) c[k] = bound;
}

/* The tone curve of the thumbnail, on one linear sRGB value (unbounded,
 * the rebuilt highlights go past 1) to 0..1 before the gamma: an exposure
 * gain, then a straight line up to the knee and a shoulder that rolls off
 * towards white (C1 at the knee, 1 never quite reached: 0.98 for a
 * balanced 2, a blue at its white). Set on a JPG and a DNG of the same
 * scene at the same exposure (cam 0, 14 Nov), then lowered to keep the
 * highlights: the camera's JPG puts a green at 15 / 50 / 85 % of the RAW's
 * range at 131 / 207 / 254; here 117 / 199 / 231, a little darker in the
 * mid-tones, with a long shoulder that leaves a gradation (clouds) where
 * the JPG is white. (1.4 and 0.6 matched the JPG's mid-tones but burnt
 * the highlights as it does: 31 % of that frame white, 12 % now.) */
#define PREVIEW_GAIN 1.2
#define PREVIEW_KNEE 0.45
static double preview_tone(double v)
{
    v *= PREVIEW_GAIN;
    if (v <= PREVIEW_KNEE) return v < 0 ? 0 : v;
    return PREVIEW_KNEE + (1.0 - PREVIEW_KNEE) * (1.0 - exp(-(v - PREVIEW_KNEE) / (1.0 - PREVIEW_KNEE)));
}

static const uint8_t k_gamma[1024] = {
    0, 11, 15, 18, 21, 23, 25, 26, 28, 30, 31, 32, 34, 35, 36, 37, 39, 40, 41, 42, 43, 44, 45, 45,
    46, 47, 48, 49, 50, 50, 51, 52, 53, 54, 54, 55, 56, 56, 57, 58, 58, 59, 60, 60, 61, 62, 62, 63,
    63, 64, 65, 65, 66, 66, 67, 68, 68, 69, 69, 70, 70, 71, 71, 72, 72, 73, 73, 74, 74, 75, 75, 76,
    76, 77, 77, 78, 78, 79, 79, 80, 80, 81, 81, 81, 82, 82, 83, 83, 84, 84, 84, 85, 85, 86, 86, 87,
    87, 87, 88, 88, 89, 89, 89, 90, 90, 91, 91, 91, 92, 92, 93, 93, 93, 94, 94, 94, 95, 95, 96, 96,
    96, 97, 97, 97, 98, 98, 98, 99, 99, 99, 100, 100, 101, 101, 101, 102, 102, 102, 103, 103, 103, 104, 104, 104,
    105, 105, 105, 106, 106, 106, 107, 107, 107, 108, 108, 108, 108, 109, 109, 109, 110, 110, 110, 111, 111, 111, 112, 112,
    112, 112, 113, 113, 113, 114, 114, 114, 115, 115, 115, 115, 116, 116, 116, 117, 117, 117, 117, 118, 118, 118, 119, 119,
    119, 119, 120, 120, 120, 121, 121, 121, 121, 122, 122, 122, 123, 123, 123, 123, 124, 124, 124, 124, 125, 125, 125, 125,
    126, 126, 126, 127, 127, 127, 127, 128, 128, 128, 128, 129, 129, 129, 129, 130, 130, 130, 130, 131, 131, 131, 131, 132,
    132, 132, 132, 133, 133, 133, 133, 134, 134, 134, 134, 135, 135, 135, 135, 136, 136, 136, 136, 137, 137, 137, 137, 138,
    138, 138, 138, 138, 139, 139, 139, 139, 140, 140, 140, 140, 141, 141, 141, 141, 142, 142, 142, 142, 142, 143, 143, 143,
    143, 144, 144, 144, 144, 144, 145, 145, 145, 145, 146, 146, 146, 146, 146, 147, 147, 147, 147, 148, 148, 148, 148, 148,
    149, 149, 149, 149, 149, 150, 150, 150, 150, 151, 151, 151, 151, 151, 152, 152, 152, 152, 152, 153, 153, 153, 153, 154,
    154, 154, 154, 154, 155, 155, 155, 155, 155, 156, 156, 156, 156, 156, 157, 157, 157, 157, 157, 158, 158, 158, 158, 158,
    159, 159, 159, 159, 159, 160, 160, 160, 160, 160, 161, 161, 161, 161, 161, 162, 162, 162, 162, 162, 163, 163, 163, 163,
    163, 164, 164, 164, 164, 164, 165, 165, 165, 165, 165, 165, 166, 166, 166, 166, 166, 167, 167, 167, 167, 167, 168, 168,
    168, 168, 168, 168, 169, 169, 169, 169, 169, 170, 170, 170, 170, 170, 171, 171, 171, 171, 171, 171, 172, 172, 172, 172,
    172, 173, 173, 173, 173, 173, 173, 174, 174, 174, 174, 174, 174, 175, 175, 175, 175, 175, 176, 176, 176, 176, 176, 176,
    177, 177, 177, 177, 177, 177, 178, 178, 178, 178, 178, 179, 179, 179, 179, 179, 179, 180, 180, 180, 180, 180, 180, 181,
    181, 181, 181, 181, 181, 182, 182, 182, 182, 182, 182, 183, 183, 183, 183, 183, 183, 184, 184, 184, 184, 184, 185, 185,
    185, 185, 185, 185, 186, 186, 186, 186, 186, 186, 186, 187, 187, 187, 187, 187, 187, 188, 188, 188, 188, 188, 188, 189,
    189, 189, 189, 189, 189, 190, 190, 190, 190, 190, 190, 191, 191, 191, 191, 191, 191, 192, 192, 192, 192, 192, 192, 192,
    193, 193, 193, 193, 193, 193, 194, 194, 194, 194, 194, 194, 195, 195, 195, 195, 195, 195, 195, 196, 196, 196, 196, 196,
    196, 197, 197, 197, 197, 197, 197, 197, 198, 198, 198, 198, 198, 198, 199, 199, 199, 199, 199, 199, 199, 200, 200, 200,
    200, 200, 200, 201, 201, 201, 201, 201, 201, 201, 202, 202, 202, 202, 202, 202, 202, 203, 203, 203, 203, 203, 203, 204,
    204, 204, 204, 204, 204, 204, 205, 205, 205, 205, 205, 205, 205, 206, 206, 206, 206, 206, 206, 206, 207, 207, 207, 207,
    207, 207, 207, 208, 208, 208, 208, 208, 208, 209, 209, 209, 209, 209, 209, 209, 210, 210, 210, 210, 210, 210, 210, 211,
    211, 211, 211, 211, 211, 211, 212, 212, 212, 212, 212, 212, 212, 213, 213, 213, 213, 213, 213, 213, 213, 214, 214, 214,
    214, 214, 214, 214, 215, 215, 215, 215, 215, 215, 215, 216, 216, 216, 216, 216, 216, 216, 217, 217, 217, 217, 217, 217,
    217, 218, 218, 218, 218, 218, 218, 218, 218, 219, 219, 219, 219, 219, 219, 219, 220, 220, 220, 220, 220, 220, 220, 221,
    221, 221, 221, 221, 221, 221, 221, 222, 222, 222, 222, 222, 222, 222, 223, 223, 223, 223, 223, 223, 223, 223, 224, 224,
    224, 224, 224, 224, 224, 225, 225, 225, 225, 225, 225, 225, 225, 226, 226, 226, 226, 226, 226, 226, 226, 227, 227, 227,
    227, 227, 227, 227, 228, 228, 228, 228, 228, 228, 228, 228, 229, 229, 229, 229, 229, 229, 229, 229, 230, 230, 230, 230,
    230, 230, 230, 230, 231, 231, 231, 231, 231, 231, 231, 232, 232, 232, 232, 232, 232, 232, 232, 233, 233, 233, 233, 233,
    233, 233, 233, 234, 234, 234, 234, 234, 234, 234, 234, 235, 235, 235, 235, 235, 235, 235, 235, 236, 236, 236, 236, 236,
    236, 236, 236, 237, 237, 237, 237, 237, 237, 237, 237, 238, 238, 238, 238, 238, 238, 238, 238, 238, 239, 239, 239, 239,
    239, 239, 239, 239, 240, 240, 240, 240, 240, 240, 240, 240, 241, 241, 241, 241, 241, 241, 241, 241, 242, 242, 242, 242,
    242, 242, 242, 242, 243, 243, 243, 243, 243, 243, 243, 243, 243, 244, 244, 244, 244, 244, 244, 244, 244, 245, 245, 245,
    245, 245, 245, 245, 245, 245, 246, 246, 246, 246, 246, 246, 246, 246, 247, 247, 247, 247, 247, 247, 247, 247, 248, 248,
    248, 248, 248, 248, 248, 248, 248, 249, 249, 249, 249, 249, 249, 249, 249, 249, 250, 250, 250, 250, 250, 250, 250, 250,
    251, 251, 251, 251, 251, 251, 251, 251, 251, 252, 252, 252, 252, 252, 252, 252, 252, 252, 253, 253, 253, 253, 253, 253,
    253, 253, 254, 254, 254, 254, 254, 254, 254, 254, 254, 255, 255, 255, 255, 255
};
static int write_dng_preview(const char *dng_path, const dng_params_t *p)
{
    char path[1100], part[1110], dir[1100];
    size_t n = strlen(dng_path);
    const char *slash = strrchr(dng_path, '/');
    const char *base = slash ? slash + 1 : dng_path;
    size_t blen = strlen(base);
    int w2 = p->width / 2, h2 = p->height / 2, x, y, mr = 0, mc = 0;
    double gr, gb, range = (double)(p->white - p->black);
    /* An HDR photo is at its short frames' scale, k stops darker than the
     * viewfinder (BaselineExposure +k): brightened by as much here, the
     * tone curve's shoulder below then folding its highlights in. */
    const double bgain = p->have_baseline_exposure ? pow(2.0, p->baseline_exposure) : 1.0;
    /* a sensor value at or above this has clipped (99.2 % of the range, as
     * the RAW zebra's default level) */
    int wclip = p->black + (int)lround(0.992 * (p->white - p->black));
    FILE *f;
    uint8_t *row;
    float *smap;                            /* the full shading map            */
    double cam2srgb[9];
    int have_c2s;
    if (n < 4 || blen < 4 || range <= 0 || w2 < 1 || h2 < 1 || n + 20 >= sizeof path) return EINVAL;
    /* Into "<folder>/.previews/": a hidden folder the system's indexer skips,
     * so the preview never shows up as a photo of its own in the Jolla
     * gallery; only indRAW's gallery (and a PC) pairs it with its DNG. */
    {
        size_t dlen = (size_t)(base - dng_path);       /* folder part, with its '/'   */
        if (dlen + 10 >= sizeof dir || dlen + blen + 24 >= sizeof path) return EINVAL;
        memcpy(dir, dng_path, dlen);
        memcpy(dir + dlen, ".previews", 10);           /* includes the NUL            */
        mkdir(dir, 0755);
        {   /* ".nomedia" inside: a second, explicit "not for the indexer" sign */
            char nomedia[1120];
            FILE *nm;
            memcpy(nomedia, dir, dlen + 9);
            memcpy(nomedia + dlen + 9, "/.nomedia", 10);
            if (access(nomedia, F_OK) != 0 && (nm = fopen(nomedia, "w"))) fclose(nm);
        }
        memcpy(path, dir, dlen + 9);
        path[dlen + 9] = '/';
        memcpy(path + dlen + 10, base, blen - 4);
        memcpy(path + dlen + 10 + blen - 4, "_vf.ppm", 8);
        memcpy(part, path, dlen + 10 + blen - 4 + 7);
        memcpy(part + dlen + 10 + blen - 4 + 7, ".part", 6);
    }
    have_c2s = dng_colour(p, &gr, &gb, cam2srgb);
    smap = dng_full_shading(p, &mr, &mc);
    row = malloc((size_t)w2 * 3);
    if (!row) { free(smap); return ENOMEM; }
    f = fopen(part, "wb");
    if (!f) { int e = errno ? errno : EIO; free(row); free(smap); return e; }
    fprintf(f, "P6\n%d %d\n255\n", w2, h2);
    for (y = 0; y < h2; ++y) {
        const uint16_t *r0 = p->pixels + (size_t)(2 * y) * p->width, *r1 = r0 + p->width;
        for (x = 0; x < w2; ++x) {
            int q[4] = { r0[2 * x], r0[2 * x + 1], r1[2 * x], r1[2 * x + 1] }, rv, g1, g2, bv, k, clip;
            double c[3];
            switch (p->cfa) {                      /* 0 RGGB 1 GRBG 2 GBRG 3 BGGR */
            case 0:  rv = q[0]; g1 = q[1]; g2 = q[2]; bv = q[3]; break;
            case 1:  g1 = q[0]; rv = q[1]; bv = q[2]; g2 = q[3]; break;
            case 2:  g1 = q[0]; bv = q[1]; rv = q[2]; g2 = q[3]; break;
            default: bv = q[0]; g1 = q[1]; g2 = q[2]; rv = q[3]; break;
            }
            /* the channels the sensor clipped (a green: either of the two) */
            clip = (rv >= wclip) | ((g1 >= wclip || g2 >= wclip) << 1) | ((bv >= wclip) << 2);
            c[0] = (rv - p->black) / range * gr;   /* white balance first ... */
            c[1] = ((g1 + g2) / 2.0 - p->black) / range;
            c[2] = (bv - p->black) / range * gb;
            if (smap) {                        /* vignetting, bilinear over the map */
                double fy = (double)y / (h2 - 1) * (mr - 1), fx = (double)x / (w2 - 1) * (mc - 1);
                int iy = (int)fy, ix = (int)fx;
                double wy = fy - iy, wx = fx - ix;
                const float *m00, *m01, *m10, *m11;
                int iy1 = iy + 1 < mr ? iy + 1 : iy, ix1 = ix + 1 < mc ? ix + 1 : ix;
                m00 = smap + (iy * mc + ix) * 4; m01 = smap + (iy * mc + ix1) * 4;
                m10 = smap + (iy1 * mc + ix) * 4; m11 = smap + (iy1 * mc + ix1) * 4;
                for (k = 0; k < 3; ++k) {
                    int ch = k == 0 ? 0 : k == 1 ? 1 : 3;   /* R, Ge, B */
                    double g = m00[ch] * (1 - wy) * (1 - wx) + m01[ch] * (1 - wy) * wx
                             + m10[ch] * wy * (1 - wx) + m11[ch] * wy * wx;
                    c[k] *= g;
                }
            }
            preview_highlights(c, clip);       /* ... then the clipped channels */
            if (have_c2s) {                    /* white-balanced camera RGB -> sRGB */
                double o[3];
                int r;
                for (r = 0; r < 3; ++r) o[r] = cam2srgb[r * 3] * c[0] + cam2srgb[r * 3 + 1] * c[1] + cam2srgb[r * 3 + 2] * c[2];
                c[0] = o[0]; c[1] = o[1]; c[2] = o[2];
            }
            for (k = 0; k < 3; ++k) {
                double v = preview_tone(c[k] * bgain);
                int idx = (int)(v * 1023.0 + 0.5);
                if (idx < 0) idx = 0;
                if (idx > 1023) idx = 1023;
                row[3 * x + k] = k_gamma[idx];
            }
        }
        if (fwrite(row, 1, (size_t)w2 * 3, f) != (size_t)w2 * 3) { int e = errno ? errno : EIO; fclose(f); unlink(part); free(row); free(smap); return e; }
    }
    free(row); free(smap);
    if (fclose(f) != 0 || rename(part, path) != 0) { int e = errno ? errno : EIO; unlink(part); return e; }
    {
        char ev[1200];
        snprintf(ev, sizeof ev, "written kind=preview path=%s orientation=%d\n", path, p->orientation);
        emit_event(ev);
    }
    return 0;
}

/* ------------------------------------------------------------------------- */
/* Abort of a running stack                                                  */
/* ------------------------------------------------------------------------- */

/* Set from a signal handler (the CLI's SIGUSR1) or when the CLI's stdin
 * closes: the stack loop checks it after every sub-frame, stops, and writes
 * what it has accumulated so far, labelled with the exposure really reached.
 * A plain volatile flag, nothing a signal handler may not touch. */
static volatile sig_atomic_t g_abort;
IR_API void indraw_request_abort(void) { g_abort = 1; }

/* ------------------------------------------------------------------------- */
/* Exposure meter thread                                                     */
/* ------------------------------------------------------------------------- */

/* The viewfinder asleep, for as long as a photo of the gallery is open in Develop: nothing
 * of it is seen then, and the sensor, its images and all that is made of each heated the
 * phone for minutes. The camera stays open, so that it wakes at once.
 * Everything that restarts the viewfinder goes through preview_repeat: asleep, a new
 * setting is only written in its request, and serves when it wakes. */
static pthread_mutex_t g_sleep_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_asleep;
static camera_status_t preview_repeat(ACaptureRequest **req)
{
    camera_status_t st = ACAMERA_OK;
    pthread_mutex_lock(&g_sleep_lock);
    if (!g_asleep) st = ACameraCaptureSession_setRepeatingRequest(g.session, &g_preview_cbs, 1, req, NULL);
    pthread_mutex_unlock(&g_sleep_lock);
    return st;
}
static void preview_sleep(int on)
{
    ACaptureRequest *reqs[1] = { g.preview_request };
    pthread_mutex_lock(&g_sleep_lock);
    if (g.session && g.preview_request && on != g_asleep) {
        if (on) ACameraCaptureSession_stopRepeating(g.session);
        else ACameraCaptureSession_setRepeatingRequest(g.session, &g_preview_cbs, 1, reqs, NULL);
        g_asleep = on;
    }
    pthread_mutex_unlock(&g_sleep_lock);
}

/* Submits one RAW16 measure capture every meter_interval_ms while the meter is
 * on, never more than one in flight, and never while a photo owns the RAW
 * stream (capture_busy) or the viewfinder sleeps. The frame is measured in on_raw_image. */
static void *meter_main(void *arg)
{
    (void)arg;
    pthread_mutex_lock(&g.lock);
    while (!g.meter_stop) {
        struct timespec dl = deadline_in(g.meter_interval_ms > 0 ? g.meter_interval_ms : 200);
        pthread_cond_timedwait(&g.cond, &g.lock, &dl);
        if (g.meter_stop) break;
        if ((g.meter_on || g.wbpick_pending) && g.session && g.meter_request && !g.capture_busy &&
            g.meter_inflight == 0 && !g_asleep && streaming()) {
            ACaptureRequest *reqs[1] = { g.meter_request };
            g.meter_inflight = 1;
            pthread_mutex_unlock(&g.lock);
            if (ACameraCaptureSession_capture(g.session, &g_meter_cbs, 1, reqs, NULL) != ACAMERA_OK) {
                pthread_mutex_lock(&g.lock);
                g.meter_inflight = 0;
            } else {
                pthread_mutex_lock(&g.lock);           /* lockcheck: branch (the other arm of the if) */
            }
        }
    }
    pthread_mutex_unlock(&g.lock);
    return NULL;
}

/* Called at the start of every photo that uses the RAW stream (or the HAL
 * heavily): pauses the meter and waits (max 1 s) for an in-flight measure
 * frame, so a photo never receives a meter frame and vice versa. */
static void meter_quiesce(void)
{
    struct timespec dl = deadline_in(1000);
    pthread_mutex_lock(&g.lock);
    g.capture_busy++;
    while (g.meter_inflight > 0)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) { g.meter_inflight = 0; break; }
    pthread_mutex_unlock(&g.lock);
}
/* (meter_quiesce's timeout is now only a safety net: a meter frame in flight
 * frees its slot when its image or its failure arrives.) */

/* The photo is done with the RAW stream: the meter may resume. */
static void meter_release(void)
{
    pthread_mutex_lock(&g.lock);
    if (g.capture_busy > 0) g.capture_busy--;
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
}

/* Stops the meter thread (close). */
static void meter_thread_stop(void)
{
    if (!g.meter_thread_up) return;
    pthread_mutex_lock(&g.lock);
    g.meter_stop = 1;
    pthread_cond_broadcast(&g.cond);
    pthread_mutex_unlock(&g.lock);
    pthread_join(g.meter_thread, NULL);
    g.meter_thread_up = 0;
    g.meter_stop = 0;
    g.meter_on = 0;
    g.meter_inflight = 0;
}

/* ------------------------------------------------------------------------- */
/* Teardown                                                                  */
/* ------------------------------------------------------------------------- */

/* Releases everything indraw_open created, in reverse order. Safe on partial state. */
static void hdr_keep_drop(void);                         /* the HDR negative kept, below */
static void close_all(void)
{
    hdr_keep_drop();
    g_asleep = 0;                                       /* the next one opens awake */
    meter_thread_stop();                                /* before the session goes */
    shading_free(&g.shade); free(g.shade_buf); g.shade_buf = NULL; g.shade_have = 0;
    if (g.session) {
        ACameraCaptureSession_stopRepeating(g.session); /* stop the viewfinder   */
        ACameraCaptureSession_close(g.session);         /* then the session      */
        g.session = NULL;
    }
    if (g.device) { ACameraDevice_close(g.device); g.device = NULL; } /* frees the HAL */
    if (g.preview_request) { ACaptureRequest_free(g.preview_request); g.preview_request = NULL; }
    if (g.still_request) { ACaptureRequest_free(g.still_request); g.still_request = NULL; }
    if (g.trigger_request) { ACaptureRequest_free(g.trigger_request); g.trigger_request = NULL; }
    if (g.raw_request) { ACaptureRequest_free(g.raw_request); g.raw_request = NULL; }
    if (g.yuv_request) { ACaptureRequest_free(g.yuv_request); g.yuv_request = NULL; }
    {
        int qk;
        for (qk = 0; qk < YUV_BURST_MAX; ++qk)
            if (g.yuv_burst_req[qk]) { ACaptureRequest_free(g.yuv_burst_req[qk]); g.yuv_burst_req[qk] = NULL; }
        for (qk = 0; qk < g.yuv_qn; ++qk) AImage_delete(g.yuv_q[qk]);
        g.yuv_qn = 0; g.yuv_burst_on = 0;
    }
    if (g.meter_request) { ACaptureRequest_free(g.meter_request); g.meter_request = NULL; }
    if (g.raw_target) { ACameraOutputTarget_free(g.raw_target); g.raw_target = NULL; }
    if (g.yuv_target) { ACameraOutputTarget_free(g.yuv_target); g.yuv_target = NULL; }
    if (g.raw_output) { ACaptureSessionOutput_free(g.raw_output); g.raw_output = NULL; }
    if (g.yuv_output) { ACaptureSessionOutput_free(g.yuv_output); g.yuv_output = NULL; }
    if (g.preview_target) { ACameraOutputTarget_free(g.preview_target); g.preview_target = NULL; }
    if (g.jpeg_target) { ACameraOutputTarget_free(g.jpeg_target); g.jpeg_target = NULL; }
    if (g.preview_output) { ACaptureSessionOutput_free(g.preview_output); g.preview_output = NULL; }
    if (g.jpeg_output) { ACaptureSessionOutput_free(g.jpeg_output); g.jpeg_output = NULL; }
    if (g.outputs) { ACaptureSessionOutputContainer_free(g.outputs); g.outputs = NULL; }
    pthread_mutex_lock(&g.lock);
    if (g.jpeg_image) { AImage_delete(g.jpeg_image); g.jpeg_image = NULL; } /* before reader */
    if (g.raw_image) { AImage_delete(g.raw_image); g.raw_image = NULL; }
    if (g.yuv_image) { AImage_delete(g.yuv_image); g.yuv_image = NULL; }
    if (g.r_meta) { ACameraMetadata_free(g.r_meta); g.r_meta = NULL; }
    pthread_mutex_unlock(&g.lock);
    hwb_release_all(1);                  /* SF2H's held images, before their reader */
    if (g.preview_reader) { AImageReader_delete(g.preview_reader); g.preview_reader = NULL; }
    free(g.pv_rgb); g.pv_rgb = NULL; g.pv_rgb_cap = 0;  /* the listener is gone with its reader */
    free(g.pv_yuv); g.pv_yuv = NULL; g.pv_yuv_cap = 0;
    free(g.pv_aid); g.pv_aid = NULL; g.pv_aid_cap = 0;
    free(g.pv_aid_tmp); g.pv_aid_tmp = NULL; g.pv_aid_tmp_cap = 0;
    free(g.pv_aid_src); g.pv_aid_src = NULL; g.pv_aid_src_cap = 0;
    pthread_mutex_lock(&g.lock);
    g_ld.have = 0; g_ld.gen++;                         /* the model is the camera's: loaded again at the next open */
    pthread_mutex_unlock(&g.lock);
    if (g.jpeg_reader) { AImageReader_delete(g.jpeg_reader); g.jpeg_reader = NULL; }
    if (g.raw_reader) { AImageReader_delete(g.raw_reader); g.raw_reader = NULL; }
    if (g.yuv_reader) { AImageReader_delete(g.yuv_reader); g.yuv_reader = NULL; }
    g.preview_window = g.jpeg_window = g.raw_window = g.yuv_window = NULL; /* died with readers */
    g.raw_w = g.raw_h = 0;
    if (g.chars) { ACameraMetadata_free(g.chars); g.chars = NULL; }
    if (g.manager) { ACameraManager_delete(g.manager); g.manager = NULL; }
}

/* ------------------------------------------------------------------------- */
/* Exported API                                                              */
/* ------------------------------------------------------------------------- */

/* Library version string, to check that the right .so is installed. */
IR_API const char *indraw_version(void)
{
    return "rawfish-ir " IR_VERSION;   /* the installed name; the code keeps indraw */
}

/* Lists the camera ids the device exposes, as a JSON array of strings. Mirrors
 * RAWfish/minicam: we no longer assume camera "0" exists on every phone. */
/* The inspection entry points (indraw_cameras, indraw_caps) share ONE
 * camera manager per process, created on first use and never deleted: the
 * probe calls them three times in a row (cameras, then caps per camera),
 * and on the Xperia XA2 (32-bit) creating a manager again after deleting
 * one corrupted the heap ('corrupted double-linked list' at exit, 0.47.51).
 * A single 'caps' call, create + delete once, was fine. The camera session
 * has its own manager (g.manager); this one is for inspection only and
 * dies with the process. */
static ACameraManager *inspect_manager(void)
{
    static ACameraManager *mgr;
    if (!mgr) mgr = ACameraManager_create();
    return mgr;
}

IR_API int indraw_cameras(char *out, size_t out_size)
{
    ACameraManager *mgr;                          /* service client               */
    ACameraIdList *list = NULL;                    /* the ids the HAL reports      */
    camera_status_t st;
    jw_t w;
    int i;

    if (!out || !out_size) return IR_EARG;
    mgr = inspect_manager();                      /* shared, kept (see it)        */
    if (!mgr) return fail(out, out_size, IR_ESETUP, "manager", "ACameraManager_create", 0);
    st = ACameraManager_getCameraIdList(mgr, &list); /* enumerate                 */
    if (st != ACAMERA_OK) {
        return fail(out, out_size, IR_ESETUP, "list", "getCameraIdList failed", st);
    }
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"cameras\":[");       /* open the report + array      */
    for (i = 0; i < list->numCameras; ++i) {       /* each id, JSON-escaped        */
        jw_add(&w, "%s", i ? "," : "");
        jw_str(&w, list->cameraIds[i]);
    }
    jw_add(&w, "]}");                              /* close                        */
    ACameraManager_deleteCameraIdList(list);       /* free the list                */
    return IR_OK;
}

/* Describes what camera `id` offers for our purposes (does NOT open it). */
/* Names for the standard Camera2 tags a photo app drives, so the probe's
 * key lists read as words; anything else is given as hex. */
static const char *tag_name(uint32_t tag)
{
    switch (tag) {
    case ACAMERA_CONTROL_AE_MODE: return "control.aeMode";
    case ACAMERA_CONTROL_AE_LOCK: return "control.aeLock";
    case ACAMERA_CONTROL_AE_REGIONS: return "control.aeRegions";
    case ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION: return "control.aeExposureCompensation";
    case ACAMERA_CONTROL_AE_TARGET_FPS_RANGE: return "control.aeTargetFpsRange";
    case ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER: return "control.aePrecaptureTrigger";
    case ACAMERA_CONTROL_AE_ANTIBANDING_MODE: return "control.aeAntibandingMode";
    case ACAMERA_CONTROL_AF_MODE: return "control.afMode";
    case ACAMERA_CONTROL_AF_REGIONS: return "control.afRegions";
    case ACAMERA_CONTROL_AF_TRIGGER: return "control.afTrigger";
    case ACAMERA_CONTROL_AWB_MODE: return "control.awbMode";
    case ACAMERA_CONTROL_AWB_LOCK: return "control.awbLock";
    case ACAMERA_CONTROL_AWB_REGIONS: return "control.awbRegions";
    case ACAMERA_CONTROL_MODE: return "control.mode";
    case ACAMERA_CONTROL_SCENE_MODE: return "control.sceneMode";
    case ACAMERA_CONTROL_EFFECT_MODE: return "control.effectMode";
    case ACAMERA_CONTROL_VIDEO_STABILIZATION_MODE: return "control.videoStabilizationMode";
    case ACAMERA_CONTROL_CAPTURE_INTENT: return "control.captureIntent";
    case ACAMERA_CONTROL_POST_RAW_SENSITIVITY_BOOST: return "control.postRawSensitivityBoost";
    case ACAMERA_CONTROL_ENABLE_ZSL: return "control.enableZsl";
    case ACAMERA_SENSOR_EXPOSURE_TIME: return "sensor.exposureTime";
    case ACAMERA_SENSOR_SENSITIVITY: return "sensor.sensitivity";
    case ACAMERA_SENSOR_FRAME_DURATION: return "sensor.frameDuration";
    case ACAMERA_SENSOR_TEST_PATTERN_MODE: return "sensor.testPatternMode";
    case ACAMERA_LENS_FOCUS_DISTANCE: return "lens.focusDistance";
    case ACAMERA_LENS_APERTURE: return "lens.aperture";
    case ACAMERA_LENS_OPTICAL_STABILIZATION_MODE: return "lens.opticalStabilizationMode";
    case ACAMERA_NOISE_REDUCTION_MODE: return "noiseReduction.mode";
    case ACAMERA_EDGE_MODE: return "edge.mode";
    case ACAMERA_HOT_PIXEL_MODE: return "hotPixel.mode";
    case ACAMERA_SHADING_MODE: return "shading.mode";
    case ACAMERA_STATISTICS_LENS_SHADING_MAP_MODE: return "statistics.lensShadingMapMode";
    case ACAMERA_STATISTICS_HOT_PIXEL_MAP_MODE: return "statistics.hotPixelMapMode";
    case ACAMERA_STATISTICS_FACE_DETECT_MODE: return "statistics.faceDetectMode";
    case ACAMERA_TONEMAP_MODE: return "tonemap.mode";
    case ACAMERA_TONEMAP_CURVE_RED: return "tonemap.curveRed";
    case ACAMERA_TONEMAP_CURVE_GREEN: return "tonemap.curveGreen";
    case ACAMERA_TONEMAP_CURVE_BLUE: return "tonemap.curveBlue";
    case ACAMERA_TONEMAP_GAMMA: return "tonemap.gamma";
    case ACAMERA_TONEMAP_PRESET_CURVE: return "tonemap.presetCurve";
    case ACAMERA_COLOR_CORRECTION_MODE: return "colorCorrection.mode";
    case ACAMERA_COLOR_CORRECTION_GAINS: return "colorCorrection.gains";
    case ACAMERA_COLOR_CORRECTION_TRANSFORM: return "colorCorrection.transform";
    case ACAMERA_COLOR_CORRECTION_ABERRATION_MODE: return "colorCorrection.aberrationMode";
    case ACAMERA_BLACK_LEVEL_LOCK: return "blackLevel.lock";
    case ACAMERA_FLASH_MODE: return "flash.mode";
    case ACAMERA_SCALER_CROP_REGION: return "scaler.cropRegion";
    case ACAMERA_JPEG_QUALITY: return "jpeg.quality";
    case ACAMERA_JPEG_ORIENTATION: return "jpeg.orientation";
    case ACAMERA_JPEG_THUMBNAIL_SIZE: return "jpeg.thumbnailSize";
    case ACAMERA_SENSOR_TIMESTAMP: return "sensor.timestamp";
    case ACAMERA_SENSOR_NEUTRAL_COLOR_POINT: return "sensor.neutralColorPoint";
    case ACAMERA_SENSOR_NOISE_PROFILE: return "sensor.noiseProfile";
    case ACAMERA_SENSOR_DYNAMIC_BLACK_LEVEL: return "sensor.dynamicBlackLevel";
    case ACAMERA_SENSOR_DYNAMIC_WHITE_LEVEL: return "sensor.dynamicWhiteLevel";
    case ACAMERA_SENSOR_ROLLING_SHUTTER_SKEW: return "sensor.rollingShutterSkew";
    case ACAMERA_STATISTICS_LENS_SHADING_MAP: return "statistics.lensShadingMap";
    case ACAMERA_STATISTICS_SCENE_FLICKER: return "statistics.sceneFlicker";
    case ACAMERA_CONTROL_AE_STATE: return "control.aeState";
    case ACAMERA_CONTROL_AF_STATE: return "control.afState";
    case ACAMERA_CONTROL_AWB_STATE: return "control.awbState";
    case ACAMERA_LENS_STATE: return "lens.state";
    case ACAMERA_LENS_FOCUS_RANGE: return "lens.focusRange";
    default: return NULL;
    }
}
static const char *capability_name(uint8_t c)
{
    static const char *const names[] = {
        "backward_compatible", "manual_sensor", "manual_post_processing", "raw",
        "private_reprocessing", "read_sensor_settings", "burst_capture", "yuv_reprocessing",
        "depth_output", "constrained_high_speed_video", "motion_tracking",
        "logical_multi_camera", "monochrome", "secure_image_data", "system_camera",
        "offline_processing" };
    return c < sizeof names / sizeof names[0] ? names[c] : "?";
}
/* An int32 tag list as JSON names (hex for the unnamed), only tags < 0x80000000. */
static void add_tag_list(jw_t *w, const ACameraMetadata *chars, uint32_t list_tag)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    int first = 1;
    if (ACameraMetadata_getConstEntry(chars, list_tag, &e) == ACAMERA_OK && e.type == ACAMERA_TYPE_INT32)
        for (i = 0; i < e.count; ++i) {
            uint32_t t = (uint32_t)e.data.i32[i];
            const char *n;
            if (t >= 0x80000000u) continue;
            n = tag_name(t);
            if (n) jw_add(w, "%s\"%s\"", first ? "" : ",", n);
            else jw_add(w, "%s\"0x%08x\"", first ? "" : ",", t);
            first = 0;
        }
}

IR_API int indraw_caps(const char *id, char *out, size_t out_size)
{
    ACameraManager *mgr;
    ACameraMetadata *chars = NULL;
    ACameraMetadata_const_entry e;
    camera_status_t st;
    jw_t w;
    uint32_t i;

    if (!id || !out || !out_size) return IR_EARG;
    mgr = inspect_manager();                                         /* shared, kept   */
    if (!mgr) return fail(out, out_size, IR_ESETUP, "manager", "ACameraManager_create", 0);
    st = ACameraManager_getCameraCharacteristics(mgr, id, &chars);   /* static info    */
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_EARG, "characteristics", "unknown camera id", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"camera_id\":");
    jw_str(&w, id);
    jw_add(&w, ",\"jpeg\":");
    add_sizes(&w, chars, AIMAGE_FORMAT_JPEG);                        /* photo sizes    */
    jw_add(&w, ",\"raw16\":");
    add_sizes(&w, chars, AIMAGE_FORMAT_RAW16);                       /* RAW sizes      */
    jw_add(&w, ",\"yuv\":");
    add_sizes(&w, chars, AIMAGE_FORMAT_YUV_420_888);                 /* preview sizes  */
    jw_add(&w, ",\"noise_modes\":[");                                   /* noise reduction */
    if (ACameraMetadata_getConstEntry(chars,
            ACAMERA_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE)
        for (i = 0; i < e.count; ++i)
            jw_add(&w, "%s\"%s\"", i ? "," : "", nr_name(e.data.u8[i]));
    jw_add(&w, "],\"edge_modes\":[");                               /* sharpening     */
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_EDGE_AVAILABLE_EDGE_MODES, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_BYTE)
        for (i = 0; i < e.count; ++i)
            jw_add(&w, "%s\"%s\"", i ? "," : "", edge_name(e.data.u8[i]));
    jw_add(&w, "],\"iso_range\":");                                  /* manual ISO     */
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_INT32 && e.count == 2)
        jw_add(&w, "[%d,%d]", e.data.i32[0], e.data.i32[1]);
    else
        jw_add(&w, "null");
    jw_add(&w, ",\"exposure_ns_range\":");                           /* manual speed   */
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_INT64 && e.count == 2)
        jw_add(&w, "[%lld,%lld]", (long long)e.data.i64[0], (long long)e.data.i64[1]);
    else
        jw_add(&w, "null");
    jw_add(&w, ",\"min_focus_diopters\":");                          /* manual focus   */
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_LENS_INFO_MINIMUM_FOCUS_DISTANCE, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_FLOAT && e.count)
        jw_add(&w, "%.3f", e.data.f[0]);
    else
        jw_add(&w, "null");
    /* How trustworthy LENS_FOCUS_DISTANCE is: calibrated (diopters are real
     * metres), approximate (roughly right), or uncalibrated (relative only). */
    jw_add(&w, ",\"focus_distance_calibration\":");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_LENS_INFO_FOCUS_DISTANCE_CALIBRATION, &e) ==
            ACAMERA_OK && e.count) {
        const char *c = e.data.u8[0] == ACAMERA_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_CALIBRATED ? "calibrated"
                      : e.data.u8[0] == ACAMERA_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_APPROXIMATE ? "approximate"
                      : e.data.u8[0] == ACAMERA_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_UNCALIBRATED ? "uncalibrated"
                      : "unknown";
        jw_str(&w, c);
    } else {
        jw_add(&w, "null");
    }
    jw_add(&w, ",\"af_modes\":[");                                  /* focus modes    */
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_CONTROL_AF_AVAILABLE_MODES, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_BYTE)
        for (i = 0; i < e.count; ++i)
            jw_add(&w, "%s{\"name\":\"%s\",\"value\":%u}", i ? "," : "",
                   af_mode_name(e.data.u8[i]), e.data.u8[i]);
    jw_add(&w, "]");
    /* Stream timing: shortest frame duration and JPEG/RAW stall, per size. */
    jw_add(&w, ",\"min_frame_ns\":{\"jpeg\":");
    add_durations(&w, chars, ACAMERA_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, AIMAGE_FORMAT_JPEG);
    jw_add(&w, ",\"raw16\":");
    add_durations(&w, chars, ACAMERA_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, AIMAGE_FORMAT_RAW16);
    jw_add(&w, ",\"yuv\":");
    add_durations(&w, chars, ACAMERA_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, AIMAGE_FORMAT_YUV_420_888);
    jw_add(&w, "},\"stall_ns\":{\"jpeg\":");
    add_durations(&w, chars, ACAMERA_SCALER_AVAILABLE_STALL_DURATIONS, AIMAGE_FORMAT_JPEG);
    jw_add(&w, ",\"raw16\":");
    add_durations(&w, chars, ACAMERA_SCALER_AVAILABLE_STALL_DURATIONS, AIMAGE_FORMAT_RAW16);
    jw_add(&w, "},\"max_frame_ns\":");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SENSOR_INFO_MAX_FRAME_DURATION, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_INT64 && e.count)
        jw_add(&w, "%lld", (long long)e.data.i64[0]);
    else
        jw_add(&w, "null");
    /* Vignetting: can the camera report a shading map, and is RAW pre-corrected? */
    jw_add(&w, ",\"shading_map_size\":");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_LENS_INFO_SHADING_MAP_SIZE, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_INT32 && e.count == 2)
        jw_add(&w, "[%d,%d]", e.data.i32[0], e.data.i32[1]);
    else
        jw_add(&w, "null");
    jw_add(&w, ",\"shading_map_reportable\":%s",
           u8_list_has(chars, ACAMERA_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES,
                       ACAMERA_STATISTICS_LENS_SHADING_MAP_MODE_ON) ? "true" : "false");
    jw_add(&w, ",\"raw_shading_applied\":");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_SENSOR_INFO_LENS_SHADING_APPLIED, &e) ==
            ACAMERA_OK && e.count)
        jw_add(&w, "%s", e.data.u8[0] ? "true" : "false");
    else
        jw_add(&w, "null");
    jw_add(&w, ",\"ae_fps_ranges\":[");                            /* [min,max] pairs */
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_INT32)
        for (i = 0; i + 1 < e.count; i += 2)
            jw_add(&w, "%s[%d,%d]", i ? "," : "", e.data.i32[i], e.data.i32[i + 1]);
    jw_add(&w, "],\"control_modes\":[");                            /* 0 OFF 1 AUTO ... */
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_CONTROL_AVAILABLE_MODES, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_BYTE)
        for (i = 0; i < e.count; ++i)
            jw_add(&w, "%s%u", i ? "," : "", e.data.u8[i]);
    /* What this HAL declares it can do and will take. The hardware level
     * (legacy / limited / full / 3) frames it; the capabilities say which
     * families of controls are honoured (manual_sensor: exposure, ISO, frame
     * duration; manual_post_processing: noise, edge, tonemap, colour; raw;
     * read_sensor_settings: the applied values come back); the request keys
     * are the standard controls a request may carry, the result keys what a
     * capture result reports. Named where a photo app drives them. */
    jw_add(&w, "],\"hardware_level\":");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_INFO_SUPPORTED_HARDWARE_LEVEL, &e) == ACAMERA_OK && e.count) {
        static const char *const lv[] = { "limited", "full", "legacy", "3", "external" };
        jw_add(&w, "\"%s\"", e.data.u8[0] < 5 ? lv[e.data.u8[0]] : "?");
    } else jw_add(&w, "null");
    jw_add(&w, ",\"capabilities\":[");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_REQUEST_AVAILABLE_CAPABILITIES, &e) == ACAMERA_OK && e.type == ACAMERA_TYPE_BYTE)
        for (i = 0; i < e.count; ++i) jw_add(&w, "%s\"%s\"", i ? "," : "", capability_name(e.data.u8[i]));
    jw_add(&w, "],\"request_keys\":[");
    add_tag_list(&w, chars, ACAMERA_REQUEST_AVAILABLE_REQUEST_KEYS);
    jw_add(&w, "],\"result_keys\":[");
    add_tag_list(&w, chars, ACAMERA_REQUEST_AVAILABLE_RESULT_KEYS);
    /* Vendor (chipset) request keys: tag ids >= 0x80000000, as hex. */
    jw_add(&w, "],\"vendor_request_keys\":[");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_REQUEST_AVAILABLE_REQUEST_KEYS, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_INT32) {
        int first = 1;
        for (i = 0; i < e.count; ++i)
            if ((uint32_t)e.data.i32[i] >= 0x80000000u) {
                jw_add(&w, "%s\"0x%08x\"", first ? "" : ",", (uint32_t)e.data.i32[i]);
                first = 0;
            }
    }
    jw_add(&w, "]");
    /* Keys the HAL wants at SESSION creation (Camera2 session parameters): a
     * key listed here is read when the session is configured, not per frame
     * -- changing it in a request may do nothing. */
    jw_add(&w, ",\"session_keys\":[");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_REQUEST_AVAILABLE_SESSION_KEYS, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_INT32)
        for (i = 0; i < e.count; ++i)
            jw_add(&w, "%s\"0x%08x\"", i ? "," : "", (uint32_t)e.data.i32[i]);
    jw_add(&w, "]");
    /* The VALUES of the vendor characteristics (tags >= 0x80000000, e.g.
     * MediaTek's "available3dnrmodes"): what a vendor request may take. Up to
     * 16 values each, in their own type. */
    jw_add(&w, ",\"vendor_chars\":{");
    {
        int32_t ntags = 0;
        const uint32_t *tags = NULL;
        int first = 1;
        if (ACameraMetadata_getAllTags(chars, &ntags, &tags) == ACAMERA_OK && tags)
            for (i = 0; i < (uint32_t)ntags; ++i) {
                ACameraMetadata_const_entry ve;
                uint32_t k, n;
                if (tags[i] < 0x80000000u || ACameraMetadata_getConstEntry(chars, tags[i], &ve) != ACAMERA_OK) continue;
                jw_add(&w, "%s\"0x%08x\":[", first ? "" : ",", tags[i]);
                first = 0;
                n = ve.count < 16 ? ve.count : 16;
                for (k = 0; k < n; ++k) {
                    const char *sep = k ? "," : "";
                    switch (ve.type) {
                    case ACAMERA_TYPE_BYTE:     jw_add(&w, "%s%u", sep, ve.data.u8[k]); break;
                    case ACAMERA_TYPE_INT32:    jw_add(&w, "%s%d", sep, ve.data.i32[k]); break;
                    case ACAMERA_TYPE_FLOAT:    jw_add(&w, "%s%g", sep, ve.data.f[k]); break;
                    case ACAMERA_TYPE_INT64:    jw_add(&w, "%s%lld", sep, (long long)ve.data.i64[k]); break;
                    case ACAMERA_TYPE_DOUBLE:   jw_add(&w, "%s%g", sep, ve.data.d[k]); break;
                    case ACAMERA_TYPE_RATIONAL: jw_add(&w, "%s\"%d/%d\"", sep, ve.data.r[k].numerator, ve.data.r[k].denominator); break;
                    default: break;
                    }
                }
                if (ve.count > 16) jw_add(&w, ",\"...%u\"", ve.count);
                jw_add(&w, "]");
            }
    }
    jw_add(&w, "}");
    jw_add(&w, ",\"raw_capability\":%s",
           u8_list_has(chars, ACAMERA_REQUEST_AVAILABLE_CAPABILITIES,
                       ACAMERA_REQUEST_AVAILABLE_CAPABILITIES_RAW) ? "true" : "false");
    /* Grouped controls, listed as {name,value} FOR INFORMATION ONLY. indraw
     * never drives these (it keeps every control atomic); they are reported so a
     * future UI knows what the device offers. What each scene/effect actually
     * does is vendor-defined, so we do not interpret it. */
    jw_add(&w, ",\"scene_modes\":[");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_CONTROL_AVAILABLE_SCENE_MODES, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_BYTE)
        for (i = 0; i < e.count; ++i)
            jw_add(&w, "%s{\"name\":\"%s\",\"value\":%u}", i ? "," : "",
                   scene_name(e.data.u8[i]), e.data.u8[i]);
    jw_add(&w, "],\"effects\":[");
    if (ACameraMetadata_getConstEntry(chars, ACAMERA_CONTROL_AVAILABLE_EFFECTS, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_BYTE)
        for (i = 0; i < e.count; ++i)
            jw_add(&w, "%s{\"name\":\"%s\",\"value\":%u}", i ? "," : "",
                   effect_name(e.data.u8[i]), e.data.u8[i]);
    jw_add(&w, "]");
    /* jw_finish closes the object with ,"truncated":true/false} using the
     * reserved tail, so the flag is present even if the body was cut off. */
    jw_finish(&w);
    ACameraMetadata_free(chars);                 /* the manager stays (inspect_manager) */
    return IR_OK;
}

/* Reads a u8 control from a request as created by its template (-1 if unset).
 * Kept so that "default" restores it: the still request is reused, so a
 * setting from one photo would otherwise stick to the next. */
static int template_u8(const ACaptureRequest *req, uint32_t tag)
{
    ACameraMetadata_const_entry e;
    if (ACaptureRequest_getConstEntry(req, tag, &e) != ACAMERA_OK || !e.count) return -1;
    return e.data.u8[0];
}

/* Reads the phone's make and model from Android properties into g.make/g.model,
 * with fallbacks, so the DNG and the noise profile identify the device the same
 * way on any phone (not hard-coded to the JP2). */
static void read_product_id(void)
{
    char v[92];                                   /* PROP_VALUE_MAX on bionic     */
    v[0] = '\0';
    if (__system_property_get("ro.product.manufacturer", v) > 0 && v[0])
        snprintf(g.make, sizeof g.make, "%s", v);
    else
        snprintf(g.make, sizeof g.make, "unknown");
    v[0] = '\0';
    if (__system_property_get("ro.product.model", v) > 0 && v[0])
        snprintf(g.model, sizeof g.model, "%s", v);
    else
        snprintf(g.model, sizeof g.model, "unknown");
}

/* Opens camera `id`, attaches a YUV preview stream (pw x ph), a JPEG stream
 * (jw x jh) and, if rw x rh is not 0 x 0, a RAW16 stream to one session,
 * starts the preview and waits for its first frame. */
IR_API int indraw_open(const char *id, int jw, int jh, int pw, int ph, int rw, int rh,
                   char *out, size_t out_size)
{
    ACameraDevice_StateCallbacks dev_cb = { NULL, on_disconnected, on_device_error };
    ACameraCaptureSession_stateCallbacks ses_cb = { NULL, on_session_noop,
                                                    on_session_noop, on_session_noop };
    AImageReader_ImageListener prev_l = { NULL, on_preview_image };
    AImageReader_ImageListener jpeg_l = { NULL, on_jpeg_image };
    AImageReader_ImageListener raw_l = { NULL, on_raw_image };
    AImageReader_ImageListener yuv_l = { NULL, on_yuv_image };
    ACaptureRequest *reqs[1];
    camera_status_t st;
    media_status_t ms;
    double t0, t_open, t_session, t_first = -1;
    struct timespec dl;
    uint8_t u8;
    ACameraMetadata_const_entry e;           /* for reading characteristics       */
    jw_t w;

#define SETUP_FAIL(stage, what, code) \
    do { int c_ = (int)(code); close_all(); return fail(out, out_size, IR_ESETUP, stage, what, c_); } while (0)

    /* -1 x -1 = let the engine pick: the largest JPEG / RAW16 size, and for
     * the preview the largest YUV size no wider than 1280 (so any camera,
     * front included, opens without the UI knowing its size list). */
    if (!id || !out || !out_size || (jw <= 0 && jw != -1 && jw != -3) || (jh <= 0 && jh != -1 && jh != -3) ||
        (pw <= 0 && pw != -1) || (ph <= 0 && ph != -1) ||
        (rw < -1) || (rh < -1) || (rw == 0) != (rh == 0)) return IR_EARG;
    if (g.device) return fail(out, out_size, IR_ESTATE, "open", "already open", 0);
    sync_init();
    pthread_mutex_lock(&g.lock);                  /* reset callback-written state  */
    g.preview_frames = 0;
    g.device_error = 0;
    g.lens_settle = -1;                          /* no wait for a distance made yet (lens_note): at 0, the
                                                    first photo of a session said "NOT SETTLED" (25 Nov 2026) */
    pthread_mutex_unlock(&g.lock);

    t0 = now_ms();
    g.manager = ACameraManager_create();
    if (!g.manager) SETUP_FAIL("manager", "ACameraManager_create", 0);
    st = ACameraManager_getCameraCharacteristics(g.manager, id, &g.chars);
    if (st != ACAMERA_OK) {
        close_all();
        return fail(out, out_size, IR_EARG, "characteristics", "unknown camera id", st);
    }
    if (jw == -3 && !default_jpeg_size(g.chars, &jw, &jh)) jw = jh = -1;   /* none fits the rule: the largest */
    if (jw == -1 && !largest_output_size(g.chars, AIMAGE_FORMAT_JPEG, 0, &jw, &jh)) {
        close_all();
        return fail(out, out_size, IR_EARG, "check", "no jpeg size listed", 0);
    }
    /* The device profile's limits (indraw_set_stream_limits): a JPEG no
     * larger than jpeg_max (a larger one asked becomes the largest within),
     * no RAW stream when raw_stream is off. Nothing changes without them. */
    if (g.lim_jw > 0 && (jw > g.lim_jw || jh > g.lim_jh)) {
        if (!largest_output_size_within(g.chars, AIMAGE_FORMAT_JPEG, g.lim_jw, g.lim_jh, &jw, &jh)) {
            close_all();
            return fail(out, out_size, IR_EARG, "check", "no jpeg size within jpeg_max", 0);
        }
    }
    if (g.lim_raw_off) rw = rh = 0;
    if (pw == -1 && !preview_output_size(g.chars, AIMAGE_FORMAT_YUV_420_888, 1280, jw, jh, &pw, &ph)) {
        close_all();
        return fail(out, out_size, IR_EARG, "check", "no preview size listed", 0);
    }
    if (rw == -1 && !largest_output_size(g.chars, AIMAGE_FORMAT_RAW16, 0, &rw, &rh))
        rw = rh = 0;                                /* no RAW on this camera: skip   */
    if (g.lim_exclusive && g.yuv_w != 0) {        /* JPEG or RAW alone in a session: no third stream */
        g.yuv_w = g.yuv_h = 0;
    }
    /* "fps_max" (device profile): the AE frame-rate range every request and
     * the session ask, the listed one whose maximum is the highest at most
     * fps_max (then the lowest minimum: the longest automatic exposures). On
     * the Xperia 10 III the templates ask 15-120 fps, and the AE range is a
     * session key there: the HAL then runs the sensor in a binned 2016x1136
     * mode and a RAW16 4032x3016 holds only that small image in its first
     * rows (23 Nov 2026); the JPEG, upscaled from it, is soft and dull. At
     * 15-30 the sensor runs its full 4032x3016 mode. */
    g.cap_fps[0] = g.cap_fps[1] = -1;
    if (g.fps_max > 0) {
        ACameraMetadata_const_entry fe;
        uint32_t k;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, &fe) == ACAMERA_OK
                && fe.type == ACAMERA_TYPE_INT32)
            for (k = 0; k + 1 < fe.count; k += 2) {
                int32_t lo = fe.data.i32[k], hi = fe.data.i32[k + 1];
                if (hi > g.fps_max || lo <= 0) continue;
                if (g.cap_fps[1] < 0 || hi > g.cap_fps[1] || (hi == g.cap_fps[1] && lo < g.cap_fps[0])) {
                    g.cap_fps[0] = lo; g.cap_fps[1] = hi;
                }
            }
    }
    if (g.yuv_w == -1 && !largest_output_size(g.chars, AIMAGE_FORMAT_YUV_420_888, 0, &g.yuv_w, &g.yuv_h))
        g.yuv_w = g.yuv_h = 0;
    g.yuv_down = 1;
    /* -3: "as the JPEG" (-2) plus the largest-stream rule below. The
     * interface always asks for it. */
    if (g.yuv_w == -3) { g.yuv_w = g.yuv_h = -2; g.yuv_from_largest = 1; }
    if (g.yuv_w == -2) {
        /* "As the JPEG": the photo's size, but through the LARGEST listed YUV
         * size that is a whole multiple of it, averaged down on copy. A
         * mid-size YUV stream (4096x3072 on the JP2) makes the HAL's
         * viewfinder lag by a second (a "video" path, it seems), the full
         * sensor size does not; and the averaging is a free 2x2 binning. */
        int k, bw = 0, bh = 0, bk = 0, lw = 0, lh = 0, ak = 0;
        for (k = 4; k >= 2; --k)
            if (has_output_size(g.chars, AIMAGE_FORMAT_YUV_420_888, jw * k, jh * k)) { bw = jw * k; bh = jh * k; bk = k; break; }
        /* No exact multiple, and the rule asked for (yuv=jpeg+largest): the
         * largest stream the camera lists, if it can be averaged down to about
         * the size asked (yuvsize.h: halved or quartered within 2 %, the
         * Resolution menu's own rule). The selfie
         * camera of the JP2 (photo 3264x2448, largest stream 6560x4928) used
         * to get a 3264x2448 stream here, and its viewfinder lagged. The
         * photo is then the stream's size over k (3280x2464), not exactly the
         * size asked. A camera whose largest stream is the photo's own size
         * (camera 2: 4096x3072) gets no factor and keeps the next branch. */
        if (g.yuv_from_largest && !bk && largest_output_size(g.chars, AIMAGE_FORMAT_YUV_420_888, 0, &lw, &lh)) ak = yuv_binned_k(jw, jh, lw, lh);
        if (bk) { g.yuv_w = bw; g.yuv_h = bh; g.yuv_down = bk; }
        else if (ak) { g.yuv_w = lw; g.yuv_h = lh; g.yuv_down = ak; }
        else if (has_output_size(g.chars, AIMAGE_FORMAT_YUV_420_888, jw, jh)) { g.yuv_w = jw; g.yuv_h = jh; }
        else if (!largest_output_size_within(g.chars, AIMAGE_FORMAT_YUV_420_888, jw, jh, &g.yuv_w, &g.yuv_h)) {
            close_all();
            return fail(out, out_size, IR_EARG, "check", "no yuv size within the jpeg size", 0);
        }
    }
    if (g.yuv_w > 0 && !has_output_size(g.chars, AIMAGE_FORMAT_YUV_420_888, g.yuv_w, g.yuv_h)) {
        close_all();
        return fail(out, out_size, IR_EARG, "check", "yuv size not listed", 0);
    }
    /* Reject unsupported sizes BEFORE touching the camera. */
    if (!has_output_size(g.chars, AIMAGE_FORMAT_JPEG, jw, jh)) {
        close_all();
        return fail(out, out_size, IR_EARG, "check", "jpeg size not listed", 0);
    }
    if (!has_output_size(g.chars, AIMAGE_FORMAT_YUV_420_888, pw, ph)) {
        close_all();
        return fail(out, out_size, IR_EARG, "check", "preview size not listed", 0);
    }
    if (rw && !has_output_size(g.chars, AIMAGE_FORMAT_RAW16, rw, rh)) {
        close_all();
        return fail(out, out_size, IR_EARG, "check", "raw16 size not listed", 0);
    }
    /* The lens shading map is a per-frame result; it is only produced if asked
     * for and if the camera lists STATISTICS_LENS_SHADING_MAP_MODE_ON. */
    g.shading_map = u8_list_has(g.chars, ACAMERA_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES,
                                ACAMERA_STATISTICS_LENS_SHADING_MAP_MODE_ON);
    g.af_continuous = u8_list_has(g.chars, ACAMERA_CONTROL_AF_AVAILABLE_MODES,
                                  ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE);
    /* Physical max focus diopters (= 1 / min focus distance), the clamp for the
     * calibration table so we never ask the lens past its closest distance. */
    g.max_diopters = 0.0f;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_MINIMUM_FOCUS_DISTANCE, &e) ==
            ACAMERA_OK && e.type == ACAMERA_TYPE_FLOAT && e.count)
        g.max_diopters = e.data.f[0];
    setup_colour_temperature();              /* the camera->XYZ matrix, for the WB temperature */
    g.sensor_orientation = 0;                /* JPEG_ORIENTATION uses this (JP2: 90) */
    g.device_rot = 0;
    g.wb_fixed = 0; g.wb_offset_on = 0; g.wb_shift = 0; g.wb_tint = 0; g.wbpick_pending = 0; g.wb_base_frozen = 0; g.ae_region_on = 0; g.ae_whole_on = 0;
    g.last_scan_wait_ms = -1; g.af_scan_wait_ms = 1000;   /* the app sends rawfish-ir.conf's value at each start */
    g.awb_auto_results = 0;
    scene_ev_seen(NAN);
    g_hdr_no_burst = 0;
    g.awb_here = 0; g.awb_hold = 0; g.photo_dim = 1; g.photo_white_ok = 0;
    g.vw_n = 0;
    g.af_tapped = 0; g.af_zoom_on = 0; g.scene_mode = 0;   /* a new session starts with no scene */
    if (!g.shade_balance && !g.shade_strength) { g.shade_balance = 50; g.shade_strength = 100; g.shade_max_gain = 5; }
    g.lens_front = 0;
    g.ts_realtime = ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE, &e) == ACAMERA_OK && e.count &&
                    e.data.u8[0] == ACAMERA_SENSOR_INFO_TIMESTAMP_SOURCE_REALTIME;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_FACING, &e) == ACAMERA_OK && e.count)
        g.lens_front = e.data.u8[0] == ACAMERA_LENS_FACING_FRONT;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_ORIENTATION, &e) ==
            ACAMERA_OK && e.count)
        g.sensor_orientation = e.data.i32[0];

    /* Image readers: 4 preview buffers (drained at once), 2 JPEG buffers. */
    /* The viewfinder's buffers: 6 by default (zero copy holds the one shown
     * and the one on its way while the camera fills others), 4 to 10 from
     * RAWFISH_VF_BUFFERS (rawfish-ir.conf viewfinderFramesInMemory, passed by the app);
     * refused, 4 as before. */
    g.vf_buffers = 6;
    if (getenv("RAWFISH_VF_BUFFERS")) {
        int nb = atoi(getenv("RAWFISH_VF_BUFFERS"));
        if (nb >= 4 && nb <= 10) g.vf_buffers = nb;
    }
    ms = AImageReader_new(pw, ph, AIMAGE_FORMAT_YUV_420_888, g.vf_buffers, &g.preview_reader);
    if (ms != AMEDIA_OK && g.vf_buffers != 4) {
        g.vf_buffers = 4;
        ms = AImageReader_new(pw, ph, AIMAGE_FORMAT_YUV_420_888, 4, &g.preview_reader);
    }
    if (ms != AMEDIA_OK) SETUP_FAIL("preview_reader", "AImageReader_new", ms);
    AImageReader_setImageListener(g.preview_reader, &prev_l);  /* drain + count     */
    ms = AImageReader_getWindow(g.preview_reader, &g.preview_window); /* its surface */
    if (ms != AMEDIA_OK) SETUP_FAIL("preview_window", "AImageReader_getWindow", ms);
    /* The JPEG stream is optional (indraw_set_jpeg_stream): a driver that dies
     * with JPEG and RAW in one session gets RAW + preview alone. */
    if (!g.lim_no_jpeg) {
        ms = AImageReader_new(jw, jh, AIMAGE_FORMAT_JPEG, 2, &g.jpeg_reader);
        if (ms != AMEDIA_OK) SETUP_FAIL("jpeg_reader", "AImageReader_new", ms);
        AImageReader_setImageListener(g.jpeg_reader, &jpeg_l);     /* hand to indraw_jpeg   */
        ms = AImageReader_getWindow(g.jpeg_reader, &g.jpeg_window);
        if (ms != AMEDIA_OK) SETUP_FAIL("jpeg_window", "AImageReader_getWindow", ms);
    }
    if (rw) {                                                  /* optional RAW16    */
        ms = AImageReader_new(rw, rh, AIMAGE_FORMAT_RAW16, 2, &g.raw_reader);
        if (ms != AMEDIA_OK) SETUP_FAIL("raw_reader", "AImageReader_new", ms);
        AImageReader_setImageListener(g.raw_reader, &raw_l);   /* hand to indraw_raw    */
        ms = AImageReader_getWindow(g.raw_reader, &g.raw_window);
        if (ms != AMEDIA_OK) SETUP_FAIL("raw_window", "AImageReader_getWindow", ms);
    }
    if (g.yuv_w > 0) {                                         /* optional full YUV */
        ms = AImageReader_new(g.yuv_w, g.yuv_h, AIMAGE_FORMAT_YUV_420_888, 5, &g.yuv_reader);
        if (ms != AMEDIA_OK) SETUP_FAIL("yuv_reader", "AImageReader_new", ms);
        AImageReader_setImageListener(g.yuv_reader, &yuv_l);   /* hand to indraw_yuv    */
        ms = AImageReader_getWindow(g.yuv_reader, &g.yuv_window);
        if (ms != AMEDIA_OK) SETUP_FAIL("yuv_window", "AImageReader_getWindow", ms);
    }

    /* Open the device (needs the binder thread pool: see the Sailfish side). */
    st = ACameraManager_openCamera(g.manager, id, &dev_cb, &g.device);
    if (st != ACAMERA_OK) SETUP_FAIL("open_camera", "ACameraManager_openCamera", st);
    t_open = now_ms();

    /* Session with all outputs. Configured once; every photo reuses it. */
    st = ACaptureSessionOutputContainer_create(&g.outputs);
    if (st != ACAMERA_OK) SETUP_FAIL("container", "ACaptureSessionOutputContainer_create", st);
    st = ACaptureSessionOutput_create(g.preview_window, &g.preview_output);
    if (st != ACAMERA_OK) SETUP_FAIL("preview_output", "ACaptureSessionOutput_create", st);
    ACaptureSessionOutputContainer_add(g.outputs, g.preview_output);
    if (g.jpeg_window) {
        st = ACaptureSessionOutput_create(g.jpeg_window, &g.jpeg_output);
        if (st != ACAMERA_OK) SETUP_FAIL("jpeg_output", "ACaptureSessionOutput_create", st);
        ACaptureSessionOutputContainer_add(g.outputs, g.jpeg_output);
    }
    if (rw) {
        st = ACaptureSessionOutput_create(g.raw_window, &g.raw_output);
        if (st != ACAMERA_OK) SETUP_FAIL("raw_output", "ACaptureSessionOutput_create", st);
        ACaptureSessionOutputContainer_add(g.outputs, g.raw_output);
    }
    if (g.yuv_w > 0) {
        st = ACaptureSessionOutput_create(g.yuv_window, &g.yuv_output);
        if (st != ACAMERA_OK) SETUP_FAIL("yuv_output", "ACaptureSessionOutput_create", st);
        ACaptureSessionOutputContainer_add(g.outputs, g.yuv_output);
    }
    /* This is where the HAL accepts or refuses the combination of streams.
     * With session parameters from the device profile, the API 28 variant,
     * looked up at run time (an Android 8.1 base has it not). */
    g.session_params_used = 0;
    if (g.n_session_req > 0 || g.cap_fps[0] > 0) {   /* the profile's keys, or its AE range (a session key) */
        typedef camera_status_t (*create_sp_fn)(ACameraDevice *, const ACaptureSessionOutputContainer *,
                                                const ACaptureRequest *, const ACameraCaptureSession_stateCallbacks *,
                                                ACameraCaptureSession **);
        create_sp_fn create_sp = (create_sp_fn)dlsym(RTLD_DEFAULT, "ACameraDevice_createCaptureSessionWithSessionParameters");
        if (create_sp) {
            ACaptureRequest *sp = NULL;
            if (ACameraDevice_createCaptureRequest(g.device, TEMPLATE_PREVIEW, &sp) == ACAMERA_OK && sp) {
                int n = apply_session_request(sp);
                if (g.cap_fps[0] > 0) { apply_fps_cap(sp); ++n; }
                st = create_sp(g.device, g.outputs, sp, &ses_cb, &g.session);
                ACaptureRequest_free(sp);
                if (st != ACAMERA_OK) SETUP_FAIL("session", "createCaptureSessionWithSessionParameters", st);
                g.session_params_used = n > 0 ? 1 : 0;
            } else SETUP_FAIL("session", "session parameters request", 0);
        } else {
            g.session_params_used = -1;
            st = ACameraDevice_createCaptureSession(g.device, g.outputs, &ses_cb, &g.session);
            if (st != ACAMERA_OK) SETUP_FAIL("session", "ACameraDevice_createCaptureSession", st);
        }
    } else {
        st = ACameraDevice_createCaptureSession(g.device, g.outputs, &ses_cb, &g.session);
        if (st != ACAMERA_OK) SETUP_FAIL("session", "ACameraDevice_createCaptureSession", st);
    }
    t_session = now_ms();

    /* Targets say which outputs a request fills. */
    st = ACameraOutputTarget_create(g.preview_window, &g.preview_target);
    if (st != ACAMERA_OK) SETUP_FAIL("preview_target", "ACameraOutputTarget_create", st);
    if (g.jpeg_window) {
        st = ACameraOutputTarget_create(g.jpeg_window, &g.jpeg_target);
        if (st != ACAMERA_OK) SETUP_FAIL("jpeg_target", "ACameraOutputTarget_create", st);
    }
    if (rw) {
        st = ACameraOutputTarget_create(g.raw_window, &g.raw_target);
        if (st != ACAMERA_OK) SETUP_FAIL("raw_target", "ACameraOutputTarget_create", st);
    }
    if (g.yuv_w > 0) {
        st = ACameraOutputTarget_create(g.yuv_window, &g.yuv_target);
        if (st != ACAMERA_OK) SETUP_FAIL("yuv_target", "ACameraOutputTarget_create", st);
    }

    /* Preview request: preview stream only, full auto. */
    st = ACameraDevice_createCaptureRequest(g.device, TEMPLATE_PREVIEW, &g.preview_request);
    if (st != ACAMERA_OK) SETUP_FAIL("preview_request", "createCaptureRequest", st);
    apply_fps_cap(g.preview_request);
    ACaptureRequest_addTarget(g.preview_request, g.preview_target);
    {   /* The template's own metering and focus zones, as the HAL meters
         * before any point is set: what removing a point must give back. A
         * zone absent from the template is "no specific zone", which Camera2
         * writes as a zone of weight 0. */
        ACameraMetadata_const_entry te;
        memset(g.tpl_ae_regions, 0, sizeof g.tpl_ae_regions);
        memset(g.tpl_af_regions, 0, sizeof g.tpl_af_regions);
        if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_CONTROL_AE_REGIONS, &te) == ACAMERA_OK && te.count >= 5)
            memcpy(g.tpl_ae_regions, te.data.i32, sizeof g.tpl_ae_regions);
        if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_CONTROL_AF_REGIONS, &te) == ACAMERA_OK && te.count >= 5)
            memcpy(g.tpl_af_regions, te.data.i32, sizeof g.tpl_af_regions);
    }

    /* Still request: JPEG + preview, so the viewfinder keeps flowing during a photo. */
    st = ACameraDevice_createCaptureRequest(g.device, g.still_template_preview ? TEMPLATE_PREVIEW : TEMPLATE_STILL_CAPTURE, &g.still_request);
    if (st != ACAMERA_OK) SETUP_FAIL("still_request", "createCaptureRequest", st);
    apply_fps_cap(g.still_request);              /* before tpl_fps is read: the variants restore the cap */
    if (g.jpeg_target) ACaptureRequest_addTarget(g.still_request, g.jpeg_target);
    ACaptureRequest_addTarget(g.still_request, g.preview_target);
    g.tpl_nr = template_u8(g.still_request, ACAMERA_NOISE_REDUCTION_MODE);
    g.tpl_edge = template_u8(g.still_request, ACAMERA_EDGE_MODE);
    g.pv_nr = -1;                            /* preview processing untouched so far   */
    g.pv_edge = -1;
    pthread_mutex_lock(&g.out_lock);         /* the descriptors live under out_lock */
    g.stream_fd = -1;                        /* not streaming unless indraw_stream_* */
    g.event_fd = -1;                         /* no controller unless indraw_set_event_fd */
    pthread_mutex_unlock(&g.out_lock);
    g.tpl_control = template_u8(g.still_request, ACAMERA_CONTROL_MODE);
    {
        ACameraMetadata_const_entry fe;
        uint32_t k;
        g.tpl_fps[0] = g.tpl_fps[1] = -1;
        if (ACaptureRequest_getConstEntry(g.still_request, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, &fe) ==
                ACAMERA_OK && fe.count == 2) {
            g.tpl_fps[0] = fe.data.i32[0];
            g.tpl_fps[1] = fe.data.i32[1];
        }
        /* Lowest range: smallest minimum, then smallest maximum. */
        g.low_fps[0] = g.low_fps[1] = -1;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, &fe) ==
                ACAMERA_OK && fe.type == ACAMERA_TYPE_INT32)
            for (k = 0; k + 1 < fe.count; k += 2)
                if (g.low_fps[0] < 0 || fe.data.i32[k] < g.low_fps[0] ||
                    (fe.data.i32[k] == g.low_fps[0] && fe.data.i32[k + 1] < g.low_fps[1])) {
                    g.low_fps[0] = fe.data.i32[k];
                    g.low_fps[1] = fe.data.i32[k + 1];
                }
        /* The range the long exposures switch to (variant IR_V_FPS_LOW) must
         * not reach past the device profile's "fps_max" either, or it would
         * bring the binned sensor mode back for those photos. In practice the
         * lowest range is well under it (the Xperia 10 III: 15-15); this only
         * guards a HAL that lists nothing lower than its fast ranges. */
        if (g.cap_fps[1] > 0 && g.low_fps[1] > g.cap_fps[1]) {
            g.low_fps[0] = g.cap_fps[0];
            g.low_fps[1] = g.cap_fps[1];
        }
    }

    /* RAW request: RAW16 + preview. Noise/edge modes do not touch RAW data. */
    if (rw) {
        st = ACameraDevice_createCaptureRequest(g.device, g.still_template_preview ? TEMPLATE_PREVIEW : TEMPLATE_STILL_CAPTURE, &g.raw_request);
        if (st != ACAMERA_OK) SETUP_FAIL("raw_request", "createCaptureRequest", st);
        apply_fps_cap(g.raw_request);
        ACaptureRequest_addTarget(g.raw_request, g.raw_target);
        ACaptureRequest_addTarget(g.raw_request, g.preview_target);
        if (g.shading_map) {                     /* ask for the vignetting gains   */
            u8 = ACAMERA_STATISTICS_LENS_SHADING_MAP_MODE_ON;
            ACaptureRequest_setEntry_u8(g.raw_request, ACAMERA_STATISTICS_LENS_SHADING_MAP_MODE, 1, &u8);
        }
        /* Meter request: RAW16 + preview on the PREVIEW template, so a measure
         * frame is exposed exactly like the viewfinder (same AE / manual pair,
         * same AF), and reflects what the photo will be. */
        st = ACameraDevice_createCaptureRequest(g.device, TEMPLATE_PREVIEW, &g.meter_request);
        if (st != ACAMERA_OK) SETUP_FAIL("meter_request", "createCaptureRequest", st);
        apply_fps_cap(g.meter_request);
        ACaptureRequest_addTarget(g.meter_request, g.raw_target);
        ACaptureRequest_addTarget(g.meter_request, g.preview_target);
    }

    /* YUV request: the full-resolution YUV frame + preview, from the still
     * template, with the HAL's noise reduction and sharpening off. */
    if (g.yuv_w > 0) {
        st = ACameraDevice_createCaptureRequest(g.device, TEMPLATE_STILL_CAPTURE, &g.yuv_request);
        if (st != ACAMERA_OK) SETUP_FAIL("yuv_request", "createCaptureRequest", st);
        apply_fps_cap(g.yuv_request);
        ACaptureRequest_addTarget(g.yuv_request, g.yuv_target);
        ACaptureRequest_addTarget(g.yuv_request, g.preview_target);
        if (u8_list_has(g.chars, ACAMERA_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, ACAMERA_NOISE_REDUCTION_MODE_OFF)) {
            u8 = ACAMERA_NOISE_REDUCTION_MODE_OFF;
            ACaptureRequest_setEntry_u8(g.yuv_request, ACAMERA_NOISE_REDUCTION_MODE, 1, &u8);
        }
        if (u8_list_has(g.chars, ACAMERA_EDGE_AVAILABLE_EDGE_MODES, ACAMERA_EDGE_MODE_OFF)) {
            u8 = ACAMERA_EDGE_MODE_OFF;
            ACaptureRequest_setEntry_u8(g.yuv_request, ACAMERA_EDGE_MODE, 1, &u8);
        }
        {
            int bk;
            for (bk = 0; bk < YUV_BURST_MAX; ++bk) {
                st = ACameraDevice_createCaptureRequest(g.device, TEMPLATE_STILL_CAPTURE, &g.yuv_burst_req[bk]);
                if (st != ACAMERA_OK) SETUP_FAIL("yuv_burst_request", "createCaptureRequest", st);
                apply_fps_cap(g.yuv_burst_req[bk]);
                ACaptureRequest_addTarget(g.yuv_burst_req[bk], g.yuv_target);
                if (u8_list_has(g.chars, ACAMERA_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, ACAMERA_NOISE_REDUCTION_MODE_OFF)) {
                    u8 = ACAMERA_NOISE_REDUCTION_MODE_OFF;
                    ACaptureRequest_setEntry_u8(g.yuv_burst_req[bk], ACAMERA_NOISE_REDUCTION_MODE, 1, &u8);
                }
                if (u8_list_has(g.chars, ACAMERA_EDGE_AVAILABLE_EDGE_MODES, ACAMERA_EDGE_MODE_OFF)) {
                    u8 = ACAMERA_EDGE_MODE_OFF;
                    ACaptureRequest_setEntry_u8(g.yuv_burst_req[bk], ACAMERA_EDGE_MODE, 1, &u8);
                }
            }
        }
    }

    /* Trigger request: like the preview, sent once to start/cancel AF and AE. */
    st = ACameraDevice_createCaptureRequest(g.device, TEMPLATE_PREVIEW, &g.trigger_request);
    if (st != ACAMERA_OK) SETUP_FAIL("trigger_request", "createCaptureRequest", st);
    apply_fps_cap(g.trigger_request);
    ACaptureRequest_addTarget(g.trigger_request, g.preview_target);

    /* Same AF mode on both requests, so a photo does not restart focusing. */
    if (g.af_continuous) {
        u8 = ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE;
        ACaptureRequest_setEntry_u8(g.preview_request, ACAMERA_CONTROL_AF_MODE, 1, &u8);
        ACaptureRequest_setEntry_u8(g.still_request, ACAMERA_CONTROL_AF_MODE, 1, &u8);
        ACaptureRequest_setEntry_u8(g.trigger_request, ACAMERA_CONTROL_AF_MODE, 1, &u8);
        if (g.raw_request)
            ACaptureRequest_setEntry_u8(g.raw_request, ACAMERA_CONTROL_AF_MODE, 1, &u8);
        if (g.meter_request)
            ACaptureRequest_setEntry_u8(g.meter_request, ACAMERA_CONTROL_AF_MODE, 1, &u8);
    }

    /* Neutralise the GROUPED controls on every request, so they can never
     * silently override the atomic ones (noise, edge, exposure...). A scene or
     * an effect would reconfigure several things at once behind our back; we
     * keep CONTROL_MODE = AUTO (so auto-exposure still works) but with no scene
     * and no effect. This is what makes every capture report exactly what was
     * applied. Scenes/effects are listed by caps for a future UI, never driven
     * here. */
    {
        ACaptureRequest *reqs4[5];
        int r, nr4 = 0;
        reqs4[nr4++] = g.preview_request;
        reqs4[nr4++] = g.still_request;
        reqs4[nr4++] = g.trigger_request;
        if (g.raw_request) reqs4[nr4++] = g.raw_request;
        if (g.meter_request) reqs4[nr4++] = g.meter_request;
        for (r = 0; r < nr4; ++r) {
            u8 = ACAMERA_CONTROL_MODE_AUTO;       /* not USE_SCENE_MODE, not OFF  */
            ACaptureRequest_setEntry_u8(reqs4[r], ACAMERA_CONTROL_MODE, 1, &u8);
            u8 = ACAMERA_CONTROL_SCENE_MODE_DISABLED;
            ACaptureRequest_setEntry_u8(reqs4[r], ACAMERA_CONTROL_SCENE_MODE, 1, &u8);
            u8 = ACAMERA_CONTROL_EFFECT_MODE_OFF;
            ACaptureRequest_setEntry_u8(reqs4[r], ACAMERA_CONTROL_EFFECT_MODE, 1, &u8);
        }
    }

    /* Start the viewfinder. */
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK) SETUP_FAIL("repeating", "setRepeatingRequest", st);

    /* Live exposure starts automatic; the meter thread exists but is off until
     * the UI asks for it (indraw_meter). */
    g.pv_exposure_ns = 0; g.pv_iso = 0; g.ev_steps = 0; g.ae_results = 0;
    g.ae_sent_ae = g.ae_sent_af = -2;
    g.meter_on = 0; g.meter_stop = 0; g.meter_inflight = 0; g.capture_busy = 0;
    g.meter_interval_ms = 200;
    if (g.meter_request && !g.meter_thread_up) {
        if (pthread_create(&g.meter_thread, NULL, meter_main, NULL) == 0) g.meter_thread_up = 1;
    }

    /* Wait (max 3 s) for the first preview frame: proves the pipeline runs. */
    dl = deadline_in(3000);
    pthread_mutex_lock(&g.lock);
    while (g.preview_frames == 0 && !g.device_error)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    if (g.preview_frames > 0) t_first = now_ms();
    pthread_mutex_unlock(&g.lock);
    if (t_first < 0) SETUP_FAIL("first_frame", g.device_error ? "device error" : "no preview frame",
                                g.device_error);

    snprintf(g.camera_id, sizeof g.camera_id, "%s", id);   /* remember for reports */
    read_product_id();                                     /* phone make/model     */
    g.jpeg_w = jw;
    g.preview_w = pw;
    g.preview_h = ph;
    {   /* What is shown before the controller says (or without one): the
         * band, the part of the sensor the viewfinder's shape shows
         * (viewfield.h); the whole sensor with the sensor's own shape. */
        vf_rect_t b = view_band(pw, ph);
        pthread_mutex_lock(&g.lock);
        g.view_win[0] = b.x; g.view_win[1] = b.y; g.view_win[2] = b.w; g.view_win[3] = b.h;
        g.have_view_win = !(b.x <= 0.0001 && b.y <= 0.0001 && b.w >= 0.9999 && b.h >= 0.9999);
        pthread_mutex_unlock(&g.lock);
    }
    g.jpeg_h = jh;
    g.raw_w = rw;
    g.raw_h = rh;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"camera_id\":");
    jw_str(&w, id);
    jw_add(&w, ",\"jpeg_size\":[%d,%d],\"preview_size\":[%d,%d],"
               "\"raw16_size\":[%d,%d],\"yuv_size\":[%d,%d],\"yuv_down\":%d,\"shading_map\":%s,"
               "\"af_continuous\":%s,\"template\":{\"noise\":\"%s\",\"edge\":\"%s\"},"
               "\"session_params\":\"%s\",\"limits\":{\"raw_stream\":%s,\"jpeg_max\":\"%dx%d\",\"jpeg_stream\":%s,\"exclusive\":%s,\"fps\":[%d,%d]},"
               "\"ms\":{\"open\":%.1f,\"session\":%.1f,\"first_frame\":%.1f}}",
           jw, jh, pw, ph, rw, rh, g.yuv_w > 0 ? g.yuv_w : 0, g.yuv_h > 0 ? g.yuv_h : 0, g.yuv_down > 0 ? g.yuv_down : 1, g.shading_map ? "true" : "false",
           g.af_continuous ? "true" : "false",
           g.tpl_nr >= 0 ? nr_name(g.tpl_nr) : "none", g.tpl_edge >= 0 ? edge_name(g.tpl_edge) : "none",
           g.session_params_used < 0 ? "unsupported" : g.session_params_used ? "applied" : "none",
           g.lim_raw_off ? "false" : "true", g.lim_jw, g.lim_jh, g.lim_no_jpeg ? "false" : "true", g.lim_exclusive ? "true" : "false",
           g.cap_fps[0] > 0 ? g.cap_fps[0] : 0, g.cap_fps[1] > 0 ? g.cap_fps[1] : 0,
           t_open - t0, t_session - t0, t_first - t0);
    return IR_OK;
#undef SETUP_FAIL
}

/* Sets or restores the variant controls of a reusable still request. */
static void set_variant(ACaptureRequest *req, int variant)
{
    uint8_t u8;
    if ((variant & IR_V_FPS_LOW) && g.low_fps[0] > 0)
        ACaptureRequest_setEntry_i32(req, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, g.low_fps);
    else if (g.tpl_fps[0] >= 0)
        ACaptureRequest_setEntry_i32(req, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, 2, g.tpl_fps);
    if (variant & IR_V_CONTROL_OFF) {
        u8 = ACAMERA_CONTROL_MODE_OFF;
        ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_MODE, 1, &u8);
    } else if (g.scene_mode > 0) {
        /* A scene is on: the capture must stay in USE_SCENE_MODE, or the HAL
         * takes the photo without the scene (the preview had it, the photo
         * never did: the HDR scene changed nothing, 0.47.67). */
        u8 = ACAMERA_CONTROL_MODE_USE_SCENE_MODE;
        ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_MODE, 1, &u8);
    } else if (g.tpl_control >= 0) {
        u8 = (uint8_t)g.tpl_control;
        ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_MODE, 1, &u8);
    }
}

/* Stops / restarts the repeating preview around a capture (IR_V_PAUSE). */
static void preview_pause(void)
{
    ACameraCaptureSession_stopRepeating(g.session);
}
static void preview_resume(void)
{
    ACaptureRequest *reqs[1] = { g.preview_request };
    preview_repeat(reqs);
}

/* Appends the variant flags as JSON. */
static void add_variant(jw_t *w, int variant)
{
    jw_add(w, "\"variant\":{\"preview\":\"%s\",\"fps\":\"%s\",\"control\":\"%s\"}",
           variant & IR_V_PAUSE ? "pause" : "run", variant & IR_V_FPS_LOW ? "low" : "default",
           variant & IR_V_CONTROL_OFF ? "off" : "default");
}

/* Sets the exposure controls of a reusable still request, every time, so a
 * manual setting never sticks to the next photo.
 *   exposure_ns > 0 : manual. AE off, exposure and ISO as given (ISO 0 ->
 *                     lowest), frame duration stretched to fit the exposure.
 *   exposure_ns = 0 : automatic (AE on); the sensor entries are ignored. */
/* Applies a focus mode (and, for IR_FOCUS_MANUAL, a distance in diopters) to a
 * reusable request, atomically: focus is set here and nowhere else, so it never
 * mixes with exposure. IR_FOCUS_KEEP leaves whatever the request already has
 * (the session opens every request on continuous AF, so "keep" means auto).
 * Returns 1 if a single-shot AF scan should be triggered (AUTO/MACRO), else 0. */
/* Translates a REAL focus diopter (what the user means: 1/metres, 0 = infinity)
 * into the diopter to send the HAL, using the calibration table if present.
 * Linear interpolation in diopters (optics is linear there); extrapolation
 * beyond the ends keeps the end segments' slope; the result is clamped to
 * [0, max_diopters] so we never ask the lens past its physical range. With no
 * table, returns the input unchanged (the uncalibrated 1:1 mapping). */
static float focus_translate(float real_d)
{
    int n = g.focus_cal_n, i;
    float out;
    if (n <= 0) return real_d;                    /* no table: 1:1                */
    if (n == 1) {                                  /* one point: the 1:1 mapping   */
        out = real_d + (g.focus_cal_hal[0] - g.focus_cal_real[0]);   /* shifted to it */
        if (out < 0.0f) out = 0.0f;
        if (g.max_diopters > 0.0f && out > g.max_diopters) out = g.max_diopters;
        return out;
    }
    /* Find the segment [i, i+1] whose real_d brackets the request; clamp index
     * to the ends so we extrapolate along the first/last segment. */
    i = 0;
    while (i < n - 2 && real_d > g.focus_cal_real[i + 1]) ++i;
    {
        float r0 = g.focus_cal_real[i], r1 = g.focus_cal_real[i + 1];
        float h0 = g.focus_cal_hal[i], h1 = g.focus_cal_hal[i + 1];
        float t = (r1 > r0) ? (real_d - r0) / (r1 - r0) : 0.0f; /* may be <0 or >1 */
        out = h0 + t * (h1 - h0);                 /* interpolate / extrapolate    */
    }
    if (out < 0.0f) out = 0.0f;                    /* never past infinity          */
    if (g.max_diopters > 0.0f && out > g.max_diopters) out = g.max_diopters; /* nor min dist */
    return out;
}

/* The inverse: the lens value the HAL reports -> the REAL diopters it means
 * (what the user would call the distance), along the same segments as
 * focus_translate (interpolating, extrapolating at the ends); with no table,
 * unchanged. Used to tell the UI the distance the autofocus found, so manual
 * focus can continue from there. Never negative (infinity at most). */
static float focus_untranslate(float hal_d)
{
    int n = g.focus_cal_n, i;
    float out;
    if (n <= 0) return hal_d;
    if (n == 1) out = hal_d - (g.focus_cal_hal[0] - g.focus_cal_real[0]);
    else {
        /* Segments are ordered by real diopters; the HAL values along them are
         * monotonic for a sane lens, so the same walk finds the segment. */
        int rising = g.focus_cal_hal[n - 1] >= g.focus_cal_hal[0];
        i = 0;
        while (i < n - 2 && (rising ? hal_d > g.focus_cal_hal[i + 1] : hal_d < g.focus_cal_hal[i + 1])) ++i;
        {
            float r0 = g.focus_cal_real[i], r1 = g.focus_cal_real[i + 1];
            float h0 = g.focus_cal_hal[i], h1 = g.focus_cal_hal[i + 1];
            float t = (h1 != h0) ? (hal_d - h0) / (h1 - h0) : 0.0f;
            out = r0 + t * (r1 - r0);
        }
    }
    return out < 0.0f ? 0.0f : out;
}

/* Copies the preview's focus (AF mode, and the lens distance when AF is off)
 * onto another request, so a capture or a meter frame asks the HAL for the
 * SAME focus as the preview. The still, raw and meter requests were created
 * at setup with the setup's AF mode (CONTINUOUS_PICTURE where available)
 * and never followed the preview afterwards: a capture that "keeps" the
 * focus (no focus= -- the 'once' mode after a tap, a locked focus) still
 * asked for continuous AF, and the XA2's HAL started a scan at the capture,
 * undoing the lock; its meter frames did the same in RAW (0.47.50/51). */
static void copy_preview_focus(ACaptureRequest *req)
{
    ACameraMetadata_const_entry e;
    if (!req || !g.preview_request || req == g.preview_request) return;
    if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_CONTROL_AF_MODE, &e) == ACAMERA_OK && e.count)
        ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_AF_MODE, 1, e.data.u8);
    if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK && e.count)
        ACaptureRequest_setEntry_float(req, ACAMERA_LENS_FOCUS_DISTANCE, 1, e.data.f);
}

/* The focus of one request (IR_FOCUS_*): an AF mode, or the AF off and a
 * lens distance -- MANUAL through the calibration table, RAW as the HAL's
 * own value, HOLD where the lens is now -- or KEEP, the preview's. Returns
 * 1 when the mode needs one scan triggered by the caller (AUTO, MACRO). */
static int set_focus(ACaptureRequest *req, int mode, float diopters)
{
    uint8_t af;
    switch (mode) {
    case IR_FOCUS_AUTO:             af = ACAMERA_CONTROL_AF_MODE_AUTO; break;
    case IR_FOCUS_CONTINUOUS:       af = ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE; break;
    case IR_FOCUS_CONTINUOUS_VIDEO: af = ACAMERA_CONTROL_AF_MODE_CONTINUOUS_VIDEO; break;
    case IR_FOCUS_MACRO:            af = ACAMERA_CONTROL_AF_MODE_MACRO; break;
    case IR_FOCUS_EDOF:             af = ACAMERA_CONTROL_AF_MODE_EDOF; break;
    case IR_FOCUS_MANUAL:
    case IR_FOCUS_RAW:
        af = ACAMERA_CONTROL_AF_MODE_OFF;        /* no AF; set the lens directly  */
        ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_AF_MODE, 1, &af);
        if (diopters < 0) diopters = 0;          /* 0 = infinity                  */
        {
            /* MANUAL: the user's real distance, through the focus calibration.
             * RAW: the HAL's own value as given (the assistant walks these). */
            float hal_d = mode == IR_FOCUS_RAW ? diopters : focus_translate(diopters);
            ACaptureRequest_setEntry_float(req, ACAMERA_LENS_FOCUS_DISTANCE, 1, &hal_d);
        }
        return 0;
    case IR_FOCUS_HOLD:
        /* A locked focus is a LENS POSITION, not an autofocus state: AF off
         * and the position the HAL reported in its last result (its own units,
         * no calibration involved). Then no later change of the request --
         * exposure, white balance, a scene -- can move the lens. Used after a
         * tap's scan has locked, and to freeze the lens for a stack. */
        af = ACAMERA_CONTROL_AF_MODE_OFF;
        ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_AF_MODE, 1, &af);
        {
            float lens;
            pthread_mutex_lock(&g.lock);
            lens = g.live_focus;
            pthread_mutex_unlock(&g.lock);
            if (lens >= 0 && lens == lens)                     /* known, finite        */
                ACaptureRequest_setEntry_float(req, ACAMERA_LENS_FOCUS_DISTANCE, 1, &lens);
        }
        return 0;
    default:                                     /* IR_FOCUS_KEEP: as the preview */
        copy_preview_focus(req);                 /* (nothing when req IS the preview) */
        return 0;
    }
    ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_AF_MODE, 1, &af);
    /* AUTO and MACRO are single-shot: the caller triggers one scan. */
    return mode == IR_FOCUS_AUTO || mode == IR_FOCUS_MACRO;
}

/* Flash on one capture request. With automatic exposure the AE mode carries
 * it (set_exposure above): the HAL meters with a pre-flash and fires when it
 * judges it dark ("auto") or always ("on"). With a MANUAL pair (the user's,
 * or the app holding a pair from a tapped spot) there is no AE to judge:
 * "on" fires a single flash with the shot (FLASH_MODE_SINGLE), "auto" does
 * NOT fire -- an automatic flash needs the camera's own metering. The request
 * is set back after the shot (flash_disarm), so a repeating preview never
 * flashes. Torch is a preview state (indraw_flash). */
static void flash_arm(ACaptureRequest *req, int manual)
{
    uint8_t fm = (manual && g.flash_mode == 2) ? ACAMERA_FLASH_MODE_SINGLE
               : g.flash_mode == 3 ? ACAMERA_FLASH_MODE_TORCH : ACAMERA_FLASH_MODE_OFF;
    if (req) ACaptureRequest_setEntry_u8(req, ACAMERA_FLASH_MODE, 1, &fm);
}
/* After the shot: the request back to no flash (or the torch, if on). */
static void flash_disarm(ACaptureRequest *req)
{
    uint8_t fm = g.flash_mode == 3 ? ACAMERA_FLASH_MODE_TORCH : ACAMERA_FLASH_MODE_OFF;
    if (req) ACaptureRequest_setEntry_u8(req, ACAMERA_FLASH_MODE, 1, &fm);
}

/* The exposure of one request: exposure_ns <= 0 is automatic (the AE, its
 * flash mode, the lock of a reference point, the EV wheel); else a manual
 * pair, checked against the sensor's ranges as raised by the device
 * profile, with a frame duration never shorter than the exposure. Writes
 * the error to out and returns it when the pair is refused. */
static int set_exposure(ACaptureRequest *req, int64_t exposure_ns, int iso,
                        char *out, size_t out_size)
{
    ACameraMetadata_const_entry e;
    int64_t min_exp = 0, max_exp = 0, max_frame = 0, frame;
    int32_t min_iso = 0, max_iso = 0, iso32;
    uint8_t ae;
    if (exposure_ns <= 0) {                              /* back to automatic       */
        int32_t ev = g.ev_steps;                         /* the UI's EV wheel        */
        /* Automatic exposure tells the HAL about the flash: it then pre-flashes
         * during the precapture and fires on the photo (auto: when dark). */
        ae = g.flash_mode == 1 ? ACAMERA_CONTROL_AE_MODE_ON_AUTO_FLASH
           : g.flash_mode == 2 ? ACAMERA_CONTROL_AE_MODE_ON_ALWAYS_FLASH
           : ACAMERA_CONTROL_AE_MODE_ON;
        {   /* the automatic exposure as held by a reference point, or free */
            uint8_t lk = g.ae_lock ? ACAMERA_CONTROL_AE_LOCK_ON : ACAMERA_CONTROL_AE_LOCK_OFF;
            ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_AE_LOCK, 1, &lk);
        }
        ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_AE_MODE, 1, &ae);
        ACaptureRequest_setEntry_i32(req, ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION, 1, &ev);
        return IR_OK;
    }
    /* Check the request against what the sensor declares. */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) ==
            ACAMERA_OK && e.count == 2) { min_exp = e.data.i64[0]; max_exp = e.data.i64[1]; }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) ==
            ACAMERA_OK && e.count == 2) { min_iso = e.data.i32[0]; max_iso = e.data.i32[1]; }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_MAX_FRAME_DURATION, &e) ==
            ACAMERA_OK && e.count) max_frame = e.data.i64[0];
    if (!max_exp || !max_iso)
        return fail(out, out_size, IR_EARG, "check", "manual exposure not supported", 0);
    /* observed_exposure_max_ns in the device profile: a camera found to take
     * a longer exposure than it declares (the JP2's 18 mm declares 0.1 s). */
    if (g.override_exp_max_ns > max_exp) max_exp = g.override_exp_max_ns;
    if (exposure_ns < min_exp || exposure_ns > max_exp)
        return fail(out, out_size, IR_EARG, "check", "exposure outside sensor range", 0);
    if (iso <= 0) iso = min_iso;                         /* default: cleanest ISO   */
    /* A HAL may declare less than it does: its own AE was seen at ISO 15537
     * on a camera that declares 2400 (JP2, 18 mm). observed_iso_max in the
     * device profile raises the ceiling a manual request may ask for. */
    if (g.override_iso_max > max_iso) max_iso = g.override_iso_max;
    if (iso < min_iso || iso > max_iso)
        return fail(out, out_size, IR_EARG, "check", "iso outside sensor range", iso);
    /* A frame cannot be shorter than its exposure; the stream minimum is 1/30 s
     * by default, but some HALs accept shorter/longer -- override it per device
     * with min_frame_ns in override-hal.json. */
    {
        int64_t floor = g.override_min_frame_ns > 0 ? g.override_min_frame_ns : 33333333;
        frame = exposure_ns > floor ? exposure_ns : floor;
    }
    /* The declared longest frame, unless the profile vouches for a longer
     * exposure: a frame shorter than its exposure would cut it. And never
     * below the exposure itself: Camera2 promises MAX_FRAME_DURATION >= the
     * longest exposure, but a HAL that declares less would have got a frame
     * shorter than the exposure asked (review, 14 Nov 2026). The frame then
     * stays the exposure's; the photo's "applied" frame_ns says what the HAL
     * made of it. */
    if (max_frame && frame > max_frame && !(g.override_exp_max_ns >= exposure_ns))
        frame = max_frame > exposure_ns ? max_frame : exposure_ns;
    ae = ACAMERA_CONTROL_AE_MODE_OFF;
    iso32 = iso;
    ACaptureRequest_setEntry_u8(req, ACAMERA_CONTROL_AE_MODE, 1, &ae);
    ACaptureRequest_setEntry_i64(req, ACAMERA_SENSOR_EXPOSURE_TIME, 1, &exposure_ns);
    ACaptureRequest_setEntry_i32(req, ACAMERA_SENSOR_SENSITIVITY, 1, &iso32);
    ACaptureRequest_setEntry_i64(req, ACAMERA_SENSOR_FRAME_DURATION, 1, &frame);
    return IR_OK;
}

/* Sends the trigger request once with the given AF / AE trigger values. */
static int send_trigger(uint8_t af, uint8_t ae)
{
    ACaptureRequest *reqs[1] = { g.trigger_request };
    char dummy[256];
    /* The trigger request goes to the HAL as a frame of its own between the
     * preview's: it must carry the PREVIEW's focus and exposure. It was built
     * once at setup (AF continuous, no lens distance = infinity, AE on) and
     * never followed the preview: with the focus manual or held and the
     * exposure manual, the cancel sent after every photo told the HAL, for
     * one frame, "continuous AF, lens at infinity, auto exposure" -- the XA2's
     * lens left for the distance and came back, and the photo, a few frames
     * ahead in the pipeline, was sometimes taken while it travelled (0.47.56). */
    copy_preview_focus(g.trigger_request);
    set_exposure(g.trigger_request, g.pv_exposure_ns, g.pv_iso, dummy, sizeof dummy);
    /* ... and the PREVIEW's crop (0.3.8). The trigger request kept the
     * photo's crop (the zoom window): in the loupe, where the preview is cut
     * much smaller, the frame that starts a focus search showed the whole
     * field -- a visible jump at every touch -- and the HAL got the order to
     * search on a frame framed unlike all the others around it. Camera 0
     * focused anyway (11 of 11, 14 Nov); camera 2 did not even move its
     * lens in the loupe (0 of 5, its lens where it was before). Copied from
     * the preview request itself, so it is whatever the preview uses now
     * (zoom, loupe, a gesture keeping the zoom window). */
    {
        ACameraMetadata_const_entry ce;
        if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_SCALER_CROP_REGION, &ce) == ACAMERA_OK && ce.count == 4)
            ACaptureRequest_setEntry_i32(g.trigger_request, ACAMERA_SCALER_CROP_REGION, 4, ce.data.i32);
    }
    ACaptureRequest_setEntry_u8(g.trigger_request, ACAMERA_CONTROL_AF_TRIGGER, 1, &af);
    ACaptureRequest_setEntry_u8(g.trigger_request, ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER, 1, &ae);
    if (af == ACAMERA_CONTROL_AF_TRIGGER_START || ae == ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_START)
        g.trigger_pending = 1;                      /* af_release has something to cancel */
    return ACameraCaptureSession_capture(g.session, &g_preview_cbs, 1, reqs, NULL);
}

/* Cancels any AF scan / AE precapture we started, so the preview is never left
 * with a locked focus or exposure. Safe to call even if nothing was triggered
 * (an AF_TRIGGER_CANCEL on an idle request is harmless). Called on EVERY exit
 * path of a capture that may have triggered one, not just success. */
static void af_release(int focus_mode)
{
    /* Cancel only what was started: an AF scan or an AE precapture sent with
     * send_trigger (START). Without one there is nothing to release, and an
     * extra frame between the preview's is only a risk (0.47.56). */
    (void)focus_mode;
    if (!g.trigger_pending) return;
    send_trigger(ACAMERA_CONTROL_AF_TRIGGER_CANCEL, ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
    g.trigger_pending = 0;
}

/* What run_3a() ended with, for the report. */
typedef struct {
    const char *result;   /* "ready", "timeout", "skipped"   */
    int ae, af;           /* last AE / AF states seen         */
} a3_report_t;

/* AF is done when locked (sharp or not); AE when it stopped searching. */
static int af_done(int s)
{
    return s == ACAMERA_CONTROL_AF_STATE_FOCUSED_LOCKED ||
           s == ACAMERA_CONTROL_AF_STATE_NOT_FOCUSED_LOCKED;
}
static int ae_done(int s)
{
    return s == ACAMERA_CONTROL_AE_STATE_CONVERGED ||
           s == ACAMERA_CONTROL_AE_STATE_FLASH_REQUIRED ||
           s == ACAMERA_CONTROL_AE_STATE_LOCKED;
}

/* Starts an AF scan (if continuous AF exists) and an AE precapture, then waits
 * until both settle on a frame AFTER the trigger, or `timeout_ms` elapses.
 * A timeout is not an error: the photo is taken anyway and the report says so. */
static int run_3a(int timeout_ms, a3_report_t *rep)
{
    struct timespec dl;
    int st, ok = 0;
    pthread_mutex_lock(&g.lock);
    g.trigger_seen = 0;                         /* wait for OUR trigger's frame  */
    g.live_results = 0;
    pthread_mutex_unlock(&g.lock);
    st = send_trigger(g.af_continuous ? ACAMERA_CONTROL_AF_TRIGGER_START
                                      : ACAMERA_CONTROL_AF_TRIGGER_IDLE,
                      ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_START);
    if (st != ACAMERA_OK) return st;
    dl = deadline_in(timeout_ms);
    pthread_mutex_lock(&g.lock);
    for (;;) {
        /* live_results > 1: ignore the trigger frame itself (stale states). */
        ok = g.live_results > 1 && ae_done(g.live_ae) &&
             (!g.af_continuous || af_done(g.live_af));
        if (ok || g.device_error) break;
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    }
    rep->result = ok ? "ready" : "timeout";
    rep->ae = g.live_ae;
    rep->af = g.live_af;
    pthread_mutex_unlock(&g.lock);
    return ACAMERA_OK;
}

/* Applies a focus mode to the running PREVIEW request and restarts it, so the
 * lens physically moves and the viewfinder reflects it -- the capture requests
 * alone are too brief to move the lens (this is why a one-shot manual distance
 * on the still request did nothing). For a manual mode it then waits (up to
 * FOCUS_SETTLE_MAX_MS, 2 s) for the lens to stop moving near the requested
 * distance. Mirrors how RAWfish drives focus on the repeating request. Returns 1 if an AF scan should
 * be triggered (AUTO/MACRO), else 0. */
static int set_preview_focus_opt(int mode, float diopters, int wait);
static int set_preview_focus(int mode, float diopters) { return set_preview_focus_opt(mode, diopters, 1); }
/* The lens is settled within this of its target (HAL units; see the wait
 * below), and "still" when two results in a row differ by less than this. */
#define FOCUS_SETTLE_TOL 0.05f
#define FOCUS_STILL_TOL 0.005f
/* The longest wait for a manual distance before a photo: 2 s since 0.3.11-553
 * (1.2 s before; the user's choice, 26 Nov 2026 -- a lens already in place
 * costs nothing, one still on its way gets the time to arrive). */
#define FOCUS_SETTLE_MAX_MS 2000

/* Waits until the lens is settled at `target` (HAL units), at most
 * FOCUS_SETTLE_MAX_MS: the HAL says it is stationary, it reports the same
 * position as on the result before (a lens pausing on its way does not
 * pass), and that position is within FOCUS_SETTLE_TOL of the target. Notes
 * the outcome for the log's "lens" line (lens_note): lens_target,
 * lens_settle (1 settled, 0 not when the time ran out), lens_wait_ms. Not
 * under g.lock (it takes it). */
static void lens_wait_settled(float target)
{
    double t0 = now_ms();
    struct timespec dl = deadline_in(FOCUS_SETTLE_MAX_MS);
    pthread_mutex_lock(&g.lock);
    g.lens_target = target;
    g.lens_settle = 0;
    for (;;) {
        int still = g.live_lens_state == ACAMERA_LENS_STATE_STATIONARY &&
                    fabsf(g.live_focus - g.prev_live_focus) < FOCUS_STILL_TOL;
        if (still && fabsf(g.live_focus - target) < FOCUS_SETTLE_TOL) { g.lens_settle = 1; break; }
        if (g.device_error) break;
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    }
    g.lens_wait_ms = (int)(now_ms() - t0 + 0.5);
    pthread_mutex_unlock(&g.lock);
}
/* wait = 0: a manual distance is set and the call returns at once (the
 * controller's volume-key stepping sends one every few tens of ms; waiting
 * for the lens on each made the steps pile up and run on after the key
 * was released). The lens still moves; the next result tells where it is. */
static int set_preview_focus_opt(int mode, float diopters, int wait)
{
    ACaptureRequest *reqs[1] = { g.preview_request };
    int want_af_scan = set_focus(g.preview_request, mode, diopters); /* on the PREVIEW */
    if (mode == IR_FOCUS_KEEP) return 0;           /* leave the preview as it is   */
    /* The RAW meter's request (a frame every 200 ms when the meter is on)
     * must carry the SAME focus as the preview, as it does for the exposure:
     * it kept the setup's CONTINUOUS_PICTURE, so with the focus manual or
     * 'once' every meter frame told the HAL "continuous AF" between preview
     * frames saying "AF off" -- the XA2's HAL restarted a scan each time and
     * the lens hunted without end in RAW (0.47.50). A HOLD becomes the
     * preview's current lens value, as set_focus did for the preview. */
    copy_preview_focus(g.meter_request);
    /* Restart the repeating request so the new focus takes effect now. */
    preview_repeat(reqs);
    if ((mode != IR_FOCUS_MANUAL && mode != IR_FOCUS_RAW) || !wait) return want_af_scan; /* AF modes settle via 3A; HOLD is already there */
    /* Manual distance: wait for the lens to reach the (translated) target and
     * stop moving, at most FOCUS_SETTLE_MAX_MS (lens_wait_settled). The
     * position is the HAL's (its own units), so it is compared with the
     * calibrated value, not the user's diopters.
     *
     * Settled = the HAL says the lens is stationary, it reports the same
     * position as on the result before (a lens pausing on its way does not
     * pass), and that position is within FOCUS_SETTLE_TOL of the target.
     * Until patch 0542 the margin was 0.5 HAL units: on the JP2 that is from
     * infinity (2.0) to about 1.8 m (2.5), or 0.8 to 1.5 m around 1 m (its
     * calibration table), so a lens stopping short could pass at close range.
     * 0.05 is about 0.03 to 0.06 real dioptre, well inside the depth of field
     * at f/1.8. A lens already in place passes at once (the same results).
     * Not settled when the wait runs out: the photo is taken all the same, as
     * before, and the log's "lens" line says so with the distance left. */
    lens_wait_settled(mode == IR_FOCUS_RAW ? (diopters < 0 ? 0 : diopters) : focus_translate(diopters < 0 ? 0 : diopters));
    return 0;
}

/* A continuous autofocus caught searching (PASSIVE_SCAN): waits for the
 * search to end, at most af_scan_wait_ms (rawfish-ir.conf focusWaitMaxMs).
 * Returns how long it waited, or -1 when no search was running. Not under
 * g.lock (it takes it). */
static int af_search_wait(void)
{
    double t0 = now_ms();
    int scanning;
    pthread_mutex_lock(&g.lock);
    scanning = g.live_af == ACAMERA_CONTROL_AF_STATE_PASSIVE_SCAN;
    if (scanning) {
        struct timespec sdl = deadline_in(g.af_scan_wait_ms);
        while (g.live_af == ACAMERA_CONTROL_AF_STATE_PASSIVE_SCAN && !g.device_error)
            if (pthread_cond_timedwait(&g.cond, &g.lock, &sdl) == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&g.lock);
    return scanning ? (int)(now_ms() - t0 + 0.5) : -1;
}

/* Before a burst (the camera's JPEG burst, our merged JPG, a stack;
 * 0.3.11, patch 0553). These take the viewfinder's focus as it is
 * (copy_preview_focus: no focus of their own), and until now started at
 * once: a burst right after a distance was set ran while the lens was still
 * on its way (Xperia 10 III, 26 Nov 2026: a bracket x7 0.16 s after the
 * camera's start, "moved 5.032 during the photo"). The same two waits as a
 * single photo's (prepare_capture):
 *  - the viewfinder's focus manual (AF off, a distance or a held lens):
 *    until the lens is settled at that distance, at most
 *    FOCUS_SETTLE_MAX_MS (a lens in place passes at once);
 *  - a continuous AF caught searching: until the search ends, at most
 *    focusWaitMaxMs (that wait is said in the log, the distance's in the
 *    "lens before" line).
 * Not under g.lock. */
static void burst_focus_wait(void)
{
    ACameraMetadata_const_entry e;
    int af_off = 0, have_d = 0, waited;
    float d = 0.0f;
    pthread_mutex_lock(&g.lock);
    g.lens_settle = -1;                          /* no wait for a distance yet (lens_note) */
    pthread_mutex_unlock(&g.lock);
    if (!g.preview_request) return;
    if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_CONTROL_AF_MODE, &e) == ACAMERA_OK && e.count)
        af_off = e.data.u8[0] == ACAMERA_CONTROL_AF_MODE_OFF;
    if (af_off && ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK &&
        e.count && isfinite(e.data.f[0])) { d = e.data.f[0]; have_d = 1; }
    if (af_off) {
        if (have_d) lens_wait_settled(d);
        return;
    }
    if (!g.af_continuous || g.af_scan_wait_ms <= 0) return;
    waited = af_search_wait();
    if (waited >= 0) {
        char line[120];
        snprintf(line, sizeof line, "lensdiag search: the burst waited %d ms for the continuous focus's search to end\n", waited);
        emit_event(line);
    }
}

/* ---- the focus during a long exposure, and the lens in the log ----------- */
/* A long exposure with the continuous autofocus running: the HAL's AF works
 * on the viewfinder's frames, which go on during the photo, and may move the
 * lens in the middle of the exposure or as the viewfinder comes back at its
 * end (seen on the JP2, 24 Nov 2026: a 30 s RAW taken in continuous AF). So
 * from FOCUS_FREEZE_NS up, the focus is held where the lens
 * is at the release, on the viewfinder and on the photo (AF off at that
 * lens position, the HOLD rule of set_focus), and the continuous AF comes
 * back after the photo (focus_thaw). A burst (the camera's JPEG burst, our
 * merged JPG) and a stack are held the same way whatever their exposure
 * (bursts since patch 0567): their frames are one series, at one focus.
 * A manual distance, a locked focus or a
 * tap's single scan are not continuous: nothing to hold, nothing changes. */
#define FOCUS_FREEZE_NS 250000000LL               /* 1/4 s and longer */
static int focus_freeze_wanted(int64_t exposure_ns)
{
    return exposure_ns >= FOCUS_FREEZE_NS;
}
/* Holds the focus where the lens is, if the viewfinder is in a continuous
 * AF mode (otherwise nothing). Not under g.lock (set_focus takes it). */
static void focus_freeze(void)
{
    ACaptureRequest *reqs[1] = { g.preview_request };
    ACameraMetadata_const_entry e;
    uint8_t mode;
    if (g.focus_frozen || !g.session || !g.preview_request) return;
    if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_CONTROL_AF_MODE, &e) != ACAMERA_OK || !e.count) return;
    mode = e.data.u8[0];
    if (mode != ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE && mode != ACAMERA_CONTROL_AF_MODE_CONTINUOUS_VIDEO) return;
    g.frozen_af_mode = mode;
    g.focus_frozen = 1;
    set_focus(g.preview_request, IR_FOCUS_HOLD, 0);     /* AF off, the lens where it is */
    copy_preview_focus(g.meter_request);               /* the RAW meter's frames too */
    preview_repeat(reqs);
}
/* Puts the viewfinder's continuous AF back after a held focus (idempotent:
 * nothing when focus_freeze held nothing). */
static void focus_thaw(void)
{
    ACaptureRequest *reqs[1] = { g.preview_request };
    if (!g.focus_frozen) return;
    g.focus_frozen = 0;
    if (!g.session || !g.preview_request) return;
    ACaptureRequest_setEntry_u8(g.preview_request, ACAMERA_CONTROL_AF_MODE, 1, &g.frozen_af_mode);
    copy_preview_focus(g.meter_request);
    preview_repeat(reqs);
}
/* One "lens" line in the log (the "lensdiag" event, which the controller
 * writes to the log only): where the lens is and whether it moves, just
 * before a photo is submitted ("before", with how the wait for a manual
 * distance ended and whether the focus is held) and when its image is in
 * ("after", with how far the lens went meanwhile). The position is the
 * HAL's (its units) and, through the calibration, a distance in metres.
 * Not under g.lock (it takes it; emit_event must not be called under it). */
static float lens_before_at = -1.0f;
static void lens_note(const char *when)
{
    char line[256], m[24];
    float at, real;
    int state, settle, wait_ms;
    float target;
    pthread_mutex_lock(&g.lock);
    at = g.live_focus; state = g.live_lens_state;
    settle = g.lens_settle; wait_ms = g.lens_wait_ms; target = g.lens_target;
    pthread_mutex_unlock(&g.lock);
    real = focus_untranslate(at);
    if (real > 0.001f) snprintf(m, sizeof m, "%.2f m", 1.0f / real);
    else snprintf(m, sizeof m, "infinity");
    if (!strcmp(when, "before")) {
        lens_before_at = at;
        if (settle == 1)
            snprintf(line, sizeof line, "lensdiag before: at %.3f (%s), %s; settled in %d ms, %.3f from the target; focus %s\n",
                     at, m, state == ACAMERA_LENS_STATE_STATIONARY ? "stationary" : state == 1 ? "MOVING" : "state unknown",
                     wait_ms, fabsf(at - target), g.focus_frozen ? "held" : "as set");
        else if (settle == 0)
            snprintf(line, sizeof line, "lensdiag before: at %.3f (%s), %s; NOT SETTLED after %d ms, %.3f from the target %.3f; focus %s\n",
                     at, m, state == ACAMERA_LENS_STATE_STATIONARY ? "stationary" : state == 1 ? "MOVING" : "state unknown",
                     wait_ms, fabsf(at - target), target, g.focus_frozen ? "held" : "as set");
        else
            snprintf(line, sizeof line, "lensdiag before: at %.3f (%s), %s; focus %s\n",
                     at, m, state == ACAMERA_LENS_STATE_STATIONARY ? "stationary" : state == 1 ? "MOVING" : "state unknown",
                     g.focus_frozen ? "held" : "as set");
    } else {
        snprintf(line, sizeof line, "lensdiag after: at %.3f (%s), %s; moved %.3f during the photo\n",
                 at, m, state == ACAMERA_LENS_STATE_STATIONARY ? "stationary" : state == 1 ? "MOVING" : "state unknown",
                 lens_before_at >= 0 ? fabsf(at - lens_before_at) : 0.0f);
        /* the wait reported belongs to this photo only: the next "before"
         * (a burst, a stack: no wait of their own) must not repeat it */
        pthread_mutex_lock(&g.lock);
        g.lens_settle = -1;
        pthread_mutex_unlock(&g.lock);
    }
    emit_event(line);
}

/* Prepares focus and (optionally) exposure before a still/raw capture, keeping
 * them ATOMIC and independent:
 *   - focus_mode/diopters: applied to `req` via set_focus (one responsibility)
 *   - if that mode is single-shot (AUTO/MACRO), an AF scan is triggered
 *   - ae_precapture: the photo is in automatic exposure. With the flash to
 *     fire, an AE precapture (its pre-flash metering) and up to af_wait_ms
 *     (1.5 s); without flash no precapture, only a wait of at most 0.5 s
 *     for the continuous AE to settle (0.47.29); independent of focus
 *   - freeze: a long exposure (focus_freeze_wanted): a continuous AF is held
 *     where the lens is, once any search in progress is over (the caller
 *     puts it back, focus_thaw)
 * Fills `rep` with the 3A outcome. A timeout is not fatal. This replaces the old
 * all-in-one "focus" flag; the combined easy path calls run_3a directly. */
static void prepare_capture(ACaptureRequest *req, int focus_mode, float focus_diopters,
                            int ae_precapture, int freeze, a3_report_t *rep)
{
    int want_af_scan;
    struct timespec dl;
    int ok = 0;
    pthread_mutex_lock(&g.lock);
    g.lens_settle = -1;                          /* no wait for a distance yet (lens_note) */
    pthread_mutex_unlock(&g.lock);
    /* Move the lens via the preview first, then copy the same focus to the
     * capture request so the shot is taken at that focus -- including when
     * the capture KEEPS the preview's focus (no focus= from the interface:
     * set_focus then copies the preview's AF mode and lens distance; up to
     * 0.47.50 it touched nothing and the capture kept its setup AF mode). */
    want_af_scan = set_preview_focus(focus_mode, focus_diopters);
    set_focus(req, focus_mode, focus_diopters);
    /* Continuous autofocus caught in the middle of a search at the release
     * (after a reframing, say): a photo taken then is soft. Wait for the
     * search to end, at most af_scan_wait_ms (1 s: the JP2's searches take
     * 0.4-0.95 s), and only then; a lens already settled costs nothing. (A
     * manual distance is waited for in set_preview_focus: the lens stationary
     * and at its target, up to FOCUS_SETTLE_MAX_MS, 2 s; a touch's search,
     * below, up to 1.5 s. A burst does the same, burst_focus_wait.) */
    g.last_scan_wait_ms = -1;
    if (g.af_continuous && g.af_scan_wait_ms > 0 && !want_af_scan &&
        (focus_mode == IR_FOCUS_KEEP || focus_mode == IR_FOCUS_CONTINUOUS))
        g.last_scan_wait_ms = af_search_wait();
    if (g.capture_delay_ms > 0) {                  /* device profile: let the lens settle */
        struct timespec ts;
        ts.tv_sec = g.capture_delay_ms / 1000;
        ts.tv_nsec = (long)(g.capture_delay_ms % 1000) * 1000000L;
        while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {}
    }
    /* A long exposure: the continuous AF held here, after its search (above)
     * is over, and the photo's request given the same held focus. */
    if (freeze) {
        focus_freeze();
        if (g.focus_frozen && (focus_mode == IR_FOCUS_KEEP || focus_mode == IR_FOCUS_CONTINUOUS))
            copy_preview_focus(req);
    }
    rep->result = "skipped";
    rep->ae = rep->af = -1;
    /* The automatic exposure (ae_precapture: the photo is in automatic
     * exposure). WITH the flash to fire, the HAL needs a precapture (its
     * pre-flash metering), converged or not, and up to 1.5 s for it.
     * WITHOUT flash, no precapture at all (0.47.29): it is a sequence for
     * the flash, it outlasts 0.5 s on the JP2, and its state lingered from
     * one shot to the next, so every shot triggered another and waited
     * 0.5 s. The AE runs continuously anyway: the photo only waits, at most
     * 0.5 s, for it to settle if it is still searching; a precapture left
     * over from earlier is cancelled first. */
    {
        int flash, settle, cancel, full;
        pthread_mutex_lock(&g.lock);
        flash = ae_precapture && (g.flash_mode == 1 || g.flash_mode == 2);
        settle = ae_precapture && !flash && !ae_done(g.live_ae);
        cancel = ae_precapture && !flash && g.live_ae == ACAMERA_CONTROL_AE_STATE_PRECAPTURE;
        pthread_mutex_unlock(&g.lock);
        if (!want_af_scan && !flash && !settle) return;   /* nothing to wait for */
        pthread_mutex_lock(&g.lock);
        g.trigger_seen = 0;
        g.live_results = 0;
        pthread_mutex_unlock(&g.lock);
        /* Trigger only what is needed: an AF scan, the flash's precapture, or
         * the cancel of a lingering one. */
        if (want_af_scan || flash || cancel)
            send_trigger(want_af_scan ? ACAMERA_CONTROL_AF_TRIGGER_START : ACAMERA_CONTROL_AF_TRIGGER_IDLE,
                         flash ? ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_START
                               : cancel ? ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_CANCEL
                                        : ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
        /* How long: 1.5 s (af_wait_ms; shorter and the flash has no time to
         * meter: over-exposed) for the flash or an AF scan asked for (the
         * CLI's focus=auto); otherwise at most 0.5 s for the exposure to
         * settle (0.1-0.3 s for ordinary changes). */
        full = g.af_wait_ms > 0 ? g.af_wait_ms : 1500;
        dl = deadline_in((flash || want_af_scan) ? full : (full < 500 ? full : 500));
        pthread_mutex_lock(&g.lock);
        for (;;) {
            ok = g.live_results > 1 &&
                 (!(flash || settle) || ae_done(g.live_ae)) &&
                 (!want_af_scan || af_done(g.live_af));
            if (ok || g.device_error) break;
            if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
        }
    }
    rep->result = ok ? "ready" : "timeout";
    rep->ae = g.live_ae;
    rep->af = g.live_af;
    pthread_mutex_unlock(&g.lock);
}


/* Writes `len` bytes to `path` through "<path>.part" + rename, so a failure
 * never leaves a truncated photo behind. Returns 0 or an errno value. */
static int write_file(const char *path, const uint8_t *data, size_t len)
{
    char tmp[1024];
    size_t done = 0;
    int fd, err = 0;
    if (snprintf(tmp, sizeof tmp, "%s.part", path) >= (int)sizeof tmp) return ENAMETOOLONG;
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);         /* fresh temp file */
    if (fd < 0) return errno;
    while (done < len) {                                        /* write may be short */
        ssize_t n = write(fd, data + done, len - done);
        if (n < 0) { if (errno == EINTR) continue; err = errno; break; }
        done += (size_t)n;
    }
    if (close(fd) != 0 && !err) err = errno;                    /* flush errors     */
    if (!err && rename(tmp, path) != 0) err = errno;            /* atomic replace   */
    if (err) unlink(tmp);                                       /* no leftovers     */
    return err;
}

/* Takes one JPEG on the open session and saves it to `path`.
 *   quality  1..100 (ACAMERA_JPEG_QUALITY)
 *   nr       noise-reduction mode value, or -1 to keep the template default
 *   edge     edge (sharpening) mode value, or -1 to keep the template default
 *   focus_mode     IR_FOCUS_* (KEEP = leave the session's auto focus)
 *   focus_diopters for IR_FOCUS_MANUAL: 0 = infinity, else 1/metres
 *   ae_precapture  1 = run an auto-exposure precapture first (auto exposure only)
 *   exposure_ns, iso   manual exposure (see set_exposure); 0 = automatic
 *   variant  RF_V_* flags (0 = normal capture)
 *   timeout  max wait for the image, in ms (add the exposure for long ones) */
static int indraw_jpeg_impl(const char *path, int quality, int nr, int edge,
                   int focus_mode, float focus_diopters, int ae_precapture,
                   int64_t exposure_ns, int iso, int variant, int timeout_ms,
                   char *out, size_t out_size)
{
    ACaptureRequest *reqs[1];
    AImage *img = NULL;
    uint8_t *data = NULL;
    int data_len = 0, err, failed, fail_reason, dev_err, exif_dropped = 0;
    int64_t img_ts = -1;
    size_t jpeg_len;
    double t0, t_3a, t_image, t_written;
    long frames_before, frames_during;
    a3_report_t a3 = { "skipped", -1, -1 };
    struct timespec dl;
    camera_status_t st;
    uint8_t u8;
    jw_t w;

    if (!path || !out || !out_size || quality < 1 || quality > 100 || timeout_ms <= 0)
        return IR_EARG;
    if (!g.session) return fail(out, out_size, IR_ESTATE, "jpeg", "camera not open", 0);
    if (!g.jpeg_reader) return fail(out, out_size, IR_ESTATE, "jpeg", "no jpeg stream in this session", 0);
    if (nr >= 0 && !u8_list_has(g.chars, ACAMERA_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, nr))
        return fail(out, out_size, IR_EARG, "check", "noise reduction mode not listed", nr);
    if (edge >= 0 && !u8_list_has(g.chars, ACAMERA_EDGE_AVAILABLE_EDGE_MODES, edge))
        return fail(out, out_size, IR_EARG, "check", "edge mode not listed", edge);

    /* Per-photo settings on the reusable still request. */
    if (set_exposure(g.still_request, exposure_ns, iso, out, out_size)) return IR_EARG;
    set_variant(g.still_request, variant);
    u8 = (uint8_t)quality;
    ACaptureRequest_setEntry_u8(g.still_request, ACAMERA_JPEG_QUALITY, 1, &u8);
    {   /* Tag the JPEG upright: ACAMERA_JPEG_ORIENTATION is in degrees and the
         * HAL bakes the matching EXIF orientation, so the gallery shows it the
         * right way up (not rotated 90 like before). Use the sensor mounting
         * angle read at open. */
        int32_t jo = photo_orientation_deg();      /* upright on the ground */
        ACaptureRequest_setEntry_i32(g.still_request, ACAMERA_JPEG_ORIENTATION, 1, &jo);
    }
    /* -1 ("default") restores the template value instead of keeping the last one. */
    {   /* Per-shot nr/edge override the session setting, which overrides the
         * template. So "jpeg off_noise" wins for that shot; otherwise the
         * session value set via "preview noise=..." applies; else the template. */
        int use_nr = nr >= 0 ? nr : g.tpl_nr;       /* the shot's own, or the template's */
        int use_edge = edge >= 0 ? edge : g.tpl_edge;
        if (use_nr >= 0) { u8 = (uint8_t)use_nr; ACaptureRequest_setEntry_u8(g.still_request, ACAMERA_NOISE_REDUCTION_MODE, 1, &u8); }
        if (use_edge >= 0) { u8 = (uint8_t)use_edge; ACaptureRequest_setEntry_u8(g.still_request, ACAMERA_EDGE_MODE, 1, &u8); }
    }

    /* Forget anything left from a previous photo. */
    pthread_mutex_lock(&g.lock);
    if (g.jpeg_image) { AImage_delete(g.jpeg_image); g.jpeg_image = NULL; }
    g.capture_failed = 0;
    g.result_ready = 0;
    g.captured_owed = "captured kind=jpeg\n";   /* sent at its result or its image */
    pthread_mutex_unlock(&g.lock);

    t0 = now_ms();
    /* Atomic focus + optional AE precapture, each independent. */
    prepare_capture(g.still_request, focus_mode, focus_diopters, ae_precapture, focus_freeze_wanted(exposure_ns), &a3);
    t_3a = now_ms();
    if (variant & IR_V_PAUSE) preview_pause();
    pthread_mutex_lock(&g.lock);
    frames_before = g.preview_frames;           /* to count frames during capture */
    pthread_mutex_unlock(&g.lock);
    lens_note("before");                         /* the lens just before the submit (log) */
    reqs[0] = g.still_request;
    flash_arm(g.still_request, exposure_ns > 0);
    st = ACameraCaptureSession_capture(g.session, &g_still_cbs, 1, reqs, NULL); /* one shot */
    flash_disarm(g.still_request);              /* the request is copied at submit */
    /* The still capture has latched the focus/exposure it needs, so release any
     * AF scan / AE precapture now: this runs on EVERY path below (success and
     * all errors), so the preview is never left locked. */
    af_release(focus_mode);
    if (st != ACAMERA_OK) {
        if (variant & IR_V_PAUSE) preview_resume();
        return fail(out, out_size, IR_ECAPTURE, "capture", "capture refused", st);
    }

    /* Wait for the image (or a failure). */
    dl = deadline_in(timeout_ms);
    pthread_mutex_lock(&g.lock);
    while (!g.jpeg_image && !g.capture_failed && !g.device_error)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    frames_during = g.preview_frames - frames_before;
    img = g.jpeg_image;                         /* take ownership                 */
    g.jpeg_image = NULL;
    failed = g.capture_failed;
    fail_reason = g.capture_fail_reason;
    dev_err = g.device_error;
    pthread_mutex_unlock(&g.lock);
    t_image = now_ms();
    lens_note("after");                          /* and once the image is in */
    if (variant & IR_V_PAUSE) preview_resume();  /* viewfinder back on            */

    if (!img) {
        if (failed) return fail(out, out_size, IR_ECAPTURE, "capture_failed", "camera reported failure", fail_reason);
        if (dev_err) return fail(out, out_size, IR_ECAPTURE, "device", "device error", dev_err);
        return fail(out, out_size, IR_ECAPTURE, "wait_image", "timeout", timeout_ms);
    }

    /* The JPEG buffer can be longer than the image (zero padding):
     * keep everything up to the last End-Of-Image marker (FF D9). */
    AImage_getTimestamp(img, &img_ts);
    if (AImage_getPlaneData(img, 0, &data, &data_len) != AMEDIA_OK || data_len < 4 ||
        data[0] != 0xFF || data[1] != 0xD8) {
        AImage_delete(img);
        return fail(out, out_size, IR_ECAPTURE, "jpeg_data", "not a JPEG buffer", data_len);
    }
    /* Trim the zero padding the reader leaves after the JPEG by walking back
     * from the END to the last End-Of-Image marker (FF D9). Scanning from the
     * end (not forward) avoids stopping at an FF D9 that occurs inside the
     * entropy-coded data. The only residual risk is a stray FF D9 in trailing
     * padding, which is vanishingly unlikely; if no marker is found we keep the
     * whole buffer. */
    jpeg_len = (size_t)data_len;
    while (jpeg_len >= 2 && !(data[jpeg_len - 2] == 0xFF && data[jpeg_len - 1] == 0xD9))
        --jpeg_len;                             /* walk back to FF D9             */
    if (jpeg_len < 2) jpeg_len = (size_t)data_len; /* no marker: keep it all      */

    captured_now();                               /* if the result has not already */

    /* The result usually arrives before the image; allow 500 ms more if not.
     * It is needed BEFORE writing: the Exif we add carries the applied
     * exposure and ISO from it (the HAL's own Exif lacks them). */
    dl = deadline_in(500);
    pthread_mutex_lock(&g.lock);
    while (!g.result_ready)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    {
        exif_info_t ex;
        ACameraMetadata_const_entry fe;
        char dt[24];
        /* Make / Model: the device's own, from the Android properties the HAL
         * runs with (ro.product.manufacturer / ro.product.model), so the tags
         * say what the hardware is; a missing property leaves the tag out. */
        static char make[PROP_VALUE_MAX], model[PROP_VALUE_MAX];
        static int props_read = 0;
        if (!props_read) {
            if (__system_property_get("ro.product.manufacturer", make) <= 0) make[0] = '\0';
            if (__system_property_get("ro.product.model", model) <= 0 &&
                __system_property_get("ro.product.device", model) <= 0) model[0] = '\0';
            props_read = 1;
        }
        memset(&ex, 0, sizeof ex);
        exif_datetime(dt, sizeof dt);
        ex.make = make[0] ? make : NULL;
        ex.model = model[0] ? model : NULL;
        ex.software = "RAWfish-ir " IR_VERSION " (HAL JPEG)";   /* the camera driver's JPEG, as against ours (JPG from YUV) */
        ex.flash = exif_flash_value(g.result_ready && g.r_flash_fired);
        ex.digital_zoom = g.zoom > 1.01f ? g.zoom : 0;
        ex.datetime = dt;
        ex.exposure_ns = g.result_ready ? g.r_exposure_ns : -1;    /* only what the HAL reported */
        ex.iso = g.result_ready ? g.r_iso : -1;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, &fe) == ACAMERA_OK && fe.count)
            ex.focal_mm = fe.data.f[0];
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_APERTURES, &fe) == ACAMERA_OK && fe.count)
            ex.f_number = fe.data.f[0];
        if (ex.focal_mm > 0 && ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_PHYSICAL_SIZE, &fe) == ACAMERA_OK &&
            fe.count >= 2 && fe.data.f[0] > 0)
            ex.focal_eq_mm = (int)(focal_35mm(ex.focal_mm, fe.data.f[0], fe.data.f[1]) + 0.5f);
        ex.orientation = 0;                                         /* keep the HAL's tag  */
        ex.wb_manual = g.wb_fixed || g.wb_offset_on || g.wb_shift || g.wb_tint;       /* the white the file got */
        ex.exposure_manual = exposure_ns > 0;                       /* a manual pair was asked */
        ex.hal_dropped = &exif_dropped;                             /* reported if not 0 */
        pthread_mutex_unlock(&g.lock);
        err = exif_write_jpeg(path, data, jpeg_len, &ex);
        if (err) err = write_file(path, data, jpeg_len);           /* never lose the shot */
        pthread_mutex_lock(&g.lock);
    }
    AImage_delete(img);                         /* buffer back to the reader      */
    t_written = now_ms();
    if (err) { pthread_mutex_unlock(&g.lock); return fail(out, out_size, IR_EFILE, "write", strerror(err), err); }
    pthread_mutex_unlock(&g.lock);
    emit_written("jpeg", path);
    pthread_mutex_lock(&g.lock);

    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"path\":");
    jw_str(&w, path);                            /* JSON-escaped path            */
    jw_add(&w, ",\"size\":[%d,%d],\"bytes\":%zu,\"quality\":%d,"
               "\"noise\":\"%s\",\"edge\":\"%s\","
               "\"3a\":{\"result\":\"%s\",\"ae\":\"%s\",\"af\":\"%s\"},"
               "\"ms\":{\"3a\":%.1f,\"image\":%.1f,\"written\":%.1f},\"preview_frames\":%ld,\"applied\":",
           g.jpeg_w, g.jpeg_h, jpeg_len, quality, nr >= 0 ? nr_name(nr) : "default_noise",
           edge >= 0 ? edge_name(edge) : "default_edge", a3.result, ae_state_name(a3.ae), af_state_name(a3.af),
           t_3a - t0, t_image - t0, t_written - t0, g.preview_frames);
    if (g.result_ready)
        jw_add(&w, "{\"exposure_ns\":%lld,\"frame_ns\":%lld,\"iso\":%d,\"fps_range\":[%d,%d],"
                   "\"control\":%d,\"ae\":\"%s\",\"af\":\"%s\","
                   "\"focus_diopters\":%.3f,\"noise\":\"%s\",\"edge\":\"%s\",\"matches_image\":%s}",
               (long long)g.r_exposure_ns, (long long)g.r_frame_ns, g.r_iso, g.r_fps[0], g.r_fps[1],
               g.r_control, ae_state_name(g.r_ae_state),
               af_state_name(g.r_af_state), g.r_focus_diopters,
               g.r_nr >= 0 ? nr_name(g.r_nr) : "none", g.r_edge >= 0 ? edge_name(g.r_edge) : "none",
               g.r_timestamp == img_ts ? "true" : "false");
    else
        jw_add(&w, "null");                     /* never invent values            */
    jw_add(&w, ",\"requested\":{\"exposure_ns\":%lld,\"iso\":%d},\"preview_frames_during\":%ld,",
           (long long)exposure_ns, iso, frames_during); /* 0 = automatic            */
    if (exif_dropped > 0) jw_add(&w, "\"exif_hal_dropped\":%d,", exif_dropped);   /* never silent */
    add_variant(&w, variant);
    jw_add(&w, "}");
    pthread_mutex_unlock(&g.lock);
    return IR_OK;
}

/* ------------------------------------------------------------------------- */
/* RAW16                                                                     */
/* ------------------------------------------------------------------------- */

/* Tag number + its name without the "ACAMERA_" prefix (8 characters), for the
 * sidecar. &(#t)[8] points 8 characters into the string; written this way
 * because clang warns on the equivalent "#t + 8" (-Wstring-plus-int). */
#define TAG(t) { t, &(#t)[8] }
typedef struct { uint32_t tag; const char *name; } tag_name_t;

/* Static facts needed to develop the RAW or to build a DNG. */
static const tag_name_t k_raw_static[] = {
    TAG(ACAMERA_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT),  /* Bayer order (3 = BGGR)       */
    TAG(ACAMERA_SENSOR_INFO_WHITE_LEVEL),               /* saturation value             */
    TAG(ACAMERA_SENSOR_BLACK_LEVEL_PATTERN),            /* black per 2x2 position       */
    TAG(ACAMERA_SENSOR_OPTICAL_BLACK_REGIONS),
    TAG(ACAMERA_SENSOR_INFO_PIXEL_ARRAY_SIZE),
    TAG(ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE),
    TAG(ACAMERA_SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE),
    TAG(ACAMERA_SENSOR_INFO_PHYSICAL_SIZE),             /* mm                           */
    TAG(ACAMERA_SENSOR_INFO_LENS_SHADING_APPLIED),      /* 1 = RAW already de-vignetted */
    TAG(ACAMERA_SENSOR_ORIENTATION),
    TAG(ACAMERA_SENSOR_REFERENCE_ILLUMINANT1),          /* colour calibration ...       */
    TAG(ACAMERA_SENSOR_REFERENCE_ILLUMINANT2),
    TAG(ACAMERA_SENSOR_CALIBRATION_TRANSFORM1),
    TAG(ACAMERA_SENSOR_CALIBRATION_TRANSFORM2),
    TAG(ACAMERA_SENSOR_COLOR_TRANSFORM1),
    TAG(ACAMERA_SENSOR_COLOR_TRANSFORM2),
    TAG(ACAMERA_SENSOR_FORWARD_MATRIX1),
    TAG(ACAMERA_SENSOR_FORWARD_MATRIX2),                /* ... for the DNG              */
    TAG(ACAMERA_LENS_INFO_AVAILABLE_APERTURES),
    TAG(ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS),
    TAG(ACAMERA_LENS_INFO_SHADING_MAP_SIZE),            /* columns, rows of the gain map */
    TAG(ACAMERA_LENS_INFO_MINIMUM_FOCUS_DISTANCE),
    TAG(ACAMERA_LENS_INFO_HYPERFOCAL_DISTANCE),
    TAG(ACAMERA_LENS_INFO_FOCUS_DISTANCE_CALIBRATION),
    TAG(ACAMERA_LENS_DISTORTION),
    TAG(ACAMERA_LENS_INTRINSIC_CALIBRATION),
};

/* Per-frame facts, from the capture result of this very RAW. */
static const tag_name_t k_raw_result[] = {
    TAG(ACAMERA_SENSOR_TIMESTAMP),
    TAG(ACAMERA_SENSOR_EXPOSURE_TIME),
    TAG(ACAMERA_SENSOR_FRAME_DURATION),
    TAG(ACAMERA_SENSOR_SENSITIVITY),
    TAG(ACAMERA_CONTROL_POST_RAW_SENSITIVITY_BOOST),
    TAG(ACAMERA_SENSOR_DYNAMIC_BLACK_LEVEL),            /* if present, beats the static one */
    TAG(ACAMERA_SENSOR_DYNAMIC_WHITE_LEVEL),
    TAG(ACAMERA_SENSOR_NEUTRAL_COLOR_POINT),            /* as-shot white balance        */
    TAG(ACAMERA_COLOR_CORRECTION_GAINS),
    TAG(ACAMERA_COLOR_CORRECTION_TRANSFORM),
    TAG(ACAMERA_SENSOR_NOISE_PROFILE),                  /* noise model, for denoising   */
    TAG(ACAMERA_SENSOR_GREEN_SPLIT),
    TAG(ACAMERA_SENSOR_ROLLING_SHUTTER_SKEW),
    TAG(ACAMERA_LENS_APERTURE),
    TAG(ACAMERA_LENS_FOCAL_LENGTH),
    TAG(ACAMERA_LENS_FOCUS_DISTANCE),
    TAG(ACAMERA_LENS_FOCUS_RANGE),
    TAG(ACAMERA_LENS_STATE),
    TAG(ACAMERA_LENS_OPTICAL_STABILIZATION_MODE),
    TAG(ACAMERA_CONTROL_MODE),
    TAG(ACAMERA_CONTROL_AE_MODE),
    TAG(ACAMERA_CONTROL_AE_TARGET_FPS_RANGE),
    TAG(ACAMERA_CONTROL_AE_STATE),
    TAG(ACAMERA_CONTROL_AF_STATE),
    TAG(ACAMERA_CONTROL_AWB_MODE),
    TAG(ACAMERA_CONTROL_AWB_STATE),
    TAG(ACAMERA_SHADING_MODE),
    TAG(ACAMERA_STATISTICS_LENS_SHADING_MAP_MODE),
    TAG(ACAMERA_STATISTICS_LENS_SHADING_MAP),           /* vignetting gains R,Ge,Go,B   */
};

/* Writes the entries of `meta` listed in `tags` as a JSON object body.
 * Absent tags are skipped; single values are written bare, lists as arrays,
 * rationals as [numerator, denominator] to keep them exact. */
static void dump_tags(FILE *f, const ACameraMetadata *meta, const tag_name_t *tags, size_t n)
{
    size_t t;
    uint32_t i;
    int first = 1;
    for (t = 0; t < n; ++t) {
        ACameraMetadata_const_entry e;
        if (!meta || ACameraMetadata_getConstEntry(meta, tags[t].tag, &e) != ACAMERA_OK) continue;
        fprintf(f, "%s\n    \"%s\": %s", first ? "" : ",", tags[t].name, e.count == 1 ? "" : "[");
        first = 0;
        for (i = 0; i < e.count; ++i) {
            if (i) fputc(',', f);
            switch (e.type) {
            case ACAMERA_TYPE_BYTE:   fprintf(f, "%u", e.data.u8[i]); break;
            case ACAMERA_TYPE_INT32:  fprintf(f, "%d", e.data.i32[i]); break;
            case ACAMERA_TYPE_INT64:  fprintf(f, "%lld", (long long)e.data.i64[i]); break;
            case ACAMERA_TYPE_FLOAT:  fprintf(f, "%.9g", e.data.f[i]); break;
            case ACAMERA_TYPE_DOUBLE: fprintf(f, "%.12g", e.data.d[i]); break;
            case ACAMERA_TYPE_RATIONAL:
                fprintf(f, "[%d,%d]", e.data.r[i].numerator, e.data.r[i].denominator);
                break;
            default:                  fputs("null", f); break;
            }
        }
        if (e.count != 1) fputc(']', f);
    }
}

/* Writes `rows` rows of `row_bytes` bytes, taken every `stride` bytes, to
 * "<path>.part" then renames it to `path`. Returns 0 or an errno value. */
static int write_rows(const char *path, const uint8_t *data, size_t row_bytes,
                      size_t stride, size_t rows)
{
    char tmp[1024];
    FILE *f;
    size_t r;
    int err = 0;
    if (snprintf(tmp, sizeof tmp, "%s.part", path) >= (int)sizeof tmp) return ENAMETOOLONG;
    f = fopen(tmp, "wb");
    if (!f) return errno;
    for (r = 0; r < rows && !err; ++r)                    /* drop the row padding */
        if (fwrite(data + r * stride, 1, row_bytes, f) != row_bytes) err = errno ? errno : EIO;
    if (fclose(f) != 0 && !err) err = errno;
    if (!err && rename(tmp, path) != 0) err = errno;
    if (err) unlink(tmp);
    return err;
}

/* True if `path` ends in ".dng" (case-insensitive). */
static int path_is_dng(const char *path)
{
    size_t n = path ? strlen(path) : 0;
    return n >= 4 && (path[n - 4] == '.') &&
           (path[n - 3] == 'd' || path[n - 3] == 'D') &&
           (path[n - 2] == 'n' || path[n - 2] == 'N') &&
           (path[n - 1] == 'g' || path[n - 1] == 'G');
}

/* Fills a dng matrix from a 3x3 rational metadata entry (9 pairs). */
static void dng_mat_from(dng_matrix_t *m, const ACameraMetadata *meta, uint32_t tag)
{
    ACameraMetadata_const_entry e;
    uint32_t i;
    m->have = 0;
    if (!meta || ACameraMetadata_getConstEntry(meta, tag, &e) != ACAMERA_OK ||
        e.type != ACAMERA_TYPE_RATIONAL || e.count != 9)
        return;
    for (i = 0; i < 9; ++i) { m->num[i] = e.data.r[i].numerator; m->den[i] = e.data.r[i].denominator; }
    m->have = 1;
}

/* Fills dng_params_t from the static characteristics and the capture result.
 * `shading_gains`, if non-NULL, must hold cols*rows*4 floats already copied out
 * of the (transient) result; dng_write copies them again, so it may be freed
 * after the call. */
/* The user's white for the open camera, as gains on linear R, G, B
 * (indraw_neutral_scale): the DNG's as-shot neutral is divided by them.
 * Set by the command thread, read by the capture thread: its own lock
 * (g.lock may be held around a DNG's writing). */
static pthread_mutex_t g_neutral_lock = PTHREAD_MUTEX_INITIALIZER;
static double g_neutral_k[3] = { 1.0, 1.0, 1.0 };
static int g_neutral_in_gains;    /* 1: the photo being taken has them in its own gains (photo_white_arm) */

/* The colour temperature (K, colortemp.h) of a RAW's light, from the HAL's own
 * neutral; 0: unknown. A photo taken with the user's white in its gains
 * (photo_white_arm) reports a neutral that has it: taken out again, for the light
 * is the same however warm the user likes his pictures. The measured lens-shading
 * map is chosen by it, and a calibration keyed with it (indraw_shading_calibrate):
 * the two must come from here. */
static int light_cct(const ACameraMetadata *res)
{
    ACameraMetadata_const_entry e;
    double n[3], duv;
    int i, cct = 0, off;
    if (!g.have_ct || ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_NEUTRAL_COLOR_POINT, &e) != ACAMERA_OK ||
        e.type != ACAMERA_TYPE_RATIONAL || e.count != 3) return 0;
    for (i = 0; i < 3; ++i) n[i] = e.data.r[i].denominator ? (double)e.data.r[i].numerator / e.data.r[i].denominator : 1;
    off = ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AWB_MODE, &e) == ACAMERA_OK && e.count &&
          e.data.u8[0] == ACAMERA_CONTROL_AWB_MODE_OFF;
    pthread_mutex_lock(&g_neutral_lock);
    if (g_neutral_in_gains && off) for (i = 0; i < 3; ++i) n[i] *= g_neutral_k[i];
    pthread_mutex_unlock(&g_neutral_lock);
    ct_estimate(g.ct_m1, g.ct_t1, g.ct_t2 > 0 ? g.ct_m2 : NULL, g.ct_t2, n, &cct, &duv);
    return cct > 0 ? cct : 0;
}

static void dng_params_from(dng_params_t *p, const ACameraMetadata *res,
                            const uint16_t *pixels, int w, int h,
                            float *shading_gains, int sh_cols, int sh_rows,
                            int64_t exposure_ns, int iso, const char *software)
{
    ACameraMetadata_const_entry e;
    memset(p, 0, sizeof *p);
    g.shade_last_measured = 0;
    p->pixels = pixels;
    p->width = w;
    p->height = h;
    p->software = software;
    p->make = g.make;                             /* dynamic, from Android props  */
    p->model = g.model;
    p->black = 64;
    p->white = 1023;
    p->cfa = 3;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &e) == ACAMERA_OK && e.count == 4) {
        int bi;
        p->have_black4 = 1;                        /* keep the 2x2 pattern         */
        for (bi = 0; bi < 4; ++bi) p->black4[bi] = e.data.i32[bi];
        p->black = (e.data.i32[0] + e.data.i32[1] + e.data.i32[2] + e.data.i32[3]) / 4; /* mean fallback */
    }
    /* Orientation: the sensor's mounting plus the phone's rotation at the
     * shot (photo_orientation_tiff), so the developer shows the image upright. */
    p->orientation = photo_orientation_tiff();
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_WHITE_LEVEL, &e) == ACAMERA_OK && e.count)
        p->white = e.data.i32[0];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT, &e) == ACAMERA_OK && e.count)
        p->cfa = e.data.u8[0];
    p->illuminant1 = 21;                          /* D65 default                 */
    p->illuminant2 = 17;                          /* Standard A default          */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_REFERENCE_ILLUMINANT1, &e) == ACAMERA_OK && e.count)
        p->illuminant1 = e.data.u8[0];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_REFERENCE_ILLUMINANT2, &e) == ACAMERA_OK && e.count)
        p->illuminant2 = e.data.u8[0];
    dng_mat_from(&p->color1, g.chars, ACAMERA_SENSOR_COLOR_TRANSFORM1);
    dng_mat_from(&p->color2, g.chars, ACAMERA_SENSOR_COLOR_TRANSFORM2);
    dng_mat_from(&p->forward1, g.chars, ACAMERA_SENSOR_FORWARD_MATRIX1);
    dng_mat_from(&p->forward2, g.chars, ACAMERA_SENSOR_FORWARD_MATRIX2);
    dng_mat_from(&p->calibration1, g.chars, ACAMERA_SENSOR_CALIBRATION_TRANSFORM1);
    dng_mat_from(&p->calibration2, g.chars, ACAMERA_SENSOR_CALIBRATION_TRANSFORM2);
    /* AsShotNeutral: the white the photo was really balanced on. With a
     * manual white (measured on an object, or shifted) the HAL's
     * NEUTRAL_COLOR_POINT is still ITS estimate, not what was applied; the
     * applied gains are in the result (AWB off), and the neutral is their
     * inverse -- the file says what was applied (0.47.21). */
    p->wb_manual = g.wb_fixed || g.wb_offset_on || g.wb_shift || g.wb_tint;
    {
        /* With the AWB off in this shot's result, its gains are the ones we
         * set (a manual white): the neutral is their inverse.
         * Otherwise the HAL's own NEUTRAL_COLOR_POINT. */
        ACameraMetadata_const_entry am;
        int awb_off = ACameraMetadata_getConstEntry(res, ACAMERA_CONTROL_AWB_MODE, &am) == ACAMERA_OK && am.count &&
                      am.data.u8[0] == ACAMERA_CONTROL_AWB_MODE_OFF;
        int from_gains = awb_off && ACameraMetadata_getConstEntry(res, ACAMERA_COLOR_CORRECTION_GAINS, &e) == ACAMERA_OK &&
                         e.count == 4 && e.data.f[0] > 0 && e.data.f[1] + e.data.f[2] > 0 && e.data.f[3] > 0;
        if (from_gains) {
            double gr = e.data.f[0], gg = (e.data.f[1] + e.data.f[2]) / 2, gb = e.data.f[3];
            p->have_neutral = 1;
            p->neutral_num[0] = (int32_t)lround(gg / gr * 1000000); p->neutral_den[0] = 1000000;
            p->neutral_num[1] = 1000000;                              p->neutral_den[1] = 1000000;
            p->neutral_num[2] = (int32_t)lround(gg / gb * 1000000); p->neutral_den[2] = 1000000;
        } else if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_NEUTRAL_COLOR_POINT, &e) == ACAMERA_OK &&
                   e.type == ACAMERA_TYPE_RATIONAL && e.count == 3) {
            int i;
            p->have_neutral = 1;
            for (i = 0; i < 3; ++i) { p->neutral_num[i] = e.data.r[i].numerator; p->neutral_den[i] = e.data.r[i].denominator; }
        }
        /* The user's white for this camera (indraw_neutral_scale): the
         * neutral divided by its gains (a warmer picture has more red
         * gain, so a smaller red neutral), green kept at 1. */
        if (p->have_neutral && p->neutral_den[0] > 0 && p->neutral_den[1] > 0 && p->neutral_den[2] > 0) {
            double k[3], n[3];
            int i;
            pthread_mutex_lock(&g_neutral_lock);
            k[0] = g_neutral_k[0]; k[1] = g_neutral_k[1]; k[2] = g_neutral_k[2];
            if (g_neutral_in_gains && from_gains) k[0] = k[1] = k[2] = 1.0;   /* there already: not twice */
            pthread_mutex_unlock(&g_neutral_lock);
            if (k[0] != 1.0 || k[1] != 1.0 || k[2] != 1.0) {
                for (i = 0; i < 3; ++i) n[i] = (double)p->neutral_num[i] / p->neutral_den[i] / k[i];
                if (n[1] > 0)
                    for (i = 0; i < 3; ++i) { p->neutral_num[i] = (int32_t)lround(n[i] / n[1] * 1000000); p->neutral_den[i] = 1000000; }
            }
        }
    }
    if (ACameraMetadata_getConstEntry(res, ACAMERA_SENSOR_NOISE_PROFILE, &e) == ACAMERA_OK &&
        e.type == ACAMERA_TYPE_DOUBLE && e.count >= 2) {
        p->have_noise = 1;
        p->noise[0] = e.data.d[0];
        p->noise[1] = e.data.d[1];
    }
    p->exposure_ns = exposure_ns;
    p->iso = iso;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_FOCAL_LENGTH, &e) == ACAMERA_OK && e.count)
        p->focal_mm = e.data.f[0];
    if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_APERTURE, &e) == ACAMERA_OK && e.count)
        p->aperture = e.data.f[0];
    g.light_k = light_cct(res);
    /* The gain map: none if asked (shade_mode 2); the measured calibration
     * at THIS photo's lens position and light when one is loaded; else the
     * HAL's map. Never when the HAL says the RAW is already lens-shading
     * corrected (a double correction). */
    {
        int already = 0;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_LENS_SHADING_APPLIED, &e) ==
                ACAMERA_OK && e.count)
            already = e.data.u8[0];
        if (already || g.shade_mode == 2) return;
        if (g.shade_mode == 1 && g.shade_have && g.shade_buf) {
            double hal_d = 0;
            const int cct = g.light_k > 0 ? g.light_k : 5500;   /* unknown: daylight */
            const double sun = sun_seen(g.light_k);
            /* the lens position: the HAL's own value (no focus calibration) */
            if (ACameraMetadata_getConstEntry(res, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK && e.count)
                hal_d = e.data.f[0];
            shading_compose(&g.shade, hal_d, cct, sun, g.shade_balance, g.shade_strength,
                             g.shade_max_gain, g.shade_buf);
            p->shading.have = 1;
            p->shading.cols = g.shade.cols;
            p->shading.rows = g.shade.rows;
            p->shading.cfa = p->cfa;
            p->shading.gains = g.shade_buf;
            g.shade_last_d = hal_d; g.shade_last_k = cct; g.shade_last_sun = sun;  /* for the preview, undosed */
            g.shade_last_measured = 1;
            return;
        }
    }
    if (shading_gains && sh_cols > 0 && sh_rows > 0) {      /* the HAL's map */
        p->shading.have = 1;
        p->shading.cols = sh_cols;
        p->shading.rows = sh_rows;
        p->shading.cfa = p->cfa;                 /* map gain phases per arrangement */
        p->shading.gains = shading_gains;
    }
}

/* Copies the lens shading map out of a (transient) result into a new float
 * buffer, returning it and its grid size, or NULL if the result has none. */
static float *copy_shading(const ACameraMetadata *res, int *cols, int *rows)
{
    ACameraMetadata_const_entry e, sz;
    float *g2;
    uint32_t i;
    *cols = *rows = 0;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_SHADING_MAP_SIZE, &sz) != ACAMERA_OK ||
        sz.type != ACAMERA_TYPE_INT32 || sz.count != 2)
        return NULL;
    if (ACameraMetadata_getConstEntry(res, ACAMERA_STATISTICS_LENS_SHADING_MAP, &e) != ACAMERA_OK ||
        e.type != ACAMERA_TYPE_FLOAT)
        return NULL;
    *cols = sz.data.i32[0];
    *rows = sz.data.i32[1];
    if ((uint32_t)(*cols * *rows * 4) != e.count) { *cols = *rows = 0; return NULL; }
    g2 = malloc(e.count * sizeof *g2);
    if (!g2) { *cols = *rows = 0; return NULL; }
    for (i = 0; i < e.count; ++i) g2[i] = e.data.f[i];
    return g2;
}

/* Takes one RAW16 frame on the open session and saves:
 *   path         the pixels: uint16 little-endian, width x height, row-major,
 *                no padding (values are sensor counts, black ~64, white ~1023)
 *   path.json    image layout + static and per-frame metadata (see k_raw_*)
 *   focus        1 = lock AF + AE precapture first, 0 = shoot now
 *   exposure_ns, iso   manual exposure (see set_exposure); 0 = automatic
 *   variant      RF_V_* flags (0 = normal capture)
 *   path "-"     measure only: nothing is written (for exposure sweeps)
 * The report always includes "measured": the black-subtracted mean of the
 * central quarter of the frame, so the real exposure can be checked
 * without copying 25 MB around. */
/* Diagnosis (raw ... vres=KEY,...): the photo's own result, for vendor keys
 * that only a result carries (the gains the sensor applied, the shutter the
 * HAL chose...), so that what the camera really did can be told from what it
 * reports in the standard keys. On: the CLI sets the keys for one "raw" and
 * clears them after. Values printed by their type, at most 16 each; a key
 * the result lacks is "absent". */
IR_API void indraw_set_raw_vres(const uint32_t *tags, int n)
{
    int i;
    if (n < 0 || !tags) n = 0;
    if (n > (int)(sizeof g.raw_vres / sizeof g.raw_vres[0])) n = (int)(sizeof g.raw_vres / sizeof g.raw_vres[0]);
    for (i = 0; i < n; ++i) g.raw_vres[i] = tags[i];
    g.raw_vres_n = n;
}

/* "\"0x80060010\":[..],..." for the keys set above, from one result. */
static void vendor_results_json(const ACameraMetadata *meta, char *buf, size_t size)
{
    size_t len = 0;
    int k;
    buf[0] = '\0';
    for (k = 0; k < g.raw_vres_n && len + 64 < size; ++k) {
        ACameraMetadata_const_entry e;
        uint32_t i, n;
        int r;
        r = snprintf(buf + len, size - len, "%s\"0x%08x\":", k ? "," : "", (unsigned)g.raw_vres[k]);
        if (r < 0 || (size_t)r >= size - len) break;
        len += (size_t)r;
        if (ACameraMetadata_getConstEntry(meta, g.raw_vres[k], &e) != ACAMERA_OK) {
            r = snprintf(buf + len, size - len, "\"absent\"");
            if (r > 0 && (size_t)r < size - len) len += (size_t)r;
            continue;
        }
        n = e.count < 16 ? e.count : 16;
        if (len + 2 < size) buf[len++] = '[';
        for (i = 0; i < n && len + 32 < size; ++i) {
            const char *sep = i ? "," : "";
            switch (e.type) {
            case ACAMERA_TYPE_BYTE:     r = snprintf(buf + len, size - len, "%s%u", sep, e.data.u8[i]); break;
            case ACAMERA_TYPE_INT32:    r = snprintf(buf + len, size - len, "%s%d", sep, e.data.i32[i]); break;
            case ACAMERA_TYPE_FLOAT:    r = snprintf(buf + len, size - len, "%s%g", sep, e.data.f[i]); break;
            case ACAMERA_TYPE_INT64:    r = snprintf(buf + len, size - len, "%s%lld", sep, (long long)e.data.i64[i]); break;
            case ACAMERA_TYPE_DOUBLE:   r = snprintf(buf + len, size - len, "%s%g", sep, e.data.d[i]); break;
            case ACAMERA_TYPE_RATIONAL: r = snprintf(buf + len, size - len, "%s\"%d/%d\"", sep,
                                                     e.data.r[i].numerator, e.data.r[i].denominator); break;
            default:                    r = snprintf(buf + len, size - len, "%s\"?\"", sep); break;
            }
            if (r < 0 || (size_t)r >= size - len) break;
            len += (size_t)r;
        }
        r = snprintf(buf + len, size - len, "%s]", e.count > n ? ",\"...\"" : "");
        if (r > 0 && (size_t)r < size - len) len += (size_t)r;
    }
}

static int indraw_raw_impl(const char *path, const char *datetime, int focus_mode,
                  float focus_diopters, int ae_precapture, int64_t exposure_ns,
                  int iso, int variant, int timeout_ms, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1];
    AImage *img = NULL;
    uint8_t *data = NULL;
    int data_len = 0, err = 0, failed, fail_reason, dev_err, w_px = 0, h_px = 0, stride = 0, res_ok;
    int64_t img_ts = -1, res_ts = -1;
    double t0, t_3a, t_image, t_written;
    long frames_before, frames_during;
    double sum = 0.0, black = 64.0;
    long long n_px = 0, n_clip = 0;
    int white = 1023, save = strcmp(path ? path : "-", "-") != 0;
    int want_dng = save && path_is_dng(path);    /* .dng -> DNG, else raw16+json */
    ACameraMetadata *rmeta = NULL;                /* owned copy of this result    */
    char vres[1024] = "";                         /* raw ... vres=: their values, JSON */
    int64_t a_exposure = -1, a_frame = -1;        /* applied values, read from     */
    int a_iso = -1, a_fps0 = -1, a_fps1 = -1, a_control = -1; /* rmeta (not globals) */
    float a_focus = -1.0f;
    uint16_t *dng_px = NULL;                      /* contiguous copy for the DNG  */
    long chk_hist[3][64] = {{0}}; int chk_ok = 0;  /* the image's histogram, meter's bins (report) */
    int unwritten = -1;                           /* rows the HAL left unwritten (rawcheck.h) */
    float *sh_gains = NULL;
    int sh_cols = 0, sh_rows = 0;
    a3_report_t a3 = { "skipped", -1, -1 };
    ACameraMetadata_const_entry e;
    char side[1024];
    struct timespec dl;
    camera_status_t st;
    FILE *f;
    jw_t w;

    if (!path || !out || !out_size || timeout_ms <= 0) return IR_EARG;
    if (!g.session) return fail(out, out_size, IR_ESTATE, "raw", "camera not open", 0);
    if (!g.raw_request) return fail(out, out_size, IR_ESTATE, "raw", "session has no raw16 stream", 0);
    if (snprintf(side, sizeof side, "%s.json", path) >= (int)sizeof side)
        return fail(out, out_size, IR_EARG, "raw", "path too long", 0);
    if (set_exposure(g.raw_request, exposure_ns, iso, out, out_size)) return IR_EARG;
    set_variant(g.raw_request, variant);

    pthread_mutex_lock(&g.lock);                 /* forget any previous frame      */
    if (g.raw_image) { AImage_delete(g.raw_image); g.raw_image = NULL; }
    g.capture_failed = 0;
    g.result_ready = 0;
    g.captured_owed = save ? "captured kind=raw\n" : NULL;   /* a photo: owed */
    pthread_mutex_unlock(&g.lock);

    t0 = now_ms();
    prepare_capture(g.raw_request, focus_mode, focus_diopters, ae_precapture, focus_freeze_wanted(exposure_ns), &a3);
    t_3a = now_ms();
    if (variant & IR_V_PAUSE) preview_pause();
    pthread_mutex_lock(&g.lock);
    frames_before = g.preview_frames;
    pthread_mutex_unlock(&g.lock);
    lens_note("before");                         /* the lens just before the submit (log) */
    reqs[0] = g.raw_request;
    flash_arm(g.raw_request, exposure_ns > 0);
    st = ACameraCaptureSession_capture(g.session, &g_still_cbs, 1, reqs, NULL);
    flash_disarm(g.raw_request);
    af_release(focus_mode);                      /* release on every path below   */
    if (st != ACAMERA_OK) {
        if (variant & IR_V_PAUSE) preview_resume();
        return fail(out, out_size, IR_ECAPTURE, "capture", "capture refused", st);
    }

    /* A RAW is useless without its metadata: wait for BOTH image and result. */
    dl = deadline_in(timeout_ms);
    pthread_mutex_lock(&g.lock);
    while (!(g.raw_image && g.result_ready) && !g.capture_failed && !g.device_error)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    frames_during = g.preview_frames - frames_before;
    img = g.raw_image;
    g.raw_image = NULL;
    failed = g.capture_failed;
    fail_reason = g.capture_fail_reason;
    dev_err = g.device_error;
    res_ok = g.result_ready;                     /* read under the lock           */
    /* Copy the result under the lock: reading g.r_meta after unlocking would
     * race a later still capture overwriting it (safe today only because the
     * caller is single-threaded; this makes it robust regardless). */
    if (res_ok && g.r_meta) rmeta = ACameraMetadata_copy(g.r_meta);
    pthread_mutex_unlock(&g.lock);
    t_image = now_ms();
    lens_note("after");                          /* and once the image is in */
    if (variant & IR_V_PAUSE) preview_resume();  /* viewfinder back on            */
    if (img) captured_now();                     /* if the result has not already */

    if (!img || !res_ok) {
        if (img) AImage_delete(img);
        if (rmeta) ACameraMetadata_free(rmeta); /* may be NULL on this path     */
        if (failed) return fail(out, out_size, IR_ECAPTURE, "capture_failed", "camera reported failure", fail_reason);
        if (dev_err) return fail(out, out_size, IR_ECAPTURE, "device", "device error", dev_err);
        return fail(out, out_size, IR_ECAPTURE, "wait_raw", img ? "no capture result" : "timeout", timeout_ms);
    }

    /* Pixel buffer: plane 0, 2 bytes per pixel, rows may be padded (stride). */
    AImage_getTimestamp(img, &img_ts);
    /* Pair the image with its result NOW, on every path: a mismatch means a late
     * frame from an earlier capture, whose metadata (noise, neutral, shading)
     * must not be written into this file. Refuse it rather than lie. */
    if (rmeta && ACameraMetadata_getConstEntry(rmeta, ACAMERA_SENSOR_TIMESTAMP, &e) ==
            ACAMERA_OK && e.count)
        res_ts = e.data.i64[0];
    /* Read the applied values from rmeta (the under-lock copy), not the globals
     * that a later still capture could overwrite. */
    if (rmeta) {
        if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_SENSOR_EXPOSURE_TIME, &e) == ACAMERA_OK && e.count)
            a_exposure = e.data.i64[0];
        if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_SENSOR_FRAME_DURATION, &e) == ACAMERA_OK && e.count)
            a_frame = e.data.i64[0];
        if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_SENSOR_SENSITIVITY, &e) == ACAMERA_OK && e.count)
            a_iso = e.data.i32[0];
        if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_CONTROL_AE_TARGET_FPS_RANGE, &e) == ACAMERA_OK && e.count == 2)
            { a_fps0 = e.data.i32[0]; a_fps1 = e.data.i32[1]; }
        if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_CONTROL_MODE, &e) == ACAMERA_OK && e.count)
            a_control = e.data.u8[0];
        if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK && e.count)
            a_focus = isfinite(e.data.f[0]) ? e.data.f[0] : -1.0f;
        if (g.raw_vres_n > 0)                    /* raw ... vres=: while rmeta lives */
            vendor_results_json(rmeta, vres, sizeof vres);
    }
    if (save && res_ts != img_ts) {              /* measure-only may skip this    */
        AImage_delete(img);
        if (rmeta) ACameraMetadata_free(rmeta);
        return fail(out, out_size, IR_ECAPTURE, "raw_sync", "image/result timestamp mismatch", 0);
    }
    AImage_getWidth(img, &w_px);
    AImage_getHeight(img, &h_px);
    if (AImage_getPlaneData(img, 0, &data, &data_len) != AMEDIA_OK ||
        AImage_getPlaneRowStride(img, 0, &stride) != AMEDIA_OK ||
        w_px <= 0 || h_px <= 0 || stride < w_px * 2 ||
        (int64_t)stride * (h_px - 1) + w_px * 2 > data_len) {
        AImage_delete(img);
        if (rmeta) ACameraMetadata_free(rmeta);
        return fail(out, out_size, IR_ECAPTURE, "raw_data", "unexpected raw16 layout", data_len);
    }
    /* Measure the central quarter: mean above black, and clipped pixels. */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &e) ==
            ACAMERA_OK && e.count == 4)
        black = (e.data.i32[0] + e.data.i32[1] + e.data.i32[2] + e.data.i32[3]) / 4.0;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_WHITE_LEVEL, &e) ==
            ACAMERA_OK && e.count)
        white = e.data.i32[0];
    {
        int y, x;
        for (y = h_px / 4; y < 3 * h_px / 4; ++y) {
            const uint16_t *row = (const uint16_t *)(data + (size_t)y * stride);
            for (x = w_px / 4; x < 3 * w_px / 4; ++x) {
                sum += row[x];
                n_clip += row[x] >= white;
            }
            n_px += 3 * w_px / 4 - w_px / 4;
        }
    }
    /* A frame the HAL filled only in part (rawcheck.h): said in the reply
     * ("damaged"), the photo still written as before. */
    unwritten = raw_unwritten_rows(data, (size_t)stride, w_px, h_px, black);
    {   /* Meter vs photo: the same histogram as the RAW meter's (64 bins,
         * k_hist_edge, of (value - black) / (white - black)) on this image,
         * every 16th quad, by colour from the CFA; reported beside the
         * meter's last one so the app's RAW histogram can be checked. */
        ACameraMetadata_const_entry ce;
        int cfa = 3, c, x, y;
        double range = white - black;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT, &ce) == ACAMERA_OK && ce.count) cfa = ce.data.u8[0];
        if (g.checks && range > 0 && w_px >= 2 && h_px >= 2) {
            for (y = 0; y + 1 < h_px; y += 16) {
                const uint16_t *r0 = (const uint16_t *)(data + (size_t)y * stride), *r1 = (const uint16_t *)(data + (size_t)(y + 1) * stride);
                for (x = 0; x + 1 < w_px; x += 16) {
                    int q[4] = { r0[x], r0[x + 1], r1[x], r1[x + 1] }, v[3];
                    switch (cfa) {
                    case 0:  v[0] = q[0]; v[1] = (q[1] + q[2]) / 2; v[2] = q[3]; break;
                    case 1:  v[0] = q[1]; v[1] = (q[0] + q[3]) / 2; v[2] = q[2]; break;
                    case 2:  v[0] = q[2]; v[1] = (q[0] + q[3]) / 2; v[2] = q[1]; break;
                    default: v[0] = q[3]; v[1] = (q[1] + q[2]) / 2; v[2] = q[0]; break;
                    }
                    for (c = 0; c < 3; ++c) {
                        double nv = (v[c] - black) / range;
                        chk_hist[c][nv <= 0 ? 0 : nv >= 1 ? 63 : hist_bin(nv)]++;
                    }
                }
            }
            chk_ok = 1;
        }
    }
    if (want_dng) {
        /* Copy pixels (dropping row padding) and the shading map while the
         * image and result are still valid, then write the DNG. */
        int y;
        dng_px = malloc((size_t)w_px * h_px * 2);
        if (!dng_px) { AImage_delete(img); if (rmeta) ACameraMetadata_free(rmeta); return fail(out, out_size, IR_EFILE, "dng", "out of memory", 0); }
        for (y = 0; y < h_px; ++y)
            memcpy(dng_px + (size_t)y * w_px, data + (size_t)y * stride, (size_t)w_px * 2);
        sh_gains = copy_shading(rmeta, &sh_cols, &sh_rows);
    } else if (save) {
        err = write_rows(path, data, (size_t)w_px * 2, (size_t)stride, (size_t)h_px);
    }
    AImage_delete(img);                          /* buffer back to the reader      */
    if (focus_mode == IR_FOCUS_AUTO || focus_mode == IR_FOCUS_MACRO)
        send_trigger(ACAMERA_CONTROL_AF_TRIGGER_CANCEL,  /* end the one-shot scan */
                     ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);

    if (want_dng) {
        dng_params_t dp;
        char sw[32], dt[24];
        snprintf(sw, sizeof sw, "RAWfish-ir %s", IR_VERSION);
        dng_params_from(&dp, rmeta, dng_px, w_px, h_px, sh_gains, sh_cols, sh_rows,
                        a_exposure, a_iso, sw);
        if (datetime && datetime[0]) dp.datetime = datetime; /* caller's instant */
        else { exif_datetime(dt, sizeof dt); dp.datetime = dt; }
        err = dng_write(path, &dp);
        if (!err) write_dng_preview(path, &dp);       /* best effort: a thumbnail   */
        free(dng_px);
        free(sh_gains);
        if (err) { if (rmeta) ACameraMetadata_free(rmeta); return fail(out, out_size, IR_EFILE, "dng", err > 0 ? strerror(err) : "bad dng params", err); }
        goto report;                             /* no .json sidecar for DNG      */
    }
    if (err) { if (rmeta) ACameraMetadata_free(rmeta); return fail(out, out_size, IR_EFILE, "write", strerror(err), err); }

    /* Sidecar: layout, then everything needed to develop or wrap as DNG.
     * (res_ts was read and matched right after the capture.) */
    f = save ? fopen(side, "w") : NULL;
    if (!save) goto report;                      /* measure-only: no files        */
    if (!f) { if (rmeta) ACameraMetadata_free(rmeta); return fail(out, out_size, IR_EFILE, "sidecar", strerror(errno), errno); }
    /* make / model / orientation since 0.1.1: the PC converter
     * (scripts/raw16-to-dng.py) wrote "Jolla Phone 2" and no rotation for
     * every phone (October 2026 audit) */
    fprintf(f, "{\n  \"indraw\": \"%s\",\n  \"camera_id\": \"%s\",\n"
               "  \"make\": \"%s\",\n  \"model\": \"%s\",\n  \"photo_orientation\": %d,\n"
               "  \"layout\": {\"format\": \"uint16le\", \"width\": %d, \"height\": %d, "
               "\"source_row_stride\": %d},\n  \"image_timestamp\": %lld,\n"
               "  \"matches_result\": %s,\n  \"static\": {",
            IR_VERSION, g.camera_id, g.make, g.model, (int)photo_orientation_deg(), w_px, h_px, stride, (long long)img_ts,
            res_ts == img_ts ? "true" : "false");
    dump_tags(f, g.chars, k_raw_static, sizeof k_raw_static / sizeof k_raw_static[0]);
    fputs("\n  },\n  \"result\": {", f);
    dump_tags(f, rmeta, k_raw_result, sizeof k_raw_result / sizeof k_raw_result[0]);
    fputs("\n  }\n}\n", f);
    if (fclose(f) != 0) { if (rmeta) ACameraMetadata_free(rmeta); return fail(out, out_size, IR_EFILE, "sidecar", strerror(errno), errno); }
report:
    if (rmeta) ACameraMetadata_free(rmeta);      /* done with the result copy     */
    rmeta = NULL;
    t_written = now_ms();
    if (save) emit_written(want_dng ? "dng" : "raw16", path);

    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"path\":");
    jw_str(&w, path);                            /* JSON-escaped path            */
    jw_add(&w, ",\"sidecar\":");
    jw_str(&w, want_dng ? "-" : (save ? side : "-")); /* escaped sidecar path    */
    jw_add(&w, ",\"size\":[%d,%d],"
               "\"bytes\":%lld,\"3a\":{\"result\":\"%s\",\"ae\":\"%s\",\"af\":\"%s\"},"
               "\"ms\":{\"3a\":%.1f,\"image\":%.1f,\"written\":%.1f},"
               "\"applied\":{\"exposure_ns\":%lld,\"frame_ns\":%lld,\"iso\":%d,\"fps_range\":[%d,%d],"
               "\"control\":%d,\"focus_diopters\":%.3f,"
               "\"matches_image\":%s},\"requested\":{\"exposure_ns\":%lld,\"iso\":%d},"
               "\"measured\":{\"center_mean\":%.2f,\"center_clip_pct\":%.3f},"
               "\"preview_frames_during\":%ld,",
           w_px, h_px,
           save ? (long long)w_px * h_px * 2 : 0LL, a3.result,
           ae_state_name(a3.ae), af_state_name(a3.af),
           t_3a - t0, t_image - t0, t_written - t0,
           (long long)a_exposure, (long long)a_frame, a_iso, a_fps0, a_fps1,
           a_control, a_focus,
           res_ts == img_ts ? "true" : "false", (long long)exposure_ns, iso,
           n_px ? sum / n_px - black : -1.0, n_px ? 100.0 * n_clip / n_px : -1.0, frames_during);
    if (raw_damaged(unwritten, h_px))
        jw_add(&w, "\"damaged\":\"%d of %d rows unwritten\",", unwritten, h_px);
    if (vres[0]) jw_add(&w, "\"vendor_results\":{%s},", vres);
    if (chk_ok) {   /* meter vs photo (computed above, while the image was ours) */
        int c, i;
        long mh[3][64];                          /* the meter's, copied under the lock (its thread writes it) */
        pthread_mutex_lock(&g.lock);
        memcpy(mh, g.meter_last_hist, sizeof mh);
        pthread_mutex_unlock(&g.lock);
        jw_add(&w, "\"check\":{\"meter_hist\":\"");
        for (c = 0; c < 3; ++c) { for (i = 0; i < 64; ++i) jw_add(&w, "%s%ld", i ? "," : "", mh[c][i]); if (c < 2) jw_add(&w, ";"); }
        jw_add(&w, "\",\"photo_hist\":\"");
        for (c = 0; c < 3; ++c) { for (i = 0; i < 64; ++i) jw_add(&w, "%s%ld", i ? "," : "", chk_hist[c][i]); if (c < 2) jw_add(&w, ";"); }
        jw_add(&w, "\",\"black\":%.1f,\"white\":%d},", black, white);
    }
    add_variant(&w, variant);
    jw_add(&w, "}");
    return IR_OK;
}

/* Sensor white (saturation) level, with a sane default. */
static int white_level(void)
{
    ACameraMetadata_const_entry e;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_WHITE_LEVEL, &e) == ACAMERA_OK && e.count)
        return e.data.i32[0];
    return 1023;
}

/* One RAW16 capture on the open session, for stacking. On success returns 0,
 * hands the image out through *img (caller deletes it) and fills *stride, *w,
 * *h. On failure returns an RF_E* code and writes the JSON error into out.
 * The exposure/variant are already set on g.raw_request by the caller. */
static int capture_one_raw(int timeout_ms, AImage **img, int *w, int *h, int *stride,
                           char *out, size_t out_size)
{
    ACaptureRequest *reqs[1] = { g.raw_request };
    int data_len = 0, failed, dev_err, res_ok, fail_reason;
    uint8_t *data = NULL;
    struct timespec dl;
    camera_status_t st;

    pthread_mutex_lock(&g.lock);
    if (g.raw_image) { AImage_delete(g.raw_image); g.raw_image = NULL; }
    g.capture_failed = 0;
    g.result_ready = 0;
    g.captured_owed = NULL;                  /* a stack frame / a burst signals by itself */
    pthread_mutex_unlock(&g.lock);

    st = ACameraCaptureSession_capture(g.session, &g_still_cbs, 1, reqs, NULL);
    if (st != ACAMERA_OK) return fail(out, out_size, IR_ECAPTURE, "capture", "capture refused", st);

    dl = deadline_in(timeout_ms);
    pthread_mutex_lock(&g.lock);
    while (!(g.raw_image && g.result_ready) && !g.capture_failed && !g.device_error)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    *img = g.raw_image;
    g.raw_image = NULL;
    failed = g.capture_failed;
    fail_reason = g.capture_fail_reason;
    dev_err = g.device_error;
    res_ok = g.result_ready;
    pthread_mutex_unlock(&g.lock);

    if (!*img || !res_ok) {
        int had_image = (*img != NULL);          /* note it before we free *img   */
        if (*img) { AImage_delete(*img); *img = NULL; }
        if (failed) return fail(out, out_size, IR_ECAPTURE, "capture_failed", "camera reported failure", fail_reason);
        if (dev_err) return fail(out, out_size, IR_ECAPTURE, "device", "device error", dev_err);
        return fail(out, out_size, IR_ECAPTURE, "wait_raw",
                    had_image ? "no capture result" : "timeout", timeout_ms);
    }
    /* Make sure the result belongs to this image: compare their timestamps.
     * A mismatch means a frame was dropped or reordered, which would silently
     * pair pixels with the wrong metadata. */
    {
        int64_t img_ts = -1, res_ts = -1;
        ACameraMetadata_const_entry te;
        AImage_getTimestamp(*img, &img_ts);
        if (g.r_meta && ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_SENSOR_TIMESTAMP, &te) ==
                ACAMERA_OK && te.count) res_ts = te.data.i64[0];
        if (img_ts != res_ts) {
            AImage_delete(*img);
            *img = NULL;
            return fail(out, out_size, IR_ECAPTURE, "raw_sync", "image/result timestamp mismatch", 0);
        }
    }
    AImage_getWidth(*img, w);
    AImage_getHeight(*img, h);
    if (AImage_getPlaneData(*img, 0, &data, &data_len) != AMEDIA_OK ||
        AImage_getPlaneRowStride(*img, 0, stride) != AMEDIA_OK ||
        *w <= 0 || *h <= 0 || *stride < *w * 2 ||
        (int64_t)*stride * (*h - 1) + *w * 2 > data_len) {
        AImage_delete(*img);
        *img = NULL;
        return fail(out, out_size, IR_ECAPTURE, "raw_data", "unexpected raw16 layout", data_len);
    }
    return IR_OK;
}

/* Applies sensor-capability CORRECTIONS from a device override profile
 * (nature 2 in docs/DEVICE-PROFILES.md). The Sailfish side parses
 * override-hal.json and passes typed values here, so the bridge needs no JSON
 * parser and the correction is explicit and atomic. Each argument is 0 / <=0
 * for "no override, keep what the HAL/our constants say".
 *   observed_shutter_max_ns  the real single-exposure ceiling found by testing;
 *                            overrides the built-in 1/2 s stacking sub-frame max
 * Must be called after indraw_open (it stores into the open session's state). */
/* observed_iso_max (device profile, per camera): the highest ISO a manual
 * exposure may ask for, when testing showed the camera takes more than its
 * declared SENSITIVITY_RANGE (0 = the declared range). Whether the HAL
 * really applies it shows in each photo's report: "requested" against
 * "applied". Set before the stream starts (the caps carry it). */
/* observed_exposure_max_ns (device profile, per camera): the longest single
 * exposure a manual request may ask for, when testing showed the camera
 * takes more than its declared EXPOSURE_TIME_RANGE (0 = the declared
 * range). It raises the declared maximum; observed_shutter_max_ns, the
 * ceiling before stacking, still applies under it. */
IR_API int indraw_set_exposure_max(int64_t exp_max_ns, char *out, size_t out_size)
{
    jw_t w;
    g.override_exp_max_ns = exp_max_ns > 0 ? exp_max_ns : 0;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"observed_exposure_max_ns\":%lld}", (long long)g.override_exp_max_ns);
    return IR_OK;
}

/* Device profile, per camera: focus_max_diopters, the lens' real closest
 * stop when it is below the declared LENS_INFO_MINIMUM_FOCUS_DISTANCE (the
 * JP2's 18 mm declares 20 and stops near 9: from 20 the lens is at 9.01 at
 * once); and touch_focus 0, a camera whose autofocus a touch cannot drive
 * (the 18 mm: its search goes one way only and misses the sharp position,
 * logs of 15 Nov). 0 / 1 = nothing changed. Set before the caps. */
IR_API int indraw_set_focus_profile(float focus_max_d, int touch_focus, int step_pct, char *out, size_t out_size)
{
    jw_t w;
    g.override_focus_max_d = focus_max_d > 0 ? focus_max_d : 0;
    g.no_touch_focus = touch_focus == 0;
    g.focus_step_pct = step_pct > 0 && step_pct < 50 ? step_pct : 0;   /* focus_step_percent: the manual steps (controller) */
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"focus_max_diopters\":%.2f,\"touch_focus\":%d,\"focus_step_pct\":%d}",
           g.override_focus_max_d, !g.no_touch_focus, g.focus_step_pct);
    return IR_OK;
}

IR_API int indraw_set_iso_max(int iso_max, char *out, size_t out_size)
{
    jw_t w;
    g.override_iso_max = iso_max > 0 ? iso_max : 0;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"observed_iso_max\":%d}", g.override_iso_max);
    return IR_OK;
}

IR_API int indraw_set_override(int64_t observed_shutter_max_ns, int64_t min_frame_ns,
                               char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.manager) return fail(out, out_size, IR_ESTATE, "override", "camera not open", 0);
    g.override_shutter_max_ns = observed_shutter_max_ns > 0 ? observed_shutter_max_ns : 0;
    g.override_min_frame_ns = min_frame_ns > 0 ? min_frame_ns : 0;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"observed_shutter_max_ns\":%lld,\"min_frame_ns\":%lld}",
           (long long)g.override_shutter_max_ns, (long long)g.override_min_frame_ns);
    return IR_OK;
}

/* Sets the preview-aid thresholds (device-tunable, from override-hal.json via
 * the CLI): the peaking edge gradient, and the zebra clipping level for jpg
 * (0..255 on the 8-bit viewfinder) and for raw (per-mille of the white level:
 * how close to saturation the RAW must be). 0 keeps the built-in default
 * (peak 40, zebra jpg 250, zebra raw 992). Published in caps for the UI. */
IR_API int indraw_set_aids_override(int64_t peak_edge, int64_t zebra_jpeg, int64_t zebra_raw,
                                    int64_t peak_width, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    g.override_peak_edge = peak_edge > 0 ? peak_edge : 0;
    g.override_zebra_jpeg = zebra_jpeg > 0 ? zebra_jpeg : 0;
    g.override_zebra_raw = zebra_raw > 0 ? zebra_raw : 0;
    g.override_peak_width = peak_width > 0 ? peak_width : 0;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"peak_edge\":%lld,\"zebra_jpeg\":%lld,\"zebra_raw\":%lld,\"peak_width\":%lld}",
           (long long)g.override_peak_edge, (long long)g.override_zebra_jpeg, (long long)g.override_zebra_raw,
           (long long)g.override_peak_width);
    return IR_OK;
}

/* Sets the focus calibration table: `n` points mapping a real focus diopter
 * (1/metres, 0 = infinity) to the diopter to send the HAL. The Sailfish side
 * parses the table from override-hal.json and passes it here, so the bridge
 * stays JSON-free. Points must be given ascending by real diopter; up to 16.
 * n = 0 clears the table (back to the 1:1 uncalibrated mapping). */
IR_API int indraw_set_focus_calibration(const float *real_d, const float *hal_d, int n,
                                        char *out, size_t out_size)
{
    jw_t w;
    int i;
    if (!out || !out_size) return IR_EARG;
    if (!g.manager) return fail(out, out_size, IR_ESTATE, "focus_cal", "camera not open", 0);
    if (n < 0) n = 0;
    if (n > 16) n = 16;
    /* The table must be usable by focus_translate / focus_untranslate: real
     * diopters strictly increasing, lens values non-decreasing with them (a
     * lens does not go the other way). Anything else is refused as a whole
     * rather than interpolated into nonsense (an audit's point, 0.47.15). */
    for (i = 0; i < n; ++i) {
        if (!(real_d[i] >= 0) || !(hal_d[i] >= 0))
            return fail(out, out_size, IR_EARG, "focus_cal", "negative or NaN point", i);
        if (i > 0 && !(real_d[i] > real_d[i - 1]))
            return fail(out, out_size, IR_EARG, "focus_cal", "real diopters must increase", i);
        if (i > 0 && hal_d[i] < hal_d[i - 1])
            return fail(out, out_size, IR_EARG, "focus_cal", "lens values must not decrease", i);
    }
    pthread_mutex_lock(&g.lock);                    /* focus_untranslate reads it on the callbacks */
    g.focus_cal_n = n;
    for (i = 0; i < n; ++i) { g.focus_cal_real[i] = real_d[i]; g.focus_cal_hal[i] = hal_d[i]; }
    pthread_mutex_unlock(&g.lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"focus_calibration_points\":%d}", n);
    return IR_OK;
}

/* Long exposure by stacking. The HAL caps a real single exposure near 1/2 s
 * (longer requests are wrong or never arrive), so a "film-equivalent" exposure
 * is built from many sub-frames summed into 16-bit pixels, with the DNG's
 * black/white levels scaled to match -- a lossless brute sum, correct exposure.
 *   path         .dng -> a DNG; else uint32 sum pixels + path.json
 *   film_ns      wanted film-equivalent exposure; it sets the BRIGHTNESS. The
 *                frame count is film_ns / sub_ns.
 *   sub_ns       per-frame exposure (0 -> 500 ms, the measured safe maximum);
 *                shorter sub-frames clip highlights later, at the cost of more
 *                frames for the same film_ns
 *   iso          manual ISO (0 -> sensor minimum)
 * N = film_ns / sub_ns frames are summed: the written pixels carry the
 * brightness of film_ns (docs/STACKING.md).
 * Each frame is manual-exposure with AE off; AF is turned OFF for the whole
 * burst so the focus cannot drift. The preview is paused throughout. */
static int indraw_stack_impl(const char *path, const char *datetime, int64_t film_ns, int64_t sub_ns,
                    int iso, char *out, size_t out_size)
{
    /* Per-frame ceiling: the device override (observed_shutter_max_ns) if set,
     * else the built-in 1/2 s that we proved exact on the JP2. This is the one
     * value that is hardware-specific, so it comes from the device profile. */
    const int64_t SAFE_SUB = g.override_shutter_max_ns > 0 ? g.override_shutter_max_ns : 500000000;
    AImage *img = NULL;
    uint32_t *acc = NULL;
    uint8_t *data = NULL;
    int w = 0, h = 0, i, n, rc = IR_OK;
    int64_t base;                                  /* frame count (int64)           */
    int aborted = 0;                               /* stopped early (indraw_request_abort) */
    int want_dng = path_is_dng(path);
    double base_eff;                               /* frames of light in the result */
    double blk_sum[4] = { 0, 0, 0, 0 };            /* sum of every frame's black, per CFA phase */
    int blk_frames = 0;                            /* frames whose black was added  */
    int n_damaged = 0;                             /* frames the HAL filled only in part (rawcheck.h) */
    char dmg[48] = "";                             /* ,"damaged_frames":N for the reply, if any */
    double black = 64.0, peak = 0.0;
    float *sh_gains = NULL;
    int sh_cols = 0, sh_rows = 0;
    ACameraMetadata *first_meta = NULL;           /* owned copy of frame 0 result  */
    int64_t img_ts = -1, res_ts = -1;
    double t0, t_written;
    long long n_sat = 0;
    char side[1024], tmp[1024];
    ACameraMetadata_const_entry e;
    FILE *f;
    jw_t w_;

    if (!path || !out || !out_size || film_ns <= 0) return IR_EARG;
    if (!g.session || !g.raw_request)
        return fail(out, out_size, IR_ESTATE, "stack", "camera not open with a raw16 stream", 0);
    if (!strcmp(path, "-")) return fail(out, out_size, IR_EARG, "stack", "needs a real path", 0);
    if (snprintf(side, sizeof side, "%s.json", path) >= (int)sizeof side ||
        snprintf(tmp, sizeof tmp, "%s.part", path) >= (int)sizeof tmp)
        return fail(out, out_size, IR_EARG, "stack", "path too long", 0);
    if (sub_ns <= 0) sub_ns = SAFE_SUB;
    if (sub_ns > SAFE_SUB) sub_ns = SAFE_SUB;    /* never above the safe maximum   */
    base = (film_ns + sub_ns - 1) / sub_ns;      /* the frames set the brightness (int64) */
    if (base < 1) base = 1;
    /* 4096 frames: 34 min at 1/2 s (32-bit accumulator:
     * 4096 x 1023 fits with room). Beyond that the per-frame HAL latency and
     * the heat make it a bad idea. */
    if (base > 4096)                             /* test in int64, before the cast */
        return fail(out, out_size, IR_EARG, "stack", "too many frames (max 4096)", 4096);
    n = (int)base;
    base_eff = (double)base;
    /* How the stack becomes a DNG: see the "if (want_dng)" block below. */

    /* Validate the manual exposure FIRST, so invalid params don't waste an AF. */
    if (set_exposure(g.raw_request, sub_ns, iso, out, out_size)) return IR_EARG;
    /* FREEZE the focus where the live preview has it (the HOLD rule of
     * set_focus): no scan here, the point was made before the shot (circle,
     * continuous, or the distance), as for a photo. Without a position, AF off
     * had sent the lens to infinity mid-stack. */
    set_focus(g.raw_request, IR_FOCUS_HOLD, 0);
    g_abort = 0;
    {   /* the stack starts: the interface shows its progress from here (it
         * no longer sees the "stack" command itself: the controller issues it) */
        char ev[64];
        snprintf(ev, sizeof ev, "stack_start n=%d\n", n);
        emit_event(ev);
    }
    set_variant(g.raw_request, 0);
    preview_pause();
    t0 = now_ms();

    for (i = 0; i < n; ++i) {
        int cw, ch, cs;
        char ev[128];
        if (g_abort) {                                   /* keep what we have      */
            aborted = 1;
            if (i == 0) { rc = fail(out, out_size, IR_ECAPTURE, "stack", "aborted before the first frame", 0); goto done; }
            break;
        }
        rc = capture_one_raw(10000, &img, &cw, &ch, &cs, out, out_size);
        if (rc) goto done;                       /* out already holds the error    */
        /* Progress for the UI: frame i+1 of n, elapsed so far. */
        snprintf(ev, sizeof ev, "progress kind=stack frame=%d n=%d elapsed_ms=%.0f\n", i + 1, n, now_ms() - t0);
        emit_event(ev);
        if (i == 0) {                            /* first frame sets the geometry  */
            w = cw; h = ch;
            acc = calloc((size_t)w * h, sizeof *acc);
            if (!acc) { rc = fail(out, out_size, IR_EFILE, "stack", "out of memory", 0); AImage_delete(img); img = NULL; goto done; }
            AImage_getTimestamp(img, &img_ts);
            if (ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_SENSOR_TIMESTAMP, &e) == ACAMERA_OK && e.count)
                res_ts = e.data.i64[0];
            /* Own a copy of the first frame's result and shading: g.r_meta is
             * overwritten by every later frame, so the DNG/sidecar must not read
             * it directly. */
            first_meta = ACameraMetadata_copy(g.r_meta);
            if (want_dng) sh_gains = copy_shading(g.r_meta, &sh_cols, &sh_rows);  /* first frame */
        } else if (cw != w || ch != h) {         /* geometry must not change       */
            AImage_delete(img);
            img = NULL;                          /* avoid a double free at done:  */
            rc = fail(out, out_size, IR_ECAPTURE, "stack", "frame size changed mid-burst", 0);
            goto done;
        }
        {
            int y, x, data_len = 0, cs = 0;
            if (AImage_getPlaneData(img, 0, &data, &data_len) != AMEDIA_OK ||
                AImage_getPlaneRowStride(img, 0, &cs) != AMEDIA_OK ||
                cs < w * 2 || (int64_t)cs * (h - 1) + w * 2 > data_len) {
                AImage_delete(img);
                img = NULL;                      /* avoid a double free at done:  */
                rc = fail(out, out_size, IR_ECAPTURE, "stack", "unexpected raw16 layout mid-burst", 0);
                goto done;
            }
            {   /* a frame the HAL filled only in part: counted for the reply,
                 * summed as before (rawcheck.h) */
                ACameraMetadata_const_entry be;
                double sb = 64.0;
                if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &be) == ACAMERA_OK && be.count == 4)
                    sb = (be.data.i32[0] + be.data.i32[1] + be.data.i32[2] + be.data.i32[3]) / 4.0;
                if (raw_damaged(raw_unwritten_rows(data, (size_t)cs, w, h, sb), h)) ++n_damaged;
            }
            for (y = 0; y < h; ++y) {             /* sum into the 32-bit accumulator */
                const uint16_t *src = (const uint16_t *)(data + (size_t)y * cs);
                uint32_t *dst = acc + (size_t)y * w;
                for (x = 0; x < w; ++x) dst[x] += src[x];  /* 4096 x 1023 fits in 32 bits */
            }
            /* This frame's black level, per CFA phase: the HAL's per-frame
             * measure (SENSOR_DYNAMIC_BLACK_LEVEL, from the sensor's optical
             * black rows) when it gives one, else the static pattern. The black
             * drifts with temperature over a long stack; removing each frame's
             * own black, not N times the first one, keeps the shadows neutral. */
            {
                ACameraMetadata_const_entry be;
                int k;
                if (ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_SENSOR_DYNAMIC_BLACK_LEVEL, &be) == ACAMERA_OK && be.count == 4) {
                    for (k = 0; k < 4; ++k) blk_sum[k] += be.data.f[k];
                } else if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &be) == ACAMERA_OK && be.count == 4) {
                    for (k = 0; k < 4; ++k) blk_sum[k] += be.data.i32[k];
                } else {
                    for (k = 0; k < 4; ++k) blk_sum[k] += 64.0;   /* last resort, logged as such below */
                }
                blk_frames++;
            }
        }
        AImage_delete(img);                       /* back to the reader before next */
        img = NULL;
    }
    preview_resume();
    emit_event("captured kind=stack\n");           /* last sub-frame exposed        */
    {
        /* Tell the UI how it went (frames, time: it refines its estimates). An
         * abort leaves `i` of n frames in the sum: the picture is then a stack
         * of i frames, as bright as i sub-frames, and every level and the EXIF
         * exposure follow that. */
        char ev[160];
        snprintf(ev, sizeof ev, "stack_done frames=%d n=%d aborted=%d ms=%.0f\n", aborted ? i : n, n, aborted, now_ms() - t0);
        emit_event(ev);
        if (aborted) {
            base_eff = (double)i;
            n = i;
            film_ns = (int64_t)(base_eff * (double)sub_ns + 0.5);
            base = (int64_t)(base_eff + 0.5);              /* reports (int64)      */
        }
    }

    /* Stats on the summed centre: peak value and saturated-input pixels. */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &e) ==
            ACAMERA_OK && e.count == 4)
        black = (e.data.i32[0] + e.data.i32[1] + e.data.i32[2] + e.data.i32[3]) / 4.0;
    {
        int y, x;
        for (y = h / 4; y < 3 * h / 4; ++y)
            for (x = w / 4; x < 3 * w / 4; ++x) {
                uint32_t v = acc[(size_t)y * w + x];
                if (v > peak) peak = v;
            }
    }

    if (want_dng) {
        /* A stack is written as ONE long exposure would be (summing and
         * averaging calibrated frames give the same signal-to-noise ratio; the
         * sum keeps the brightness of the total exposure -- docs/STACKING.md).
         * The sum holds the light of n frames plus n black pedestals. Per pixel,
         * with Bk = this CFA phase's black of frame k (its own measured black):
         *     v = sum - sum_k Bk               -> n frames of light, no black
         *     v = min(v, W - B)                -> what saturates, saturates
         *     out = scale x (v + B)            -> one black B on top
         * B and W are the single frame's black and white (from frame 0), and
         * `scale` = the largest integer with scale x W <= 65535 (64 for a
         * 10-bit sensor): the DNG's black and white are multiplied by the same
         * factor, so a raw developer sees exactly the same picture, but the
         * fractions left by the per-frame blacks are
         * kept instead of being rounded to whole sensor units.
         * Earlier versions scaled black/white by the frame count (a developer
         * then cancels the gain: a Σ8s as bright as 1/2 s) or kept one black
         * under n pedestals (lifted, magenta shadows).
         * Noise profile: in units of the single-frame range the shot term is
         * unchanged by the sum, the read term grows with the frames.
         * EXIF exposure = the photo-equivalent. */
        dng_params_t dp;
        uint16_t *px16 = malloc((size_t)w * h * 2);
        char sw[32], dt[24];
        int y, x, k, scale;
        if (!px16) { rc = fail(out, out_size, IR_EFILE, "stack", "out of memory", 0); goto done; }
        snprintf(sw, sizeof sw, "RAWfish-ir %s", IR_VERSION);
        /* Metadata (levels, matrices, noise) from the first frame. */
        dng_params_from(&dp, first_meta ? first_meta : g.r_meta, px16, w, h,
                        sh_gains, sh_cols, sh_rows, (int64_t)(base_eff * sub_ns + 0.5), g.r_iso, sw);
        if (datetime && datetime[0]) dp.datetime = datetime; /* caller's instant */
        else { exif_datetime(dt, sizeof dt); dp.datetime = dt; }
        scale = dp.white > 0 ? 65535 / dp.white : 1;
        if (scale < 1) scale = 1;
        if (scale > 64) scale = 64;
        {
            const double W = dp.white;
            double B[4], blk_frame_sum[4];
            for (k = 0; k < 4; ++k) {
                B[k] = dp.have_black4 ? dp.black4[k] : dp.black;
                /* Frames summed so far (an abort leaves fewer than n). */
                blk_frame_sum[k] = blk_frames > 0 ? blk_sum[k] * ((double)n / blk_frames) : B[k] * n;
            }
            for (y = 0; y < h; ++y)
                for (x = 0; x < w; ++x) {
                    const int ph = ((y & 1) << 1) | (x & 1);
                    double v = (double)acc[(size_t)y * w + x] - blk_frame_sum[ph];
                    if (v < -B[ph]) v = -B[ph];            /* never below 0 in the file */
                    if (v > W - B[ph]) v = W - B[ph];      /* saturation, as one exposure */
                    v = scale * (v + B[ph]);
                    px16[(size_t)y * w + x] = (uint16_t)(v + 0.5);
                }
        }
        /* The DNG's levels follow the same scale (normalisation unchanged). */
        dp.black = dp.black * scale;
        dp.white = dp.white * scale;
        if (dp.have_black4) for (k = 0; k < 4; ++k) dp.black4[k] = dp.black4[k] * scale;
        if (dp.have_noise) dp.noise[1] *= base_eff;       /* the read-noise term, once a frame */
        rc = dng_write(path, &dp);
        if (!rc) write_dng_preview(path, &dp);        /* best effort: a thumbnail   */
        free(px16);
        if (rc) { rc = fail(out, out_size, IR_EFILE, "dng", rc > 0 ? strerror(rc) : "bad dng params", rc); goto done; }
        t_written = now_ms();
        emit_written("dng", path);                     /* like any other photo       */
        if (n_damaged) snprintf(dmg, sizeof dmg, ",\"damaged_frames\":%d", n_damaged);
        jw_init(&w_, out, out_size);
        jw_add(&w_, "{\"ok\":true,\"path\":");
        jw_str(&w_, path);                       /* JSON-escaped path            */
        jw_add(&w_, ",\"sidecar\":\"-\",\"size\":[%d,%d],\"bytes\":%lld,"
                    "\"frames\":%d%s,\"sub_exposure_ns\":%lld,"
                    "\"film_exposure_ns\":%lld,\"iso\":%d,"
                    "\"equiv\":{\"brightness_ns\":%lld,\"noise_like_ns\":%lld},"
                    "\"saturated\":%s,\"ms\":{\"total\":%.1f}}",
               w, h, (long long)w * h * 2, n, dmg, (long long)sub_ns,
               (long long)(base * sub_ns), g.r_iso,
               /* brightness equivalent: the film exposure (base frames) */
               (long long)(base * sub_ns),
               /* noise equivalent: a single exposure of the whole stacked time */
               (long long)sub_ns * n,
               /* a summed pixel saturates if every input frame clipped */
               (peak >= (double)white_level() * n) ? "true" : "false",
               t_written - t0);
        goto done;
    }

    /* Write the 32-bit sum (little-endian), row by row, via <path>.part. */
    f = fopen(tmp, "wb");
    if (!f) { rc = fail(out, out_size, IR_EFILE, "write", strerror(errno), errno); goto done; }
    {
        int y, x, werr = 0;
        for (y = 0; y < h && !werr; ++y) {
            for (x = 0; x < w; ++x) {
                uint32_t v = acc[(size_t)y * w + x];
                uint8_t b4[4] = { v, v >> 8, v >> 16, v >> 24 };
                if (fwrite(b4, 1, 4, f) != 4) werr = 1;
            }
        }
        if (fclose(f) != 0) werr = 1;
        if (werr) { unlink(tmp); rc = fail(out, out_size, IR_EFILE, "write", "short write", 0); goto done; }
    }
    if (rename(tmp, path) != 0) { rc = fail(out, out_size, IR_EFILE, "write", strerror(errno), errno); goto done; }

    f = fopen(side, "w");
    if (!f) { rc = fail(out, out_size, IR_EFILE, "sidecar", strerror(errno), errno); goto done; }
    fprintf(f, "{\n  \"indraw\": \"%s\",\n  \"camera_id\": \"%s\",\n"
               "  \"make\": \"%s\",\n  \"model\": \"%s\",\n  \"photo_orientation\": %d,\n"
               "  \"layout\": {\"format\": \"uint32le\", \"width\": %d, \"height\": %d},\n"
               "  \"stack\": {\"frames\": %d, \"sub_exposure_ns\": %lld, "
               "\"film_exposure_ns\": %lld, \"iso\": %d},\n"
               "  \"image_timestamp\": %lld,\n  \"matches_result\": %s,\n  \"static\": {",
            IR_VERSION, g.camera_id, g.make, g.model, (int)photo_orientation_deg(), w, h, n, (long long)sub_ns,
            (long long)(base * sub_ns), g.r_iso,
            (long long)img_ts, res_ts == img_ts ? "true" : "false");
    dump_tags(f, g.chars, k_raw_static, sizeof k_raw_static / sizeof k_raw_static[0]);
    fputs("\n  },\n  \"result\": {", f);          /* metadata of the FIRST frame    */
    dump_tags(f, first_meta ? first_meta : g.r_meta, k_raw_result,
              sizeof k_raw_result / sizeof k_raw_result[0]);
    fputs("\n  }\n}\n", f);
    if (fclose(f) != 0) { rc = fail(out, out_size, IR_EFILE, "sidecar", strerror(errno), errno); goto done; }

    /* A summed pixel saturates if any input frame was clipped: white x frames. */
    {
        double full = ((double)white_level() - black) * n;
        n_sat = full > 0 && peak - black * n >= full ? 1 : 0;
    }
    t_written = now_ms();
    emit_written(path_is_dng(path) ? "dng" : "stack", path);
    jw_init(&w_, out, out_size);
    jw_add(&w_, "{\"ok\":true,\"path\":");
    jw_str(&w_, path);                           /* JSON-escaped path            */
    jw_add(&w_, ",\"sidecar\":");
    jw_str(&w_, side);                           /* escaped sidecar path         */
    if (n_damaged) snprintf(dmg, sizeof dmg, ",\"damaged_frames\":%d", n_damaged);
    jw_add(&w_, ",\"size\":[%d,%d],"
                "\"bytes\":%lld,\"frames\":%d%s,\"sub_exposure_ns\":%lld,"
                "\"film_exposure_ns\":%lld,\"iso\":%d,\"peak_above_black\":%.0f,"
                "\"saturated\":%s,\"ms\":{\"total\":%.1f}}",
           w, h, (long long)w * h * 4, n, dmg, (long long)sub_ns,
           (long long)(base * sub_ns), g.r_iso, peak - black * n,
           n_sat ? "true" : "false", t_written - t0);

done:
    free(acc);
    free(sh_gains);
    if (first_meta) ACameraMetadata_free(first_meta);
    if (img) AImage_delete(img);
    if (g.af_continuous) {                       /* restore continuous AF on every path */
        uint8_t af_cont = ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE;
        ACaptureRequest_setEntry_u8(g.raw_request, ACAMERA_CONTROL_AF_MODE, 1, &af_cont);
    }
    preview_resume();                            /* harmless if already running    */
    return rc;
}

/* ---- The HDR photo (android/hdrmerge.h) ----------------------------------------
 * Google's "HDR+ with Bracketing" (2021), as far as a phone without a RAW
 * ring buffer can follow it: five SHORT frames, the same exposure, short
 * enough that the highlights do not clip, then one LONG frame for the
 * shadows (Google: five short frames from the viewfinder before the press,
 * one long after it; here all six after the press). Aligned and merged in
 * hdrmerge.h, written as ONE DNG at the short frames' scale, with
 * BaselineExposure saying how many stops under the viewfinder that is.
 *
 * The short frames' exposure: Google chooses it from about 4 500 example
 * scenes (HDR+, 2016), which we do not have. Instead a METERING frame, 3
 * stops under the viewfinder's exposure (HDR+ compresses the range 8
 * times at most, i.e. 3 stops), measures the scene's brightest 0.1 %; the
 * short frames are exposed so that it lands at 90 % of the white, between
 * the viewfinder's exposure (nothing to protect) and 3 stops under it.
 * Each short frame at most 100 ms (HDR+'s cap, hand-held), the lowest ISO
 * that allows; the long frame at the viewfinder's exposure, the short
 * frames' ISO, up to the single-exposure ceiling (1/2 s on the JP2), the
 * ISO raised beyond. When the short frames are within a quarter stop of
 * the viewfinder, there is nothing for a long frame to add: six short
 * frames instead. */
#define HDR_SHORTS 5                     /* short frames (Google's HDR+ with Bracketing) */
#define HDR_SHORT_MAX_NS 100000000LL     /* a short frame: at most 100 ms (HDR+) */
#define HDR_METER_STOPS 3.0              /* the metering frame: 3 stops under the viewfinder */
#define HDR_HIGHLIGHT_TARGET 0.90        /* the brightest 0.1 % at 90 % of the white */
#define HDR_MIN_LONG_STOPS 0.25          /* a long frame only when it adds more than this */

/* How the frames of the next HDR photo are asked of the camera: 0, one by one, each once
 * the one before it has come (hdr_take); 1, in one burst (hdr_take_series).
 * The metering frame, which sets their exposure, is on its own before them either way. */
static volatile int g_hdr_burst;
IR_API void indraw_hdr_burst(int on) { g_hdr_burst = on != 0; }

typedef struct { int64_t tmin, tmax; int iso_min, iso_max; } hdr_ranges_t;

/* The exposure and ISO a manual request may ask for (as set_exposure
 * checks them, the device profile's corrections included). 0 / -1. */
static int hdr_ranges(hdr_ranges_t *r)
{
    ACameraMetadata_const_entry e;
    memset(r, 0, sizeof *r);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) == ACAMERA_OK && e.count == 2) {
        r->tmin = e.data.i64[0]; r->tmax = e.data.i64[1];
    }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) == ACAMERA_OK && e.count == 2) {
        r->iso_min = e.data.i32[0]; r->iso_max = e.data.i32[1];
    }
    if (g.override_exp_max_ns > r->tmax) r->tmax = g.override_exp_max_ns;
    if (g.override_iso_max > r->iso_max) r->iso_max = g.override_iso_max;
    return r->tmax > 0 && r->iso_max > 0 && r->iso_min > 0 ? 0 : -1;
}

/* A pair of exposure E (nanoseconds x ISO): the lowest ISO, the time up to
 * tcap, the ISO raised beyond it (up to the sensor's); then the time kept
 * within the sensor's range (the pair is then a little off E: the frame's
 * real exposure, read back from its result, is what the merge uses). */
static void hdr_pair(double E, const hdr_ranges_t *r, int64_t tcap, int64_t *t, int *iso)
{
    double tt, ii = r->iso_min;
    tt = E / ii;
    if (tt > (double)tcap) {
        tt = (double)tcap;
        ii = E / tt;
        if (ii > r->iso_max) ii = r->iso_max;
    }
    if (tt < (double)r->tmin) tt = (double)r->tmin;
    if (tt > (double)r->tmax) tt = (double)r->tmax;
    *t = (int64_t)(tt + 0.5);
    *iso = (int)(ii + 0.5);
    if (*iso < r->iso_min) *iso = r->iso_min;
    if (*iso > r->iso_max) *iso = r->iso_max;
}

/* Takes one RAW16 frame at (t, iso) into *s; *w, *h set by the first frame
 * and checked for the next. IR_OK, or an error written into out. */
static int hdr_take(int64_t t, int iso, int *w, int *h, raw_shot_t *s, char *out, size_t out_size)
{
    AImage *img = NULL;
    uint8_t *data = NULL;
    int cw = 0, ch = 0, cs = 0, len = 0, y, rc;
    memset(s, 0, sizeof *s);
    if (set_exposure(g.raw_request, t, iso, out, out_size)) return IR_EARG;
    rc = capture_one_raw(10000 + (int)(t / 1000000), &img, &cw, &ch, &cs, out, out_size);
    if (rc) return rc;
    if ((*w && (cw != *w || ch != *h)) || (cw & 1) || (ch & 1)) {
        AImage_delete(img);
        return fail(out, out_size, IR_ECAPTURE, "hdr", *w ? "frame size changed mid-burst" : "odd raw16 size", cw);
    }
    if (AImage_getPlaneData(img, 0, &data, &len) != AMEDIA_OK || !data) {
        AImage_delete(img);
        return fail(out, out_size, IR_ECAPTURE, "hdr", "unexpected raw16 layout", 0);
    }
    s->px = malloc((size_t)cw * ch * sizeof(uint16_t));
    if (!s->px) { AImage_delete(img); return fail(out, out_size, IR_EFILE, "hdr", "out of memory", 0); }
    for (y = 0; y < ch; ++y) memcpy(s->px + (size_t)y * cw, data + (size_t)y * cs, (size_t)cw * 2);
    AImage_delete(img);
    *w = cw; *h = ch;
    s->t = g.r_exposure_ns > 0 ? g.r_exposure_ns : t;
    s->iso = g.r_iso > 0 ? g.r_iso : iso;
    raw_shot_meta(g.r_meta, s);
    return IR_OK;
}

/* The HDR photo's frames in one burst: ns at (t, iso) then, when n is one more, the long
 * one at (tl, isol), all asked of the camera at once. Into sh, in the order taken. t0:
 * when the photo began, for the counter on the screen. n; 0: the camera did not give them
 * all, each with its result and at an exposure it tells: the caller then takes them one by
 * one, as hdr_take does. */
static int hdr_take_series(int n, int ns, int64_t t, int iso, int64_t tl, int isol, int w, int h, double t0,
                           raw_shot_t *sh, char *out, size_t out_size)
{
    ACaptureRequest *reqs[RS_MAX];
    struct timespec dl;
    char ev[96];
    int i, said = 0, sent, got;
    if (ns < 1 || n < ns || n > ns + 1 || rs_begin(&g_series, &g.lock, &g.cond, n, w, h)) return 0;
    for (i = 0; i < ns; ++i) reqs[i] = g.raw_request;
    pthread_mutex_lock(&g.lock);
    if (g.raw_image) { AImage_delete(g.raw_image); g.raw_image = NULL; }
    g.capture_failed = 0;
    g.result_ready = 0;
    g.captured_owed = NULL;                      /* a burst signals by itself */
    pthread_mutex_unlock(&g.lock);
    /* A request's settings are copied when it is sent: the long frame's are set at once
     * after, on the same request, and it follows the short ones without a gap. */
    sent = !set_exposure(g.raw_request, t, iso, out, out_size) &&
           ACameraCaptureSession_capture(g.session, &g_still_cbs, ns, reqs, NULL) == ACAMERA_OK &&
           (n == ns || (!set_exposure(g.raw_request, tl, isol, out, out_size) &&
                        ACameraCaptureSession_capture(g.session, &g_still_cbs, 1, reqs, NULL) == ACAMERA_OK));
    dl = deadline_in(5000 + (int)((ns * t + (n - ns) * tl) / 1000000));
    pthread_mutex_lock(&g.lock);
    while (sent && !rs_done(&g_series) && !g.capture_failed && !g.device_error) {
        if (g_series.copied > said) {            /* the counter */
            said = g_series.copied;
            pthread_mutex_unlock(&g.lock);
            snprintf(ev, sizeof ev, "progress kind=hdr frame=%d n=%d elapsed_ms=%.0f\n", said, n, now_ms() - t0);
            emit_event(ev);
            pthread_mutex_lock(&g.lock);
            continue;                            /* more may have come meanwhile */
        }
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    }
    pthread_mutex_unlock(&g.lock);
    got = rs_end(&g_series, sh);
    for (i = 0; i < got; ++i) if (sh[i].t <= 0 || sh[i].iso <= 0) break;         /* no exposure told: the merge needs it */
    if (got && i == got) return got;
    for (i = 0; i < got; ++i) { free(sh[i].px); memset(&sh[i], 0, sizeof sh[i]); }
    /* What is still on its way must not be taken for the next frame: dropped by the
     * camera, or here once it has had the time to come. */
    ACameraCaptureSession_abortCaptures(g.session);
    usleep(500000);
    pthread_mutex_lock(&g.lock);
    if (g.raw_image) { AImage_delete(g.raw_image); g.raw_image = NULL; }
    pthread_mutex_unlock(&g.lock);
    return 0;
}

/* The metering frame's brightest 0.1 %: of each 2x2 quad's brightest
 * colour (a clipped red is a clipped highlight), every other quad, in
 * [0, 1] of the range. */
static double hdr_p999(const raw_shot_t *s, int w, int h, double white)
{
    enum { NB = 4096 };
    uint32_t hist[NB];
    long n = 0, acc = 0;
    int x, y, k, i;
    memset(hist, 0, sizeof hist);
    for (y = 0; y + 1 < h; y += 4)
        for (x = 0; x + 1 < w; x += 4) {
            double m = 0;
            for (k = 0; k < 4; ++k) {
                const double v = (s->px[(size_t)(y + (k >> 1)) * w + x + (k & 1)] - s->black[k]) / (white - s->black[k]);
                if (v > m) m = v;
            }
            i = (int)(m * (NB - 1));
            if (i >= NB) i = NB - 1;
            hist[i]++; ++n;
        }
    for (i = NB - 1; i >= 0; --i) {
        acc += hist[i];
        if (acc * 1000 >= n) return (double)i / (NB - 1);
    }
    return 0;
}

/* "1/250 s", "0.5 s": an exposure for the description. */
static void hdr_exp_text(int64_t ns, char *b, size_t n)
{
    if (ns >= 300000000LL) snprintf(b, n, "%.2g s", ns / 1e9);
    else snprintf(b, n, "1/%d s", ns > 0 ? (int)(1e9 / (double)ns + 0.5) : 0);
}

static void photo_field(int w, int h, int32_t out[4]);
static void zoom_crop(float z, int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t crop[4]);

/* The frame's lens and phone, for the Exif. */
static void yuv_frame_maker(ir_yuv_t *f)
{
    ACameraMetadata_const_entry fe;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, &fe) == ACAMERA_OK && fe.count)
        f->focal_mm = fe.data.f[0];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_APERTURES, &fe) == ACAMERA_OK && fe.count)
        f->f_number = fe.data.f[0];
    if (f->focal_mm > 0 && ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_PHYSICAL_SIZE, &fe) == ACAMERA_OK &&
        fe.count >= 2 && fe.data.f[0] > 0)
        f->focal_eq_mm = (int)(focal_35mm(f->focal_mm, fe.data.f[0], fe.data.f[1]) + 0.5f);
    snprintf(f->make, sizeof f->make, "%s", g.make);
    snprintf(f->model, sizeof f->model, "%s", g.model);
}

/* Develop's look (devtone.h): 38 numbers, in the order of its enums; one out of its
 * limits is brought back to the nearest. Kept until changed. */
static devt_look_t g_hdr_look = { { 3, 10, -6, -11, 9, 16, 29, 0 }, { { 0 } } };
IR_API void indraw_set_hdr_look(const int v[DEVT_N])
{
    int i, lo, hi;
    for (i = 0; i < DEVT_N; ++i) {
        const int x = v[i];
        devt_limits(i, &lo, &hi);
        *(i < DEVT_GLOBALS ? &g_hdr_look.g[i] : &g_hdr_look.z[(i - DEVT_GLOBALS) / DEVT_Z_VALUES][(i - DEVT_GLOBALS) % DEVT_Z_VALUES]) = x < lo ? lo : x > hi ? hi : x;
    }
}

/* The HDR photo's JPG: the merged mosaic dp describes, `stops` under the
 * viewfinder, developed (hdrrender.h) into the frame f, which the CLI then
 * finishes and compresses as any photo of ours. The part shown is the
 * photo's: the zoom, and the shape of the format chosen (this session's photo
 * stream). Its size is that part's own in the RAW: nothing is enlarged.
 * shade, sr x sc: dng_full_shading's map of this photo (NULL: none).
 * v: a photo read back from its files, with its own zoom and shape (NULL: the
 * one just taken); taken by another camera than the open one, its RAW is
 * all that is known of it, and the frame has no field (no lens correction). */
typedef struct { double zoom; int w, h, same_camera; } hdr_view_t;
static int hdr_develop(const dng_params_t *dp, double stops, const adjust_t *adj, const float *shade, int sr, int sc, const hdr_view_t *v, ir_yuv_t *f, hdrr_report_t *rr)
{
    const int w = dp->width, h = dp->height;
    hdrr_in_t in;
    ACameraMetadata_const_entry e;
    int32_t fld[4], ax, ay, aw, ah;
    double sx = 1, sy = 1, ox = 0, oy = 0;
    int k, rc;
    memset(&in, 0, sizeof in);
    in.px = dp->pixels; in.w = w; in.h = h; in.white = dp->white; in.cfa = dp->cfa; in.stops = stops;
    for (k = 0; k < 4; ++k) in.black[k] = dp->have_black4 ? dp->black4[k] : dp->black;
    if (!dng_colour(dp, &in.wb_r, &in.wb_b, in.m)) { memset(in.m, 0, sizeof in.m); in.m[0] = in.m[4] = in.m[8] = 1; }
    if (adj) in.adj = *adj;
    in.look = g_hdr_look;
    in.cw = w; in.ch = h;
    /* Which pixels of the RAW: the photo's field is in pixels of the active
     * array. A RAW of nearly its size holds it with its borders, the array
     * starting at its offset (the XA2: at 8, 8); another size is the array's
     * read by groups (binning): the same field, scaled. */
    ax = ay = 0; aw = w; ah = h;
    if (!v) photo_field(g.yuv_w > 0 ? g.yuv_w : g.jpeg_w, g.yuv_w > 0 ? g.yuv_h : g.jpeg_h, fld);
    if ((v && !v->same_camera) || active_array(&ax, &ay, &aw, &ah, NULL) == 0) {
        if (v) { int32_t zc[4]; zoom_crop((float)v->zoom, ax, ay, aw, ah, zc); frame_field(zc, v->w, v->h, fld); }
    } else memset(fld, 0, sizeof fld);
    if (fld[2] > 0 && fld[3] > 0) {
        if (w >= aw && h >= ah && w <= aw * 1.05 && h <= ah * 1.05) {
            if ((!v || v->same_camera) && ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &e) == ACAMERA_OK && e.count >= 4) {
                ox = e.data.i32[0]; oy = e.data.i32[1];
                if (ox + aw > w) ox = 0;
                if (oy + ah > h) oy = 0;
            }
        } else { sx = (double)w / aw; sy = (double)h / ah; }
        in.cx = (int)(fld[0] * sx + ox) & ~1; in.cy = (int)(fld[1] * sy + oy) & ~1;
        in.cw = (int)lround(fld[2] * sx) & ~1; in.ch = (int)lround(fld[3] * sy) & ~1;
        if (in.cx + in.cw > w) in.cw = (w - in.cx) & ~1;
        if (in.cy + in.ch > h) in.ch = (h - in.cy) & ~1;
        if (in.cx < 0 || in.cy < 0 || in.cw < 32 || in.ch < 32) { in.cx = in.cy = 0; in.cw = w; in.ch = h; memset(fld, 0, sizeof fld); }
        else {                                   /* the field really shown, for the lens correction */
            fld[0] = (int32_t)lround((in.cx - ox) / sx); fld[1] = (int32_t)lround((in.cy - oy) / sy);
            fld[2] = (int32_t)lround(in.cw / sx); fld[3] = (int32_t)lround(in.ch / sy);
        }
    } else memset(fld, 0, sizeof fld);
    if (v && !v->same_camera) memset(fld, 0, sizeof fld);        /* not this camera's pixels */
    memset(f, 0, sizeof *f);
    f->w = in.cw; f->h = in.ch;
    f->y = malloc((size_t)f->w * f->h);
    f->u = malloc((size_t)(f->w / 2) * (f->h / 2));
    f->v = malloc((size_t)(f->w / 2) * (f->h / 2));
    if (!f->y || !f->u || !f->v) { indraw_yuv_free(f); return -2; }
    in.shade = shade; in.sr = sr; in.sc = sc;
    rc = hdrr_render(&in, f->y, f->u, f->v, rr);
    if (rc) { indraw_yuv_free(f); return rc; }
    memcpy(f->field, fld, sizeof fld);
    f->orientation_deg = photo_orientation_deg();
    f->wb_manual = g.wb_fixed || g.wb_offset_on || g.wb_shift || g.wb_tint;
    f->digital_zoom = g.zoom > 1.01f ? g.zoom : 0;
    yuv_frame_maker(f);
    return 0;
}

/* ---- A photo developed again (patch 0769) -------------------------
 *
 * A DNG of the gallery, read back by indraw_hdr_load, stays in memory (25 MB on
 * the JP2) and is developed again at each change of the look, without the camera.
 * One at a time; it goes with indraw_hdr_drop and with the camera's close. A small
 * copy, a mean of 3 x 3 photosites of each colour (1/9 of the pixels), makes the
 * picture shown while the sliders move. */
#define HDR_KEEP_BIN 3
static struct {
    int have;
    uint16_t *px, *small;
    int w, h, sw, sh;
    dng_params_t dp;             /* its pixels, shading and texts are not used from here */
    double stops, k[3];          /* k: the user's white already in dp's neutral */
    float *shade; int sr, sc;
    ir_yuv_t f;                  /* the first JPG's frame, without its planes: orientation, Exif */
    int small_scale;             /* the small copy's values are this many times the mosaic's (10-bit ones: finer means) */
    int frames;                  /* how many it was made of */
    hdr_view_t view;             /* what its JPG showed of it */
} g_keep;
static void hdr_keep_drop(void)
{
    free(g_keep.px); free(g_keep.small); free(g_keep.shade);
    g_keep.px = g_keep.small = NULL; g_keep.shade = NULL; g_keep.have = 0;
}
/* Called by the command thread, as the photos are. */
IR_API void indraw_hdr_drop(void) { hdr_keep_drop(); preview_sleep(0); }
/* The photo's mosaic and its shading become ours (1), or are left to the caller (0). */
static int hdr_keep_take(uint16_t *px, const dng_params_t *dp, double stops, float *shade, int sr, int sc, const ir_yuv_t *f)
{
    const int B = HDR_KEEP_BIN, w = dp->width, h = dp->height, sw = w / 2 / B * 2, sh = h / 2 / B * 2;
    const uint32_t K = dp->white > 0 && dp->white < 65535 ? 65535u / (uint32_t)dp->white : 1;
    int x, y, i, j;
    hdr_keep_drop();
    if (sw < 64 || sh < 64) return 0;
    g_keep.small = malloc((size_t)sw * sh * sizeof(uint16_t));
    if (!g_keep.small) return 0;
    for (y = 0; y < sh; ++y) for (x = 0; x < sw; ++x) {      /* the same place of the 2x2 square, over B x B squares */
        const uint16_t *q = px + (size_t)((y >> 1) * 2 * B + (y & 1)) * w + (x >> 1) * 2 * B + (x & 1);
        uint32_t sum = 0;
        for (j = 0; j < B; ++j) for (i = 0; i < B; ++i) sum += q[(size_t)(2 * j) * w + 2 * i];
        sum = (sum * K + B * B / 2) / (B * B);
        g_keep.small[(size_t)y * sw + x] = (uint16_t)(sum > 65535 ? 65535 : sum);
    }
    g_keep.small_scale = (int)K;
    g_keep.px = px; g_keep.w = w; g_keep.h = h; g_keep.sw = sw; g_keep.sh = sh;
    g_keep.dp = *dp; g_keep.stops = stops;
    memset(&g_keep.dp.shading, 0, sizeof g_keep.dp.shading);
    g_keep.dp.pixels = NULL; g_keep.dp.description = g_keep.dp.software = g_keep.dp.datetime = NULL;
    pthread_mutex_lock(&g_neutral_lock);
    memcpy(g_keep.k, g_neutral_k, sizeof g_keep.k);
    pthread_mutex_unlock(&g_neutral_lock);
    g_keep.shade = shade; g_keep.sr = sr; g_keep.sc = sc;
    g_keep.f = *f; g_keep.f.y = g_keep.f.u = g_keep.f.v = NULL;
    g_keep.have = 1;
    return 1;
}
/* Develops it again, with the look (indraw_set_hdr_look), the white
 * (indraw_neutral_scale) and the adjustments of now. small: the small copy.
 * f: the frame, freed with indraw_yuv_free. */
IR_API int indraw_hdr_again(int small, const adjust_t *adj, ir_yuv_t *f, char *out, size_t out_size)
{
    dng_params_t dp;
    hdrr_report_t rr;
    ir_yuv_t was;
    double n[3];
    int i, rc;
    jw_t w;
    if (!f || !out || !out_size) return IR_EARG;
    memset(f, 0, sizeof *f);
    if (!g_keep.have) return fail(out, out_size, IR_ESTATE, "hdr", "no photo loaded", 0);
    if (!g.session) return fail(out, out_size, IR_ESTATE, "hdr", "camera not open", 0);
    dp = g_keep.dp;
    dp.pixels = small ? g_keep.small : g_keep.px;
    dp.width = small ? g_keep.sw : g_keep.w; dp.height = small ? g_keep.sh : g_keep.h;
    if (small) {
        dp.white *= g_keep.small_scale; dp.black *= g_keep.small_scale;
        for (i = 0; i < 4; ++i) dp.black4[i] *= g_keep.small_scale;
    }
    if (dp.have_neutral && dp.neutral_num[0] > 0 && dp.neutral_num[1] > 0 && dp.neutral_num[2] > 0) {
        pthread_mutex_lock(&g_neutral_lock);
        for (i = 0; i < 3; ++i) n[i] = (double)dp.neutral_num[i] / dp.neutral_den[i] * g_keep.k[i] / g_neutral_k[i];
        pthread_mutex_unlock(&g_neutral_lock);
        for (i = 0; i < 3; ++i) { dp.neutral_num[i] = (int32_t)lround(n[i] / n[1] * 1000000); dp.neutral_den[i] = 1000000; }
    }
    memset(&rr, 0, sizeof rr);
    rc = hdr_develop(&dp, g_keep.stops, adj, g_keep.shade, g_keep.sr, g_keep.sc, &g_keep.view, f, &rr);
    if (rc) return fail(out, out_size, rc == -2 ? IR_EFILE : IR_EARG, "hdr", rc == -2 ? "out of memory (development)" : "cannot develop this frame", rc);
    was = g_keep.f;                              /* the phone may have turned since */
    was.y = f->y; was.u = f->u; was.v = f->v; was.w = f->w; was.h = f->h;
    memcpy(was.field, f->field, sizeof was.field);
    *f = was;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"again\":\"%s\",\"size\":[%d,%d],\"frames\":%d,\"range_stops\":%.2f,\"exposure_ns\":%lld,\"iso\":%d,\"camera\":\"%s\",\"ms_maps\":%.0f,\"ms_render\":%.0f}",
           small ? "small" : "full", f->w, f->h, g_keep.frames, rr.range_stops, (long long)f->exposure_ns, f->iso, g.camera_id, rr.ms_maps, rr.ms_render);
    return IR_OK;
}

/* A photo of the gallery, developed again as one just taken (patch 0769): its
 * DNG read back (dngread.h) into the same place, with its own exposure, white,
 * shading, orientation and Exif. jpg: the one saved with it, for its zoom, its
 * shape and the exposure it says; NULL: the whole of the RAW. The DNG's white has
 * the user's in it: indraw_hdr_white says which. Called by the command thread.
 * The reply: hdr (merged by us), same_camera (as the open one: its lens fix
 * applies), date (Exif's), the description, the JPG's when it has one, and the DNG's. */
static int hdr_load(const char *path, const char *jpg, char *out, size_t out_size)
{
    dng_file_t d;
    dng_text_t t;
    ir_yuv_t f, now;
    float *shade = NULL;
    int rc, sr = 0, sc = 0, have_jpg, merged, same;
    const char *q;
    jw_t w;
    if (!path || !out || !out_size) return IR_EARG;
    hdr_keep_drop();
    if (!g.session) return fail(out, out_size, IR_ESTATE, "hdr", "camera not open", 0);
    if ((rc = dng_read(path, &d))) return fail(out, out_size, IR_EFILE, "hdr", rc > 0 ? strerror(rc) : "not a DNG of ours", rc);
    have_jpg = jpg && jpg[0] && jpg_text(jpg, &t) == 0;
    memset(&f, 0, sizeof f); memset(&now, 0, sizeof now);
    yuv_frame_maker(&now);
    same = d.p.focal_mm > 0 && fabs(d.p.focal_mm - now.focal_mm) < 0.02 && !strcmp(d.model, now.model);
    merged = !strncmp(d.description, "RAWfish-ir HDR", 14);
    if (d.p.shading.have) {
        sr = d.p.shading.rows; sc = d.p.shading.cols;
        shade = malloc(sizeof(float) * 4 * (size_t)(sr * sc));
        if (shade) {
            float *fine;
            memcpy(shade, d.gains, sizeof(float) * 4 * (size_t)(sr * sc));
            dng_gains_full(shade, sr * sc, g.shade_strength / 100.0);
            fine = mapsmooth(shade, &sr, &sc);           /* NULL: fine enough already */
            if (fine) { free(shade); shade = fine; }
        }
    }
    f.orientation_deg = d.p.orientation == 6 ? 90 : d.p.orientation == 3 ? 180 : d.p.orientation == 8 ? 270 : 0;
    f.exposure_ns = d.p.exposure_ns; f.iso = d.p.iso;
    if (have_jpg && t.exposure_ns > 0 && t.iso > 0) { f.exposure_ns = t.exposure_ns; f.iso = t.iso; }
    else if (d.p.have_baseline_exposure) f.exposure_ns = (int64_t)(f.exposure_ns * exp2(d.p.baseline_exposure));
    f.focal_mm = (float)d.p.focal_mm; f.f_number = (float)d.p.aperture;
    f.focal_eq_mm = have_jpg && t.focal_eq > 0 ? t.focal_eq : same ? now.focal_eq_mm : 0;
    f.wb_manual = d.p.wb_manual;
    if (have_jpg && t.zoom > 1.01) f.digital_zoom = (float)t.zoom;
    snprintf(f.make, sizeof f.make, "%s", d.make); snprintf(f.model, sizeof f.model, "%s", d.model);
    if (!hdr_keep_take(d.px, &d.p, d.p.have_baseline_exposure ? d.p.baseline_exposure : 0, shade, sr, sc, &f)) {
        free(shade); dng_file_free(&d);
        return fail(out, out_size, IR_EFILE, "hdr", "out of memory", 0);
    }
    d.px = NULL;                                 /* kept, as the shading is */
    g_keep.dp.make = g_keep.dp.model = NULL;
    g_keep.view.zoom = have_jpg ? t.zoom : 1; g_keep.view.same_camera = same;
    if (have_jpg && strstr(t.description, "; Rolapoid ")) t.w = t.h = 0;      /* its card's shape, not the photo's */
    g_keep.view.w = have_jpg && t.w ? t.w : d.p.width; g_keep.view.h = have_jpg && t.h ? t.h : d.p.height;
    /* "RAWfish-ir HDR: 5 frames of ... and one of ...", or its JPG's "...: 6 frames ..." */
    g_keep.frames = 1;
    if (merged && (q = strstr(d.description, ": "))) g_keep.frames = atoi(q + 2) + (strstr(d.description, " and one of ") != NULL);
    if (g_keep.frames < 1 || g_keep.frames > 99) g_keep.frames = 1;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"loaded\":[%d,%d],\"hdr\":%s,\"same_camera\":%s,\"stops\":%.2f,\"zoom\":%.2f,\"date\":", g_keep.w, g_keep.h, merged ? "true" : "false",
           same ? "true" : "false", g_keep.stops, g_keep.view.zoom);
    jw_str(&w, d.datetime);
    jw_add(&w, ",\"description\":");
    jw_str(&w, have_jpg && t.description[0] ? t.description : d.description);
    jw_add(&w, ",\"dng_description\":");
    jw_str(&w, d.description);
    jw_add(&w, "}");
    dng_file_free(&d);
    return IR_OK;
}
/* Open, the viewfinder sleeps until indraw_hdr_drop; not opened, it runs. */
IR_API int indraw_hdr_load(const char *path, const char *jpg, char *out, size_t out_size)
{
    const int rc = hdr_load(path, jpg, out, out_size);
    preview_sleep(rc == IR_OK);
    return rc;
}
/* The white in force (indraw_neutral_scale) is the one the photo loaded has in it. */
IR_API void indraw_hdr_white(void)
{
    pthread_mutex_lock(&g_neutral_lock);
    memcpy(g_keep.k, g_neutral_k, sizeof g_keep.k);
    pthread_mutex_unlock(&g_neutral_lock);
}

/* path: the DNG to write; f: the frame of the JPG to make, with the user's
 * adjustments adj. Either may be NULL, not both. */
static int indraw_hdr_impl(const char *path, const char *datetime, int64_t exposure_ns, int iso,
                           const adjust_t *adj, ir_yuv_t *f, char *out, size_t out_size)
{
    const int64_t SAFE_SUB = g.override_shutter_max_ns > 0 ? g.override_shutter_max_ns : 500000000;
    const double white = white_level();
    hdr_ranges_t rg;
    raw_shot_t meter, sh[HDR_MAX_FRAMES];
    hdr_in_t in;
    hdr_report_t rep;
    dng_params_t dp;
    uint16_t *px16 = NULL;
    float *sh_gains = NULL;
    int sh_cols = 0, sh_rows = 0;
    ACameraMetadata *first_meta = NULL;
    int n_planned, nsh = 0, have_long = 0, long_taken = 0, w = 0, h = 0, i, k, rc = IR_OK, aborted = 0, iso_s = 0, iso_l = 0, iso_m = 0;
    int64_t t_s = 0, t_l = 0, t_m = 0;
    double E, Em, Es, p999 = 0, t0, t_cap = 0, t_frames = 0, baseline = 0;
    int in_burst = 0;                            /* 1: the frames came in one burst */
    double white_first = 0, white_last = 0;      /* the automatic white, red over blue: at the first frame, at the last */
    char ev[160], sw[32], dt[24], es[24], el[24], desc[256];
    hdrr_report_t rr;
    jw_t w_;

    memset(&meter, 0, sizeof meter);
    memset(sh, 0, sizeof sh);
    if ((!path && !f) || !out || !out_size) return IR_EARG;
    if (f) memset(f, 0, sizeof *f);
    memset(&rr, 0, sizeof rr);
    if (!g.session || !g.raw_request)
        return fail(out, out_size, IR_ESTATE, "hdr", "camera not open with a raw16 stream", 0);
    if (path && (!strcmp(path, "-") || !path_is_dng(path))) return fail(out, out_size, IR_EARG, "hdr", "needs a .dng path", 0);
    /* The viewfinder's exposure, the reference of every frame: the one the
     * controller sent (the wheels' pair, automatic or not), else the RAW
     * meter's latest frame. */
    if (exposure_ns <= 0 || iso <= 0) { exposure_ns = g.meter_exposure_ns; iso = g.meter_iso; }
    if (exposure_ns <= 0 || iso <= 0) return fail(out, out_size, IR_EARG, "hdr", "no exposure to start from (exp= iso=)", 0);
    if (hdr_ranges(&rg)) return fail(out, out_size, IR_EARG, "hdr", "manual exposure not supported", 0);
    E = (double)exposure_ns * iso;

    /* The focus held where the live preview has it (as a Σ stack), the
     * viewfinder paused: the RAW stream is ours until the last frame. */
    set_focus(g.raw_request, IR_FOCUS_HOLD, 0);
    set_variant(g.raw_request, 0);
    g_abort = 0;
    preview_pause();
    t0 = now_ms();

    /* 1. The metering frame, 3 stops under. */
    hdr_pair(E / pow(2.0, HDR_METER_STOPS), &rg, HDR_SHORT_MAX_NS, &t_m, &iso_m);
    if ((rc = hdr_take(t_m, iso_m, &w, &h, &meter, out, out_size))) goto done;
    /* The DNG's metadata, its white among them: this first frame's. The
     * camera's automatic white goes on during the photo, on frames 1 to 3
     * stops under in which a window counts for much more than the room: by
     * the first short frame it had moved to the window's, and the room came
     * out orange (26 Dec 2026: red/blue 0.84 against 0.62 seven seconds
     * before, the same scene; until patch 0725). */
    first_meta = ACameraMetadata_copy(g.r_meta);
    sh_gains = copy_shading(g.r_meta, &sh_cols, &sh_rows);
    white_first = meter.white_rb;
    Em = (double)meter.t * meter.iso;
    p999 = hdr_p999(&meter, w, h, white);
    free(meter.px); meter.px = NULL;
    /* 2. The short frames' exposure: the brightest 0.1 % at 90 % of the
     * white; clipped even 3 stops under: 3 stops under (HDR+'s limit). */
    Es = p999 >= 0.97 ? Em : Em * HDR_HIGHLIGHT_TARGET / (p999 > 1e-4 ? p999 : 1e-4);
    if (Es > E) Es = E;
    if (Es < E / pow(2.0, HDR_METER_STOPS)) Es = E / pow(2.0, HDR_METER_STOPS);
    hdr_pair(Es, &rg, HDR_SHORT_MAX_NS, &t_s, &iso_s);
    /* 3. The long frame, when it adds something: the viewfinder's exposure. */
    have_long = log2(E / ((double)t_s * iso_s)) > HDR_MIN_LONG_STOPS;
    if (have_long) {
        double tl = E / iso_s;
        iso_l = iso_s;
        if (tl > (double)SAFE_SUB) {                     /* the single-exposure ceiling */
            tl = (double)SAFE_SUB;
            iso_l = (int)(E / tl + 0.5);
            if (iso_l > rg.iso_max) iso_l = rg.iso_max;
        }
        if (tl > (double)rg.tmax) tl = (double)rg.tmax;
        t_l = (int64_t)(tl + 0.5);
    }
    n_planned = HDR_SHORTS + 1;                          /* five short + one long, or six short */
    snprintf(ev, sizeof ev, "hdr_start n=%d long=%d\n", n_planned, have_long);
    emit_event(ev);

    /* 4. The frames: in one burst, or one by one -- also when the burst did not give them. */
    t_frames = now_ms();
    if (g_hdr_burst && !g_hdr_no_burst) {
        nsh = hdr_take_series(n_planned, n_planned - have_long, t_s, iso_s, t_l, iso_l, w, h, t0, sh, out, out_size);
        in_burst = nsh == n_planned;
        if (!in_burst && !g_abort && !g.device_error) g_hdr_no_burst = 1;
        if (in_burst) { long_taken = have_long; white_last = sh[nsh - 1].white_rb; }
    }
    for (i = nsh; i < n_planned; ++i) {
        const int is_long = have_long && i == n_planned - 1;
        if (g_abort) { aborted = 1; break; }             /* keep what we have */
        if ((rc = hdr_take(is_long ? t_l : t_s, is_long ? iso_l : iso_s, &w, &h, &sh[nsh], out, out_size))) {
            if (nsh >= 2) { rc = IR_OK; aborted = 1; break; }   /* merge what we have */
            goto done;
        }
        white_last = sh[nsh].white_rb;
        if (is_long) long_taken = 1;
        ++nsh;
        snprintf(ev, sizeof ev, "progress kind=hdr frame=%d n=%d elapsed_ms=%.0f\n", nsh, n_planned, now_ms() - t0);
        emit_event(ev);
    }
    t_frames = now_ms() - t_frames;
    if (nsh < 2) { rc = fail(out, out_size, IR_ECAPTURE, "hdr", "aborted before the second frame", nsh); goto done; }
    t_cap = now_ms() - t0;
    snprintf(ev, sizeof ev, "hdr_captured frames=%d ms=%.0f\n", nsh, t_cap);
    emit_event(ev);                                      /* "you may move" */
    preview_resume();                                    /* the viewfinder back while it merges */

    /* 5. The merge. */
    memset(&in, 0, sizeof in);
    in.w = w; in.h = h; in.white = white; in.n = nsh;
    for (i = 0; i < nsh; ++i) {
        hdr_frame_t *f = &in.f[i];
        f->px = sh[i].px;
        for (k = 0; k < 4; ++k) { f->black[k] = sh[i].black[k]; f->noise_s[k] = sh[i].ns; f->noise_o[k] = sh[i].no; }
        f->gain = ((double)sh[i].t * sh[i].iso) / ((double)sh[0].t * sh[0].iso);
        f->iso = sh[i].iso;
        f->have_noise = sh[i].have_noise;
        f->is_long = long_taken && i == nsh - 1;
    }
    snprintf(sw, sizeof sw, "RAWfish-ir %s", IR_VERSION);
    px16 = malloc((size_t)w * h * sizeof(uint16_t));
    if (!px16) { rc = fail(out, out_size, IR_EFILE, "hdr", "out of memory", 0); goto done; }
    dng_params_from(&dp, first_meta ? first_meta : g.r_meta, px16, w, h, sh_gains, sh_cols, sh_rows, sh[0].t, sh[0].iso, sw);
    /* 16 bits for the merge's extra precision, as a Σ stack: the levels
     * and the pixels multiplied by the largest whole factor that fits */
    in.out_scale = dp.white > 0 ? 65535 / dp.white : 1;
    if (in.out_scale < 1) in.out_scale = 1;
    if (in.out_scale > 64) in.out_scale = 64;
    for (k = 0; k < 4; ++k) in.out_black[k] = dp.have_black4 ? dp.black4[k] : dp.black;
    if ((rc = hdr_merge(&in, px16, &rep))) {
        rc = fail(out, out_size, rc == -2 ? IR_EFILE : IR_EARG, "hdr", rc == -2 ? "out of memory" : "cannot merge these frames", rc);
        goto done;
    }
    for (i = 0; i < nsh; ++i) { free(sh[i].px); sh[i].px = NULL; }   /* the memory back before writing */

    /* 6. The DNG: one exposure of the short frames, BaselineExposure the
     * stops between them and the viewfinder. No NoiseProfile: the merge's
     * noise changes from pixel to pixel (the long frame's shadows, the
     * short frames' highlights, a frame left out where something moved),
     * which the tag's one model cannot describe. */
    dp.black *= (int)in.out_scale;
    dp.white *= (int)in.out_scale;
    if (dp.have_black4) for (k = 0; k < 4; ++k) dp.black4[k] *= (int)in.out_scale;
    dp.have_noise = 0;
    baseline = log2(E / ((double)sh[0].t * sh[0].iso));
    if (baseline < 0) baseline = 0;
    dp.have_baseline_exposure = baseline > 0.01;
    dp.baseline_exposure = baseline;
    hdr_exp_text(sh[0].t, es, sizeof es);
    if (long_taken) {
        hdr_exp_text(sh[nsh - 1].t, el, sizeof el);
        snprintf(desc, sizeof desc, "RAWfish-ir HDR: %d frames of %s at ISO %d and one of %s at ISO %d%s, aligned and merged; %+.1f EV to the viewfinder's exposure",
                 nsh - 1, es, sh[0].iso, el, sh[nsh - 1].iso, in_burst ? ", in one burst" : "", baseline);
    } else {
        snprintf(desc, sizeof desc, "RAWfish-ir HDR: %d frames of %s at ISO %d%s, aligned and merged; %+.1f EV to the viewfinder's exposure",
                 nsh, es, sh[0].iso, in_burst ? ", in one burst" : "", baseline);
    }
    dp.description = desc;
    if (datetime && datetime[0]) dp.datetime = datetime;
    else { exif_datetime(dt, sizeof dt); dp.datetime = dt; }
    if (path) {
        rc = dng_write(path, &dp);
        if (!rc) write_dng_preview(path, &dp);           /* best effort: a thumbnail */
        if (rc) { rc = fail(out, out_size, IR_EFILE, "dng", rc > 0 ? strerror(rc) : "bad dng params", rc); goto done; }
        emit_written("dng", path);
    }
    /* 7. The JPG's frame. Its exposure in the Exif is the viewfinder's: the
     * one the picture has the brightness of (the frames' own ones are in
     * the reply, and in the DNG). */
    if (f) {
        int fr, fc;
        float *shade = dng_full_shading(&dp, &fr, &fc);
        if ((rc = hdr_develop(&dp, baseline, adj, shade, fr, fc, NULL, f, &rr))) {
            free(shade);
            rc = fail(out, out_size, rc == -2 ? IR_EFILE : IR_EARG, "hdr", rc == -2 ? "out of memory (development)" : "cannot develop this frame", rc);
            goto done;
        }
        f->exposure_ns = exposure_ns; f->iso = iso;
        free(shade);
    }
    jw_init(&w_, out, out_size);
    jw_add(&w_, "{\"ok\":true,");
    if (path && !f) { jw_add(&w_, "\"path\":"); jw_str(&w_, path); jw_add(&w_, ","); }
    else if (path) { jw_add(&w_, "\"dng\":{\"path\":"); jw_str(&w_, path); jw_add(&w_, ",\"state\":\"ok\"},"); }   /* "path" will be the JPG's */
    if (f) jw_add(&w_, "\"develop\":{\"range_stops\":%.2f,\"ms_maps\":%.0f,\"ms_render\":%.0f},",
                  rr.range_stops, rr.ms_maps, rr.ms_render);
    /* burst: asked for, and given (false: one by one after all); frames_ms: the six, the metering frame apart */
    jw_add(&w_, "\"burst\":{\"asked\":%s,\"given\":%s},\"frames_ms\":%.0f,", g_hdr_burst ? "true" : "false", in_burst ? "true" : "false", t_frames);
    jw_add(&w_, "\"size\":[%d,%d],\"frames\":%d,\"long\":%s,\"aborted\":%s,"
                "\"meter\":{\"exposure_ns\":%lld,\"iso\":%d,\"p999\":%.4f},"
                "\"short\":{\"exposure_ns\":%lld,\"iso\":%d},",
           f ? f->w : w, f ? f->h : h, nsh, long_taken ? "true" : "false", aborted ? "true" : "false",
           (long long)meter.t, meter.iso, p999, (long long)sh[0].t, sh[0].iso);
    if (long_taken) jw_add(&w_, "\"long_frame\":{\"exposure_ns\":%lld,\"iso\":%d},", (long long)sh[nsh - 1].t, sh[nsh - 1].iso);
    jw_add(&w_, "\"white_rb\":{\"used\":%.3f,\"last_frame\":%.3f},", white_first, white_last);
    jw_add(&w_, "\"baseline_ev\":%.2f,\"ref\":%d,\"used_pct\":[", baseline, rep.ref);
    for (i = 0; i < nsh; ++i) jw_add(&w_, "%s%.0f", i ? "," : "", rep.used_pct[i]);
    jw_add(&w_, "],\"shift\":[");
    for (i = 0; i < nsh; ++i) jw_add(&w_, "%s[%d,%d]", i ? "," : "", rep.dx[i], rep.dy[i]);
    jw_add(&w_, "],\"noise\":{\"s\":%.3g,\"o\":%.3g,\"measured\":%s,\"read_steps\":%.3f},"
                "\"ms\":{\"capture\":%.0f,\"align\":%.0f,\"merge\":%.0f,\"total\":%.0f}}",
           rep.noise_s, rep.noise_o, rep.noise_measured ? "true" : "false", rep.read_noise,
           t_cap, rep.ms_align, rep.ms_merge, now_ms() - t0);

done:
    free(meter.px);
    for (i = 0; i < HDR_MAX_FRAMES; ++i) free(sh[i].px);
    free(px16);
    free(sh_gains);
    if (first_meta) ACameraMetadata_free(first_meta);
    if (g.af_continuous) {                       /* restore continuous AF on every path */
        uint8_t af_cont = ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE;
        ACaptureRequest_setEntry_u8(g.raw_request, ACAMERA_CONTROL_AF_MODE, 1, &af_cont);
    }
    preview_resume();                            /* harmless if already running */
    return rc;
}

/* Builds a darktable noise profile by sweeping ISO.
 *
 * darktable's denoise(profiled) module reads its noise model from a
 * noiseprofiles.json indexed by maker/model, with, per ISO, a poissonian
 * coefficient a[3] and a gaussian b[3] for R,G,B: variance = a*value + b with
 * the value normalised to [0,1]. Camera2 reports SENSOR_NOISE_PROFILE per
 * capture as (scale S, offset O) per CFA channel, in the same normalised units,
 * so a = S and b = O (greens averaged for the single G). We take one RAW per
 * ISO step (the sensor measures its own noise; the scene does not matter) and
 * write the JSON with a comment telling the user where to install it.
 *   path     the .json to write
 *   sub_ns   per-shot exposure (0 -> 1/100 s; the profile is ISO-dependent only)
 * The report lists, per ISO, the a/b coefficients, so one can see at a glance
 * whether the HAL returns real per-ISO values or a fixed model. */
static int indraw_noiseprofile_impl(const char *path, int64_t sub_ns, char *out, size_t out_size)
{
    /* ISO steps to try; each is used only if it falls in the sensor's range. */
    static const int iso_steps[] = { 100, 200, 400, 800, 1600, 3200, 6400,
                                     12800, 19200, 25600, 51200, 102400 };
    const int n_steps = (int)(sizeof iso_steps / sizeof iso_steps[0]);
    ACameraMetadata_const_entry e;
    int min_iso = 0, max_iso = 0, i, written = 0, rc = IR_OK, p_cfa = 3;
    double t0 = now_ms();
    char tmp[1024];
    FILE *f;
    jw_t w;
    /* Collected per accepted ISO step, for the JSON and the report. */
    struct { int iso; double a[3], b[3]; int have; } rows[12];

    if (!path || !out || !out_size) return IR_EARG;
    if (!g.session || !g.raw_request)
        return fail(out, out_size, IR_ESTATE, "noiseprofile", "camera not open with a raw16 stream", 0);
    if (snprintf(tmp, sizeof tmp, "%s.part", path) >= (int)sizeof tmp)
        return fail(out, out_size, IR_EARG, "noiseprofile", "path too long", 0);
    if (sub_ns <= 0) sub_ns = 10000000;          /* 1/100 s default              */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) ==
            ACAMERA_OK && e.count == 2) { min_iso = e.data.i32[0]; max_iso = e.data.i32[1]; }
    if (!max_iso) return fail(out, out_size, IR_EARG, "noiseprofile", "manual ISO not supported", 0);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT, &e) ==
            ACAMERA_OK && e.count) p_cfa = e.data.u8[0];

    /* Freeze focus for the whole sweep (the scene does not matter, but a moving
     * lens would waste time hunting). */
    {
        a3_report_t a3;
        uint8_t af_off = ACAMERA_CONTROL_AF_MODE_OFF;
        if (g.af_continuous) { run_3a(2000, &a3); af_release(IR_FOCUS_AUTO); } /* don't leave it locked */
        ACaptureRequest_setEntry_u8(g.raw_request, ACAMERA_CONTROL_AF_MODE, 1, &af_off);
    }
    preview_pause();

    for (i = 0; i < n_steps; ++i) {
        int iso = iso_steps[i];
        AImage *img = NULL;
        int cw, ch, cs;
        rows[i].have = 0;
        if (iso < min_iso || iso > max_iso) continue;   /* outside sensor range  */
        if (set_exposure(g.raw_request, sub_ns, iso, out, out_size)) { rc = IR_EARG; goto restore; }
        set_variant(g.raw_request, 0);
        if (capture_one_raw(10000, &img, &cw, &ch, &cs, out, out_size)) { rc = IR_ECAPTURE; goto restore; }
        AImage_delete(img);                       /* we only need the metadata     */
        /* Read the noise profile the HAL attached to this capture. */
        if (g.r_meta && ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_SENSOR_NOISE_PROFILE, &e) ==
                ACAMERA_OK && e.type == ACAMERA_TYPE_DOUBLE && e.count >= 8) {
            /* (scale, offset) per CFA channel, in the sensor's mosaic order. Find
             * which of the 4 positions is R, B and the two greens from the CFA
             * arrangement, so this is right on any phone, not just BGGR. The 2x2
             * colours (row-major) per arrangement: */
            static const int cfa_col[4][4] = {    /* 0=R 1=G 2=B, per position   */
                { 0, 1, 1, 2 },  /* RGGB */
                { 1, 0, 2, 1 },  /* GRBG */
                { 1, 2, 0, 1 },  /* GBRG */
                { 2, 1, 1, 0 },  /* BGGR */
            };
            const int *col = cfa_col[p_cfa & 3];
            double gs = 0, go = 0;
            int k, ng = 0;
            for (k = 0; k < 4; ++k) {
                if (col[k] == 0) { rows[i].a[0] = e.data.d[k * 2]; rows[i].b[0] = e.data.d[k * 2 + 1]; } /* R */
                else if (col[k] == 2) { rows[i].a[2] = e.data.d[k * 2]; rows[i].b[2] = e.data.d[k * 2 + 1]; } /* B */
                else { gs += e.data.d[k * 2]; go += e.data.d[k * 2 + 1]; ++ng; } /* G (two of them) */
            }
            rows[i].a[1] = ng ? gs / ng : 0;      /* G scale = mean of greens    */
            rows[i].b[1] = ng ? go / ng : 0;      /* G offset                    */
            rows[i].iso = iso;
            rows[i].have = 1;
            ++written;
        }
    }

restore:
    preview_resume();
    if (g.af_continuous) {                         /* restore continuous AF        */
        uint8_t af_cont = ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE;
        ACaptureRequest_setEntry_u8(g.raw_request, ACAMERA_CONTROL_AF_MODE, 1, &af_cont);
    }
    if (rc) return rc;                             /* out already holds the error  */
    if (!written) return fail(out, out_size, IR_ECAPTURE, "noiseprofile", "no noise profile reported", 0);

    /* Write the darktable noiseprofiles.json. The leading "comment" tells the
     * user what it is and where to put it; darktable ignores unknown keys. */
    f = fopen(tmp, "w");
    if (!f) return fail(out, out_size, IR_EFILE, "write", strerror(errno), errno);
    fprintf(f, "{\n");
    fprintf(f, "  \"comment\": \"Generated by indraw for %s %s. "
               "To use in darktable: copy this file to the darktable config dir "
               "(Linux ~/.config/darktable/, replacing or merging noiseprofiles.json), "
               "restart darktable, then enable 'denoise (profiled)' on a raw from this camera. "
               "Values come from the HAL's SENSOR_NOISE_PROFILE per ISO.\",\n",
            g.make, g.model);
    fprintf(f, "  \"version\": 0,\n  \"noiseprofiles\": [\n");
    fprintf(f, "    {\n      \"maker\": \"%s\",\n      \"models\": [\n", g.make);
    fprintf(f, "        {\n          \"model\": \"%s\",\n          \"profiles\": [\n", g.model);
    {
        int first = 1, k;
        for (k = 0; k < n_steps; ++k) {
            if (!rows[k].have) continue;
            fprintf(f, "%s            {\n", first ? "" : ",\n");
            first = 0;
            fprintf(f, "              \"name\": \"%s %s iso %d\",\n", g.make, g.model, rows[k].iso);
            fprintf(f, "              \"iso\": %d,\n", rows[k].iso);
            fprintf(f, "              \"a\": [%.9g, %.9g, %.9g],\n",
                    rows[k].a[0], rows[k].a[1], rows[k].a[2]);
            fprintf(f, "              \"b\": [%.9g, %.9g, %.9g]\n",
                    rows[k].b[0], rows[k].b[1], rows[k].b[2]);
            fprintf(f, "            }");
        }
        fprintf(f, "\n");
    }
    fprintf(f, "          ]\n        }\n      ]\n    }\n  ]\n}\n");
    if (fclose(f) != 0) { unlink(tmp); return fail(out, out_size, IR_EFILE, "write", strerror(errno), errno); }
    if (rename(tmp, path) != 0) { unlink(tmp); return fail(out, out_size, IR_EFILE, "write", strerror(errno), errno); }

    /* Report: the coefficients per ISO, so the user can judge the HAL's model. */
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"path\":");
    jw_str(&w, path);
    jw_add(&w, ",\"maker\":");
    jw_str(&w, g.make);
    jw_add(&w, ",\"model\":");
    jw_str(&w, g.model);
    jw_add(&w, ",\"entries\":%d,\"iso\":[", written);
    {
        int k, first = 1;
        for (k = 0; k < n_steps; ++k)
            if (rows[k].have) { jw_add(&w, "%s%d", first ? "" : ",", rows[k].iso); first = 0; }
    }
    jw_add(&w, "],\"profiles\":[");
    {
        int k, first = 1;
        for (k = 0; k < n_steps; ++k) {
            if (!rows[k].have) continue;
            jw_add(&w, "%s{\"iso\":%d,\"a\":[%.6g,%.6g,%.6g],\"b\":[%.6g,%.6g,%.6g]}",
                   first ? "" : ",", rows[k].iso, rows[k].a[0], rows[k].a[1], rows[k].a[2],
                   rows[k].b[0], rows[k].b[1], rows[k].b[2]);
            first = 0;
        }
    }
    jw_add(&w, "],\"ms\":{\"total\":%.1f}}", now_ms() - t0);
    return IR_OK;
}

/* A burst of n JPEGs (2..8) taken as fast as the sensor allows: ONE capture
 * call with n copies of the still request, so the HAL takes them back to back
 * at its frame rate, then the files are written. Exposure and focus are the
 * same for all: a manual pair as given, or -- in automatic exposure -- the
 * preview's current pair frozen for the burst; the lens stays where the live
 * focus put it (no scan). paths[k] are the n files. The JPEG callback queues
 * the images while burst_on; each is copied out and released at once, so the
 * reader's two buffers keep flowing. Flash: none in a burst. */
static int indraw_burst_impl(const char *const *paths, int n, int quality, int nr, int edge,
                             int64_t exposure_ns, int iso, int timeout_ms, char *out, size_t out_size)
{
    ACaptureRequest *reqs[8];
    uint8_t *buf[8] = { 0 };
    size_t len[8] = { 0 };
    int k, got = 0, err = 0, rc = IR_OK;
    uint8_t u8;
    double t0, t_cap;
    struct timespec dl;
    camera_status_t st;
    jw_t w;
    if (!paths || n < 2 || n > 8 || !out || !out_size || quality < 1 || quality > 100) return IR_EARG;
    if (!g.session) return fail(out, out_size, IR_ESTATE, "burst", "camera not open", 0);
    if (!g.jpeg_reader) return fail(out, out_size, IR_ESTATE, "burst", "no jpeg stream in this session", 0);
    if (exposure_ns <= 0) {                        /* automatic: freeze the live pair */
        pthread_mutex_lock(&g.lock);
        exposure_ns = g.live_exp_ns; iso = g.live_iso_v;
        pthread_mutex_unlock(&g.lock);
        if (exposure_ns <= 0 || iso <= 0)
            return fail(out, out_size, IR_ESTATE, "burst", "no live exposure yet", 0);
    }
    if (set_exposure(g.still_request, exposure_ns, iso, out, out_size)) return IR_EARG;
    u8 = (uint8_t)quality;
    ACaptureRequest_setEntry_u8(g.still_request, ACAMERA_JPEG_QUALITY, 1, &u8);
    {
        int32_t jo = photo_orientation_deg();      /* upright on the ground */
        int use_nr = nr >= 0 ? nr : g.tpl_nr;       /* the shot's own, or the template's */
        int use_edge = edge >= 0 ? edge : g.tpl_edge;
        ACaptureRequest_setEntry_i32(g.still_request, ACAMERA_JPEG_ORIENTATION, 1, &jo);
        if (use_nr >= 0) { u8 = (uint8_t)use_nr; ACaptureRequest_setEntry_u8(g.still_request, ACAMERA_NOISE_REDUCTION_MODE, 1, &u8); }
        if (use_edge >= 0) { u8 = (uint8_t)use_edge; ACaptureRequest_setEntry_u8(g.still_request, ACAMERA_EDGE_MODE, 1, &u8); }
    }
    flash_disarm(g.still_request);                 /* no flash in a burst            */
    pthread_mutex_lock(&g.lock);
    if (g.jpeg_image) { AImage_delete(g.jpeg_image); g.jpeg_image = NULL; }
    for (k = 0; k < g.jpeg_qn; ++k) AImage_delete(g.jpeg_q[k]);
    g.jpeg_qn = 0;
    g.burst_on = 1;
    g.capture_failed = 0;
    g.result_ready = 0;
    g.captured_owed = NULL;                  /* a stack frame / a burst signals by itself */
    pthread_mutex_unlock(&g.lock);
    for (k = 0; k < n; ++k) reqs[k] = g.still_request;
    t0 = now_ms();
    st = ACameraCaptureSession_capture(g.session, &g_still_cbs, n, reqs, NULL);
    if (st != ACAMERA_OK) {
        pthread_mutex_lock(&g.lock); g.burst_on = 0; pthread_mutex_unlock(&g.lock);
        set_exposure(g.still_request, 0, 0, out, out_size);
        return fail(out, out_size, IR_ECAPTURE, "burst", "capture refused", st);
    }
    /* Take the images as they come: copy, release, next. */
    dl = deadline_in(timeout_ms + 500 * n);
    while (got < n) {
        AImage *img = NULL;
        uint8_t *data = NULL;
        int dlen = 0, q;
        pthread_mutex_lock(&g.lock);
        while (g.jpeg_qn == 0 && !g.capture_failed && !g.device_error)
            if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
        if (g.jpeg_qn > 0) {
            img = g.jpeg_q[0];
            for (q = 1; q < g.jpeg_qn; ++q) g.jpeg_q[q - 1] = g.jpeg_q[q];
            g.jpeg_qn--;
        }
        pthread_mutex_unlock(&g.lock);
        if (!img) break;                           /* timeout or failure            */
        if (AImage_getPlaneData(img, 0, &data, &dlen) == AMEDIA_OK && dlen > 4 && data[0] == 0xFF && data[1] == 0xD8) {
            size_t l = (size_t)dlen;
            while (l >= 2 && !(data[l - 2] == 0xFF && data[l - 1] == 0xD9)) --l;   /* trim padding */
            if (l < 2) l = (size_t)dlen;
            buf[got] = malloc(l);
            if (buf[got]) { memcpy(buf[got], data, l); len[got] = l; got++; }
        }
        AImage_delete(img);
    }
    t_cap = now_ms();
    pthread_mutex_lock(&g.lock);
    g.burst_on = 0;
    for (k = 0; k < g.jpeg_qn; ++k) AImage_delete(g.jpeg_q[k]);
    g.jpeg_qn = 0;
    pthread_mutex_unlock(&g.lock);
    set_exposure(g.still_request, 0, 0, out, out_size);   /* the next photo starts in auto */
    if (got > 0) emit_event("captured kind=burst\n");
    /* Write them (Exif with the frozen pair, the same for all). */
    for (k = 0; k < got; ++k) {
        exif_info_t ex;
        char dt[24];
        memset(&ex, 0, sizeof ex);
        exif_datetime(dt, sizeof dt);
        ex.datetime = dt; ex.software = "RAWfish-ir " IR_VERSION " (HAL JPEG, burst)";
        ex.flash = exif_flash_value(g.result_ready && g.r_flash_fired);
        ex.digital_zoom = g.zoom > 1.01f ? g.zoom : 0;
        ex.wb_manual = g.wb_fixed || g.wb_offset_on || g.wb_shift || g.wb_tint;
        ex.exposure_manual = exposure_ns > 0;
        ex.exposure_ns = exposure_ns; ex.iso = iso;
        if (exif_write_jpeg(paths[k], buf[k], len[k], &ex) && (err = write_file(paths[k], buf[k], len[k]))) rc = IR_EFILE;
        else emit_written("jpeg", paths[k]);
        free(buf[k]);
    }
    if (got < n && rc == IR_OK) rc = IR_ECAPTURE;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":%s,\"burst\":%d,\"taken\":%d,\"exposure_ns\":%lld,\"iso\":%d,\"ms\":{\"capture\":%.1f,\"total\":%.1f}%s}",
           got == n && rc == IR_OK ? "true" : "false", n, got, (long long)exposure_ns, iso,
           t_cap - t0, now_ms() - t0, err ? ",\"error\":\"write failed\"" : "");
    return rc;
}

/* The photo entry points, wrapped so the exposure meter is paused (and any
 * in-flight measure frame drained) while a photo owns the HAL / RAW stream. */
IR_API int indraw_burst(const char *const *paths, int n, int quality, int nr, int edge,
                        int64_t exposure_ns, int iso, int timeout_ms, char *out, size_t out_size)
{
    int rc;
    meter_quiesce();
    burst_focus_wait();                          /* the lens at its distance, a search over (0553) */
    /* The continuous AF held for the whole burst, whatever the exposure
     * (focus_freeze; from 1/4 s only until patch 0567): the frames of one
     * burst are one series, taken at one focus. */
    focus_freeze();
    /* The burst's frames are copies of the still request, whose focus is
     * the last single photo's (a continuous AF, often): given the
     * viewfinder's focus, as our YUV burst's frames are, so that the held
     * lens holds on the burst too, and a manual distance or a locked focus
     * stays as it is. A single photo sets its own focus again
     * (prepare_capture). */
    copy_preview_focus(g.still_request);
    lens_note("before");
    rc = indraw_burst_impl(paths, n, quality, nr, edge, exposure_ns, iso, timeout_ms, out, out_size);
    lens_note("after");
    focus_thaw();
    meter_release();
    return rc;
}

IR_API int indraw_jpeg(const char *path, int quality, int nr, int edge,
                   int focus_mode, float focus_diopters, int ae_precapture,
                   int64_t exposure_ns, int iso, int variant, int timeout_ms,
                   char *out, size_t out_size)
{
    int rc;
    meter_quiesce();
    rc = indraw_jpeg_impl(path, quality, nr, edge, focus_mode, focus_diopters, ae_precapture, exposure_ns, iso, variant, timeout_ms, out, out_size);
    focus_thaw();                                /* a focus held for a long exposure, given back */
    meter_release();
    return rc;
}

IR_API int indraw_raw(const char *path, const char *datetime, int focus_mode,
                  float focus_diopters, int ae_precapture, int64_t exposure_ns,
                  int iso, int variant, int timeout_ms, char *out, size_t out_size)
{
    int rc;
    meter_quiesce();
    rc = indraw_raw_impl(path, datetime, focus_mode, focus_diopters, ae_precapture, exposure_ns, iso, variant, timeout_ms, out, out_size);
    focus_thaw();                                /* a focus held for a long exposure, given back */
    meter_release();
    return rc;
}

IR_API int indraw_stack(const char *path, const char *datetime, int64_t film_ns, int64_t sub_ns,
                    int iso, char *out, size_t out_size)
{
    int rc;
    meter_quiesce();
    /* A stack is a long exposure: the continuous AF held from the release to
     * the last sub-frame (the stack's own requests hold the lens already;
     * this keeps the viewfinder's AF from moving it in between). */
    burst_focus_wait();                          /* the lens at its distance, a search over (0553) */
    focus_freeze();
    lens_note("before");
    rc = indraw_stack_impl(path, datetime, film_ns, sub_ns, iso, out, out_size);
    lens_note("after");
    focus_thaw();
    meter_release();
    return rc;
}

/* The HDR photo (android/hdrmerge.h): exposure_ns and iso are the viewfinder's
 * exposure, the reference every frame is exposed from (0: the RAW meter's
 * latest frame). Writes one DNG at path (indraw_hdr), or gives the frame of a
 * JPG (indraw_hdr_yuv). Events: hdr_start, progress
 * kind=hdr, hdr_captured (the frames are taken: the phone may move), then
 * written. */
static int hdr_photo(const char *path, const char *datetime, int64_t exposure_ns, int iso,
                     const adjust_t *adj, ir_yuv_t *f, char *out, size_t out_size)
{
    int rc;
    meter_quiesce();
    burst_focus_wait();                          /* the lens at its distance, a search over */
    focus_freeze();                              /* and held there to the last frame */
    lens_note("before");
    rc = indraw_hdr_impl(path, datetime, exposure_ns, iso, adj, f, out, out_size);
    lens_note("after");
    focus_thaw();
    meter_release();
    return rc;
}
IR_API int indraw_hdr(const char *path, const char *datetime, int64_t exposure_ns, int iso,
                      char *out, size_t out_size)
{
    return hdr_photo(path, datetime, exposure_ns, iso, NULL, NULL, out, out_size);
}
/* The same as a JPG: its frame in f (freed with indraw_yuv_free), developed
 * with the adjustments adj; dng not NULL: the merged DNG written too. */
IR_API int indraw_hdr_yuv(const char *dng, const char *datetime, int64_t exposure_ns, int iso,
                          const adjust_t *adj, ir_yuv_t *f, char *out, size_t out_size)
{
    if (!f) return IR_EARG;
    return hdr_photo(dng, datetime, exposure_ns, iso, adj, f, out, out_size);
}

IR_API int indraw_noiseprofile(const char *path, int64_t sub_ns, char *out, size_t out_size)
{
    int rc;
    meter_quiesce();
    rc = indraw_noiseprofile_impl(path, sub_ns, out, out_size);
    meter_release();
    return rc;
}

/* Stops the preview and releases the camera. */
/* Sets the focus of the running preview WITHOUT taking a photo, so a UI can move
 * the lens live (e.g. the distance wheel on the volume buttons) and show the
 * result in the viewfinder. mode/diopters as in set_focus. Reports the distance
 * the lens actually reached. */
/* Taps a point for metering and/or focus: a small AE/AF region centred on
 * (nx, ny), normalised 0..1 in the SENSOR frame (the UI maps the touch through
 * the same rotation it draws with). do_ae / do_af choose which. On the preview
 * request, so the viewfinder reacts; an AF region also fires one AF scan. The
 * region is a fraction of the active array (6% a side). A tap with do_ae=0,
 * do_af=0 clears both regions (back to full-frame average / the focus button).
 * In manual exposure the UI calls this with do_ae=0 (focus only). */
/* Crop helper, defined with indraw_zoom below. */
static void preview_crop(int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t crop[4]);

/* The AF region while zoomed (see af_zoom_on): put on, or taken off, the
 * preview, trigger, photo and RAW requests; the caller then re-sends the
 * repeating request. Only this case: no point tapped for focus, and either
 * zoomed (the middle third of the zoom window) or our region to remove.
 * Nothing changes at zoom 1, in the loupe alone, or after a tap. */
static void photo_crop(int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t crop[4]);
static void zoom_af_region(void)
{
    ACaptureRequest *all[4];
    int32_t ax, ay, aw, ah, crop[4], r[5];
    int n = 0, i, on;
    if (g.af_tapped || active_array(&ax, &ay, &aw, &ah, NULL)) return;
    on = g.zoom > 1.01f;
    if (!on && !g.af_zoom_on) return;                 /* never touched: leave the HAL's default */
    all[n++] = g.preview_request;
    all[n++] = g.trigger_request;
    all[n++] = g.still_request;
    if (g.raw_request) all[n++] = g.raw_request;
    if (on) {
        photo_crop(ax, ay, aw, ah, crop);             /* the zoom window, [x, y, w, h] */
        r[0] = crop[0] + crop[2] / 3; r[1] = crop[1] + crop[3] / 3;
        r[2] = r[0] + crop[2] / 3;    r[3] = r[1] + crop[3] / 3;   /* [xmin, ymin, xmax, ymax] */
        r[4] = 1000;
    }
    for (i = 0; i < n; ++i) {
        if (!all[i]) continue;
        if (on) ACaptureRequest_setEntry_i32(all[i], ACAMERA_CONTROL_AF_REGIONS, 5, r);
        else    ACaptureRequest_setEntry_i32(all[i], ACAMERA_CONTROL_AF_REGIONS, 5, g.tpl_af_regions);   /* the template's own, written (an absent key may be kept by the HAL) */
    }
    g.af_zoom_on = on;
}

/* A point of the viewfinder for the exposure and / or the focus.
 * do_ae, do_af: 0 keep what is there, 1 set at (nx, ny), 2 clear (the
 * exposure meters the whole image; the focus goes back to the mode's).
 * The exposure point is a 5 % spot; the focus region is as before. */
IR_API int indraw_tap(float nx, float ny, int do_ae, int do_af, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1];
    int32_t ax, ay, aw, ah, region[5] = { 0 }, af_region[5] = { 0 }, side, af_side;
    int32_t weight = 1000;                        /* MeteringRectangle weight     */
    uint8_t af_mode;
    int continuous = 0;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "tap", "camera not open", 0);
    /* The RAW meter follows the light reference: a tap with ae measures there
     * from now on, "clear" goes back to centre-weighted. */
    pthread_mutex_lock(&g.lock);                    /* the meters read it on their threads */
    if (do_ae == 1) g.spot_on = 1; else if (do_ae == 2) g.spot_on = 0;
    pthread_mutex_unlock(&g.lock);
    /* A new light reference (or none): the held exposure is freed, the HAL
     * meters again; the UI holds it once more when the AE has converged. */
    if (do_ae) g.ae_lock = 0;
    if (do_af == 1) { g.af_tapped = 1; g.af_zoom_on = 0; }  /* the tap's region replaces ours */
    else if (do_af == 2) g.af_tapped = 0;                  /* cleared: ours again if zoomed */
    if (active_array(&ax, &ay, &aw, &ah, NULL))
        return fail(out, out_size, IR_ESTATE, "tap", "no active array size", 0);
    if (nx < 0) nx = 0;
    if (nx > 1) nx = 1;
    if (ny < 0) ny = 0;
    if (ny > 1) ny = 1;
    {
        /* (nx, ny) is a point of the VIEWFINDER frame, i.e. of the preview crop
         * (zoom and loupe): mapped back to the active array here, in the one
         * place that knows the crop. The region is 6 % of the frame's short
         * side, so in the loupe it is as many times smaller as the loupe
         * magnifies: a precise spot. */
        int32_t pc[4], cx, cy, shown;
        double vw[4] = { 0, 0, 1, 1 };                   /* what is shown: fractions of the ACTIVE ARRAY */
        preview_crop(ax, ay, aw, ah, pc);
        /* the frame shows only its shape's part of the crop (a 16:9 frame:
         * the middle band of a 4:3 crop, viewfield.h): (nx, ny) is a point of
         * THAT, not of the crop (0.3.8: up to 12.5 % of the height off) */
        frame_field(pc, g.preview_w, g.preview_h, pc);
        {   /* the viewfinder shows the lens-corrected picture: the point
             * touched is where the lens drew it (lensdist.h) */
            ld_model_t m;
            int on;
            pthread_mutex_lock(&g.lock);
            on = g_ld.on && g_ld.have;
            if (on) m = g_ld.m;
            pthread_mutex_unlock(&g.lock);
            if (on && g.preview_w > 1 && g.preview_h > 1) {
                ld_view_t v;
                double f[4] = { pc[0], pc[1], pc[2], pc[3] }, su, sv;
                if (!ld_view_init(&v, &m, g.preview_w, g.preview_h, f)) {
                    ld_src(&v, nx * g.preview_w - 0.5, ny * g.preview_h - 0.5, &su, &sv);
                    nx = (float)((su + 0.5) / g.preview_w); ny = (float)((sv + 0.5) / g.preview_h);
                    if (nx < 0) nx = 0;
                    if (nx > 1) nx = 1;
                    if (ny < 0) ny = 0;
                    if (ny > 1) ny = 1;
                }
            }
        }
        cx = pc[0] + (int32_t)(nx * pc[2]);
        cy = pc[1] + (int32_t)(ny * pc[3]);
        /* The zones are sized on what the viewfinder SHOWS (the frame, cut
         * further by the display window of the loupe and pan): the loupe
         * makes them as many times smaller on the subject as it magnifies,
         * so it can be used to point the focus or the light precisely. */
        /* g.view_win is normalised in the active array (the controller's
         * display window: zoom, loupe and pan together), NOT in the frame:
         * what is shown is view_win x the array. (0361 multiplied it by the
         * frame, already cut by the zoom and loupe: with any zoom or loupe the
         * zones shrank twice, by the square of the magnification -- at x4 a
         * focus zone of 0.6 % of the sensor, on which the HAL could not lock.)
         * Without a view window: the frame. */
        {
            int have;
            int32_t sw, sh;
            pthread_mutex_lock(&g.lock);
            have = g.have_view_win && g.view_win[2] > 0 && g.view_win[3] > 0;
            if (have) memcpy(vw, g.view_win, sizeof vw);
            pthread_mutex_unlock(&g.lock);
            sw = have ? (int32_t)(vw[2] * aw) : pc[2];
            sh = have ? (int32_t)(vw[3] * ah) : pc[3];
            shown = sw < sh ? sw : sh;                   /* the short side of what is shown, array pixels */
            if (!have) { vw[2] = (double)pc[2] / aw; vw[3] = (double)pc[3] / ah; }   /* the same, as array fractions */
        }
        side = shown * 5 / 100;                          /* the exposure spot: 5 % of the view */
        if (side < 16) side = 16;
        if (do_ae == 1) {                           /* the RAW meter's spot, array-normalised */
            pthread_mutex_lock(&g.lock);
            g.spot_x = (float)(cx - ax) / aw;
            g.spot_y = (float)(cy - ay) / ah;
            g.spot_hw = 0.025f * (float)vw[2];          /* 5 % of the VIEW (array fractions): smaller in the loupe */
            g.spot_hh = 0.025f * (float)vw[3];
            pthread_mutex_unlock(&g.lock);
        }
        region[0] = cx - side / 2; if (region[0] < ax) region[0] = ax;
        region[1] = cy - side / 2; if (region[1] < ay) region[1] = ay;
        region[2] = region[0] + side; if (region[2] > ax + aw) region[2] = ax + aw;
        region[3] = region[1] + side; if (region[3] > ay + ah) region[3] = ay + ah;
        region[4] = weight;
        /* The focus zone: 15 % of the view's short side, a size of its own
         * (0.3.8; it used to take the exposure zone's, 6 % then 5 %). 5 % of
         * the frame failed too often on plain surfaces, 10 % still did on the
         * JP2's HAL. It follows the loupe
         * like the exposure's: no floor in sensor pixels any more (there was
         * one at 5 % of the array, after small zones locked 2 touches out of
         * 20 in the loupe); a search that does not lock now shows plainly
         * (the square turns red), and the loupe is meant to aim precisely. */
        af_side = shown * 15 / 100;
        if (af_side < 32) af_side = 32;
        af_region[0] = cx - af_side / 2; if (af_region[0] < ax) af_region[0] = ax;
        af_region[1] = cy - af_side / 2; if (af_region[1] < ay) af_region[1] = ay;
        af_region[2] = af_region[0] + af_side; if (af_region[2] > ax + aw) af_region[2] = ax + aw;
        af_region[3] = af_region[1] + af_side; if (af_region[3] > ay + ah) af_region[3] = ay + ah;
        af_region[4] = weight;
    }
    {
        /* The regions go on EVERY request -- the trigger request above all
         * (the HAL scans where the request carrying the trigger says, and a
         * trigger whose AF mode or region differs from the repeating request
         * was ignored on the JP2: only the first tap worked), and the photo
         * requests so the capture does not re-meter elsewhere. */
        ACaptureRequest *all[6];
        int n = 0, i;
        const int32_t whole_ae[5] = { ax, ay, ax + aw, ay + ah, 1000 };   /* the whole active array (as 0366 at zoom 1) */
        all[n++] = g.preview_request;
        all[n++] = g.trigger_request;
        all[n++] = g.still_request;
        if (g.raw_request) all[n++] = g.raw_request;
        if (g.meter_request) all[n++] = g.meter_request;
        if (g.yuv_request) all[n++] = g.yuv_request;     /* our JPG's capture: the same zones (it was missing) */
        /* The focus button's mode decides what a tap does: continuous modes
         * keep focusing on the region all the time (no lock, no trigger);
         * the others get one scan on it, then hold (AUTO). Read from the
         * preview request so the tap follows the button. */
        {
            ACameraMetadata_const_entry cur;
            uint8_t m = ACAMERA_CONTROL_AF_MODE_AUTO;
            if (ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_CONTROL_AF_MODE, &cur) == ACAMERA_OK && cur.count)
                m = cur.data.u8[0];
            continuous = (m == ACAMERA_CONTROL_AF_MODE_CONTINUOUS_PICTURE || m == ACAMERA_CONTROL_AF_MODE_CONTINUOUS_VIDEO);
            af_mode = continuous ? m : ACAMERA_CONTROL_AF_MODE_AUTO;
        }
        for (i = 0; i < n; ++i) {
            uint8_t lk = g.ae_lock ? ACAMERA_CONTROL_AE_LOCK_ON : ACAMERA_CONTROL_AE_LOCK_OFF;
            if (!all[i]) continue;
            ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_AE_LOCK, 1, &lk);
            /* The exposure region: a light point set here or kept; otherwise the
             * TEMPLATE's own zone, written explicitly, so that the HAL meters as
             * it did before any point. Neither a whole-array zone of weight 0
             * (until 0363: metered differently) nor a removed entry (0363: a HAL
             * that applies settings as changes keeps the last zone when the key
             * is absent, so the sun's spot stayed) gives that back. */
            /* Without a point: the template's zones (the camera's own
             * metering) until a sun is removed; from then on a REAL zone over
             * the whole image, weight 1000 (whole_ae). The JP2 takes the
             * template's zone (all zero) as nothing new and goes on metering
             * the sun's last spot until the phone moves: after a dark point
             * it settled ~2 stops too bright (logs of 12 Nov, 0367 and 0369),
             * while a real zone, with the precapture below, came back exactly
             * six times out of six (0366, 11 Nov). Fixed on the whole image:
             * unlike 0366 it does not follow the zoom or the loupe, so the
             * view window never re-sends the request. */
            if (do_ae == 1) ACaptureRequest_setEntry_i32(all[i], ACAMERA_CONTROL_AE_REGIONS, 5, region);
            else if (g.ae_region_on && do_ae == 0) ACaptureRequest_setEntry_i32(all[i], ACAMERA_CONTROL_AE_REGIONS, 5, g.ae_region);
            else if (do_ae == 2 || g.ae_whole_on) ACaptureRequest_setEntry_i32(all[i], ACAMERA_CONTROL_AE_REGIONS, 5, whole_ae);
            else ACaptureRequest_setEntry_i32(all[i], ACAMERA_CONTROL_AE_REGIONS, 5, g.tpl_ae_regions);
            if (do_af == 1) {
                ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_AF_MODE, 1, &af_mode);
                ACaptureRequest_setEntry_i32(all[i], ACAMERA_CONTROL_AF_REGIONS, 5, af_region);
            }
        }
    }
    if (do_ae == 1) { memcpy(g.ae_region, region, sizeof g.ae_region); g.ae_region_on = 1; }
    else if (do_ae == 2) { g.ae_region_on = 0; g.ae_whole_on = 1; }   /* the whole-image zone from now on (a new session drops it) */
    if (do_af == 2) {                                   /* the focus back to the HAL's own (or our zoom region) */
        ACaptureRequest *af_all[6]; int na = 0, k;
        af_all[na++] = g.preview_request; af_all[na++] = g.trigger_request; af_all[na++] = g.still_request;
        if (g.raw_request) af_all[na++] = g.raw_request;
        if (g.meter_request) af_all[na++] = g.meter_request;
        /* our JPG's request: a tap wrote its zone there too (above); until
         * patch 0549 it kept the old point's zone after a clear */
        if (g.yuv_request) af_all[na++] = g.yuv_request;
        /* the template's own zone, written explicitly, as for the exposure */
        for (k = 0; k < na; ++k) if (af_all[k]) ACaptureRequest_setEntry_i32(af_all[k], ACAMERA_CONTROL_AF_REGIONS, 5, g.tpl_af_regions);
        zoom_af_region();                               /* cleared while zoomed: the middle third */
    }
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "tap", "setRepeatingRequest failed", st);
    /* A new scan: CANCEL first releases a lock from a previous tap (some HALs
     * ignore a START while FOCUSED_LOCKED), then START. No AE precapture: with
     * AE on, the HAL re-meters its region by itself. */
    if (do_af == 1 && !continuous) {
        /* A touch while a search still runs (two touches half a second
         * apart): with CANCEL and START sent back to back, the JP2's HAL
         * started the new search and never ended it -- ACTIVE_SCAN to the
         * end, the controller giving up at 3 s (log of 25 Nov 2026, 13:26
         * to 13:27, eight times out of eight; one touch at a time always
         * ended). So when a search is under way, CANCEL alone first, and
         * START only once a result shows it ended (INACTIVE), at most
         * 400 ms. Without a search, as before. */
        int scanning;
        pthread_mutex_lock(&g.lock);
        scanning = g.live_af == ACAMERA_CONTROL_AF_STATE_ACTIVE_SCAN ||
                   g.live_af == ACAMERA_CONTROL_AF_STATE_PASSIVE_SCAN;
        pthread_mutex_unlock(&g.lock);
        send_trigger(ACAMERA_CONTROL_AF_TRIGGER_CANCEL, ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
        if (scanning) {
            struct timespec cdl = deadline_in(400);
            pthread_mutex_lock(&g.lock);
            while (g.live_af != ACAMERA_CONTROL_AF_STATE_INACTIVE && !g.device_error)
                if (pthread_cond_timedwait(&g.cond, &g.lock, &cdl) == ETIMEDOUT) break;
            pthread_mutex_unlock(&g.lock);
        }
        send_trigger(ACAMERA_CONTROL_AF_TRIGGER_START, ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
    }
    /* The sun removed: "meter again, now", on the whole-image zone written
     * above. An AE precapture makes the HAL run its metering sequence at once;
     * left alone it stayed where the sun had put it until the phone moved.
     * The pair 0366 proved (zone + precapture: six returns out of six). (No
     * AF part: the focus is left as it is. No flash: the flash mode is off
     * unless asked.) */
    if (do_ae == 2) send_trigger(ACAMERA_CONTROL_AF_TRIGGER_IDLE, ACAMERA_CONTROL_AE_PRECAPTURE_TRIGGER_START);
    jw_init(&w, out, out_size);
    /* (live_*: the HAL's exposure on the last frame BEFORE this change, so that
     * the log shows what the automatic exposure was before a point and after
     * its removal.) */
    /* "region" is the exposure's square (5 % of the view); "af_region" the
     * focus's (15 % of the view), the one a focus tap uses. */
    {
        int64_t lx; int li;
        pthread_mutex_lock(&g.lock); lx = g.live_exp_ns; li = g.live_iso_v; pthread_mutex_unlock(&g.lock);
        jw_add(&w, "{\"ok\":true,\"ae\":%s,\"af\":%s,\"continuous\":%s,\"region\":[%d,%d,%d,%d],\"af_region\":[%d,%d,%d,%d],"
                   "\"live_exposure_ns\":%lld,\"live_iso\":%d}",
               do_ae == 1 ? "true" : "false", do_af == 1 ? "true" : "false", continuous ? "true" : "false",
               region[0], region[1], region[2], region[3], af_region[0], af_region[1], af_region[2], af_region[3],
               (long long)lx, li);
    }
    return IR_OK;
}

IR_API int indraw_focus_opt(int mode, float diopters, int wait, char *out, size_t out_size)
{
    jw_t w;
    float reached;
    if (!out || !out_size) return IR_EARG;
    if (!g.session) return fail(out, out_size, IR_ESTATE, "focus", "camera not open", 0);
    set_preview_focus_opt(mode, diopters, wait);   /* moves the lens, waits if manual and asked */
    pthread_mutex_lock(&g.lock);
    reached = g.live_focus;                        /* what the lens reports now     */
    pthread_mutex_unlock(&g.lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"requested_diopters\":%.3f,\"reached_diopters\":%.3f,"
               "\"lens_state\":%d}", diopters, reached, g.live_lens_state);
    return IR_OK;
}
IR_API int indraw_focus(int mode, float diopters, char *out, size_t out_size)
{
    return indraw_focus_opt(mode, diopters, 1, out, out_size);
}

/* Emits the SF2M "caps" line once streaming starts: the sensor's limits, as
 * the UI needs them to build its wheels (ISO range, analog ceiling, exposure
 * range) and the single-exposure ceiling (observed_shutter_max_ns from the
 * override file when set, else the built-in 1/2 s) above which the UI stacks.
 * ev_step is the HAL's AE compensation step (n/d EV) and ev_min/max its range.
 *   caps iso_min=N iso_max=N iso_analog_max=N exp_min_ns=N exp_max_ns=N
 *        shutter_max_ns=N ev_min=N ev_max=N ev_step=n/d orientation=D
 *        black=N white=N raw=W,H */
static void emit_caps(void)
{
    /* The camera's RAW16 capability, whatever this session opened (raw= gives
     * the session's RAW size, 0x0 when none): the app offers RAW from it. */
    int raw_cap_w = 0, raw_cap_h = 0;
    if (!g.lim_raw_off && !largest_output_size(g.chars, AIMAGE_FORMAT_RAW16, 0, &raw_cap_w, &raw_cap_h)) raw_cap_w = raw_cap_h = 0;
    ACameraMetadata_const_entry e;
    char line[1600];                            /* ~1200 at most today (sizes 300, lists, numbers); room for raw_cams and more */
    long long iso_min = -1, iso_max = -1, iso_analog = -1, exp_min = -1, exp_max = -1, shutter_max;
    int ev_min = 0, ev_max = 0, ev_n = 0, ev_d = 1, black = 64, white = 1023;
    float zoom_max = 1.0f, focal = 0.0f, focal_eq = 0.0f;
    char cams[64] = "", sizes[300] = "", awb[64] = "", scenes[96] = "", facing[64] = "", rawcams[32] = "";
    long long peak_edge, zebra_jpeg, zebra_raw, peak_width;
    int has_flash = 0, crop_free = 0;
    float aperture = 0.0f, min_focus = 0.0f;    /* the closest lens position, HAL diopters */
    if (!g.chars) return;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_MINIMUM_FOCUS_DISTANCE, &e) == ACAMERA_OK && e.count)
        min_focus = e.data.f[0];
    /* the profile's real stop, when the lens stops before the declared one */
    if (g.override_focus_max_d > 0 && min_focus > g.override_focus_max_d) min_focus = g.override_focus_max_d;
    /* 35 mm-equivalent focal length, by the diagonal (focal35.h). */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, &e) == ACAMERA_OK && e.count)
        focal = e.data.f[0];
    if (focal > 0 && ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_PHYSICAL_SIZE, &e) == ACAMERA_OK &&
        e.count >= 2 && e.data.f[0] > 0)
        focal_eq = focal_35mm(focal, e.data.f[0], e.data.f[1]);
    /* The camera ids the HAL lists, so the UI cycles only through real ones;
     * or the device profile's list (indraw_set_camera_list: its order, its
     * hidden cameras left out), already checked against the HAL's. */
    if (g.manager) {
        /* `own`: the profile's list split into an ACameraIdList of our own
         * (pointing into own_buf), so the loop below reads either list the
         * same way; `have` says it is ours (not to be freed by the NDK). */
        ACameraIdList *list = NULL, own;
        const char *own_ids[16];
        char own_buf[sizeof g.cam_list];
        int have = 0;
        if (g.cam_list[0]) {
            char *tok, *save = NULL;
            own.numCameras = 0;
            snprintf(own_buf, sizeof own_buf, "%s", g.cam_list);
            for (tok = strtok_r(own_buf, ",", &save); tok && own.numCameras < 16; tok = strtok_r(NULL, ",", &save))
                own_ids[own.numCameras++] = tok;
            own.cameraIds = own_ids;
            have = own.numCameras > 0;
            if (have) list = &own;
        }
        if (have || (ACameraManager_getCameraIdList(g.manager, &list) == ACAMERA_OK && list)) {
            int i; size_t n = 0;
            for (i = 0; i < list->numCameras && n < sizeof cams - 8; ++i) {
                ACameraMetadata *ch = NULL;
                const char *fc = "?";
                int hasraw = 0;
                n += (size_t)snprintf(cams + n, sizeof cams - n, "%s%s", i ? "," : "", list->cameraIds[i]);
                /* each camera's facing, for the app's focal button (back ones
                 * by a tap, the front one by a long press) */
                if (ACameraManager_getCameraCharacteristics(g.manager, list->cameraIds[i], &ch) == ACAMERA_OK && ch) {
                    ACameraMetadata_const_entry fe;
                    int rw0 = 0, rh0 = 0;
                    if (ACameraMetadata_getConstEntry(ch, ACAMERA_LENS_FACING, &fe) == ACAMERA_OK && fe.count)
                        fc = fe.data.u8[0] == ACAMERA_LENS_FACING_FRONT ? "front" : fe.data.u8[0] == ACAMERA_LENS_FACING_BACK ? "back" : "external";
                    /* ... and whether it gives RAW at all (a RAW16 output size
                     * listed): the lens-shading assistant offers only those,
                     * without opening every camera to find out (0.3.8) */
                    if (largest_output_size(ch, AIMAGE_FORMAT_RAW16, 0, &rw0, &rh0) && rw0 > 0) hasraw = 1;
                    ACameraMetadata_free(ch);
                }
                if (strlen(facing) + 10 < sizeof facing) snprintf(facing + strlen(facing), sizeof facing - strlen(facing), "%s%s", i ? "," : "", fc);
                if (strlen(rawcams) + 3 < sizeof rawcams) snprintf(rawcams + strlen(rawcams), sizeof rawcams - strlen(rawcams), "%s%d", i ? "," : "", hasraw);
            }
            if (!have) ACameraManager_deleteCameraIdList(list);
        }
    }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, &e) == ACAMERA_OK && e.count)
        zoom_max = e.data.f[0];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) == ACAMERA_OK && e.count == 2)
        { iso_min = e.data.i32[0]; iso_max = e.data.i32[1]; }
    if (iso_max > 0 && g.override_iso_max > iso_max) iso_max = g.override_iso_max;   /* the profile's tested ceiling: the wheel goes that far */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_MAX_ANALOG_SENSITIVITY, &e) == ACAMERA_OK && e.count)
        iso_analog = e.data.i32[0];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) == ACAMERA_OK && e.count == 2)
        { exp_min = e.data.i64[0]; exp_max = e.data.i64[1]; }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AE_COMPENSATION_RANGE, &e) == ACAMERA_OK && e.count == 2)
        { ev_min = e.data.i32[0]; ev_max = e.data.i32[1]; }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AE_COMPENSATION_STEP, &e) == ACAMERA_OK && e.count)
        { ev_n = e.data.r[0].numerator; ev_d = e.data.r[0].denominator ? e.data.r[0].denominator : 1; }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_BLACK_LEVEL_PATTERN, &e) == ACAMERA_OK && e.count == 4)
        black = (e.data.i32[0] + e.data.i32[1] + e.data.i32[2] + e.data.i32[3]) / 4;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_WHITE_LEVEL, &e) == ACAMERA_OK && e.count)
        white = e.data.i32[0];
    shutter_max = g.override_shutter_max_ns > 0 ? g.override_shutter_max_ns : 500000000;
    if (exp_max > 0 && g.override_exp_max_ns > exp_max) exp_max = g.override_exp_max_ns;   /* the profile's tested maximum */
    if (exp_max > 0 && shutter_max > exp_max) shutter_max = exp_max;
    {   /* JPEG sizes "WxH,WxH,..." as listed, and the AWB modes available. */
        ACameraMetadata_const_entry se;
        size_t n = 0; uint32_t i;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &se) == ACAMERA_OK &&
            se.type == ACAMERA_TYPE_INT32)
            for (i = 0; i + 3 < se.count && n < sizeof sizes - 16; i += 4)
                if (se.data.i32[i] == AIMAGE_FORMAT_JPEG && se.data.i32[i + 3] == 0 &&
                    !(g.lim_jw > 0 && (se.data.i32[i + 1] > g.lim_jw || se.data.i32[i + 2] > g.lim_jh)))
                    n += (size_t)snprintf(sizes + n, sizeof sizes - n, "%s%dx%d", n ? "," : "",
                                          se.data.i32[i + 1], se.data.i32[i + 2]);
        n = 0;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AWB_AVAILABLE_MODES, &se) == ACAMERA_OK)
            for (i = 0; i < se.count && n < sizeof awb - 4; ++i)
                n += (size_t)snprintf(awb + n, sizeof awb - n, "%s%d", n ? "," : "", se.data.u8[i]);
        n = 0;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AVAILABLE_SCENE_MODES, &se) == ACAMERA_OK)
            for (i = 0; i < se.count && n < sizeof scenes - 4; ++i)
                n += (size_t)snprintf(scenes + n, sizeof scenes - n, "%s%d", n ? "," : "", se.data.u8[i]);
    }
    /* Preview-aid thresholds: the device override or the built-in defaults. */
    peak_edge = g.override_peak_edge > 0 ? g.override_peak_edge : 40;
    zebra_jpeg = g.override_zebra_jpeg > 0 ? g.override_zebra_jpeg : 250;
    zebra_raw = g.override_zebra_raw > 0 ? g.override_zebra_raw : 992;
    peak_width = g.override_peak_width > 0 ? g.override_peak_width : 2;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_FLASH_INFO_AVAILABLE, &e) == ACAMERA_OK && e.count)
        has_flash = e.data.u8[0] ? 1 : 0;
    /* SCALER_CROPPING_TYPE: FREEFORM honours a crop anywhere; CENTER_ONLY
     * re-centres every crop (only its size counts). The loupe depends on it. */
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SCALER_CROPPING_TYPE, &e) == ACAMERA_OK && e.count)
        crop_free = e.data.u8[0] == ACAMERA_SCALER_CROPPING_TYPE_FREEFORM;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_APERTURES, &e) == ACAMERA_OK && e.count)
        aperture = e.data.f[0];                 /* phones: one fixed aperture       */
    snprintf(line, sizeof line,
             "caps proto=1 iso_min=%lld iso_max=%lld iso_analog_max=%lld exp_min_ns=%lld exp_max_ns=%lld "
             "shutter_max_ns=%lld ev_min=%d ev_max=%d ev_step=%d/%d orientation=%d black=%d white=%d "
             "raw=%d,%d jpeg=%d,%d zoom_max=%.2f focal_mm=%.2f focal_eq=%.1f "
             "peak_edge=%lld zebra_jpeg=%lld zebra_raw=%lld peak_width=%lld flash=%d crop_free=%d aperture=%.2f min_focus=%.2f min_focus_real=%.2f touch_focus=%d focus_step_pct=%d notch=%d cameras=%s facing=%s raw_cams=%s yuv_stream=%dx%d/%d focus_cal=%d jpg_default=%s raw_cap=%dx%d jpeg_sizes=%s awb_modes=%s scene_modes=%s\n",
             iso_min, iso_max, iso_analog, exp_min, exp_max, shutter_max, ev_min, ev_max, ev_n, ev_d,
             g.sensor_orientation, black, white, g.raw_w, g.raw_h, g.jpeg_w, g.jpeg_h, zoom_max,
             focal, focal_eq, peak_edge, zebra_jpeg, zebra_raw, peak_width, has_flash, crop_free, aperture, min_focus,
             /* the closest distance in real diopters: the HAL's through the
              * calibration table (none: the same) -- the controller stops
              * manual distances there */
             min_focus > 0.0f ? focus_untranslate(min_focus) : 0.0f,
             !g.no_touch_focus,                     /* 0: a focus touch is not offered on this camera (device profile) */
             g.focus_step_pct,                      /* the manual steps above 1 D, % of the value (0: constant 0.05 D) */
             g_screen_notch, cams, facing, rawcams,
             g.yuv_w > 0 ? g.yuv_w : 0, g.yuv_w > 0 ? g.yuv_h : 0, g.yuv_down > 0 ? g.yuv_down : 1, g.focus_cal_n,
             g.jpg_default[0] ? g.jpg_default : JPG_DEFAULT_BUILTIN,   /* our JPG's processing by default (the menu's green rings) */
             raw_cap_w, raw_cap_h, sizes, awb, scenes);
    if (g.lim_raw_off || g.lim_jw > 0 || g.lim_exclusive) {   /* a limited phone says so (the app shows it) */
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = '\0';
        snprintf(line + n, sizeof line - n, " limits=%s%s%s%s%s\n", g.lim_raw_off ? "raw_off" : "",
                 g.lim_raw_off && g.lim_jw > 0 ? "+" : "", g.lim_jw > 0 ? "jpeg_max" : "",
                 (g.lim_raw_off || g.lim_jw > 0) && g.lim_exclusive ? "+" : "", g.lim_exclusive ? "exclusive" : "");
    }
    emit_event(line);
}

/* Starts streaming SF2P preview frames to file descriptor `fd` (the caller's
 * chosen output, e.g. stdout). Frames begin once the preview settles (3A), and
 * flow until indraw_stream_stop, a broken pipe, or close. Returns 0, or an
 * error if the camera is not open. */
IR_API int indraw_stream_start(int fd, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_reader)
        return fail(out, out_size, IR_ESTATE, "stream", "camera not open", 0);
    pthread_mutex_lock(&g.out_lock);                /* stream_fd lives under out_lock */
    g.stream_fd = fd;
    pthread_mutex_unlock(&g.out_lock);
    emit_caps();                                    /* first SF2M line: the limits */
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"streaming\":true,\"size\":[%d,%d],\"format\":\"%s\"}",
           g.preview_w, g.preview_h, g.stream_yuv == 2 ? "SF2H_handles" : g.stream_yuv ? "SF2Y_i420" : "SF2P_rgb888");
    return IR_OK;
}

/* The viewfinder frames' format on the stream: "rgb" (SF2P, RGB888
 * converted here: the default, what every interface reads) or "yuv" (SF2Y,
 * I420, converted by the interface's GPU: half the bytes and no conversion
 * on the camera thread; 0.3.11). Asked by the interface once it is
 * running ("vf yuv"), so an interface that never asks keeps SF2P. Takes
 * effect from the next frame; may be called before or while streaming. */
/* SF2H (zero copy): the viewfinder's frames as handles of the camera's own
 * buffers, sent to the unix socket `path` the interface listens on
 * ("vf hwb PATH"); see hwb_take. Falls back to SF2Y by itself on failure. */
IR_API int indraw_stream_hwb(const char *path, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!path || !path[0] || strlen(path) >= sizeof g.hwb_path)
        return fail(out, out_size, IR_EARG, "vf", "vf hwb PATH", 0);
    pthread_mutex_lock(&g.out_lock);
    snprintf(g.hwb_path, sizeof g.hwb_path, "%s", path);
    g.stream_yuv = 2;
    pthread_mutex_unlock(&g.out_lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"vf\":\"hwb\",\"buffers\":%d}", g.vf_buffers);
    return IR_OK;
}

/* SF2A: which of the aids' maps go out after the zero-copy frames (AID_*,
 * 0-15; 0: none), with one frame in `every` (1-4: 30, 15, 10 or 7.5 maps
 * a second at 30 fps). "vf aids N [EVERY]". */
IR_API int indraw_stream_aids(int mask, int every, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (mask < 0 || mask > AID_ALL || every < 1 || every > 4)
        return fail(out, out_size, IR_EARG, "vf", "vf aids 0-15 [1-4]", 0);
    pthread_mutex_lock(&g.out_lock);
    g.aids_mask = mask;
    g.aids_every = every;
    pthread_mutex_unlock(&g.out_lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"vf_aids\":%d,\"every\":%d}", mask, every);
    return IR_OK;
}

IR_API int indraw_stream_format(const char *fmt, char *out, size_t out_size)
{
    jw_t w;
    int yuv;
    if (!out || !out_size) return IR_EARG;
    if (!fmt || (strcmp(fmt, "yuv") && strcmp(fmt, "rgb")))
        return fail(out, out_size, IR_EARG, "vf", "format: yuv or rgb", 0);
    yuv = !strcmp(fmt, "yuv");
    pthread_mutex_lock(&g.out_lock);
    g.stream_yuv = yuv;
    pthread_mutex_unlock(&g.out_lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"vf\":\"%s\"}", yuv ? "yuv" : "rgb");
    return IR_OK;
}

/* Stops streaming (the fd is not closed here; the caller owns it). */
IR_API int indraw_stream_stop(char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    pthread_mutex_lock(&g.out_lock);                /* no writer can hold the old fd after this */
    g.stream_fd = -1;
    pthread_mutex_unlock(&g.out_lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"streaming\":false}");
    return IR_OK;
}

/* Sets the session noise-reduction and edge (sharpening) modes live. They apply
 * to the PREVIEW request immediately (the viewfinder changes at once) and become
 * the default for photos, so the viewfinder matches the file (WYSIWYG). This is
 * the lever behind the UI's noise/sharpening menu. The JP2's default is
 * hq_noise/hq_edge, which "repaints" textures (the known detail-loss issue);
 * setting off_noise/off_edge here shows the real sensor detail. nr/edge are the
 * Camera2 enum values, or -1 to leave that one unchanged. Also (re)applies the
 * white balance to the preview so its colour matches the JPEG. */
IR_API int indraw_preview_settings(int nr, int edge, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1];
    uint8_t u8;
    jw_t w;
    camera_status_t st;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "preview", "camera not open", 0);
    if (nr >= 0 && !u8_list_has(g.chars, ACAMERA_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, nr))
        return fail(out, out_size, IR_EARG, "preview", "noise mode not listed", nr);
    if (edge >= 0 && !u8_list_has(g.chars, ACAMERA_EDGE_AVAILABLE_EDGE_MODES, edge))
        return fail(out, out_size, IR_EARG, "preview", "edge mode not listed", edge);

    /* The preview's processing only: it is there to judge framing, focus and
     * exposure (a clean, unsharpened view suits that best), while a photo's
     * noise reduction and sharpening come with the photo command. Before,
     * this command set both, and a choice made for the photos (no noise
     * reduction, sharpening on) turned a high-ISO preview into a maze. */
    if (nr >= 0) {
        g.pv_nr = nr;
        u8 = (uint8_t)nr;
        ACaptureRequest_setEntry_u8(g.preview_request, ACAMERA_NOISE_REDUCTION_MODE, 1, &u8);
    }
    if (edge >= 0) {
        g.pv_edge = edge;
        u8 = (uint8_t)edge;
        ACaptureRequest_setEntry_u8(g.preview_request, ACAMERA_EDGE_MODE, 1, &u8);
    }
    /* Ensure the preview uses auto white balance so its colour matches the HAL's
     * JPEG (the raw YUV->RGB without WB looked slightly warm). */
    u8 = g.awb_mode > 0 ? (uint8_t)g.awb_mode : ACAMERA_CONTROL_AWB_MODE_AUTO;
    ACaptureRequest_setEntry_u8(g.preview_request, ACAMERA_CONTROL_AWB_MODE, 1, &u8);

    /* Push the updated request so the change takes effect on the live preview. */
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "preview", "setRepeatingRequest failed", st);

    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"noise\":\"%s\",\"edge\":\"%s\"}",
           g.pv_nr >= 0 ? nr_name(g.pv_nr) : "template",
           g.pv_edge >= 0 ? edge_name(g.pv_edge) : "template");
    return IR_OK;
}

/* Sets the LIVE exposure of the preview (and of the meter frames): exposure_ns
 * and iso > 0 = manual pair (AE off), both 0 = back to the HAL's AE. The UI
 * composes semi-auto from this: it pins one value and sends the pair it
 * computed from the meter, so the viewfinder always shows the real exposure
 * (no display gain). Photos still take their own exp=/iso= arguments; the UI
 * sends the same pair. Reports what was requested. */
IR_API int indraw_preview_exposure(int64_t exposure_ns, int iso, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1];
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "exposure", "camera not open", 0);
    if (exposure_ns > 0) {
        int64_t cap = g.override_shutter_max_ns > 0 ? g.override_shutter_max_ns : 500000000;
        if (exposure_ns > cap)                        /* the HAL would lie above it */
            return fail(out, out_size, IR_EARG, "exposure", "above the single-exposure ceiling", 0);
    }
    if (exposure_ns <= 0) g.ae_lock = 0;          /* back to free automatic exposure */
    if (set_exposure(g.preview_request, exposure_ns, iso, out, out_size)) return IR_EARG;
    if (g.meter_request && set_exposure(g.meter_request, exposure_ns, iso, out, out_size)) return IR_EARG;
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "exposure", "setRepeatingRequest failed", st);
    pthread_mutex_lock(&g.lock);
    g.pv_exposure_ns = exposure_ns > 0 ? exposure_ns : 0;
    g.pv_iso = exposure_ns > 0 ? iso : 0;
    pthread_mutex_unlock(&g.lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"auto\":%s,\"exposure_ns\":%lld,\"iso\":%d}",
           exposure_ns > 0 ? "false" : "true", (long long)g.pv_exposure_ns, g.pv_iso);
    return IR_OK;
}

/* Sets the AE compensation (in the HAL's steps, see caps ev_step) for the
 * preview, the meter and every automatic photo. Ignored by the HAL when AE
 * is off, which is exactly the manual case (the UI then shows a number). */
IR_API int indraw_ev(int steps, char *out, size_t out_size)
{
    ACameraMetadata_const_entry e;
    ACaptureRequest *reqs[1];
    int32_t ev = steps;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "ev", "camera not open", 0);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_AE_COMPENSATION_RANGE, &e) == ACAMERA_OK &&
        e.count == 2 && (steps < e.data.i32[0] || steps > e.data.i32[1]))
        return fail(out, out_size, IR_EARG, "ev", "outside the compensation range", steps);
    pthread_mutex_lock(&g.lock);
    g.ev_steps = steps;
    pthread_mutex_unlock(&g.lock);
    ACaptureRequest_setEntry_i32(g.preview_request, ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION, 1, &ev);
    if (g.meter_request)
        ACaptureRequest_setEntry_i32(g.meter_request, ACAMERA_CONTROL_AE_EXPOSURE_COMPENSATION, 1, &ev);
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "ev", "setRepeatingRequest failed", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"ev_steps\":%d}", steps);
    return IR_OK;
}

/* Digital zoom: SCALER_CROP_REGION, a centred window of the active array
 * 1/factor wide and high, on every request (preview, meter, trigger, JPEG,
 * RAW), so the viewfinder and the JPEG zoom together. Factor clamped to
 * [1, SCALER_AVAILABLE_MAX_DIGITAL_ZOOM]. The RAW16 output is NOT cropped by
 * the HAL (it is always the full sensor): a DNG keeps the whole frame -- a
 * DefaultCrop tag for the zoomed window is a later addition. */
/* The active array and the zoom limit, read once per call (they are static). */
static int active_array(int32_t *ax, int32_t *ay, int32_t *aw, int32_t *ah, float *max_zoom)
{
    ACameraMetadata_const_entry e;
    if (max_zoom) {
        *max_zoom = 1.0f;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, &e) == ACAMERA_OK && e.count)
            *max_zoom = e.data.f[0];
    }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &e) != ACAMERA_OK || e.count < 4)
        return -1;
    /* Crop regions, AE / AF regions and the crops the results report are all
     * in ACTIVE-ARRAY coordinates: (0, 0) is the active array's top-left
     * pixel, whatever its offset in the pixel array (Camera2's
     * SCALER_CROP_REGION). So the offset is 0 here. Adding it (0.47.25 and
     * before) made the full-frame crop overflow by the offset: the JP2's HAL
     * let it pass; the Xperia XA2's (active array at 8,8) raised a fatal
     * device error and the viewfinder froze after the first frames. */
    *ax = 0; *ay = 0; *aw = e.data.i32[2]; *ah = e.data.i32[3];
    return 0;
}

/* The crops, in active-array pixels, even-aligned (keeps the CFA phase).
 * - photo crop: the digital zoom, centred (all requests but the preview);
 * - preview crop: the zoom window, then the focus loupe inside it -- a
 *   window loupe times smaller, centred on (loupe_cx, loupe_cy), kept inside
 *   the zoom window. The loupe is limited so zoom x loupe stays within the
 *   HAL's maximum; beyond that the app magnifies the display.
 * The preview crop is the frame the viewfinder shows, so taps are given in
 * its coordinates (indraw_tap maps them back to the array). */
static void zoom_crop(float z, int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t crop[4])
{
    if (!(z >= 1.0f)) z = 1.0f;
    crop[2] = (int32_t)(aw / z) & ~1;
    crop[3] = (int32_t)(ah / z) & ~1;
    crop[0] = ax + ((aw - crop[2]) / 2 & ~1);
    crop[1] = ay + ((ah - crop[3]) / 2 & ~1);
}
static void photo_crop(int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t crop[4]) { zoom_crop(g.zoom, ax, ay, aw, ah, crop); }
/* What a photo of w x h shows of the active array (pixels x, y, w, h): its
 * shape's part of the photo crop (viewfield.h). Zeros when unknown. */
static void photo_field(int w, int h, int32_t out[4])
{
    int32_t ax, ay, aw, ah, pc[4];
    memset(out, 0, sizeof(int32_t) * 4);
    if (w <= 0 || h <= 0 || active_array(&ax, &ay, &aw, &ah, NULL)) return;
    photo_crop(ax, ay, aw, ah, pc);
    frame_field(pc, w, h, out);
}
static void preview_crop(int32_t ax, int32_t ay, int32_t aw, int32_t ah, int32_t crop[4])
{
    int32_t zc[4];
    float l = g.loupe >= 1.0f ? g.loupe : 1.0f;
    double cx, cy, x0, y0;
    photo_crop(ax, ay, aw, ah, zc);
    if (l <= 1.0f) { memcpy(crop, zc, sizeof zc); return; }
    crop[2] = (int32_t)(zc[2] / l) & ~1;
    crop[3] = (int32_t)(zc[3] / l) & ~1;
    cx = ax + g.loupe_cx * aw;
    cy = ay + g.loupe_cy * ah;
    x0 = cx - crop[2] / 2.0;
    y0 = cy - crop[3] / 2.0;
    if (x0 < zc[0]) x0 = zc[0];
    if (y0 < zc[1]) y0 = zc[1];
    if (x0 > zc[0] + zc[2] - crop[2]) x0 = zc[0] + zc[2] - crop[2];
    if (y0 > zc[1] + zc[3] - crop[3]) y0 = zc[1] + zc[3] - crop[3];
    crop[0] = (int32_t)x0 & ~1;
    crop[1] = (int32_t)y0 & ~1;
}

/* The focus loupe: crops the PREVIEW only (photos, RAW and the meter keep
 * the photo crop), so the viewfinder gets the sensor's real detail at the
 * magnified spot -- up to the HAL's maximum over the zoom; the app enlarges
 * the display beyond that. A preview request change, on a user gesture. */
IR_API int indraw_loupe(float factor, float cx, float cy, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1];
    int32_t ax, ay, aw, ah, crop[4];
    float max_zoom, z;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request) return fail(out, out_size, IR_ESTATE, "loupe", "camera not open", 0);
    if (active_array(&ax, &ay, &aw, &ah, &max_zoom)) return fail(out, out_size, IR_ESTATE, "loupe", "no active array size", 0);
    z = g.zoom >= 1.0f ? g.zoom : 1.0f;
    if (!(factor >= 1.0f)) factor = 1.0f;
    if (factor * z > max_zoom) factor = max_zoom / z;
    if (factor < 1.0f) factor = 1.0f;
    pthread_mutex_lock(&g.lock);                    /* preview_crop reads these on the callbacks */
    g.loupe = factor;
    {   /* the centre comes in band fractions (viewfield.h): to the sensor */
        vf_rect_t b = view_band(g.preview_w, g.preview_h), p = { cx < 0 ? 0 : cx > 1 ? 1 : cx, cy < 0 ? 0 : cy > 1 ? 1 : cy, 0, 0 };
        p = vf_to_sensor(b, p);
        g.loupe_cx = (float)p.x;
        g.loupe_cy = (float)p.y;
    }
    {   /* A CENTER_ONLY HAL re-centres the crop anyway: say so, by using it.
         * (The app then keeps the HAL crop wide enough to contain the panned
         * view and pans in the display.) */
        ACameraMetadata_const_entry ct;
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SCALER_CROPPING_TYPE, &ct) == ACAMERA_OK && ct.count &&
            ct.data.u8[0] != ACAMERA_SCALER_CROPPING_TYPE_FREEFORM) { g.loupe_cx = 0.5f; g.loupe_cy = 0.5f; }
    }
    pthread_mutex_unlock(&g.lock);
    preview_crop(ax, ay, aw, ah, crop);
    ACaptureRequest_setEntry_i32(g.preview_request, ACAMERA_SCALER_CROP_REGION, 4, crop);
    if (g.meter_request) ACaptureRequest_setEntry_i32(g.meter_request, ACAMERA_SCALER_CROP_REGION, 4, crop);
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK) return fail(out, out_size, IR_ECAPTURE, "loupe", "setRepeatingRequest failed", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"loupe\":%.3f,\"crop\":[%d,%d,%d,%d]}", factor, crop[0], crop[1], crop[2], crop[3]);
    return IR_OK;
}

IR_API int indraw_zoom(float factor, char *out, size_t out_size)
{
    ACameraMetadata_const_entry e;
    ACaptureRequest *reqs[1], *all[5 + YUV_BURST_MAX];
    int32_t crop[4], ax = 0, ay = 0, aw = 0, ah = 0, n = 0, i;
    float max_zoom = 1.0f;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "zoom", "camera not open", 0);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, &e) == ACAMERA_OK && e.count)
        max_zoom = e.data.f[0];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &e) != ACAMERA_OK || e.count < 4)
        return fail(out, out_size, IR_ESTATE, "zoom", "no active array size", 0);
    ax = 0; ay = 0; aw = e.data.i32[2]; ah = e.data.i32[3];   /* active-array coordinates (see active_array) */
    if (!(factor >= 1.0f)) factor = 1.0f;
    if (factor > max_zoom) factor = max_zoom;
    pthread_mutex_lock(&g.lock);
    g.zoom = factor;
    if (g.loupe * factor > max_zoom) g.loupe = max_zoom / factor;   /* keep the product legal */
    pthread_mutex_unlock(&g.lock);
    photo_crop(ax, ay, aw, ah, crop);
    all[n++] = g.still_request;
    all[n++] = g.trigger_request;
    if (g.raw_request) all[n++] = g.raw_request;
    if (g.yuv_request) all[n++] = g.yuv_request;   /* our JPEG is a finished photo: it follows the zoom (a DNG does not) */
    /* ... and so does our JPEG of several merged frames (2 to 8), taken with its own
     * requests (one per frame, indraw_yuv_burst): they were left out, so a
     * multi-frame JPG came out unzoomed while its Exif said zoomed (found
     * by the user, 12 Nov). (Its DNG is the RAW stream: full frame anyway.) */
    for (i = 0; i < YUV_BURST_MAX; ++i) if (g.yuv_burst_req[i]) all[n++] = g.yuv_burst_req[i];
    for (i = 0; i < n; ++i)
        if (all[i]) ACaptureRequest_setEntry_i32(all[i], ACAMERA_SCALER_CROP_REGION, 4, crop);
    {   /* the preview: the zoom window, and the loupe inside it if one is open.
         * The meter request takes it too: its RAW output ignores crops, and its
         * preview frame must look like the viewfinder's (it beat otherwise). */
        int32_t pc[4];
        preview_crop(ax, ay, aw, ah, pc);
        ACaptureRequest_setEntry_i32(g.preview_request, ACAMERA_SCALER_CROP_REGION, 4, pc);
        if (g.meter_request) ACaptureRequest_setEntry_i32(g.meter_request, ACAMERA_SCALER_CROP_REGION, 4, pc);
    }
    zoom_af_region();                                 /* zoomed, nothing tapped: focus in the frame */
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "zoom", "setRepeatingRequest failed", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"zoom\":%.3f,\"max_zoom\":%.3f,\"crop\":[%d,%d,%d,%d]}",
           factor, max_zoom, crop[0], crop[1], crop[2], crop[3]);
    return IR_OK;
}

/* Adds our JPEG's capture requests (the YUV photo, and the up to
 * YUV_BURST_MAX of a JPG of several merged frames) to a list of requests
 * a setting is written into. They are reusable requests made once at the open, like the HAL
 * JPEG's still_request: a setting written into the preview only reaches
 * them if it is written there too. Up to 0.3.10-519 the white balance was
 * not: on the JP2 (MediaTek) the photo followed the
 * viewfinder anyway, the HAL applying its current white to every capture;
 * on the Xperia 10 III (Qualcomm), which applies each request's own
 * settings, our JPG kept the automatic white whatever the menu said
 * (23 Nov 2026). `all` must have room for YUV_REQS more. Until patch 0549
 * only the first four burst requests were added: since the JPG of 8
 * frames (0.3.11), its frames 5 to 8 kept the automatic white on the
 * Xperia 10 III. */
#define YUV_REQS (1 + YUV_BURST_MAX)
static void add_yuv_requests(ACaptureRequest **all, int *n)
{
    int i;
    if (g.yuv_request) all[(*n)++] = g.yuv_request;
    for (i = 0; i < YUV_BURST_MAX; ++i) if (g.yuv_burst_req[i]) all[(*n)++] = g.yuv_burst_req[i];
}

/* White balance (JPEG and preview; the RAW stays linear, its as-shot
 * multipliers are only written as metadata): CONTROL_AWB_MODE on every
 * request. mode is the Camera2 value (1 AUTO .. 8 SHADE); OFF is refused
 * because without manual gains it would leave the HAL's last state. */
static int wb_apply(int shift, int tint, char *out, size_t out_size);
static int wb_wait_awb(void);
IR_API int indraw_wb(int mode, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1], *all[5 + YUV_REQS];   /* 5 HAL requests + our JPEG's (add_yuv_requests) */
    uint8_t u8;
    int n = 0, i;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "wb", "camera not open", 0);
    if (mode <= 0 || !u8_list_has(g.chars, ACAMERA_CONTROL_AWB_AVAILABLE_MODES, mode))
        return fail(out, out_size, IR_EARG, "wb", "white balance mode not listed", mode);
    if (g.wb_fixed || g.wb_offset_on || ((g.wb_shift || g.wb_tint) && mode == g.awb_mode)) {
        /* A measured white rules whatever the mode; and the SAME mode sent
         * again while a shift is in force (the menu restates it with every
         * setting) must not touch anything: re-enabling the AWB, even for a
         * few frames, let it write new gains into the base of the next step
         * (a visible jump each time). The mode is recorded for the return. */
        g.awb_mode = mode;
        jw_init(&w, out, out_size);
        jw_add(&w, "{\"ok\":true,\"awb_mode\":%d,\"kept\":\"%s\"}", mode, g.wb_fixed ? "fixed white" : g.wb_offset_on ? "white offset" : "manual shift");
        return IR_OK;
    }
    if (g.wb_shift || g.wb_tint) {
        /* ANOTHER mode chosen while a shift is in force (daylight to cloudy,
         * say): the shift moves onto the new mode's neutral. The AWB runs in
         * the new mode until it has settled (wb_apply waits for it, up to
         * 2 s), then the same shift and tint are applied again on that base. */
        int shift = g.wb_shift, tint = g.wb_tint, err;
        g.awb_mode = mode;
        err = wb_apply(0, 0, out, out_size);          /* the AWB, in the new mode */
        if (err) return err;
        pthread_mutex_lock(&g.lock);
        g.awb_seen = 0; g.awb_auto_results = 0;       /* its neutral must be a new, settled one */
        pthread_mutex_unlock(&g.lock);
        return wb_apply(shift, tint, out, out_size);
    }
    u8 = (uint8_t)mode;
    all[n++] = g.preview_request;
    all[n++] = g.still_request;
    all[n++] = g.trigger_request;
    if (g.raw_request) all[n++] = g.raw_request;
    if (g.meter_request) all[n++] = g.meter_request;
    add_yuv_requests(all, &n);                   /* our JPG: the same white (add_yuv_requests) */
    for (i = 0; i < n; ++i)
        if (all[i]) ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_AWB_MODE, 1, &u8);
    g.awb_mode = mode;
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "wb", "setRepeatingRequest failed", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"awb_mode\":%d}", mode);
    return IR_OK;
}

/* Manual white balance, as a SHIFT from the HAL's own AWB (JPEG + preview;
 * the RAW stays linear, its as-shot neutral is only metadata): AWB off,
 * colour-correction TRANSFORM_MATRIX with the AWB's last transform and its
 * last gains shifted -- `shift` percent on the red/blue ratio (positive =
 * warmer image; patch 0645, steps of 5 % before), `tint` percent of green
 * (negative = greener, positive = magenta); a negative value undoes the
 * positive one, as the CLI's colourfix warmth and tint (colourfix.c).
 * shift 0 and tint 0 = back to AWB, colour correction back to the HAL's
 * own (FAST) so its gains apply again. Applied in the ISP, after the
 * sensor, so preview and JPEG agree and the RAW is untouched. */
/* The gains of a manual white: `base` (a fixed white, or the AWB's last)
 * shifted by `shift` % on the red/blue ratio (+S: x (1 + S/100), -S: the
 * inverse; red and blue take its square root each) and `tint` % of green
 * (+T: / (1 + T/100), -T: x (1 + |T|/100)). */
static void wb_shifted(const float base[4], int shift, int tint, float gains[4])
{
    const double ratio = shift >= 0 ? 1.0 + shift / 100.0 : 1.0 / (1.0 - shift / 100.0);
    const double k = sqrt(ratio), t = tint >= 0 ? 1.0 / (1.0 + tint / 100.0) : 1.0 - tint / 100.0;
    gains[0] = (float)(base[0] * k);
    gains[1] = (float)(base[1] * t);
    gains[2] = (float)(base[2] * t);
    gains[3] = (float)(base[3] / k);
}
IR_API int indraw_wb_manual(int shift, int tint, char *out, size_t out_size)
{
    return wb_apply(shift, tint, out, out_size);
}
/* The user's white for the open camera, as gains on linear red, green and
 * blue (the CLI's colourfix_gains: its warmth and tint), applied to our
 * JPG by the CLI and here to the DNG: its as-shot neutral is divided by
 * them, so that a developer opens it as warm as our JPG. The pixels are
 * not changed, and the camera's automatic white balance keeps running.
 * 1, 1, 1: none. (g_neutral_k, kept by dng_params_from.) */
IR_API int indraw_neutral_scale(double gr, double gg, double gb)
{
    if (!(gr > 0.1 && gr < 10.0 && gg > 0.1 && gg < 10.0 && gb > 0.1 && gb < 10.0)) return IR_EARG;
    pthread_mutex_lock(&g_neutral_lock);
    g_neutral_k[0] = gr; g_neutral_k[1] = gg; g_neutral_k[2] = gb;
    pthread_mutex_unlock(&g_neutral_lock);
    return IR_OK;
}
/* The manual white balance from its base (the measured white when one is
 * fixed, else the AWB's last gains) and the shift / tint on top; with no
 * base fixed and no shift, back to the HAL's AWB. */
static int wb_apply(int shift, int tint, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1], *all[5 + YUV_REQS];   /* 5 HAL requests + our JPEG's (add_yuv_requests) */
    float gains[4] = { 1, 1, 1, 1 };
    uint8_t u8, cc;
    int n = 0, i;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "wb", "camera not open", 0);
    all[n++] = g.preview_request;
    all[n++] = g.still_request;
    all[n++] = g.trigger_request;
    if (g.raw_request) all[n++] = g.raw_request;
    if (g.meter_request) all[n++] = g.meter_request;
    add_yuv_requests(all, &n);                   /* our JPG: the same white (add_yuv_requests) */
    if (shift < -600 || shift > 600 || tint < -300 || tint > 300)          /* red/blue x 7 or / 7, green x 4 or / 4 */
        return fail(out, out_size, IR_EARG, "wb", "shift -600..600, tint -300..300", shift);
    if (shift == 0 && tint == 0 && !g.wb_fixed && !g.wb_offset_on) {  /* back to the HAL's AWB     */
        pthread_mutex_lock(&g.lock);
        g.wb_shift = 0; g.wb_tint = 0;
        g.wb_base_frozen = 0;                     /* the next shift starts from the AWB's neutral again */
        pthread_mutex_unlock(&g.lock);
        u8 = g.awb_mode > 0 ? (uint8_t)g.awb_mode : ACAMERA_CONTROL_AWB_MODE_AUTO;
        cc = ACAMERA_COLOR_CORRECTION_MODE_FAST;
        for (i = 0; i < n; ++i) {
            if (!all[i]) continue;
            ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_AWB_MODE, 1, &u8);
            ACaptureRequest_setEntry_u8(all[i], ACAMERA_COLOR_CORRECTION_MODE, 1, &cc);
        }
    } else {
        float base[4];
        ACameraMetadata_rational tr[9];
        /* A manual white needs the AWB's neutral: its first settled result
         * is waited for (a shift kept from the last run arrives right after
         * the start). Nothing is changed if it does not come: the state stays
         * what it was, and the caller may ask again. */
        if (!g.wb_base_frozen && !wb_wait_awb())
            return fail(out, out_size, IR_ESTATE, "wb", "no AWB result yet", 0);
        pthread_mutex_lock(&g.lock);                  /* the result thread writes the AWB's gains */
        /* The base is FROZEN at the first step away from zero and kept for
         * every step until the return to zero: each step is then an exact
         * multiple of the same neutral, and the AWB's later estimates cannot
         * move the result between two steps. A fixed white is its own base
         * for the gains; the transform is the frozen one in both cases. */
        if (!g.wb_base_frozen) {
            memcpy(g.wb_base_gains, g.awb_gains, sizeof g.wb_base_gains);
            memcpy(g.wb_base_transform, g.awb_transform, sizeof g.wb_base_transform);
            g.wb_base_frozen = 1;
        }
        memcpy(base, g.wb_fixed ? g.wb_fixed_gains : g.wb_base_gains, sizeof base);
        /* A white carried from another camera: this camera's AWB neutral,
         * moved the way that white was moved from ITS camera's AWB. */
        if (!g.wb_fixed && g.wb_offset_on) { base[0] *= g.wb_offset_r; base[3] *= g.wb_offset_b; }
        memcpy(tr, g.wb_base_transform, sizeof tr);
        g.wb_shift = shift; g.wb_tint = tint;         /* from here the results' gains are ours: not read as the AWB's */
        pthread_mutex_unlock(&g.lock);
        wb_shifted(base, shift, tint, gains);         /* R, G even, G odd, B */
        u8 = ACAMERA_CONTROL_AWB_MODE_OFF;
        cc = ACAMERA_COLOR_CORRECTION_MODE_TRANSFORM_MATRIX;
        for (i = 0; i < n; ++i) {
            if (!all[i]) continue;
            ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_AWB_MODE, 1, &u8);
            ACaptureRequest_setEntry_u8(all[i], ACAMERA_COLOR_CORRECTION_MODE, 1, &cc);
            ACaptureRequest_setEntry_rational(all[i], ACAMERA_COLOR_CORRECTION_TRANSFORM, 9, tr);
            ACaptureRequest_setEntry_float(all[i], ACAMERA_COLOR_CORRECTION_GAINS, 4, gains);
        }
    }
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "wb", "setRepeatingRequest failed", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"manual\":%s,\"fixed\":%s,\"shift\":%d,\"tint\":%d,\"gains\":[%.3f,%.3f,%.3f,%.3f]}",
           (shift || tint || g.wb_fixed || g.wb_offset_on) ? "true" : "false", g.wb_fixed ? "true" : "false", shift, tint, gains[0], gains[1], gains[2], gains[3]);
    return IR_OK;
}

/* Waits (up to 2 s) for the AWB's first SETTLED result (see the result
 * handler): its gains and colour transform are the base a manual white
 * balance keeps. */
static int wb_wait_awb(void)
{
    int i, seen = 0;
    for (i = 0; i < 40 && !seen; ++i) {
        pthread_mutex_lock(&g.lock);
        seen = g.awb_seen;
        pthread_mutex_unlock(&g.lock);
        if (!seen) usleep(50000);
    }
    return seen;
}

/* A measured white balance, fixed (gains R, Ge, Go, B), or cleared (NULL):
 * the base of the manual white balance from now on; the shift and tint are
 * reset (they start again from the measured white). Restores a pick kept
 * across restarts. */
IR_API int indraw_wb_fixed(const float *gains, char *out, size_t out_size)
{
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request) return fail(out, out_size, IR_ESTATE, "wb", "camera not open", 0);
    if (gains) {
        int k;
        for (k = 0; k < 4; ++k)
            if (!(gains[k] > 0.05f && gains[k] < 20.0f)) return fail(out, out_size, IR_EARG, "wb", "gains out of range", k);
        if (!wb_wait_awb()) return fail(out, out_size, IR_ESTATE, "wb", "no AWB result yet", 0);
        pthread_mutex_lock(&g.lock);
        memcpy(g.wb_fixed_gains, gains, sizeof g.wb_fixed_gains);
        g.wb_fixed = 1;
        pthread_mutex_unlock(&g.lock);
    } else {
        pthread_mutex_lock(&g.lock);
        g.wb_fixed = 0;
        pthread_mutex_unlock(&g.lock);
    }
    return wb_apply(0, 0, out, out_size);
}

/* A white measured on another camera, carried to this one (0.3.8).
 *
 * Why not just send that white's gains? Gains are the sensor's own: "multiply
 * this sensor's red by 1.12 and its blue by 3.03 to make a white grey". The
 * JP2's three cameras have three different sensors, so another camera's gains
 * give a colour cast. What carries over is how far that white was from its
 * camera's AUTOMATIC white when it was measured: e.g. "18 % more red and 9 %
 * less blue than automatic" -- the user's intention, whether a neutral
 * correction or a deliberate tint (a white measured on a coloured card).
 *
 * f = { red factor, blue factor }, each > 0 (1 = no change); NULL clears.
 * The result: this camera's AWB gains (frozen at the first manual step, as
 * for the warmth and tint), red and blue multiplied by f. Approximate: each
 * camera's automatic white leans its own way under the same light. A white
 * measured on THIS camera (indraw_wb_fixed) takes precedence. */
IR_API int indraw_wb_offset(const float *f, char *out, size_t out_size)
{
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request) return fail(out, out_size, IR_ESTATE, "wb", "camera not open", 0);
    if (f) {
        if (!(f[0] > 0.1f && f[0] < 10.0f && f[1] > 0.1f && f[1] < 10.0f))
            return fail(out, out_size, IR_EARG, "wb", "offset factors out of range", 0);
        if (!g.wb_base_frozen && !wb_wait_awb()) return fail(out, out_size, IR_ESTATE, "wb", "no AWB result yet", 0);
        pthread_mutex_lock(&g.lock);
        g.wb_offset_r = f[0]; g.wb_offset_b = f[1];
        g.wb_offset_on = 1;
        pthread_mutex_unlock(&g.lock);
    } else {
        pthread_mutex_lock(&g.lock);
        g.wb_offset_on = 0;
        pthread_mutex_unlock(&g.lock);
    }
    return wb_apply(g.wb_shift, g.wb_tint, out, out_size);
}

/* Measures the white on a neutral object -- the spot of a light reference,
 * else the middle of what is shown -- on one RAW frame, and fixes it (as
 * indraw_wb_fixed). The interface learns the outcome from the event
 * "wbpick ok=1 gains=R,Ge,Go,B" or "wbpick ok=0 why=clipped|dark|timeout|
 * no_raw". The camera's colour shading makes a pick off-centre slightly
 * less exact (the raw corners carry a colour cast the HAL corrects later). */
IR_API int indraw_wb_pick(char *out, size_t out_size)
{
    struct timespec dl = deadline_in(2500);
    int done = 0, status = 0, from_vf = 0;
    double rgb[3];
    float gains[4];
    char ev[160];
    if (!out || !out_size) return IR_EARG;
    if (!g.session) return fail(out, out_size, IR_ESTATE, "wb", "camera not open", 0);
    /* With RAW: the meter thread measures on a RAW frame. Without (the JP2's
     * front and wide cameras): the viewfinder's listener measures on its
     * next frame (wbpick_from_view), which needs the viewfinder streamed. */
    if (!g.meter_request) {
        int streaming;
        pthread_mutex_lock(&g.out_lock);
        streaming = g.stream_fd >= 0;
        pthread_mutex_unlock(&g.out_lock);
        if (!streaming) { emit_event("wbpick ok=0 why=no_raw\n"); return fail(out, out_size, IR_ESTATE, "wb", "no RAW stream and no viewfinder", 0); }
    }
    pthread_mutex_lock(&g.lock);
    g.wbpick_done = 0;
    g.wbpick_from_vf = 0;
    g.wbpick_pending = 1;
    pthread_cond_broadcast(&g.cond);                /* wake the meter thread */
    while (!g.wbpick_done)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    done = g.wbpick_done; status = g.wbpick_status; from_vf = g.wbpick_from_vf;
    memcpy(rgb, g.wbpick_rgb, sizeof rgb);
    memcpy(gains, g.wbpick_gains, sizeof gains);
    g.wbpick_pending = 0;
    pthread_mutex_unlock(&g.lock);
    if (!done || status) {
        /* status 3 (the viewfinder's white balance unknown) has no word of
         * its own in the interface: "timeout", a plain "could not measure" */
        snprintf(ev, sizeof ev, "wbpick ok=0 why=%s\n", !done || status == 3 ? "timeout" : status == 1 ? "clipped" : "dark");
        emit_event(ev);
        return fail(out, out_size, IR_ECAPTURE, "wb", !done ? "no measure" : status == 1 ? "clipped" : status == 2 ? "too dark" : "no white balance in the frame's result", status);
    }
    /* From RAW: the gains that make this camera RGB neutral, green at 1.
     * From the viewfinder: wbpick_from_view gave the gains already. */
    if (!from_vf) { gains[0] = (float)(rgb[1] / rgb[0]); gains[1] = 1.0f; gains[2] = 1.0f; gains[3] = (float)(rgb[1] / rgb[2]); }
    if (indraw_wb_fixed(gains, out, out_size) != IR_OK) {
        emit_event("wbpick ok=0 why=apply\n");
        return IR_ECAPTURE;
    }
    /* With the camera's automatic white at the time of the measure (its
     * frozen base if a manual white was already in force): the interface
     * keeps the ratio between the two, to carry this white to another
     * camera as an offset (indraw_wb_offset). */
    {
        float awb[4];
        pthread_mutex_lock(&g.lock);
        memcpy(awb, g.wb_base_frozen ? g.wb_base_gains : g.awb_gains, sizeof awb);
        pthread_mutex_unlock(&g.lock);
        snprintf(ev, sizeof ev, "wbpick ok=1 gains=%.4f,%.4f,%.4f,%.4f awb=%.4f,%.4f,%.4f,%.4f\n",
                 gains[0], gains[1], gains[2], gains[3], awb[0], awb[1], awb[2], awb[3]);
    }
    emit_event(ev);
    return IR_OK;
}

/* Scene mode: CONTROL_MODE USE_SCENE_MODE + CONTROL_SCENE_MODE on every
 * request (mode > 0), or back to CONTROL_MODE AUTO (mode 0). A scene is a
 * grouped control: the HAL then drives AE / AWB / AF itself, so the UI greys
 * the atomic controls while one is on (the engine still accepts them, the
 * HAL ignores most). The mode is the Camera2 value (caps: scene_modes). */
IR_API int indraw_scene(int mode, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1], *all[5];
    uint8_t ctrl, scene;
    int n = 0, i;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "scene", "camera not open", 0);
    if (mode > 0 && !u8_list_has(g.chars, ACAMERA_CONTROL_AVAILABLE_SCENE_MODES, mode))
        return fail(out, out_size, IR_EARG, "scene", "scene mode not listed", mode);
    ctrl = mode > 0 ? ACAMERA_CONTROL_MODE_USE_SCENE_MODE : ACAMERA_CONTROL_MODE_AUTO;
    scene = mode > 0 ? (uint8_t)mode : ACAMERA_CONTROL_SCENE_MODE_DISABLED;
    all[n++] = g.preview_request;
    all[n++] = g.still_request;
    all[n++] = g.trigger_request;
    if (g.raw_request) all[n++] = g.raw_request;
    if (g.meter_request) all[n++] = g.meter_request;
    for (i = 0; i < n; ++i) {
        if (!all[i]) continue;
        ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_MODE, 1, &ctrl);
        ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_SCENE_MODE, 1, &scene);
    }
    g.scene_mode = mode > 0 ? mode : 0;               /* set_variant keeps it on captures */
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "scene", "setRepeatingRequest failed", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"scene_mode\":%d}", mode);
    return IR_OK;
}

/* How long a photo waits for the AF scan / AE precapture it asked for, in
 * ms (the "focus delay" of the menu); a timeout is not fatal, the shot is
 * taken as is and reported "timeout". 0 = the default 2000. */
IR_API int indraw_set_af_wait(int ms, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    g.af_wait_ms = ms > 0 ? ms : 0;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"af_wait_ms\":%d}", g.af_wait_ms > 0 ? g.af_wait_ms : 1500);
    return IR_OK;
}

/* The lens position the HAL last reported (LENS_FOCUS_DISTANCE of the latest
 * preview result, in the HAL's own "diopters"), for the focus calibration
 * assistant: after the user focused on a target at a known distance, this is
 * the value that distance maps to. Negative when unknown. */
IR_API float indraw_lens_position(void)
{
    float v;
    pthread_mutex_lock(&g.lock);
    v = g.live_focus;
    pthread_mutex_unlock(&g.lock);
    return v;
}

/* Writes the AE lock state on every request (automatic exposure only reads
 * it; a manual pair ignores it) and restarts the preview with it. */
static int apply_ae_lock(int on)
{
    ACaptureRequest *reqs[1], *all[5];
    uint8_t lk = on ? ACAMERA_CONTROL_AE_LOCK_ON : ACAMERA_CONTROL_AE_LOCK_OFF;
    int n = 0, i;
    g.ae_lock = on;
    all[n++] = g.preview_request;
    all[n++] = g.still_request;
    all[n++] = g.trigger_request;
    if (g.raw_request) all[n++] = g.raw_request;
    if (g.meter_request) all[n++] = g.meter_request;
    for (i = 0; i < n; ++i) if (all[i]) ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_AE_LOCK, 1, &lk);
    reqs[0] = g.preview_request;
    return preview_repeat(reqs) == ACAMERA_OK ? 0 : -1;
}

/* Holds (on) or frees (off) the automatic exposure. The UI holds it once the
 * HAL's AE has converged on a tapped point; a new tap, "tap ... clear" and
 * "exposure auto" free it. One request change per user action, none in
 * between: the preview's flow and the focus are never disturbed. */
IR_API int indraw_ae_lock(int on, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request) return fail(out, out_size, IR_ESTATE, "aelock", "camera not open", 0);
    if (apply_ae_lock(on ? 1 : 0)) return fail(out, out_size, IR_ECAPTURE, "aelock", "setRepeatingRequest failed", 0);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"ae_lock\":%s}", on ? "true" : "false");
    return IR_OK;
}

/* The orientation a photo must carry so it shows upright ON THE GROUND,
 * whatever the OS does with its screen: the sensor's mounting plus the
 * phone's physical rotation at the shot (gravity, read by the interface's
 * orientation sensor), the other way round for a front camera -- the
 * Camera2 rule for JPEG_ORIENTATION. In degrees, clockwise. */
static int photo_orientation_deg(void)
{
    int d = g.lens_front ? (g.sensor_orientation - g.device_rot + 360) % 360
                         : (g.sensor_orientation + g.device_rot) % 360;
    return d;
}
/* The same as a TIFF/DNG Orientation code (1 upright, 6 = 90 CW, 3 = 180, 8 = 270 CW). */
static int photo_orientation_tiff(void)
{
    switch (photo_orientation_deg()) {
    case 90:  return 6;
    case 180: return 3;
    case 270: return 8;
    default:  return 1;
    }
}

/* The window the interface shows, normalised in the active array (the
 * controller's display window): what the histograms cover -- "what you see
 * is what is measured". The HAL's own frame can be wider (a centre-only HAL
 * crops little away from the centre; a gesture keeps it at the zoom window). */
IR_API int indraw_view_window(double x, double y, double w, double h, char *out, size_t out_size)
{
    jw_t w_;
    if (!out || !out_size) return IR_EARG;
    if (!(w > 0) || !(h > 0) || x < 0 || y < 0 || x + w > 1.0001 || y + h > 1.0001)
        return fail(out, out_size, IR_EARG, "viewwin", "x y w h in 0..1", 0);
    {   /* sent in band fractions (viewfield.h), kept in sensor fractions:
         * a 16:9 viewfinder shows only the middle of a 4:3 sensor, and that
         * is what the histograms and the zones must cover */
        vf_rect_t v = { x, y, w, h }, b = view_band(g.preview_w, g.preview_h), sv = vf_to_sensor(b, v);
        pthread_mutex_lock(&g.lock);
        g.view_win[0] = sv.x; g.view_win[1] = sv.y; g.view_win[2] = sv.w; g.view_win[3] = sv.h;
        g.have_view_win = !(sv.x <= 0.0001 && sv.y <= 0.0001 && sv.w >= 0.9999 && sv.h >= 0.9999);
        pthread_mutex_unlock(&g.lock);
    }
    /* Only recorded (the tap zones are sized on it): no request goes to the
     * camera here. 0366 re-sent the repeating request at every change, up to
     * 76 times a second while a finger moved the loupe. */
    jw_init(&w_, out, out_size);
    jw_add(&w_, "{\"ok\":true,\"view\":[%.4f,%.4f,%.4f,%.4f]}", x, y, w, h);
    return IR_OK;
}

/* The phone's physical rotation, from the interface (0, 90, 180, 270
 * clockwise from its natural portrait). Kept until the next; read at each
 * shot. Independent of the screen's orientation lock. */
IR_API int indraw_orient(int degrees, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270)
        return fail(out, out_size, IR_EARG, "orient", "0, 90, 180 or 270", degrees);
    g.device_rot = degrees;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"device_rot\":%d,\"photo_orientation\":%d}", degrees, photo_orientation_deg());
    return IR_OK;
}

/* Flash: off, auto, on (fires with the photo; in automatic exposure through
 * the AE mode and a precapture with pre-flash, in manual as a single flash),
 * or torch (continuous light, on the preview and the photos). Refused when
 * the camera has no flash unit (FLASH_INFO_AVAILABLE). */
/* A vendor (chipset) request key, from the device profile's "vendor_request"
 * list: tag id (0x8000xxxx), type (0 u8, 1 i32, 2 float, 3 i64), value, and
 * which requests take it (on: 0 preview only, 1 photo requests only, 2 all).
 * The engine never interprets such keys (they belong to one chipset, hence
 * to override-hal.json); it applies what the file says and reports whether
 * the NDK accepted it (a key the camera service has not published is
 * refused by the NDK). Applied at open, kept on the requests after. */
/* --- The measured lens-shading calibration -------------------------------
 * File name (so that users of the same phone can exchange it):
 *   shading_<manufacturer>-<model>_cam<ID>_<W>x<H>.json
 * from ro.product.manufacturer / ro.product.model (lowercase, anything but
 * letters and digits as '-'), the camera id and the raw size; looked for in
 * the user's dir, then in the one shipped with indRAW. Checked against the
 * sensor (CFA, size) before use. mode: 1 measured (if found), 0 HAL, 2 none. */
static void slug_into(const char *src, char *out, size_t n)
{
    size_t k = 0;
    for (; *src && k + 1 < n; ++src) {
        char c = *src;
        if (c >= 'A' && c <= 'Z') c = (char)(c - 'A' + 'a');
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) out[k++] = c;
        else if (k > 0 && out[k - 1] != '-') out[k++] = '-';
    }
    while (k > 0 && out[k - 1] == '-') --k;
    out[k] = '\0';
}
/* "cal_done ok=1 path=..." / "cal_done ok=0 why=...": the calibration's
 * outcome as an event, so the interface's assistant (which does not see
 * command replies) learns it, like wbpick. Paths carry no spaces. */
static void cal_done_event(int ok, const char *path, const char *why)
{
    char ev[800], w[200];
    int i;
    if (ok) { snprintf(ev, sizeof ev, "cal_done ok=1 path=%s\n", path ? path : ""); emit_event(ev); return; }
    /* the event line is split on spaces: spaces in the reason become '_' */
    snprintf(w, sizeof w, "%s", why ? why : "");
    for (i = 0; w[i]; ++i) if (w[i] == ' ') w[i] = '_';
    snprintf(ev, sizeof ev, "cal_done ok=0 why=%s\n", w);
    emit_event(ev);
}

/* Reads a just-written flat-field DNG back into a capture grid. The file is
 * ours (indraw_raw wrote it a moment ago), so the path is trusted. */
static int cal_read_back(const char *path, int rows, int cols, double hal_d, double cct,
                         shading_capture_t *cap, char *err, size_t errn)
{
    FILE *f = fopen(path, "rb");
    long len;
    uint8_t *bytes;
    int rc;
    if (!f) { snprintf(err, errn, "cannot reopen the capture"); return -1; }
    fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
    if (len <= 0 || !(bytes = malloc((size_t)len))) { fclose(f); snprintf(err, errn, "capture unreadable"); return -1; }
    if (fread(bytes, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(bytes); snprintf(err, errn, "short read"); return -1; }
    fclose(f);
    rc = shading_read_dng(bytes, (size_t)len, rows, cols, hal_d, cct, cap, err, errn);
    free(bytes);
    return rc;
}

static double target_dn(void) { return 500.0; }   /* centre target on a 10-bit sensor */
/* Finds an exposure (returns ns and iso) giving a centre near `target` DN
 * on a flat field, not clipped: starts from the lowest ISO and a short time,
 * takes measure-only RAW frames and scales the exposure toward the target,
 * halving if it clips. Up to 6 tries. 0 on success. */
static int cal_find_exposure(int64_t *ns_out, int *iso_out, char *err, size_t errn)
{
    ACameraMetadata_const_entry e;
    int iso_min = 100, iso_max = 3200, iso = 400, tries;
    int64_t ns = 30000000, ns_max = 500000000;   /* start 1/33 s, ceiling 1/2 s */
    char out[1024];
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) == ACAMERA_OK && e.count >= 2)
        { iso_min = e.data.i32[0]; iso_max = e.data.i32[1]; }
    if (iso < iso_min) iso = iso_min;
    if (iso > iso_max) iso = iso_max;
    /* Walk exposure (time x iso) toward a centre near target_dn(), scaling by
     * the measured ratio each time -- time first up to 1/2 s, then iso up to
     * the maximum. Halve if it clips. Flat fields through a diffuser can be
     * dim, so this must reach far, not cap at x4 from the lowest ISO (0.47.40:
     * the first version started at iso_min, 1/50 s and never reached 500 DN). */
    for (tries = 0; tries < 10; ++tries) {
        double centre, clip, f;
        if (indraw_raw("-", "", IR_FOCUS_RAW, 0.0f, 0, ns, iso, 0, 15000, out, sizeof out) != IR_OK) {
            snprintf(err, errn, "metering failed"); return -1;
        }
        {
            const char *cm = strstr(out, "\"center_mean\":"), *cp = strstr(out, "\"center_clip_pct\":");
            centre = cm ? atof(cm + 14) : 0;
            clip = cp ? atof(cp + 18) : 0;
        }
        if (clip > 1.0) {                        /* too bright: less light */
            if (iso > iso_min) iso = iso / 2 < iso_min ? iso_min : iso / 2;
            else if (ns > 2000000) ns /= 2;
            else { snprintf(err, errn, "cannot avoid clipping"); return -1; }
            continue;
        }
        if (centre > target_dn() * 0.8 && centre < target_dn() * 1.2) { *ns_out = ns; *iso_out = iso; return 0; }
        f = centre > 1 ? target_dn() / centre : 8.0;  /* how much more light we need */
        if (f > 1.0) {                           /* brighter: time first, then iso */
            if (ns < ns_max) {
                ns = (int64_t)(ns * f);
                if (ns > ns_max) { iso = (int)(iso * (double)ns / ns_max); ns = ns_max; }
            } else {
                iso = (int)(iso * f);
            }
            if (iso > iso_max) iso = iso_max;
        } else {                                 /* darker: iso first, then time */
            if (iso > iso_min) { iso = (int)(iso * f); if (iso < iso_min) iso = iso_min; }
            else ns = (int64_t)(ns * f);
        }
        if (ns < 1000000) ns = 1000000;
    }
    snprintf(err, errn, "could not settle the exposure (too dark even at the maximum)");
    return -1;
}

/* Builds (or extends) a lens-shading calibration by capturing flat fields.
 * cct: the light's colour temperature, 0 (the assistant) = as the camera sees it,
 * the mean over the captures (light_cct; 5500 K if it cannot say, as for a photo).
 * A nominal one, a lamp's label or "daylight 5500 K", is not what a photo is looked
 * up by: the sun's reads about 4650 K on the JP2. The caller also says whether to measure the LUMINANCE too (full: the lens positions)
 * or only the COLOUR at this light (add a light to an existing file, one
 * position). lens_values: the HAL lens values to walk (full), ignored when
 * not full. shots: frames per position (averaged). The DNGs are written to
 * a temporary dir and removed. On success the file in `dir` is written (or
 * merged) and its path reported; progress is emitted as
 * "cal_progress done=N total=M". A frame is refused if clipped, too dark, or
 * its centre level strays from the first frame of its lens position by more
 * than 5 %, or a position's first frame from the previous position's by more
 * than 15 % (the light or the framing moved; shading_level_check). */
IR_API int indraw_shading_calibrate(const char *dir, int full, double cct,
                                    const float *lens_values, int nlens, int shots,
                                    char *out, size_t out_size)
{
    shading_capture_t caps[SHADING_MAX_POINTS * 4];
    shading_cal_t built, existing;
    char tmpl[] = "/tmp/indraw-cal-XXXXXX", rawpath[320], name[200], path[600], err[128] = "", mk[64], md[64];
    char dt[24] = "";
    int ncap = 0, i, k, total, done = 0, rc = IR_OK, have_existing = 0, rows = 12, cols = 16, seen_n = 0;
    double seen_k = 0;          /* the light as the camera saw it, summed over seen_n captures */
    double pos_centre = -1;     /* centre level of the first frame at this lens position */
    double prev_centre = -1;    /* ... and at the previous position */
    const int R = 12, C = 16;
    int64_t fix_ns = 0;
    int fix_iso = 0;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.chars) return fail(out, out_size, IR_ESTATE, "cal", "camera not open", 0);
    if (shots < 1) shots = 3;
    if (shots > 4) shots = 4;
    /* Fix the exposure once, for a flat field with the centre mid-range and
     * not clipped; every capture then uses this same pair (the AE drifting
     * between frames ruined the first attempt). */
    if (cal_find_exposure(&fix_ns, &fix_iso, err, sizeof err) != 0) {
        cal_done_event(0, NULL, err);
        return fail(out, out_size, IR_ESTATE, "cal", err, 0);
    }
    {
        char ev[96];
        snprintf(ev, sizeof ev, "cal_exposure exp_ns=%lld iso=%d\n", (long long)fix_ns, fix_iso);
        emit_event(ev);
    }
    if (!mkdtemp(tmpl)) return fail(out, out_size, IR_EFILE, "cal", "no temp dir", 0);
    if (full) {
        if (nlens < 1 || nlens > SHADING_MAX_POINTS) { rmdir(tmpl); return fail(out, out_size, IR_EARG, "cal", "lens positions out of range", nlens); }
    } else {
        nlens = 1;
    }
    total = nlens * shots;
    for (i = 0; i < nlens && rc == IR_OK; ++i) {
        float lv = full ? lens_values[i] : 0.0f;    /* add-a-light: infinity */
        if (pos_centre > 0) prev_centre = pos_centre;   /* the position just done */
        pos_centre = -1;                            /* each position is its own reference */
        for (k = 0; k < shots; ++k) {
            char rout[1024];
            snprintf(rawpath, sizeof rawpath, "%s/p%d_%d.dng", tmpl, i, k);
            /* raw capture, lens at the HAL value lv (IR_FOCUS_RAW = 8), AE off
             * if a manual pair is in force, else auto; let the engine pick. */
            if (indraw_raw(rawpath, dt, IR_FOCUS_RAW, lv, 0, fix_ns, fix_iso, 0, 15000, rout, sizeof rout) != IR_OK) {
                snprintf(err, sizeof err, "capture failed at position %d", i); rc = IR_ECAPTURE; break;
            }
            if (cal_read_back(rawpath, R, C, g.live_focus, cct, &caps[ncap], err, sizeof err) != 0) { rc = IR_EFILE; unlink(rawpath); break; }
            unlink(rawpath);
            if (g.light_k > 0) { seen_k += g.light_k; ++seen_n; }
            /* guards: clipping, darkness, a wandering centre level */
            if (caps[ncap].clip_fraction > 0.02) { snprintf(err, sizeof err, "clipped: lower the exposure"); shading_capture_free(&caps[ncap]); rc = IR_EARG; break; }
            if (caps[ncap].centre_level < 40) { snprintf(err, sizeof err, "too dark: raise the exposure"); shading_capture_free(&caps[ncap]); rc = IR_EARG; break; }
            /* the corners must carry real signal, or the field is too dark at
             * the edges (diffuser not covering, or too strong a falloff): a
             * corner below 8 % of the centre is not measurable. */
            if (caps[ncap].corner_min_frac < 0.08) { snprintf(err, sizeof err, "the corners are too dark to measure (cover the whole frame, more light)"); shading_capture_free(&caps[ncap]); rc = IR_EARG; break; }
            /* Light/framing check (shading_level_check, host-tested): a frame
             * against the first of its own position (5 %), the first frame of
             * a position against the first of the previous one (15 %: the
             * falloff moves the centre a few % per step). 0.47.47 compared
             * within a position only, at 20 %; 0.47.46 against the very first
             * frame, which stopped a run at the closest position. */
            if (shading_level_check(caps[ncap].centre_level, pos_centre, prev_centre, err, sizeof err)) {
                shading_capture_free(&caps[ncap]); rc = IR_ESTATE; break;
            }
            if (pos_centre < 0) pos_centre = caps[ncap].centre_level;
            ++ncap; ++done;
            {
                char ev[64];
                snprintf(ev, sizeof ev, "cal_progress done=%d total=%d\n", done, total);
                emit_event(ev);
            }
        }
    }
    if (rc != IR_OK) {
        for (i = 0; i < ncap; ++i) shading_capture_free(&caps[i]);
        rmdir(tmpl);
        cal_done_event(0, NULL, err[0] ? err : "capture");
        return fail(out, out_size, rc, "cal", err[0] ? err : "capture", done);
    }
    /* the file name and path */
    slug_into(g.make, mk, sizeof mk); slug_into(g.model, md, sizeof md);
    snprintf(name, sizeof name, "shading_%s-%s_cam%s_%dx%d.json", mk, md, g.camera_id, g.raw_w, g.raw_h);
    snprintf(path, sizeof path, "%s/%s", dir, name);
    /* A full calibration never overwrites a previous one: an existing file is
     * moved into previous/ with a timestamp. (Adding a light edits in place:
     * it is meant to extend the current file.) */
    if (full) {
        FILE *ef = fopen(path, "rb");
        if (ef) {
            char prevdir[700], prevpath[900], stamp[24];
            time_t t = time(NULL);
            struct tm tm;
            fclose(ef);
            snprintf(prevdir, sizeof prevdir, "%s/previous", dir);
            mkdir(prevdir, 0755);
            localtime_r(&t, &tm);
            strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", &tm);
            snprintf(prevpath, sizeof prevpath, "%s/shading_%s-%s_cam%s_%dx%d_%s.json",
                     prevdir, mk, md, g.camera_id, g.raw_w, g.raw_h, stamp);
            rename(path, prevpath);              /* best effort */
        }
    }
    /* add-a-light: merge into the existing file if present */
    if (!full) {
        FILE *ef = fopen(path, "rb");
        if (ef) {
            long len; char *text;
            fseek(ef, 0, SEEK_END); len = ftell(ef); fseek(ef, 0, SEEK_SET);
            if (len > 0 && len <= 4000000 && (text = malloc((size_t)len + 1))) {   /* the cap of the other reader of this file */
                if (fread(text, 1, (size_t)len, ef) == (size_t)len) { text[len] = '\0'; if (shading_parse(text, &existing, err, sizeof err) == 0) have_existing = 1; }
                free(text);
            }
            fclose(ef);
        }
        if (!have_existing) {
            for (i = 0; i < ncap; ++i) shading_capture_free(&caps[i]);
            rmdir(tmpl);
            cal_done_event(0, NULL, "no existing calibration to add a light to");
            return fail(out, out_size, IR_ESTATE, "cal", "no existing calibration to add a light to", 0);
        }
    }
    /* one light, one key: the estimate wanders by a few kelvins between captures */
    if (!(cct > 0)) cct = seen_n ? floor(seen_k / seen_n + 0.5) : 5500;
    for (i = 0; i < ncap; ++i) caps[i].cct = cct;
    if (shading_build_assemble(caps, ncap, &built, err, sizeof err) != 0) {
        for (i = 0; i < ncap; ++i) shading_capture_free(&caps[i]);
        if (have_existing) shading_free(&existing);
        rmdir(tmpl);
        cal_done_event(0, NULL, err);
        return fail(out, out_size, IR_EARG, "cal", err, 0);
    }
    rows = built.rows; cols = built.cols;
    if (have_existing) {
        /* keep the existing luminance; add this light's colour (replace a
         * light within 50 K). */
        int li, ci = -1;
        for (li = 0; li < existing.ncol; ++li) if (fabs(existing.col_k[li] - built.col_k[0]) < 50) ci = li;
        if (ci < 0 && existing.ncol < SHADING_MAX_POINTS) {
            ci = existing.ncol++;
            existing.col_r[ci] = malloc(sizeof(float) * (size_t)(rows * cols));
            existing.col_g[ci] = malloc(sizeof(float) * (size_t)(rows * cols));
            existing.col_b[ci] = malloc(sizeof(float) * (size_t)(rows * cols));
        }
        if (ci >= 0 && existing.col_r[ci] && existing.col_g[ci] && existing.col_b[ci]) {
            existing.col_k[ci] = built.col_k[0];
            memcpy(existing.col_r[ci], built.col_r[0], sizeof(float) * (size_t)(rows * cols));
            memcpy(existing.col_g[ci], built.col_g[0], sizeof(float) * (size_t)(rows * cols));
            memcpy(existing.col_b[ci], built.col_b[0], sizeof(float) * (size_t)(rows * cols));
        }
        rc = shading_write_file(path, &existing, g.make, g.model, g.camera_id) > 0 ? IR_OK : IR_EFILE;
        shading_free(&existing);
    } else {
        rc = shading_write_file(path, &built, g.make, g.model, g.camera_id) > 0 ? IR_OK : IR_EFILE;
    }
    for (i = 0; i < ncap; ++i) shading_capture_free(&caps[i]);
    shading_free(&built);
    rmdir(tmpl);
    if (rc != IR_OK) { cal_done_event(0, NULL, "could not write the file"); return fail(out, out_size, IR_EFILE, "cal", "could not write the file", 0); }
    cal_done_event(1, path, NULL);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"%s\":true,\"captures\":%d,\"cct\":%.0f,\"path\":", full ? "full" : "added_light", ncap, cct);
    jw_str(&w, path);
    jw_add(&w, "}");
    return IR_OK;
}

/* The calibration file name a device profile gives (one name for every
 * variant of a camera module: the XA2 single and dual SIM report different
 * models), tried after the name computed from this phone's make and model. */
static char g_shade_profile_name[200];
IR_API int indraw_shading_name(const char *name)
{
    snprintf(g_shade_profile_name, sizeof g_shade_profile_name, "%s", name ? name : "");
    return IR_OK;
}

IR_API int indraw_shading_load(const char *user_dir, const char *sys_dir, int mode, char *out, size_t out_size)
{
    static const char *const cfa_names[4] = { "RGGB", "GRBG", "GBRG", "BGGR" };
    char mk[64], md[64], name[200], path[600], err[128] = "";
    const char *dirs[4], *names[4];
    ACameraMetadata_const_entry e;
    int d, cfa = 3, nd = 0;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.chars) return fail(out, out_size, IR_ESTATE, "shading", "camera not open", 0);
    shading_free(&g.shade);
    free(g.shade_buf); g.shade_buf = NULL;
    g.shade_have = 0; g.shade_path[0] = '\0';
    g.shade_mode = mode < 0 || mode > 2 ? 1 : mode;
    jw_init(&w, out, out_size);
    if (g.shade_mode != 1) {
        jw_add(&w, "{\"ok\":true,\"shading\":\"%s\"}", g.shade_mode == 2 ? "none" : "hal");
        return IR_OK;
    }
    slug_into(g.make, mk, sizeof mk);
    slug_into(g.model, md, sizeof md);
    snprintf(name, sizeof name, "shading_%s-%s_cam%s_%dx%d.json", mk, md, g.camera_id, g.raw_w, g.raw_h);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_COLOR_FILTER_ARRANGEMENT, &e) == ACAMERA_OK && e.count)
        cfa = e.data.u8[0] & 3;
    /* in order: the user's own (computed name: what the assistant writes),
     * the user's under the profile's name, the shipped one under the
     * profile's name, the shipped one under the computed name */
    dirs[nd] = user_dir; names[nd++] = name;
    if (g_shade_profile_name[0]) { dirs[nd] = user_dir; names[nd++] = g_shade_profile_name; }
    if (g_shade_profile_name[0]) { dirs[nd] = sys_dir; names[nd++] = g_shade_profile_name; }
    dirs[nd] = sys_dir; names[nd++] = name;
    for (d = 0; d < nd && !g.shade_have; ++d) {
        FILE *f;
        long len;
        char *text;
        if (!dirs[d] || !dirs[d][0]) continue;
        snprintf(path, sizeof path, "%s/%s", dirs[d], names[d]);
        if (!(f = fopen(path, "rb"))) continue;
        fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
        if (len <= 0 || len > 4000000 || !(text = malloc((size_t)len + 1))) { fclose(f); snprintf(err, sizeof err, "unreadable"); continue; }
        if (fread(text, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(text); snprintf(err, sizeof err, "short read"); continue; }
        fclose(f);
        text[len] = '\0';
        if (shading_parse(text, &g.shade, err, sizeof err) == 0) {
            if (strcmp(g.shade.cfa, cfa_names[cfa]) || g.shade.width != g.raw_w || g.shade.height != g.raw_h) {
                snprintf(err, sizeof err, "not this sensor (cfa %s, %dx%d)", g.shade.cfa, g.shade.width, g.shade.height);
                shading_free(&g.shade);
            } else if (!(g.shade_buf = malloc(sizeof(float) * 4 * (size_t)(g.shade.rows * g.shade.cols)))) {
                snprintf(err, sizeof err, "no memory");
                shading_free(&g.shade);
            } else {
                g.shade_have = 1;
                snprintf(g.shade_path, sizeof g.shade_path, "%s", path);
            }
        }
        free(text);
    }
    if (!g.shade_have) {
        jw_add(&w, "{\"ok\":true,\"shading\":\"hal\",\"measured\":false,\"looked_for\":");
        jw_str(&w, name);
        if (err[0]) { jw_add(&w, ",\"refused\":"); jw_str(&w, err); }
        jw_add(&w, "}");
        return IR_OK;
    }
    jw_add(&w, "{\"ok\":true,\"shading\":\"measured\",\"lens_positions\":%d,\"lights\":%d,\"path\":",
           g.shade.nlum, g.shade.ncol);
    jw_str(&w, g.shade_path);
    jw_add(&w, "}");
    return IR_OK;
}
/* The user's dosing of the measured map (pivot and strength 0..100,
 * maximum gain >= 1); see shading.h. */
IR_API int indraw_shading_params(double balance, double strength, double max_gain, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    g.shade_balance = balance < 0 ? 0 : balance > 100 ? 100 : balance;
    g.shade_strength = strength < 0 ? 0 : strength > 100 ? 100 : strength;
    g.shade_max_gain = max_gain < 1 ? 1 : max_gain > 16 ? 16 : max_gain;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"balance\":%.0f,\"strength\":%.0f,\"max_gain\":%.2f}",
           g.shade_balance, g.shade_strength, g.shade_max_gain);
    return IR_OK;
}

/* What the preview results say of the vendor keys set so far: "tag=value"
 * pairs ("absent" when the result does not carry the key). */
IR_API int indraw_vendor_report(char *out, size_t out_size)
{
    jw_t w;
    int i;
    if (!out || !out_size) return IR_EARG;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"in_results\":{");
    pthread_mutex_lock(&g.lock);
    for (i = 0; i < g.vw_n; ++i)
        jw_add(&w, "%s\"0x%08x\":\"%s\"", i ? "," : "", g.vw_tag[i], g.vw_value[i][0] ? g.vw_value[i] : "no result yet");
    pthread_mutex_unlock(&g.lock);
    jw_add(&w, "}}");
    return IR_OK;
}

/* The phone's make and model as Android declares them, before any camera is
 * open: what a shipped device profile is matched against. */
IR_API int indraw_device_info(char *out, size_t out_size)
{
    char mk[92] = "", md[92] = "";
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    __system_property_get("ro.product.manufacturer", mk);
    __system_property_get("ro.product.model", md);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"make\":");
    jw_str(&w, mk);
    jw_add(&w, ",\"model\":");
    jw_str(&w, md);
    jw_add(&w, "}");
    return IR_OK;
}

/* Whether the screen has a cutout at the top, from the device profile
 * (-1 unknown: the interface then guesses from the screen's proportions);
 * passed to the interface in the caps line. */
IR_API int indraw_set_screen_notch(int notch)
{
    g_screen_notch = notch < 0 ? -1 : notch ? 1 : 0;
    return IR_OK;
}

/* Device profile, before indraw_open: a session parameter (tag, type as
 * indraw_vendor_set: 0 u8, 1 i32, 2 float, 3 i64, 4 double; value). Up to 8;
 * a tag given twice keeps the last value. */
IR_API int indraw_set_session_request(uint32_t tag, int type, double value)
{
    int i;
    for (i = 0; i < g.n_session_req; ++i) if (g.session_req[i].tag == tag) break;
    if (i == g.n_session_req) { if (g.n_session_req >= 8) return IR_EARG; g.n_session_req++; }
    g.session_req[i].tag = tag; g.session_req[i].type = type; g.session_req[i].value = value;
    return IR_OK;
}
/* Sets the session parameters on a request (the one handed to the HAL at
 * session creation). Returns the number set. */
static int apply_session_request(ACaptureRequest *req)
{
    int i, n = 0;
    for (i = 0; i < g.n_session_req; ++i) {
        uint8_t u8 = (uint8_t)g.session_req[i].value; int32_t i32 = (int32_t)g.session_req[i].value;
        float f = (float)g.session_req[i].value; int64_t i64 = (int64_t)g.session_req[i].value; double d = g.session_req[i].value;
        camera_status_t st;
        switch (g.session_req[i].type) {
        case 0: st = ACaptureRequest_setEntry_u8(req, g.session_req[i].tag, 1, &u8); break;
        case 1: st = ACaptureRequest_setEntry_i32(req, g.session_req[i].tag, 1, &i32); break;
        case 2: st = ACaptureRequest_setEntry_float(req, g.session_req[i].tag, 1, &f); break;
        case 3: st = ACaptureRequest_setEntry_i64(req, g.session_req[i].tag, 1, &i64); break;
        default: st = ACaptureRequest_setEntry_double(req, g.session_req[i].tag, 1, &d); break;
        }
        if (st == ACAMERA_OK) ++n;
    }
    return n;
}

/* Copies a YUV_420_888 image into f's planar 4:2:0 planes (whatever the
 * reader's row and pixel strides), and fills its size and orientation. */
static int yuv_copy(AImage *img, ir_yuv_t *f)
{
    int sw = 0, sh = 0, w, h, p, k = g.yuv_down > 1 ? g.yuv_down : 1;
    AImage_getWidth(img, &sw); AImage_getHeight(img, &sh);
    sw &= ~1; sh &= ~1;
    if (sw < 16 || sh < 16) return -1;
    w = (sw / k) & ~1; h = (sh / k) & ~1;        /* the photo's size: the stream's divided by k */
    if (w < 16 || h < 16) return -1;
    f->y = malloc((size_t)w * h);
    f->u = malloc((size_t)(w / 2) * (h / 2));
    f->v = malloc((size_t)(w / 2) * (h / 2));
    if (!f->y || !f->u || !f->v) return -1;
    for (p = 0; p < 3; ++p) {
        uint8_t *data = NULL, *dst = p == 0 ? f->y : p == 1 ? f->u : f->v;
        int len = 0, rs = 0, ps = 0, x, yy, pw = p ? w / 2 : w, ph = p ? h / 2 : h;
        int spw = p ? sw / 2 : sw, sph = p ? sh / 2 : sh;
        if (AImage_getPlaneData(img, p, &data, &len) != AMEDIA_OK || AImage_getPlaneRowStride(img, p, &rs) != AMEDIA_OK ||
            AImage_getPlanePixelStride(img, p, &ps) != AMEDIA_OK || !data || ps < 1 ||
            (long)(sph - 1) * rs + (long)(spw - 1) * ps >= len)
            return -1;
        if (k == 1) {
            for (yy = 0; yy < ph; ++yy) {
                const uint8_t *src = data + (size_t)yy * rs;
                uint8_t *d = dst + (size_t)yy * pw;
                if (ps == 1) memcpy(d, src, (size_t)pw);
                else for (x = 0; x < pw; ++x) d[x] = src[(size_t)x * ps];
            }
        } else {
            /* k x k box average: the stream's pixels binned down to the photo's
             * (a k=2 bin halves the noise's standard deviation by 2). */
            const int kk = k * k, half = kk / 2;
            for (yy = 0; yy < ph; ++yy) {
                uint8_t *d = dst + (size_t)yy * pw;
                for (x = 0; x < pw; ++x) {
                    int sum = 0, i, j;
                    for (j = 0; j < k; ++j) {
                        const uint8_t *src = data + (size_t)(yy * k + j) * rs + (size_t)(x * k) * ps;
                        for (i = 0; i < k; ++i) sum += src[(size_t)i * ps];
                    }
                    d[x] = (uint8_t)((sum + half) / kk);
                }
            }
        }
    }
    f->w = w; f->h = h;
    f->orientation_deg = photo_orientation_deg();
    return 0;
}

/* Before indraw_open: a full-resolution YUV stream in the session (w,h; -1,-1
 * the largest; 0,0 none). For a JPEG compressed by the command line. */
IR_API int indraw_set_yuv_size(int w, int h)
{
    /* -1,-1: the largest; -2,-2: the JPEG's size (the one the user chose);
     * -3,-3: the same, and where no listed stream is an exact multiple of it,
     * the camera's largest stream averaged down (yuvsize.h) */
    if (!((w == -1 && h == -1) || (w == -2 && h == -2) || (w == -3 && h == -3) || (w == 0 && h == 0) || (w > 0 && h > 0 && !(w & 1) && !(h & 1)))) return IR_EARG;
    g.yuv_w = w; g.yuv_h = h;
    return IR_OK;
}

/* A YUV frame for a JPEG of our own: the camera's processing up to the
 * colour (demosaicing, white balance, matrix, tone curve) but with its
 * noise reduction and sharpening off, so that ours can replace them. */
/* Viewfinder vs photo, when asked (g.checks): the same measures on the frame
 * (linear mean of the green, % of pixels with a channel at 255, and at 250+)
 * beside the viewfinder's last, with both histograms (64 bins of 4 levels,
 * r;g;b), so that the zebra and the histogram, computed on the viewfinder,
 * can be checked against what the photo holds. Every 8th pixel, the frame's
 * own YUV to RGB conversion. Appends ,"check":{...} to an open object. */
static void yuv_check_json(jw_t *w, const ir_yuv_t *f0)
{
    long cnt = 0, hi255 = 0, hi250 = 0, ph[3][64] = {{0}}; double sum = 0; int x, y, c, i;
    if (!g.checks) return;
    for (y = 0; y + 1 < f0->h; y += 8)
        for (x = 0; x + 1 < f0->w; x += 8) {
            int Y = f0->y[(size_t)y * f0->w + x];
            int U = f0->u[(size_t)(y / 2) * (f0->w / 2) + x / 2] - 128, V = f0->v[(size_t)(y / 2) * (f0->w / 2) + x / 2] - 128;
            int rgb3[3] = { Y + ((91881 * V) >> 16), Y - ((22554 * U + 46802 * V) >> 16), Y + ((116130 * U) >> 16) }, m = 0;
            for (c = 0; c < 3; ++c) { int v = rgb3[c] < 0 ? 0 : rgb3[c] > 255 ? 255 : rgb3[c]; rgb3[c] = v; ph[c][v >> 2]++; if (v > m) m = v; }
            if (m >= 255) hi255++;
            if (m >= 250) hi250++;
            sum += pow(rgb3[1] / 255.0, 2.2); cnt++;
        }
    if (!cnt) return;
    {   /* the viewfinder's last measure, copied under the lock (the preview thread writes it) */
        double vm, vc;
        long vh[3][64];
        pthread_mutex_lock(&g.lock);
        vm = g.vf_last_mean; vc = g.vf_last_clip_hi;
        memcpy(vh, g.vf_last_hist, sizeof vh);
        pthread_mutex_unlock(&g.lock);
        jw_add(w, ",\"check\":{\"vf_mean\":%.4f,\"vf_clip_hi\":%.3f,\"photo_mean\":%.4f,\"photo_clip_255\":%.3f,\"photo_clip_250\":%.3f,\"vf_hist\":\"",
               vm, vc, sum / cnt, 100.0 * hi255 / cnt, 100.0 * hi250 / cnt);
        for (c = 0; c < 3; ++c) { for (i = 0; i < 64; ++i) jw_add(w, "%s%ld", i ? "," : "", vh[c][i]); if (c < 2) jw_add(w, ";"); }
    }
    jw_add(w, "\",\"photo_hist\":\"");
    for (c = 0; c < 3; ++c) { for (i = 0; i < 64; ++i) jw_add(w, "%s%ld", i ? "," : "", ph[c][i]); if (c < 2) jw_add(w, ";"); }
    jw_add(w, "\"");
    /* The crop asked for this photo (the digital zoom) and the one the
     * camera's result says it used, in active-array pixels: a photo not
     * zoomed as the viewfinder was would show here (log of 12 Nov: a zoom
     * that seemed to fail after the loupe, not reproduced). hal_crop
     * [0,0,0,0]: the result did not give it. */
    {
        int32_t ax, ay, aw, ah, pc[4] = { 0, 0, 0, 0 }, rc[4];
        if (!active_array(&ax, &ay, &aw, &ah, NULL)) photo_crop(ax, ay, aw, ah, pc);
        pthread_mutex_lock(&g.lock);
        memcpy(rc, g.r_crop, sizeof rc);
        pthread_mutex_unlock(&g.lock);
        jw_add(w, ",\"asked_crop\":[%d,%d,%d,%d],\"hal_crop\":[%d,%d,%d,%d]",
               pc[0], pc[1], pc[2], pc[3], rc[0], rc[1], rc[2], rc[3]);
    }
    /* The white balance this photo was taken with, from its own result:
     * the AWB's mode and state, its gains (R, Geven, Godd, B) and the
     * colour temperature and Duv they mean through the sensor's
     * calibration (as the viewfinder's readouts), so that a photo's cast
     * can be put beside what the camera believed the light was (patch
     * 0617). -1 / 0: not in the result. */
    {
        int mode = -1, state = -1, have = 0, cct = 0, k;
        double duv = 0;
        float gn[4] = { 0, 0, 0, 0 };
        pthread_mutex_lock(&g.lock);
        if (g.result_ready && g.r_meta) {
            ACameraMetadata_const_entry e;
            if (ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_CONTROL_AWB_MODE, &e) == ACAMERA_OK && e.count) mode = e.data.u8[0];
            if (ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_CONTROL_AWB_STATE, &e) == ACAMERA_OK && e.count) state = e.data.u8[0];
            if (ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_COLOR_CORRECTION_GAINS, &e) == ACAMERA_OK && e.count == 4) {
                for (k = 0; k < 4; ++k) gn[k] = e.data.f[k];
                have = 1;
                colour_temperature(gn, &cct, &duv);
            }
        }
        pthread_mutex_unlock(&g.lock);
        jw_add(w, ",\"awb\":{\"mode\":%d,\"state\":%d,\"gains\":[%.4f,%.4f,%.4f,%.4f],\"cct\":%d,\"duv\":%.4f,\"have_gains\":%s}",
               mode, state, gn[0], gn[1], gn[2], gn[3], cct, duv, have ? "true" : "false");
    }
    jw_add(w, "}");
}

/* ---- The user's white in the photo itself (photowhite.h) -------------------
 *
 * photo_white_arm writes it into our JPG's requests just before a capture:
 * AWB off and, as for a manual white (wb_apply), the automatic white's last
 * gains and matrix, the gains times the user's; on top of a manual white
 * (the warmth and tint buttons, a measured white) when one is in force.
 * photo_white_disarm puts the requests back. The viewfinder's request is not
 * touched: its automatic white goes on following the light.
 *
 * Only on a camera whose device profile says so (photo_white_in_camera,
 * indraw_set_photo_white), so that a phone nobody tried it on keeps the
 * requests it has always had.
 *
 * Not done, and left to the CLI as before: no white set; a flash that may
 * fire (its light is not the one the viewfinder's white is for); no
 * automatic white settled yet; an exposure the camera chooses (exp_auto) that
 * the white would ask to lower (pw_gains); a camera seen not to follow. */
static struct {
    int on, manual;                         /* armed; over a manual white        */
    int no_preview;                         /* the photo's frame kept off the viewfinder */
    double k[3];                            /* the user's gains                  */
    float base[4], gains[4];                /* the white under it; what was asked */
} g_pw;                                     /* the capture thread's only         */

static int g_photo_white_on;                /* the open camera's profile allows it   */
IR_API void indraw_set_photo_white(int on) { g_photo_white_on = on ? 1 : 0; }

static void photo_white_write(ACaptureRequest **reqs, int n, const float gains[4], const ACameraMetadata_rational *tr, uint8_t awb, uint8_t cc)
{
    int i;
    for (i = 0; i < n; ++i) {
        if (!reqs[i]) continue;
        ACaptureRequest_setEntry_u8(reqs[i], ACAMERA_CONTROL_AWB_MODE, 1, &awb);
        ACaptureRequest_setEntry_u8(reqs[i], ACAMERA_COLOR_CORRECTION_MODE, 1, &cc);
        if (tr) ACaptureRequest_setEntry_rational(reqs[i], ACAMERA_COLOR_CORRECTION_TRANSFORM, 9, tr);
        if (gains) ACaptureRequest_setEntry_float(reqs[i], ACAMERA_COLOR_CORRECTION_GAINS, 4, gains);
    }
}
static void photo_white_arm(ACaptureRequest **reqs, int n, int exp_auto)
{
    ACameraMetadata_rational tr[9];
    double dim = 1.0;
    int ready;
    memset(&g_pw, 0, sizeof g_pw);
    g.photo_dim = 1.0;
    pthread_mutex_lock(&g_neutral_lock);
    memcpy(g_pw.k, g_neutral_k, sizeof g_pw.k);
    pthread_mutex_unlock(&g_neutral_lock);
    if (!g_photo_white_on || !g.session || n < 1 || !reqs[0] || (g_pw.k[0] == 1.0 && g_pw.k[1] == 1.0 && g_pw.k[2] == 1.0)) return;
    if (!u8_list_has(g.chars, ACAMERA_CONTROL_AWB_AVAILABLE_MODES, ACAMERA_CONTROL_AWB_MODE_OFF)) return;
    if (g.photo_white_ok <= -2 || g.flash_mode == 1 || g.flash_mode == 2) return;
    pthread_mutex_lock(&g.lock);
    g_pw.manual = g.wb_fixed || g.wb_offset_on || g.wb_shift || g.wb_tint;
    ready = g_pw.manual ? g.wb_base_frozen : g.awb_seen && g.awb_here;
    memcpy(g_pw.base, g.awb_gains, sizeof g_pw.base);
    memcpy(tr, g_pw.manual ? g.wb_base_transform : g.awb_transform, sizeof tr);
    pthread_mutex_unlock(&g.lock);
    if (g_pw.manual) {                       /* the gains in force are in the request itself (wb_apply) */
        ACameraMetadata_const_entry e;
        if (ACaptureRequest_getConstEntry(reqs[0], ACAMERA_COLOR_CORRECTION_GAINS, &e) == ACAMERA_OK && e.count == 4) memcpy(g_pw.base, e.data.f, sizeof g_pw.base);
        else ready = 0;
    }
    if (!ready || !(g_pw.base[0] > 0 && g_pw.base[1] > 0 && g_pw.base[2] > 0 && g_pw.base[3] > 0)) return;
    pw_gains(g_pw.base, g_pw.k, g_pw.gains, &dim);
    if (dim < 0.995 && exp_auto) return;
    photo_white_write(reqs, n, g_pw.gains, tr, ACAMERA_CONTROL_AWB_MODE_OFF, ACAMERA_COLOR_CORRECTION_MODE_TRANSFORM_MATRIX);
    /* A single photo's frame goes to the viewfinder too, which adds the
     * white itself: it would flash twice as warm. Not shown (a burst's
     * frames never are). */
    if (reqs[0] == g.yuv_request) g_pw.no_preview = ACaptureRequest_removeTarget(g.yuv_request, g.preview_target) == ACAMERA_OK;
    g.photo_dim = dim;
    g_pw.on = 1;
    pthread_mutex_lock(&g_neutral_lock); g_neutral_in_gains = 1; pthread_mutex_unlock(&g_neutral_lock);
    pthread_mutex_lock(&g.lock); g.awb_hold = 12; pthread_mutex_unlock(&g.lock);
}
static void photo_white_disarm(ACaptureRequest **reqs, int n)
{
    if (!g_pw.on) return;
    if (g_pw.manual) photo_white_write(reqs, n, g_pw.base, NULL, ACAMERA_CONTROL_AWB_MODE_OFF, ACAMERA_COLOR_CORRECTION_MODE_TRANSFORM_MATRIX);
    else photo_white_write(reqs, n, NULL, NULL, g.awb_mode > 0 ? (uint8_t)g.awb_mode : ACAMERA_CONTROL_AWB_MODE_AUTO, ACAMERA_COLOR_CORRECTION_MODE_FAST);
    if (g_pw.no_preview) ACaptureRequest_addTarget(g.yuv_request, g.preview_target);
    g.photo_dim = 1.0;
    pthread_mutex_lock(&g_neutral_lock); g_neutral_in_gains = 0; pthread_mutex_unlock(&g_neutral_lock);
    pthread_mutex_lock(&g.lock); g.awb_hold = 12; pthread_mutex_unlock(&g.lock);
}
/* The pair of a photo whose gains were raised (pw_gains): the ISO lowered
 * first (the time may be the one a lamp's flicker asks for), then the time. */
static void photo_dim_pair(int64_t *exposure_ns, int *iso)
{
    ACameraMetadata_const_entry e;
    int lo = 0, was = *iso, to;
    if (!(g.photo_dim > 0 && g.photo_dim < 0.995) || *exposure_ns <= 0 || was <= 0) return;
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) == ACAMERA_OK && e.count >= 2) lo = e.data.i32[0];
    to = (int)lround(was * g.photo_dim);
    if (to < lo) to = lo;
    if (to > was || to < 1) to = was;
    *exposure_ns = (int64_t)(*exposure_ns * (was * g.photo_dim / to));
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) == ACAMERA_OK && e.count >= 2 && *exposure_ns < e.data.i64[0]) *exposure_ns = e.data.i64[0];
    *iso = to;
}
/* After the capture: whether each frame has the white asked (compared with
 * vf, the viewfinder's histogram taken before it), for the CLI (white_done)
 * and in the reply out, whose closing brace is reopened. Too small a white to
 * tell: what this camera did with the earlier ones, else trusted. */
static void photo_white_check(const long vf[3][64], ir_yuv_t *frames, int n, char *out, size_t out_size)
{
    size_t len = strlen(out);
    char shares[120] = "";
    int i, taken = 0, seen = 0;
    if (!g_pw.on) return;
    for (i = 0; i < n; ++i) {
        const ir_yuv_t *f = &frames[i];
        long ph[3][64] = {{0}};
        double share = 0;
        int x, y, c;
        if (!f->y) continue;
        for (y = 0; y + 1 < f->h; y += 8) for (x = 0; x + 1 < f->w; x += 8) {
            const int Y = f->y[(size_t)y * f->w + x], U = f->u[(size_t)(y / 2) * (f->w / 2) + x / 2] - 128, V = f->v[(size_t)(y / 2) * (f->w / 2) + x / 2] - 128;
            const int p[3] = { Y + ((91881 * V) >> 16), Y - ((22554 * U + 46802 * V) >> 16), Y + ((116130 * U) >> 16) };
            for (c = 0; c < 3; ++c) ph[c][(p[c] < 0 ? 0 : p[c] > 255 ? 255 : p[c]) >> 2]++;
        }
        if (pw_share(vf, (const long (*)[64])ph, g_pw.k, &share)) {
            frames[i].white_done = g.photo_white_ok >= 0;
            snprintf(shares + strlen(shares), sizeof shares - strlen(shares), "%snull", i ? "," : "");
        } else {
            seen++;
            frames[i].white_done = share >= 0.5;
            taken += frames[i].white_done;
            snprintf(shares + strlen(shares), sizeof shares - strlen(shares), "%s%.2f", i ? "," : "", share);
        }
    }
    /* Two photos in a row without it: this camera does not follow, not
     * asked again until it is reopened. */
    if (seen) g.photo_white_ok = taken ? 1 : g.photo_white_ok > 0 ? -1 : g.photo_white_ok - 1;
    if (len > 1 && out[len - 1] == '}')
        snprintf(out + len - 1, out_size - len + 1, ",\"white\":{\"user\":[%.3f,%.3f,%.3f],\"base\":[%.3f,%.3f,%.3f,%.3f],\"asked\":[%.3f,%.3f,%.3f,%.3f],\"dim\":%.3f,\"over_manual\":%s,\"taken\":[%s]}}",
                 g_pw.k[0], g_pw.k[1], g_pw.k[2], g_pw.base[0], g_pw.base[1], g_pw.base[2], g_pw.base[3],
                 g_pw.gains[0], g_pw.gains[1], g_pw.gains[2], g_pw.gains[3], g.photo_dim > 0 ? g.photo_dim : 1.0, g_pw.manual ? "true" : "false", shares);
}
static void photo_white_vf(long vf[3][64])
{
    pthread_mutex_lock(&g.lock); memcpy(vf, g.vf_last_hist, sizeof g.vf_last_hist); pthread_mutex_unlock(&g.lock);
}

static int indraw_yuv_impl(int focus_mode, float focus_diopters, int64_t exposure_ns, int iso, int timeout_ms,
                           ir_yuv_t *f, char *out, size_t out_size)
{
    ACaptureRequest *reqs[1];
    AImage *img = NULL;
    a3_report_t a3 = { "skipped", -1, -1 };
    struct timespec dl;
    camera_status_t st;
    double t0, t_image, t_copied;
    int failed, dev_err, w = 0, h = 0;
    jw_t jw;
    if (!f || !out || !out_size || timeout_ms <= 0) return IR_EARG;
    memset(f, 0, sizeof *f);
    if (!g.session) return fail(out, out_size, IR_ESTATE, "yuv", "camera not open", 0);
    if (!g.yuv_request) return fail(out, out_size, IR_ESTATE, "yuv", "no yuv stream (open with yuv=WxH|max)", 0);
    photo_dim_pair(&exposure_ns, &iso);
    if (set_exposure(g.yuv_request, exposure_ns, iso, out, out_size)) return IR_EARG;
    /* The flash, as for the camera's JPEG and the RAW (0.3.8: since our JPG
     * replaced the camera's, "jpg" never fired it). In automatic
     * exposure the AE mode set just above carries it (pre-flash metering in
     * the precapture, then the flash with the shot); with a manual pair,
     * "on" fires one flash with the shot and "auto" does not fire (no
     * metering to judge by) -- see flash_arm. Disarmed after the submit, so
     * the request never flashes on its own. One frame only: a burst of
     * merged frames is not flashed (the interface sends 1 with a flash). */
    flash_arm(g.yuv_request, exposure_ns > 0);
    pthread_mutex_lock(&g.lock);
    if (g.yuv_image) { AImage_delete(g.yuv_image); g.yuv_image = NULL; }
    g.capture_failed = 0;
    g.result_ready = 0;
    g.captured_owed = "captured kind=yuv\n";
    pthread_mutex_unlock(&g.lock);
    t0 = now_ms();
    prepare_capture(g.yuv_request, focus_mode, focus_diopters, exposure_ns <= 0 && iso <= 0, focus_freeze_wanted(exposure_ns), &a3);
    lens_note("before");                         /* the lens just before the submit (log) */
    reqs[0] = g.yuv_request;
    st = ACameraCaptureSession_capture(g.session, &g_still_cbs, 1, reqs, NULL);
    flash_disarm(g.yuv_request);                /* the request is copied at submit */
    af_release(focus_mode);
    if (st != ACAMERA_OK) return fail(out, out_size, IR_ECAPTURE, "capture", "capture refused", st);
    dl = deadline_in(timeout_ms);
    pthread_mutex_lock(&g.lock);
    while (!g.yuv_image && !g.capture_failed && !g.device_error)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    img = g.yuv_image; g.yuv_image = NULL;
    failed = g.capture_failed; dev_err = g.device_error;
    pthread_mutex_unlock(&g.lock);
    t_image = now_ms();
    lens_note("after");                          /* and once the image is in */
    if (!img) {
        if (failed) return fail(out, out_size, IR_ECAPTURE, "capture_failed", "camera reported failure", 0);
        if (dev_err) return fail(out, out_size, IR_ECAPTURE, "device", "device error", dev_err);
        return fail(out, out_size, IR_ECAPTURE, "wait_image", "timeout", timeout_ms);
    }
    captured_now();
    if (yuv_copy(img, f)) {
        AImage_delete(img); indraw_yuv_free(f);
        return fail(out, out_size, IR_ECAPTURE, "yuv", "cannot copy the frame (memory or plane layout)", 0);
    }
    w = f->w; h = f->h;
    AImage_delete(img);
    t_copied = now_ms();
    dl = deadline_in(500);                            /* the result: exposure and ISO */
    pthread_mutex_lock(&g.lock);
    while (!g.result_ready)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    f->exposure_ns = g.result_ready ? g.r_exposure_ns : -1;
    f->iso = g.result_ready ? g.r_iso : -1;
    f->wb_manual = g.wb_fixed || g.wb_offset_on || g.wb_shift || g.wb_tint;
    /* Whether the flash fired, from the photo's own result: flash_arm (above)
     * fires it on one YUV frame since 0.3.8; until patch 0549 the Exif said
     * "not fired" whatever happened. */
    f->flash = exif_flash_value(g.result_ready && g.r_flash_fired);
    f->digital_zoom = g.zoom > 1.01f ? g.zoom : 0;
    pthread_mutex_unlock(&g.lock);
    photo_field(f->w, f->h, f->field);                 /* for the lens correction */
    f->exposure_manual = exposure_ns > 0;
    yuv_frame_maker(f);
    jw_init(&jw, out, out_size);
    jw_add(&jw, "{\"ok\":true,\"size\":[%d,%d],\"exposure_ns\":%lld,\"iso\":%d,\"ms\":{\"image\":%.1f,\"copied\":%.1f}",
           w, h, (long long)f->exposure_ns, f->iso, t_image - t0, t_copied - t0);
    if (g.last_scan_wait_ms >= 0) jw_add(&jw, ",\"focus_scan_wait_ms\":%d", g.last_scan_wait_ms);   /* the release waited for a search */
    yuv_check_json(&jw, f);                         /* viewfinder vs photo, when asked */
    jw_add(&jw, "}");
    return IR_OK;
}

/* Several YUV frames in one burst: the requests are submitted together,
 * so the camera takes them back to back (33-41 ms apart on the JP2).
 * With ev=, each request carries its own manual exposure, derived from
 * the automatic one frozen at the first frame, as for the bracket. */
/* One YUV frame (indraw_yuv_impl), and the focus given back after it when
 * a long exposure held it (prepare_capture, focus_thaw). */
IR_API int indraw_yuv(int focus_mode, float focus_diopters, int64_t exposure_ns, int iso, int timeout_ms,
                      ir_yuv_t *f, char *out, size_t out_size)
{
    long vf[3][64];
    int rc, light;
    double sun;
    photo_white_vf(vf);
    pthread_mutex_lock(&g.lock); light = light_seen(); sun = sun_seen(light); pthread_mutex_unlock(&g.lock);   /* before the photo's own white */
    photo_white_arm(&g.yuv_request, 1, exposure_ns <= 0);
    rc = indraw_yuv_impl(focus_mode, focus_diopters, exposure_ns, iso, timeout_ms, f, out, out_size);
    if (rc == IR_OK) { f->light_k = light; f->sun = (float)sun; }
    if (rc == IR_OK) photo_white_check((const long (*)[64])vf, f, 1, out, out_size);
    photo_white_disarm(&g.yuv_request, 1);
    focus_thaw();
    return rc;
}

/* The detail scale of a photo `photo_w` wide: 2 when it is at least twice
 * as wide as the sensor's RAW reading (the JP2: 8192 against 4096, its 50 MP
 * enlarged from a 12.5 MP binned reading), else 1. The tool's filters use it
 * (yuv_set_detail_scale). Without a RAW stream to compare with: 1. */
IR_API int indraw_detail_scale(int photo_w)
{
    return g.raw_w > 0 && photo_w * 100 >= g.raw_w * 196 ? 2 : 1;
}

/* The HAL's automatic exposure on the last frame, for the log (the app asks
 * for it a moment after the sun is removed, to compare with the reading
 * before the sun, which the tap's reply carries). */
IR_API int indraw_ae_state(char *out, size_t out_size)
{
    jw_t w;
    int64_t lx; int li;
    pthread_mutex_lock(&g.lock); lx = g.live_exp_ns; li = g.live_iso_v; pthread_mutex_unlock(&g.lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"live_exposure_ns\":%lld,\"live_iso\":%d,\"ae_lock\":%d,\"ae_region_on\":%d,\"ae_whole\":%d}",
           (long long)lx, li, g.ae_lock, g.ae_region_on, g.ae_whole_on);   /* ae_whole: the whole-image zone (after a sun) */
    return IR_OK;
}

/* How long a capture may wait for a continuous-AF search in progress at the
 * release (ms; 0 = never wait). rawfish-ir.conf focusWaitMaxMs. */
IR_API int indraw_set_focus_scan_wait(int ms, char *out, size_t out_size)
{
    jw_t w;
    g.af_scan_wait_ms = ms < 0 ? 0 : ms > 3000 ? 3000 : ms;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"focus_scan_wait_ms\":%d}", g.af_scan_wait_ms);
    return IR_OK;
}

/* JPG + DNG: the next indraw_yuv_burst also writes a DNG of the same
 * instant (path ".dng"), from the RAW16 stream of the same session: the
 * last frame of the burst carries the RAW target too, so one exposure gives
 * both. Used once, then cleared. 0 on success, IR_ESTATE without a RAW
 * stream in this session. */
/* The reports' "check" (histograms of what was shown and of the photo):
 * off unless asked, it costs a few milliseconds and about 2 KB of log per
 * shot. The CLI's "checks on|off". */
IR_API void indraw_set_checks(int on) { g.checks = on ? 1 : 0; }

IR_API int indraw_yuv_dng_next(const char *path, const char *datetime)
{
    if (!path || !path[0]) { g.yuv_dng_path[0] = '\0'; return IR_OK; }
    if (!g.raw_target || !g.yuv_burst_req[0]) return IR_ESTATE;
    snprintf(g.yuv_dng_path, sizeof g.yuv_dng_path, "%s", path);
    snprintf(g.yuv_dng_dt, sizeof g.yuv_dng_dt, "%s", datetime ? datetime : "");
    return IR_OK;
}

/* A RAW16 image and its result, paired, written as a DNG (the same steps as
 * indraw_raw's). 0 on success, else an errno or -1. */
static int write_dng_pair(AImage *img, const ACameraMetadata *rmeta, const char *path, const char *datetime, int *preview_err)
{
    uint8_t *data = NULL; int data_len = 0, stride = 0, w_px = 0, h_px = 0, y, err, sh_cols = 0, sh_rows = 0;
    int64_t a_exposure = 0; int32_t a_iso = 0;
    ACameraMetadata_const_entry e;
    uint16_t *px; float *sh;
    dng_params_t dp;
    char sw[32], dt[24];
    AImage_getWidth(img, &w_px); AImage_getHeight(img, &h_px);
    if (AImage_getPlaneData(img, 0, &data, &data_len) != AMEDIA_OK || AImage_getPlaneRowStride(img, 0, &stride) != AMEDIA_OK ||
        w_px <= 0 || h_px <= 0 || stride < w_px * 2 || (int64_t)stride * (h_px - 1) + w_px * 2 > data_len) return -1;
    if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_SENSOR_EXPOSURE_TIME, &e) == ACAMERA_OK && e.count) a_exposure = e.data.i64[0];
    if (ACameraMetadata_getConstEntry(rmeta, ACAMERA_SENSOR_SENSITIVITY, &e) == ACAMERA_OK && e.count) a_iso = e.data.i32[0];
    px = malloc((size_t)w_px * h_px * 2);
    if (!px) return ENOMEM;
    for (y = 0; y < h_px; ++y) memcpy(px + (size_t)y * w_px, data + (size_t)y * stride, (size_t)w_px * 2);
    sh = copy_shading(rmeta, &sh_cols, &sh_rows);
    snprintf(sw, sizeof sw, "RAWfish-ir %s", IR_VERSION);
    dng_params_from(&dp, rmeta, px, w_px, h_px, sh, sh_cols, sh_rows, a_exposure, a_iso, sw);
    if (datetime && datetime[0]) dp.datetime = datetime; else { exif_datetime(dt, sizeof dt); dp.datetime = dt; }
    dp.description = "RAWfish-ir JPG + DNG";      /* the JPG's own takes its place once it is made (sailfish/dngpair.h) */
    err = dng_write(path, &dp);
    if (!err && preview_err) *preview_err = write_dng_preview(path, &dp);   /* the gallery's thumbnail */
    else if (!err) write_dng_preview(path, &dp);
    free(px); free(sh);
    return err;
}

static int indraw_yuv_burst_impl(int n, const float *ev, int64_t exposure_ns, int iso, int timeout_ms,
                                 ir_yuv_t *frames, int64_t *timestamps, char *out, size_t out_size)
{
    int with_dng = g.yuv_dng_path[0] && g.raw_target, dng_err = 0, dng_preview_err = 0;
    const char *dng_state = "none";
    ACaptureRequest *reqs[YUV_BURST_MAX];
    int k, got = 0, rc = IR_OK;
    double copy_ms = 0, copy_max = 0;
    int64_t exp_min = 0, exp_max = 0, exp_ceiling;
    int32_t iso_min = 0, iso_max = 0;
    ACameraMetadata_const_entry e;
    double t0, t_cap;
    struct timespec dl;
    camera_status_t st;
    jw_t w;
    if (n < 1 || n > YUV_BURST_MAX || !frames || !timestamps || !out || !out_size || timeout_ms <= 0) return IR_EARG;
    for (k = 0; k < n; ++k) { memset(&frames[k], 0, sizeof frames[k]); timestamps[k] = -1; }
    if (!g.session) return fail(out, out_size, IR_ESTATE, "yuv", "camera not open", 0);
    if (!g.yuv_burst_req[0]) return fail(out, out_size, IR_ESTATE, "yuv", "no yuv stream (open with yuv=WxH|max)", 0);
    if (exposure_ns <= 0) {                        /* automatic: freeze the live pair */
        pthread_mutex_lock(&g.lock);
        exposure_ns = g.live_exp_ns; iso = g.live_iso_v;
        pthread_mutex_unlock(&g.lock);
        if (exposure_ns <= 0 || iso <= 0) return fail(out, out_size, IR_ESTATE, "yuv", "no live exposure yet", 0);
    }
    photo_dim_pair(&exposure_ns, &iso);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_EXPOSURE_TIME_RANGE, &e) == ACAMERA_OK && e.count >= 2) { exp_min = e.data.i64[0]; exp_max = e.data.i64[1]; }
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_SENSITIVITY_RANGE, &e) == ACAMERA_OK && e.count >= 2) { iso_min = e.data.i32[0]; iso_max = e.data.i32[1]; }
    if (exp_max > 0 && g.override_exp_max_ns > exp_max) exp_max = g.override_exp_max_ns;
    /* observed_iso_max: the same ceiling set_exposure takes. Without it a
     * burst was clamped to the declared range while the live pair it
     * freezes came from the camera's own AE above it: the 18 mm (declares
     * 2400, its AE at ISO 9125 in dim light) shot its burst at 2400, two
     * stops dark (log of 15 Nov 2026, 08:19:23). */
    if (iso_max > 0 && g.override_iso_max > iso_max) iso_max = g.override_iso_max;
    exp_ceiling = g.override_shutter_max_ns > 0 && (exp_max <= 0 || g.override_shutter_max_ns < exp_max) ? g.override_shutter_max_ns : exp_max;
    for (k = 0; k < n; ++k) {
        /* this frame's pair: the exposure time scaled by 2^ev, kept within the
         * sensor's range and the tested ceiling; what does not fit goes on the ISO */
        double f = ev ? pow(2.0, (double)ev[k]) : 1.0;
        int64_t ex = (int64_t)(exposure_ns * f + 0.5);
        int is = iso;
        /* clamped to the range: the ISO takes what the time loses */
        if (exp_ceiling > 0 && ex > exp_ceiling) { is = (int)((double)is * (double)ex / (double)exp_ceiling + 0.5); ex = exp_ceiling; }
        if (exp_min > 0 && ex < exp_min) { is = (int)((double)is * (double)ex / (double)exp_min + 0.5); ex = exp_min; }
        if (iso_max > 0 && is > iso_max) is = iso_max;
        if (iso_min > 0 && is < iso_min) is = iso_min;
        if (set_exposure(g.yuv_burst_req[k], ex, is, out, out_size)) return IR_EARG;
        copy_preview_focus(g.yuv_burst_req[k]);
        reqs[k] = g.yuv_burst_req[k];
        frames[k].exposure_ns = ex; frames[k].iso = is;
    }
    if (with_dng) { meter_quiesce(); ACaptureRequest_addTarget(reqs[n - 1], g.raw_target); }   /* the same exposure, as RAW too */
    pthread_mutex_lock(&g.lock);
    for (k = 0; k < g.yuv_qn; ++k) AImage_delete(g.yuv_q[k]);
    g.yuv_qn = 0; g.yuv_burst_on = 1;
    g.capture_failed = 0; g.result_ready = 0;
    g.captured_owed = NULL;
    g.burst_results_left = n;                    /* the flash at the n-th result (on_capture_completed) */
    if (with_dng && g.raw_image) { AImage_delete(g.raw_image); g.raw_image = NULL; }
    pthread_mutex_unlock(&g.lock);
    t0 = now_ms();
    st = ACameraCaptureSession_capture(g.session, &g_still_cbs, n, reqs, NULL);
    if (with_dng) ACaptureRequest_removeTarget(reqs[n - 1], g.raw_target);
    if (st != ACAMERA_OK) {
        pthread_mutex_lock(&g.lock); g.yuv_burst_on = 0; g.burst_results_left = 0; pthread_mutex_unlock(&g.lock);
        if (with_dng) { meter_release(); g.yuv_dng_path[0] = '\0'; }
        return fail(out, out_size, IR_ECAPTURE, "yuv", "capture refused", st);
    }
    dl = deadline_in(timeout_ms + 500 * n);
    while (got < n) {
        AImage *img = NULL;
        int q;
        pthread_mutex_lock(&g.lock);
        while (g.yuv_qn == 0 && !g.capture_failed && !g.device_error)
            if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
        if (g.yuv_qn > 0) {
            img = g.yuv_q[0];
            for (q = 1; q < g.yuv_qn; ++q) g.yuv_q[q - 1] = g.yuv_q[q];
            g.yuv_qn--;
        }
        pthread_mutex_unlock(&g.lock);
        if (!img) break;
        AImage_getTimestamp(img, &timestamps[got]);
        {
            const double tc = now_ms();             /* each copy is timed: the reader's 5 buffers last while it beats the frame rate */
            if (yuv_copy(img, &frames[got])) { AImage_delete(img); rc = IR_ECAPTURE; break; }
            const double dc = now_ms() - tc;
            copy_ms += dc; if (dc > copy_max) copy_max = dc;
        }
        AImage_delete(img);
        got++;
    }
    t_cap = now_ms();
    pthread_mutex_lock(&g.lock);
    g.yuv_burst_on = 0;
    for (k = 0; k < g.yuv_qn; ++k) AImage_delete(g.yuv_q[k]);
    g.yuv_qn = 0;
    /* The flash, if the last result has not sent it already (a result lost,
     * a frame failed): now at the latest, as before. */
    if (g.burst_results_left > 0) { g.burst_results_left = 0; g.captured_owed = "captured kind=yuv\n"; }
    pthread_mutex_unlock(&g.lock);
    captured_now();
    if (with_dng) {
        /* The RAW of the last frame and ITS result (same timestamp): a DNG
         * without its own metadata would lie, so it is skipped instead. */
        AImage *img = NULL; ACameraMetadata *rmeta = NULL; int64_t its = -1, rts = -2;
        struct timespec dl2 = deadline_in(2000);
        pthread_mutex_lock(&g.lock);
        for (;;) {
            if (g.raw_image && g.result_ready && g.r_meta) {
                if (its < 0) AImage_getTimestamp(g.raw_image, &its);
                if (ACameraMetadata_getConstEntry(g.r_meta, ACAMERA_SENSOR_TIMESTAMP, &e) == ACAMERA_OK && e.count) rts = e.data.i64[0];
                if (rts == its) break;
            }
            if (g.capture_failed || g.device_error) break;
            if (pthread_cond_timedwait(&g.cond, &g.lock, &dl2) == ETIMEDOUT) break;
        }
        if (g.raw_image && rts == its) { img = g.raw_image; g.raw_image = NULL; rmeta = ACameraMetadata_copy(g.r_meta); }
        pthread_mutex_unlock(&g.lock);
        if (img && rmeta) {
            dng_err = write_dng_pair(img, rmeta, g.yuv_dng_path, g.yuv_dng_dt, &dng_preview_err);
            dng_state = dng_err ? "write failed" : "written";
            if (!dng_err) emit_written("dng", g.yuv_dng_path);
        } else dng_state = img ? "no matching result" : "no raw image";
        if (img) AImage_delete(img);
        if (rmeta) ACameraMetadata_free(rmeta);
        meter_release();
    }
    for (k = 0; k < n; ++k) {
        frames[k].exposure_manual = 1;
        frames[k].wb_manual = g.wb_fixed || g.wb_offset_on || g.wb_shift || g.wb_tint;
        frames[k].flash = exif_flash_value(0);              /* a YUV burst never fires the flash (a torch is a light) */
        frames[k].digital_zoom = g.zoom > 1.01f ? g.zoom : 0;
        photo_field(frames[k].w, frames[k].h, frames[k].field);
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, &e) == ACAMERA_OK && e.count)
            frames[k].focal_mm = e.data.f[0];
        if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_AVAILABLE_APERTURES, &e) == ACAMERA_OK && e.count)
            frames[k].f_number = e.data.f[0];
        if (frames[k].focal_mm > 0 && ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_PHYSICAL_SIZE, &e) == ACAMERA_OK &&
            e.count >= 2 && e.data.f[0] > 0)
            frames[k].focal_eq_mm = (int)(focal_35mm(frames[k].focal_mm, e.data.f[0], e.data.f[1]) + 0.5f);
        snprintf(frames[k].make, sizeof frames[k].make, "%s", g.make);
        snprintf(frames[k].model, sizeof frames[k].model, "%s", g.model);
    }
    if (got < n) { for (k = 0; k < n; ++k) indraw_yuv_free(&frames[k]); }
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":%s,\"burst\":%d,\"taken\":%d,\"base\":{\"exposure_ns\":%lld,\"iso\":%d},\"frames\":[",
           got == n && rc == IR_OK ? "true" : "false", n, got, (long long)exposure_ns, iso);
    for (k = 0; k < got; ++k)
        jw_add(&w, "%s{\"exposure_ns\":%lld,\"iso\":%d,\"ms_after_first\":%.1f}", k ? "," : "",
               (long long)frames[k].exposure_ns, frames[k].iso, (double)(timestamps[k] - timestamps[0]) / 1e6);
    jw_add(&w, "],\"ms\":{\"capture\":%.1f,\"copy\":%.1f,\"copy_max\":%.1f}", t_cap - t0, got ? copy_ms / got : 0.0, copy_max);
    yuv_check_json(&w, &frames[0]);
    if (with_dng) { jw_add(&w, ",\"dng\":{\"path\":"); jw_str(&w, g.yuv_dng_path); jw_add(&w, ",\"state\":\"%s\",\"preview_err\":%d}", dng_state, dng_preview_err); }
    jw_add(&w, "}");
    g.yuv_dng_path[0] = '\0';
    return got == n ? rc : (rc == IR_OK ? IR_ECAPTURE : rc);
}

/* A YUV burst (indraw_yuv_burst_impl): the continuous AF held for the whole
 * burst (focus_freeze), and the lens in the log. Held whatever the exposure
 * since patch 0567 (from 1/4 s a frame only until then): the frames are
 * merged into one JPG, so they must all be taken at one focus; at 1/33 s the
 * HAL's AF moved the lens during an 8-frame burst (JP2, 27 Nov 2026,
 * "moved 1.386 during the photo"). */
IR_API int indraw_yuv_burst(int n, const float *ev, int64_t exposure_ns, int iso, int timeout_ms,
                            ir_yuv_t *frames, int64_t *timestamps, char *out, size_t out_size)
{
    long vf[3][64];
    int rc, light, i;
    double sun;
    burst_focus_wait();                          /* the lens at its distance, a search over (0553) */
    focus_freeze();
    lens_note("before");
    photo_white_vf(vf);
    pthread_mutex_lock(&g.lock); light = light_seen(); sun = sun_seen(light); pthread_mutex_unlock(&g.lock);
    photo_white_arm(g.yuv_burst_req, n > 0 && n <= YUV_BURST_MAX ? n : 0, 0);
    rc = indraw_yuv_burst_impl(n, ev, exposure_ns, iso, timeout_ms, frames, timestamps, out, out_size);
    if (rc == IR_OK) for (i = 0; i < n; ++i) { frames[i].light_k = light; frames[i].sun = (float)sun; }
    if (rc == IR_OK) photo_white_check((const long (*)[64])vf, frames, n, out, out_size);
    photo_white_disarm(g.yuv_burst_req, n > 0 && n <= YUV_BURST_MAX ? n : 0);
    /* the DNG asked for this burst (indraw_yuv_dng_next) is used once: cleared
     * here too, for the returns before the capture (no live exposure, a pair
     * refused), which left it for the next burst until patch 0549 */
    g.yuv_dng_path[0] = '\0';
    lens_note("after");
    focus_thaw();
    return rc;
}

IR_API void indraw_yuv_free(ir_yuv_t *f)
{
    if (!f) return;
    free(f->y); free(f->u); free(f->v);
    f->y = f->u = f->v = NULL;
}

/* Before indraw_open, from the device profile: raw_off = no RAW stream;
 * jpeg_max_w x jpeg_max_h = the largest JPEG asked for (0,0 = none). */
IR_API int indraw_set_stream_limits(int raw_off, int jpeg_max_w, int jpeg_max_h)
{
    if (jpeg_max_w < 0 || jpeg_max_h < 0 || (jpeg_max_w > 0) != (jpeg_max_h > 0)) return IR_EARG;
    g.lim_raw_off = raw_off ? 1 : 0;
    g.lim_jw = jpeg_max_w; g.lim_jh = jpeg_max_h;
    return IR_OK;
}

/* Before indraw_open: on = 0 opens the session without a JPEG stream (RAW +
 * preview only; jpeg and burst then answer "no jpeg stream"). */
IR_API int indraw_set_jpeg_stream(int on)
{
    g.lim_no_jpeg = on ? 0 : 1;
    return IR_OK;
}

/* Before indraw_open: the device profile's "fps_max" -- the highest AE
 * frame rate any request or the session asks (0: the templates' own). For a
 * HAL that picks a binned sensor mode for a range reaching past it (the
 * Xperia 10 III: 15-120 fps gave a 2016x1136 RAW). */
IR_API int indraw_set_fps_max(int fps)
{
    if (fps < 0 || fps > 1000) return IR_EARG;
    g.fps_max = fps;
    return IR_OK;
}

/* The cameras the app offers, in order, as "id,id,...": the device profile's
 * "camera_order" and "hidden" applied by the CLI to the HAL's list (ids the
 * HAL lists only). "" or NULL: the HAL's list, as before. The caps line's
 * cameras=, facing= and raw_cams= follow it. */
IR_API int indraw_set_camera_list(const char *ids)
{
    if (ids && strlen(ids) >= sizeof g.cam_list) return IR_EARG;
    snprintf(g.cam_list, sizeof g.cam_list, "%s", ids ? ids : "");
    return IR_OK;
}

/* Before indraw_open: the device profile says JPEG or RAW, one session each
 * ("streams": "exclusive"); the caps line carries it so the app reopens the
 * session when the image type changes. No shipped profile uses it since
 * 0.3.9-495 (the Xperia 10 III's driver deaths came from its binned mode). */
IR_API int indraw_set_streams_exclusive(int on)
{
    g.lim_exclusive = on ? 1 : 0;
    return IR_OK;
}

/* Device-profile values, before indraw_stream_start: our JPG's processing
 * by default on this camera, "method,frames,tile_frames,colour,moire,luma,
 * sharpen" (the CLI reads them from the device profile and checks them;
 * JPG_DEFAULT_BUILTIN when the profile says nothing). The
 * engine only reports them in the caps line (jpg_default=), for the app:
 * the menu's defaults, what its "default" means in rawfish-ir.conf. NULL or
 * "" = the app's own. IR_EARG for anything but letters, digits and commas
 * (it goes out in a space-separated line). */
IR_API int indraw_set_jpg_default(const char *csv)
{
    size_t i, n = csv ? strlen(csv) : 0;
    if (n >= sizeof g.jpg_default) return IR_EARG;
    for (i = 0; i < n; ++i)
        if (!((csv[i] >= 'a' && csv[i] <= 'z') || (csv[i] >= '0' && csv[i] <= '9') || csv[i] == ',')) return IR_EARG;
    snprintf(g.jpg_default, sizeof g.jpg_default, "%s", n ? csv : "");
    return IR_OK;
}

/* Device-profile pause before every capture, in ms (0..3000; 0 = none). */
IR_API int indraw_set_capture_delay(int ms)
{
    g.capture_delay_ms = ms < 0 ? 0 : ms > 3000 ? 3000 : ms;
    return IR_OK;
}

/* Device-profile switch, before indraw_open: build the photo/RAW requests
 * from the preview template (1) or the still template (0, default). */
IR_API int indraw_set_still_template(int preview)
{
    g.still_template_preview = preview ? 1 : 0;
    return IR_OK;
}

/* READ-ONLY: what the preview, photo and RAW requests carry after the HAL's
 * templates and our setup -- the AF mode, the capture intent, and every
 * vendor request key (tag >= 0x80000000 listed by the HAL) with its type
 * (u8/i32/float/i64/double/rational) and values. To see what a still
 * template adds that the preview's lacks. Changes nothing. */
static void report_request(jw_t *w, const char *name, const ACaptureRequest *req, const ACameraMetadata_const_entry *keys)
{
    ACameraMetadata_const_entry e;
    uint32_t i, k;
    static const char *const tn[] = { "u8", "i32", "float", "i64", "double", "rational" };
    jw_add(w, "\"%s\":{", name);
    if (!req) { jw_add(w, "\"absent\":true}"); return; }
    if (ACaptureRequest_getConstEntry(req, ACAMERA_CONTROL_AF_MODE, &e) == ACAMERA_OK && e.count)
        jw_add(w, "\"afMode\":%u,", e.data.u8[0]);
    if (ACaptureRequest_getConstEntry(req, ACAMERA_CONTROL_CAPTURE_INTENT, &e) == ACAMERA_OK && e.count)
        jw_add(w, "\"captureIntent\":%u,", e.data.u8[0]);
    if (ACaptureRequest_getConstEntry(req, ACAMERA_LENS_FOCUS_DISTANCE, &e) == ACAMERA_OK && e.count)
        jw_add(w, "\"focusDistance\":%.3f,", e.data.f[0]);
    jw_add(w, "\"vendor\":{");
    {
        int first = 1;
        for (i = 0; keys && i < keys->count; ++i) {
            uint32_t tag = (uint32_t)keys->data.i32[i];
            if (tag < 0x80000000u) continue;
            jw_add(w, "%s\"0x%08x\":", first ? "" : ",", tag);
            first = 0;
            if (ACaptureRequest_getConstEntry(req, tag, &e) != ACAMERA_OK || !e.count) { jw_add(w, "\"unset\""); continue; }
            jw_add(w, "{\"type\":\"%s\",\"v\":[", e.type < 6 ? tn[e.type] : "?");
            for (k = 0; k < e.count && k < 8; ++k) {
                const char *sp = k ? "," : "";
                switch (e.type) {
                case ACAMERA_TYPE_BYTE: jw_add(w, "%s%u", sp, e.data.u8[k]); break;
                case ACAMERA_TYPE_INT32: jw_add(w, "%s%d", sp, e.data.i32[k]); break;
                case ACAMERA_TYPE_FLOAT: jw_add(w, "%s%g", sp, e.data.f[k]); break;
                case ACAMERA_TYPE_INT64: jw_add(w, "%s%lld", sp, (long long)e.data.i64[k]); break;
                case ACAMERA_TYPE_DOUBLE: jw_add(w, "%s%g", sp, e.data.d[k]); break;
                default: jw_add(w, "%s0", sp); break;
                }
            }
            jw_add(w, "]}");
        }
    }
    jw_add(w, "}}");
}
/* What the camera says of its metering and focus zones, for the log at each
 * start (one line): how many zones it takes per routine (AE, AWB, AF: 0 =
 * our zone is ignored), the array the zones are measured in (the active
 * array; but with distortion correction OFF, Camera2 takes them in the
 * PRE-correction array, which can differ), the distortion correction it
 * offers and the mode the preview carries, its sensor orientation, and how
 * far its lens distances can be trusted (0 uncalibrated, 1 approximate,
 * 2 calibrated). For a new camera's zones (a touch that misses, a meter
 * that reads elsewhere); nothing here changes what the camera does. */
IR_API int indraw_region_report(char *out, size_t out_size)
{
    jw_t w;
    ACameraMetadata_const_entry e;
    ACameraMetadata_const_entry re;
    int k;
    if (!g.chars) return fail(out, out_size, IR_ESTATE, "regions", "camera not open", 0);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"camera_id\":\"%s\"", g.camera_id);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_CONTROL_MAX_REGIONS, &e) == ACAMERA_OK && e.count >= 3)
        jw_add(&w, ",\"max_regions\":{\"ae\":%d,\"awb\":%d,\"af\":%d}", e.data.i32[0], e.data.i32[1], e.data.i32[2]);
    else jw_add(&w, ",\"max_regions\":null");
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_ACTIVE_ARRAY_SIZE, &e) == ACAMERA_OK && e.count >= 4)
        jw_add(&w, ",\"active\":[%d,%d,%d,%d]", e.data.i32[0], e.data.i32[1], e.data.i32[2], e.data.i32[3]);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE, &e) == ACAMERA_OK && e.count >= 4)
        jw_add(&w, ",\"pre_correction\":[%d,%d,%d,%d]", e.data.i32[0], e.data.i32[1], e.data.i32[2], e.data.i32[3]);
    else jw_add(&w, ",\"pre_correction\":null");
    jw_add(&w, ",\"distortion_modes\":[");
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_DISTORTION_CORRECTION_AVAILABLE_MODES, &e) == ACAMERA_OK)
        for (k = 0; k < (int)e.count; ++k) jw_add(&w, "%s%d", k ? "," : "", e.data.u8[k]);
    jw_add(&w, "]");
    if (g.preview_request && ACaptureRequest_getConstEntry(g.preview_request, ACAMERA_DISTORTION_CORRECTION_MODE, &re) == ACAMERA_OK && re.count)
        jw_add(&w, ",\"distortion_mode\":%d", re.data.u8[0]);
    else jw_add(&w, ",\"distortion_mode\":null");
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_SENSOR_ORIENTATION, &e) == ACAMERA_OK && e.count)
        jw_add(&w, ",\"sensor_orientation\":%d", e.data.i32[0]);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_LENS_INFO_FOCUS_DISTANCE_CALIBRATION, &e) == ACAMERA_OK && e.count)
        jw_add(&w, ",\"focus_distance_calibration\":%d", e.data.u8[0]);
    jw_add(&w, "}");
    return IR_OK;
}

IR_API int indraw_template_report(char *out, size_t out_size)
{
    ACameraMetadata_const_entry keys;
    const ACameraMetadata_const_entry *kp = NULL;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.chars) return fail(out, out_size, IR_ESTATE, "templates", "camera not open", 0);
    if (ACameraMetadata_getConstEntry(g.chars, ACAMERA_REQUEST_AVAILABLE_REQUEST_KEYS, &keys) == ACAMERA_OK &&
        keys.type == ACAMERA_TYPE_INT32) kp = &keys;
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"still_template\":\"%s\",", g.still_template_preview ? "preview" : "still");
    report_request(&w, "preview", g.preview_request, kp); jw_add(&w, ",");
    report_request(&w, "photo", g.still_request, kp); jw_add(&w, ",");
    report_request(&w, "raw", g.raw_request, kp);
    jw_add(&w, "}");
    return IR_OK;
}

IR_API int indraw_vendor_set(uint32_t tag, int type, double value, int on, char *out, size_t out_size)
{
    ACaptureRequest *all[5], *reqs[1];
    int n = 0, i, rc = 0, applied = 0;
    camera_status_t st = ACAMERA_OK;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_request) return fail(out, out_size, IR_ESTATE, "vendor", "camera not open", 0);
    if (on == 0 || on == 2) { all[n++] = g.preview_request; if (g.meter_request) all[n++] = g.meter_request; }
    if (on == 1 || on == 2) { all[n++] = g.still_request; all[n++] = g.trigger_request; if (g.raw_request) all[n++] = g.raw_request; }
    for (i = 0; i < n; ++i) {
        if (!all[i]) continue;
        switch (type) {
        case 0: { uint8_t v = (uint8_t)value; st = ACaptureRequest_setEntry_u8(all[i], tag, 1, &v); break; }
        case 1: { int32_t v = (int32_t)value; st = ACaptureRequest_setEntry_i32(all[i], tag, 1, &v); break; }
        case 2: { float v = (float)value; st = ACaptureRequest_setEntry_float(all[i], tag, 1, &v); break; }
        case 3: { int64_t v = (int64_t)value; st = ACaptureRequest_setEntry_i64(all[i], tag, 1, &v); break; }
        default: return fail(out, out_size, IR_EARG, "vendor", "type: 0 u8, 1 i32, 2 float, 3 i64", type);
        }
        if (st != ACAMERA_OK) { rc = st; break; }
        applied++;
    }
    if (rc == 0) {                                   /* watch it in the results */
        int vi, known = 0;
        pthread_mutex_lock(&g.lock);
        for (vi = 0; vi < g.vw_n; ++vi) if (g.vw_tag[vi] == tag) known = 1;
        if (!known && g.vw_n < 8) { g.vw_tag[g.vw_n] = tag; g.vw_value[g.vw_n][0] = '\0'; g.vw_n++; }
        pthread_mutex_unlock(&g.lock);
    }
    if (rc == 0 && (on == 0 || on == 2)) {
        reqs[0] = g.preview_request;
        st = preview_repeat(reqs);
        if (st != ACAMERA_OK) rc = st;
    }
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":%s,\"vendor_tag\":\"0x%08x\",\"type\":%d,\"value\":%g,\"on\":%d,\"requests\":%d%s}",
           rc == 0 ? "true" : "false", (unsigned)tag, type, value, on, applied, rc ? ",\"error\":\"refused by the NDK (unpublished key or wrong type)\"" : "");
    return rc == 0 ? IR_OK : IR_ECAPTURE;
}

IR_API int indraw_flash(int mode, char *out, size_t out_size)
{
    ACameraMetadata_const_entry e;
    ACaptureRequest *reqs[1], *all[5];
    int n = 0, i;
    uint8_t fm, ae;
    camera_status_t st;
    jw_t w;
    if (!out || !out_size || mode < 0 || mode > 3) return IR_EARG;
    if (!g.session || !g.preview_request)
        return fail(out, out_size, IR_ESTATE, "flash", "camera not open", 0);
    if (mode > 0 && !(ACameraMetadata_getConstEntry(g.chars, ACAMERA_FLASH_INFO_AVAILABLE, &e) == ACAMERA_OK &&
                      e.count && e.data.u8[0]))
        return fail(out, out_size, IR_EARG, "flash", "this camera has no flash", mode);
    g.flash_mode = mode;
    all[n++] = g.preview_request;
    all[n++] = g.still_request;
    all[n++] = g.trigger_request;
    if (g.raw_request) all[n++] = g.raw_request;
    if (g.meter_request) all[n++] = g.meter_request;
    fm = mode == 3 ? ACAMERA_FLASH_MODE_TORCH : ACAMERA_FLASH_MODE_OFF;
    for (i = 0; i < n; ++i) {
        ACameraMetadata_const_entry am;
        if (!all[i]) continue;
        ACaptureRequest_setEntry_u8(all[i], ACAMERA_FLASH_MODE, 1, &fm);
        /* Requests in automatic exposure take the flash-aware AE mode. */
        if (ACaptureRequest_getConstEntry(all[i], ACAMERA_CONTROL_AE_MODE, &am) == ACAMERA_OK && am.count &&
            am.data.u8[0] != ACAMERA_CONTROL_AE_MODE_OFF) {
            ae = mode == 1 ? ACAMERA_CONTROL_AE_MODE_ON_AUTO_FLASH
               : mode == 2 ? ACAMERA_CONTROL_AE_MODE_ON_ALWAYS_FLASH : ACAMERA_CONTROL_AE_MODE_ON;
            ACaptureRequest_setEntry_u8(all[i], ACAMERA_CONTROL_AE_MODE, 1, &ae);
        }
    }
    reqs[0] = g.preview_request;
    st = preview_repeat(reqs);
    if (st != ACAMERA_OK)
        return fail(out, out_size, IR_ECAPTURE, "flash", "setRepeatingRequest failed", st);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"flash\":\"%s\"}", mode == 0 ? "off" : mode == 1 ? "auto" : mode == 2 ? "on" : "torch");
    return IR_OK;
}

/* Turns the exposure meter on/off and sets its period (ms, >= 50). While on,
 * the engine captures a RAW16 frame every period, measures it (meter_frame)
 * and emits an SF2M "meter" line. Needs a RAW stream in the session. */
IR_API int indraw_meter(int on, int interval_ms, char *out, size_t out_size)
{
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.session) return fail(out, out_size, IR_ESTATE, "meter", "camera not open", 0);
    if (on && !g.meter_request) return fail(out, out_size, IR_ESTATE, "meter", "session has no raw16 stream", 0);
    if (interval_ms > 0 && interval_ms < 50) interval_ms = 50;
    pthread_mutex_lock(&g.lock);
    g.meter_on = on ? 1 : 0;
    if (interval_ms > 0) g.meter_interval_ms = interval_ms;
    pthread_cond_broadcast(&g.cond);              /* wake the thread now          */
    pthread_mutex_unlock(&g.lock);
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"meter\":%s,\"interval_ms\":%d}", g.meter_on ? "true" : "false", g.meter_interval_ms);
    return IR_OK;
}

/* Diagnostic (phase 1): grabs one live preview frame, converts it to RGB and
 * writes it as a PPM (a trivial, dependency-free image: a short text header then
 * raw RGB bytes) to `path`. Lets us check the preview content and, by comparing
 * its framing to a normal capture of the same scene, whether the viewfinder
 * will match the photo. Not the real frame stream yet -- that comes next. */
IR_API int indraw_preview_frame(const char *path, char *out, size_t out_size)
{
    jw_t jw;
    struct timespec dl;
    int err, w, h;

    if (!path || !out || !out_size) return IR_EARG;
    if (!g.session || !g.preview_reader)
        return fail(out, out_size, IR_ESTATE, "preview_frame", "camera not open", 0);

    /* First WAIT for the preview to settle: auto-exposure converged and (if the
     * device has continuous AF) focus not actively scanning. The first frames
     * after the stream starts are mid-convergence -- wrong exposure, wrong
     * white balance, and heavily denoised while the ISO is still high -- which
     * is why an early grab looked flat and colourless while a later grab of the
     * same scene looked fine. Then ask the listener to save the next frame. */
    pthread_mutex_lock(&g.lock);
    dl = deadline_in(3000);
    while (!(ae_done(g.live_ae) && (!g.af_continuous || af_done(g.live_af))) &&
           !g.device_error)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    /* Now request the frame (whether or not 3A fully converged before timeout). */
    g.pf_done = 0;
    g.pf_err = 0;
    snprintf(g.pf_path_buf, sizeof g.pf_path_buf, "%s", path);
    g.pf_path = g.pf_path_buf;                     /* request: save next frame     */
    dl = deadline_in(2000);
    while (!g.pf_done && !g.device_error)
        if (pthread_cond_timedwait(&g.cond, &g.lock, &dl) == ETIMEDOUT) break;
    err = g.pf_err;
    w = g.pf_w; h = g.pf_h;
    if (!g.pf_done) g.pf_path = NULL;              /* timed out: cancel request    */
    pthread_mutex_unlock(&g.lock);

    if (!g.pf_done) return fail(out, out_size, IR_ECAPTURE, "preview_frame", "no preview frame in time", 0);
    if (err) return fail(out, out_size, IR_EFILE, "preview_frame", "convert or write failed", 0);

    jw_init(&jw, out, out_size);
    jw_add(&jw, "{\"ok\":true,\"path\":");
    jw_str(&jw, path);
    jw_add(&jw, ",\"size\":[%d,%d],\"format\":\"ppm_rgb888\"}", w, h);
    return IR_OK;
}

/* Closes the camera: the session, the requests, the readers, the device
 * and the manager, whatever was open (close_all); reports how long it
 * took. IR_ESTATE if nothing is open. */
IR_API int indraw_close(char *out, size_t out_size)
{
    double t0 = now_ms();
    jw_t w;
    if (!g.device && !g.manager) return fail(out, out_size, IR_ESTATE, "close", "not open", 0);
    close_all();
    jw_init(&w, out, out_size);
    jw_add(&w, "{\"ok\":true,\"ms\":{\"close\":%.1f}}", now_ms() - t0);
    return IR_OK;
}

/* --- Lens distortion: the model of the open camera ------------------------
 * indraw_lensdist_load: the file given (a path), else
 *   distortion_<manufacturer>-<model>_cam<ID>.json
 * (the name built from this phone), and the name the device profile gives
 * (indraw_lensdist_name: one file for every model name of a camera module,
 * as shading_file), in the order of the lens shading's: the user's under
 * the built name, the user's under the profile's, the shipped one under the
 * profile's, the shipped one under the built name. Parsed, bound to this
 * camera's active array; the viewfinder corrected only after
 * indraw_lensdist_set(1). Replies {"ok":true,"lensdist":"loaded","path":..}
 * or {"ok":true,"lensdist":"none","looked_for":..[,"refused":..]}. */
static char g_ld_profile_name[200];
IR_API int indraw_lensdist_name(const char *name)
{
    snprintf(g_ld_profile_name, sizeof g_ld_profile_name, "%s", name ? name : "");
    return IR_OK;
}

IR_API int indraw_lensdist_load(const char *user_dir, const char *sys_dir, const char *file, char *out, size_t out_size)
{
    char mk[64], md[64], name[200], path[600], err[160] = "";
    const char *dirs[4], *names[4];
    int32_t ax, ay, aw, ah;
    int d, nd = 0, found = 0;
    ld_model_t m;
    jw_t w;
    if (!out || !out_size) return IR_EARG;
    if (!g.chars) return fail(out, out_size, IR_ESTATE, "lensdist", "camera not open", 0);
    if (active_array(&ax, &ay, &aw, &ah, NULL)) return fail(out, out_size, IR_ESTATE, "lensdist", "no active array size", 0);
    memset(&m, 0, sizeof m);
    slug_into(g.make, mk, sizeof mk);
    slug_into(g.model, md, sizeof md);
    snprintf(name, sizeof name, "distortion_%s-%s_cam%s.json", mk, md, g.camera_id);
    if (file && file[0]) { dirs[nd] = NULL; names[nd++] = file; }      /* a path: it alone */
    else {
        dirs[nd] = user_dir; names[nd++] = name;
        if (g_ld_profile_name[0]) { dirs[nd] = user_dir; names[nd++] = g_ld_profile_name; }
        if (g_ld_profile_name[0]) { dirs[nd] = sys_dir; names[nd++] = g_ld_profile_name; }
        dirs[nd] = sys_dir; names[nd++] = name;
    }
    for (d = 0; d < nd && !found; ++d) {
        FILE *f;
        long len;
        char *text;
        if (dirs[d]) {
            if (!dirs[d][0]) continue;
            snprintf(path, sizeof path, "%s/%s", dirs[d], names[d]);
        } else snprintf(path, sizeof path, "%s", names[d]);
        if (!(f = fopen(path, "rb"))) { if (!dirs[d]) snprintf(err, sizeof err, "cannot open the file"); continue; }
        fseek(f, 0, SEEK_END); len = ftell(f); fseek(f, 0, SEEK_SET);
        if (len <= 0 || len > 1000000 || !(text = malloc((size_t)len + 1))) { fclose(f); snprintf(err, sizeof err, "unreadable"); continue; }
        if (fread(text, 1, (size_t)len, f) != (size_t)len) { fclose(f); free(text); snprintf(err, sizeof err, "short read"); continue; }
        fclose(f);
        text[len] = '\0';
        if (ld_parse(text, &m, err, sizeof err) == 0) {
            ld_view_t v;
            ld_bind(&m, aw, ah);
            if (ld_view_init(&v, &m, aw, ah, NULL)) snprintf(err, sizeof err, "the model folds inside the frame: not usable");
            else found = 1;
        }
        free(text);
    }
    pthread_mutex_lock(&g.lock);
    if (found) { g_ld.m = m; snprintf(g_ld.path, sizeof g_ld.path, "%s", path); }
    g_ld.have = found;
    g_ld.gen++;
    pthread_mutex_unlock(&g.lock);
    jw_init(&w, out, out_size);
    if (found) {
        jw_add(&w, "{\"ok\":true,\"lensdist\":\"loaded\",\"path\":");
        jw_str(&w, path);
        jw_add(&w, ",\"active\":[%d,%d]}", aw, ah);
    } else {
        jw_add(&w, "{\"ok\":true,\"lensdist\":\"none\",\"looked_for\":");
        jw_str(&w, file && file[0] ? file : name);
        if (!(file && file[0]) && g_ld_profile_name[0]) { jw_add(&w, ",\"profile_name\":"); jw_str(&w, g_ld_profile_name); }
        if (err[0]) { jw_add(&w, ",\"refused\":"); jw_str(&w, err); }
        jw_add(&w, "}");
    }
    return IR_OK;
}

/* Whether this phone has a lens distortion profile for any of its cameras
 * (the interface shows the Lens fix column only then): a file
 * distortion_<manufacturer>-<model>_cam*.json in either folder, or one of
 * `names` (the device profile's distortion_file of each camera, one per
 * line). 1 or 0. */
IR_API int indraw_lensdist_any(const char *user_dir, const char *sys_dir, const char *names)
{
    char mk[64], md[64], prefix[160], path[600], one[200];
    const char *dirs[2], *p;
    int d, any = 0;
    dirs[0] = user_dir; dirs[1] = sys_dir;
    slug_into(g.make, mk, sizeof mk);
    slug_into(g.model, md, sizeof md);
    snprintf(prefix, sizeof prefix, "distortion_%s-%s_cam", mk, md);
    for (d = 0; d < 2 && !any; ++d) {
        DIR *dir;
        struct dirent *e;
        if (!dirs[d] || !dirs[d][0] || !(dir = opendir(dirs[d]))) continue;
        while (!any && (e = readdir(dir)) != NULL) {
            size_t n = strlen(e->d_name);
            if (!strncmp(e->d_name, prefix, strlen(prefix)) && n > 5 && !strcmp(e->d_name + n - 5, ".json")) any = 1;
        }
        closedir(dir);
        for (p = names; !any && p && *p; ) {
            size_t n = strcspn(p, "\n");
            if (n > 0 && n < sizeof one) {
                FILE *f;
                snprintf(one, sizeof one, "%.*s", (int)n, p);
                snprintf(path, sizeof path, "%s/%s", dirs[d], one);
                if ((f = fopen(path, "rb")) != NULL) { fclose(f); any = 1; }
            }
            p += n;
            if (*p) ++p;
        }
    }
    return any;
}

/* The correction on (1) or off (0): the taps follow it. Returns 1 if a
 * model is loaded (so the correction really applies), 0 if not. */
IR_API int indraw_lensdist_set(int on)
{
    int have;
    pthread_mutex_lock(&g.lock);
    g_ld.on = on ? 1 : 0;
    g_ld.gen++;
    have = g_ld.have;
    pthread_mutex_unlock(&g.lock);
    return have;
}

/* The loaded model, bound to the active array (for the photos, in the
 * CLI). 0 and *m filled, or -1 when none is loaded. */
IR_API int indraw_lensdist_get(ld_model_t *m)
{
    int have;
    if (!m) return -1;
    pthread_mutex_lock(&g.lock);
    have = g_ld.have;
    if (have) *m = g_ld.m;
    pthread_mutex_unlock(&g.lock);
    return have ? 0 : -1;
}

/* What a photo of w x h taken now shows of the active array (pixels x, y,
 * w, h; the zoom's crop, the photo's shape): for the camera's own JPEG,
 * which the CLI corrects after the engine wrote it. 0, or -1 (unknown). */
IR_API int indraw_photo_field(int w, int h, int32_t out[4])
{
    if (!out) return -1;
    photo_field(w, h, out);
    return out[2] > 0 ? 0 : -1;
}

/* The rotation (degrees clockwise) the camera's JPEG is asked to carry
 * (JPEG_ORIENTATION) for a photo taken now. Some drivers turn the pixels
 * instead of tagging the Exif (the JP2's): the CLI's lens correction turns
 * them back to the sensor's frame first. */
IR_API int indraw_photo_rotation(void)
{
    return photo_orientation_deg();
}
