/* rawseries.h -- several RAW frames asked of the camera at once, for the HDR photo's
 * burst. Asked one by one, each waits for the one before it to have come out: on the
 * JP2 about 0.38 s a frame, for 0.03 s of light.
 *
 * The camera then gives, on threads of its own and in no promised order between them,
 * the images and the results (each image's exposure, black level and noise). An image is
 * copied out where it comes (rs_image), so that the stream's few buffers go round and the
 * camera never waits for one; the result it belongs to is known by its timestamp. Only a
 * whole series is of use: one image or result missing, and rs_end gives none.
 *
 * The lock and the condition are the caller's, which waits for more than this (a failed
 * capture, a device lost). Nothing of the camera here: host test
 * android/tests/rawseries_test.c, also under the thread checker. */
#ifndef INDRAW_RAWSERIES_H
#define INDRAW_RAWSERIES_H
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define RS_MAX 8

/* One RAW16 frame, out of the camera's buffer, and what the camera says of it. */
typedef struct {
    uint16_t *px;               /* w x h, no row padding (malloc)            */
    int64_t ts;                 /* its timestamp: the image's and the result's */
    int64_t t; int iso;         /* the exposure it says it applied (ns)      */
    double black[4];            /* its own black, per CFA phase              */
    int have_noise; double ns, no;   /* its noise model (Camera2), colours averaged */
    double white_rb;            /* its automatic white, red's gain over blue's; 0: not told */
} raw_shot_t;

typedef struct {
    pthread_mutex_t *lock;
    pthread_cond_t *cond;
    int on;                     /* 1: the images and the results that come are the series' */
    int n, w, h;                /* frames wanted, their size                 */
    int begun, copied;          /* images whose copy has begun, has ended    */
    int results;
    uint16_t *px[RS_MAX];
    int64_t ts[RS_MAX];         /* each image's timestamp; -1: it could not be read */
    raw_shot_t r[RS_MAX];       /* the results, in the order they came (px unused) */
} raw_series_t;

/* Ready for n frames of w x h: their memory taken, and touched, now rather than between
 * two images. 0; -1: bad arguments or not enough memory, nothing begun. */
static inline int rs_begin(raw_series_t *s, pthread_mutex_t *lock, pthread_cond_t *cond, int n, int w, int h)
{
    const size_t size = (size_t)(w > 0 ? w : 0) * (size_t)(h > 0 ? h : 0) * sizeof(uint16_t);
    int i;
    memset(s, 0, sizeof *s);
    if (n < 1 || n > RS_MAX || !size) return -1;
    s->lock = lock; s->cond = cond; s->n = n; s->w = w; s->h = h;
    for (i = 0; i < n; ++i) {
        s->ts[i] = -1;
        s->px[i] = malloc(size);
        if (!s->px[i]) {
            while (i-- > 0) { free(s->px[i]); s->px[i] = NULL; }
            return -1;
        }
        memset(s->px[i], 0, size);
    }
    pthread_mutex_lock(lock);
    s->on = 1;
    pthread_mutex_unlock(lock);
    return 0;
}

/* An image has come (the lock not held): copied. data, len, stride: its plane, in bytes
 * (NULL: unreadable). The caller gives the image back to the camera afterwards. */
static inline void rs_image(raw_series_t *s, const uint8_t *data, int64_t len, int stride, int w, int h, int64_t ts)
{
    int k = -1, y;
    pthread_mutex_lock(s->lock);
    if (s->on && s->begun < s->n) k = s->begun++;
    pthread_mutex_unlock(s->lock);
    if (k < 0) return;                           /* one too many, or too late */
    if (data && w == s->w && h == s->h && stride >= w * 2 && (int64_t)stride * (h - 1) + w * 2 <= len)
        for (y = 0; y < h; ++y) memcpy(s->px[k] + (size_t)y * w, data + (size_t)y * stride, (size_t)w * 2);
    else
        ts = -1;
    pthread_mutex_lock(s->lock);
    s->ts[k] = ts;
    ++s->copied;
    pthread_cond_broadcast(s->cond);
    pthread_mutex_unlock(s->lock);
}

/* A result has come (the lock held; the caller wakes the condition). */
static inline void rs_result(raw_series_t *s, const raw_shot_t *r)
{
    if (s->on && s->results < s->n) s->r[s->results++] = *r;
}

/* Has everything come? (the lock held) */
static inline int rs_done(const raw_series_t *s) { return s->copied >= s->n && s->results >= s->n; }

/* The series is over (the lock not held): what still comes is not its own any more.
 * out: its n frames in the order taken, their pixels the caller's to free. n; 0: not all
 * of them came with their result, nothing is given. */
static inline int rs_end(raw_series_t *s, raw_shot_t *out)
{
    int i, k, good = 0;
    pthread_mutex_lock(s->lock);
    s->on = 0;
    while (s->copied < s->begun) pthread_cond_wait(s->cond, s->lock);        /* a copy under way: it ends in ours */
    pthread_mutex_unlock(s->lock);
    for (i = 0; i < s->n; ++i) {
        for (k = 0; i < s->copied && s->ts[i] >= 0 && k < s->results; ++k)
            if (s->r[k].ts == s->ts[i]) {
                out[good] = s->r[k];
                out[good++].px = s->px[i];
                break;
            }
    }
    if (good < s->n) {
        for (i = 0; i < s->n; ++i) free(s->px[i]);
        memset(out, 0, (size_t)s->n * sizeof *out);
        good = 0;
    }
    memset(s->px, 0, sizeof s->px);
    for (i = 1; i < good; ++i) {                 /* by their timestamps, were two images given out of turn */
        const raw_shot_t q = out[i];
        for (k = i; k > 0 && out[k - 1].ts > q.ts; --k) out[k] = out[k - 1];
        out[k] = q;
    }
    return good;
}
#endif
