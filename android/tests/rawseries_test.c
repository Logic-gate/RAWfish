/* rawseries.h: a burst's images and results, given by two threads as a camera does --
 * the results before, after or between the images, one of either missing, an image of
 * another size, one too many, one that comes when it is over.
 * gcc -std=c11 -D_GNU_SOURCE -Wall -Wextra -Werror -O1 -I android \
 *     android/tests/rawseries_test.c -lpthread */
#include "rawseries.h"
#include <stdio.h>
#include <time.h>
#include <unistd.h>

enum { W = 64, H = 48, STRIDE = 2 * W + 32, N = 6 };
static int fails;
#define CHECK(c, msg) do { if (c) printf("  %s: OK\n", msg); else { printf("  %s: FAILED (%s)\n", msg, #c); ++fails; } } while (0)

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static raw_series_t s;

/* What the camera does this time. */
static struct { int images, results, no_image, no_result, odd, images_late_us, results_late_us, swap; } cam;

static void image(int i)
{
    uint8_t *d = malloc((size_t)STRIDE * H);
    int x, y;
    if (!d) return;
    memset(d, 0xEE, (size_t)STRIDE * H);         /* the padding: never to be seen */
    for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) { const uint16_t v = (uint16_t)(1000 * i + x + y); memcpy(d + y * STRIDE + 2 * x, &v, 2); }
    rs_image(&s, d, (int64_t)STRIDE * H, STRIDE, i == cam.odd ? W / 2 : W, H, 5000 + i);
    free(d);
}
static void *images(void *p)
{
    int i;
    for (i = 0; i < cam.images; ++i) {
        usleep((unsigned)cam.images_late_us);
        if (i == cam.no_image) continue;
        image(cam.swap && i < 2 ? 1 - i : i);
    }
    return p;
}
static void *results(void *p)
{
    int i;
    for (i = 0; i < cam.results; ++i) {
        raw_shot_t r;
        usleep((unsigned)cam.results_late_us);
        if (i == cam.no_result) continue;
        memset(&r, 0, sizeof r);
        r.ts = 5000 + i; r.t = 1000000 * (i + 1); r.iso = 100 + i;
        pthread_mutex_lock(&lock);
        rs_result(&s, &r);
        pthread_cond_broadcast(&cond);
        pthread_mutex_unlock(&lock);
    }
    return p;
}
/* One series; how many frames came of it, 0 or N, each looked at. -1: a frame is wrong. */
static int run(void)
{
    raw_shot_t out[RS_MAX];
    pthread_t a, b;
    struct timespec dl;
    int i, n, x, y, bad = 0;
    if (rs_begin(&s, &lock, &cond, N, W, H)) return -1;
    pthread_create(&a, NULL, images, NULL);
    pthread_create(&b, NULL, results, NULL);
    clock_gettime(CLOCK_REALTIME, &dl);
    dl.tv_nsec += 300000000; if (dl.tv_nsec >= 1000000000) { dl.tv_nsec -= 1000000000; ++dl.tv_sec; }
    pthread_mutex_lock(&lock);
    while (!rs_done(&s)) if (pthread_cond_timedwait(&cond, &lock, &dl)) break;
    pthread_mutex_unlock(&lock);
    n = rs_end(&s, out);
    pthread_join(a, NULL); pthread_join(b, NULL);
    for (i = 0; i < n; ++i) {
        if (out[i].ts != 5000 + i || out[i].t != 1000000 * (i + 1) || out[i].iso != 100 + i) bad = 1;
        for (y = 0; y < H; ++y) for (x = 0; x < W; ++x) if (out[i].px[y * W + x] != 1000 * i + x + y) bad = 1;
        free(out[i].px);
    }
    return bad ? -1 : n;
}
static void as_usual(void)
{
    memset(&cam, 0, sizeof cam);
    cam.images = cam.results = N; cam.no_image = cam.no_result = cam.odd = -1;
    cam.images_late_us = cam.results_late_us = 500;
}

int main(void)
{
    int i, ok;
    for (ok = 1, i = 0; i < 40; ++i) { as_usual(); cam.images_late_us = 100 * (i % 7); cam.results_late_us = 100 * (i % 5); if (run() != N) ok = 0; }
    CHECK(ok, "40 series, images and results in any order: each frame with its own result");
    as_usual(); cam.results_late_us = 0; cam.images_late_us = 3000;
    CHECK(run() == N, "every result before the first image");
    as_usual(); cam.swap = 1;
    CHECK(run() == N, "two images out of turn: put back in order");
    as_usual(); cam.no_image = 3;
    CHECK(run() == 0, "an image missing: none given");
    as_usual(); cam.no_result = 5;
    CHECK(run() == 0, "a result missing: none given");
    as_usual(); cam.odd = 2;
    CHECK(run() == 0, "an image of another size: none given");
    as_usual(); cam.images = N + 1;
    CHECK(run() == N, "an image too many: left out");
    as_usual(); cam.images_late_us = 120000;     /* the wait ends (300 ms) before they have all come */
    CHECK(run() == 0, "too slow: none given, and what comes afterwards is left alone");
    CHECK(rs_begin(&s, &lock, &cond, 0, W, H) == -1 && rs_begin(&s, &lock, &cond, RS_MAX + 1, W, H) == -1 && rs_begin(&s, &lock, &cond, 2, 0, H) == -1,
          "a series of nothing: refused");
    printf(fails ? "rawseries: %d FAILED\n" : "rawseries: a burst's frames and their results (OK)\n", fails);
    return fails != 0;
}
