/* Host test of devvalues.h (check-host.sh): the mean of Develop's Saves, a photo's own
 * last one, and a file that its user has edited. */
#include "../devvalues.h"

static int fails;
#define CHECK(c, msg) do { if (c) printf("  ok: %s\n", msg); else { ++fails; printf("  FAIL: %s\n", msg); } } while (0)

int main(void)
{
    static const int start[DEVT_N] = { 3, 10, -6, -11, 9, 16, 29, 0 };
    int a[DEVT_N] = { 7, 50, 34, -11, 9, 16, 29, 0 }, b[DEVT_N], out[DEVT_N], hdr, k;
    char line[600], name[300];
    FILE *f = tmpfile();
    if (!f) return 1;
    a[DEVT_N - 1] = -40;                         /* the whites' sharpness, the last number */
    CHECK(devv_mean(NULL, start, out) == 0 && !memcmp(out, start, sizeof out), "no file: the starting look");
    fputs("# a comment, and an empty line\n\n", f);
    CHECK((rewind(f), devv_mean(f, start, out)) == 0 && !memcmp(out, start, sizeof out), "no Save: the starting look");
    fseek(f, 0, SEEK_END);
    devv_line(f, a, 1, 2.7, 0.01, 185, "hdr6_x_20261228_112114_dev.jpg");
    rewind(f);
    while (fgets(line, sizeof line, f)) if (line[0] != '#' && line[0] != '\n') break;
    CHECK(devv_read(line, b, &hdr, name, sizeof name) && hdr && !memcmp(a, b, sizeof a) && !strcmp(name, "hdr6_x_20261228_112114_dev.jpg"),
          "a line is read back as written");
    rewind(f);
    CHECK(devv_mean(f, start, out) == 1 && out[0] == 3 && out[1] == 20 && out[2] == 4 && out[3] == -11 && out[DEVT_N - 1] == -10,
          "one Save: a quarter of the way, but the exposure, which stays");
    fseek(f, 0, SEEK_END);
    a[1] = -100;
    devv_line(f, a, 0, 1, 0.01, 100, "photo_20261228_120000_dev.jpg");
    rewind(f);
    CHECK(devv_mean(f, start, out) == 1 && out[1] == 20, "an ordinary photo's Save does not count");
    rewind(f);
    CHECK(devv_last(f, "photo_20261228_120000", out) && out[1] == -100, "but it is found again for that photo");
    fseek(f, 0, SEEK_END);
    a[1] = 77;
    devv_line(f, a, 1, 2.7, 0.01, 185, "hdr6_x_20261228_112114_dev-2.jpg");
    fputs("0.3 10 20\n0.3 abc\n9.9 0 0 0 0 0 0 0  0 0 0 0 0 0  0 0 0 0 0 0  0 0 0 0 0 0  0 0 0 0 0 0  0 0 0 0 0 0 | HDR 1 1 1 z_dev.jpg\n", f);
    rewind(f);
    CHECK(devv_last(f, "hdr6_x_20261228_112114", out) && out[1] == 77, "a photo's last Save, not its first");
    rewind(f);
    CHECK(!devv_last(f, "hdr6_x_20261228_1121", out) && out[1] == 77, "another photo whose name begins alike: none");
    rewind(f);
    CHECK(devv_mean(f, start, out) == 2 && out[1] == 31, "two Saves; lines cut short, not numbers, out of limits: skipped");
    CHECK(devv_of("p_dev-12.jpg", "p") && !devv_of("p_dev-x.jpg", "p") && !devv_of("p.jpg", "p") && !devv_of("p_dev.jpg", ""), "the names Develop gives");
    fseek(f, 0, SEEK_END);
    a[1] = 60;
    for (k = 0; k < 400; ++k) devv_line(f, a, 1, 2.7, 0.01, 185, "q_dev.jpg");
    rewind(f);
    CHECK(devv_mean(f, start, out) == 402 && out[0] == 3 && out[1] == 60, "after many Saves the starting look has faded");
    fclose(f);
    printf(fails ? "devvalues: %d FAILED\n" : "devvalues: the mean of Develop's Saves, a photo's last one (OK)\n", fails);
    return fails != 0;
}
