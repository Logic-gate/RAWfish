/* capturelist_test.cpp -- the gallery's list (app/capturelist.cpp): the names, the order,
 * one file at a time, the folders' readings, and 10000 captures. A stand-in for the view
 * follows the row shown through the model's own signals, as a Qt view does.
 * Host-only (check-host.sh), where Qt 5 is installed. */
#include "../capturelist.h"
#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <cstdio>
#include <utime.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); fails++; } } while (0)

static QString root;
static QString jp(const char *n) { return root + "/j/" + n; }
static QString dp(const char *n) { return root + "/d/" + n; }
static void touch(const QString &p, long when = 0)
{
    QFile f(p);
    if (!f.open(QIODevice::WriteOnly)) { printf("FAIL cannot write %s\n", qPrintable(p)); ++fails; }
    f.close();
    if (when) { struct utimbuf u = { when, when }; utime(qPrintable(p), &u); }
}
static void wait(CaptureList &l) { QEventLoop e; QObject::connect(&l, &CaptureList::refreshed, &e, &QEventLoop::quit); l.refresh(); e.exec(); }
static QString names(const CaptureList &l)
{
    QStringList s;
    for (int i = 0; i < l.count(); ++i) s << l.get(i).value("fileName").toString();
    return s.join(' ');
}

/* The strip: a current row, moved as a view moves it, and by goTo. */
struct View {
    CaptureList &l; int cur = 0; bool removedShown = false; QVector<int> asked;
    explicit View(CaptureList &m) : l(m)
    {
        QObject::connect(&l, &CaptureList::goTo, [this](int r) { asked << r; cur = r; l.setShown(cur); });
        QObject::connect(&l, &QAbstractItemModel::rowsRemoved, [this](const QModelIndex &, int a, int b) {
            if (cur >= a && cur <= b) { removedShown = l.count() > 0; cur = qMin(a, qMax(0, l.count() - 1)); } else if (cur > b) cur -= b - a + 1;
            l.setShown(cur); });
        QObject::connect(&l, &QAbstractItemModel::rowsInserted, [this](const QModelIndex &, int a, int b) {
            if (l.count() > b - a + 1 && cur >= a) cur += b - a + 1;
            l.setShown(cur); });
    }
    QString shown() const { return l.get(cur).value("fileName").toString(); }
};

static void test_names()
{
    bool d;
    const double t = CaptureList::nameTime("photo__20261229_142914.jpg");
    CHECK(t > 0 && CaptureList::nameTime("20261229_142914.jpg") == t, "with a prefix or without");
    CHECK(CaptureList::nameTime("a_20261229_142914_123.jpg") == t + 123, "the milliseconds");
    CHECK(qAbs(CaptureList::nameTime("a_20261229_142914_123-2.jpg") - (t + 123.02)) < 1e-3, "the counter");
    CHECK(CaptureList::nameTime("a_20261229_142914_dev.jpg") > t && CaptureList::nameTime("a_20261229_142914_dev-2.jpg") > CaptureList::nameTime("a_20261229_142914_dev.jpg")
          && CaptureList::nameTime("a_20261229_142914_dev-2.jpg") < t + 1, "developed again: just after its photo");
    CHECK(CaptureList::nameTime("IMG_1234.jpg") < 0 && CaptureList::nameTime("a_20269929_142914.jpg") < 0, "no date, or not one");
    CHECK(CaptureList::wanted("20261229_142914.jpg", &d) && !d && CaptureList::wanted("a_20261229_142914_123-2.DNG", &d) && d, "ours, and Jolla Camera's");
    CHECK(CaptureList::wanted("x_abc.jpeg", &d) && !d, "an older name");
    CHECK(!CaptureList::wanted("holiday.jpg", &d) && !CaptureList::wanted("a_20261229_142914.png", &d) && !CaptureList::wanted(".a_123456.jpg", &d), "not these");
    CHECK(CaptureList::previewOf("/p/a_1.dng") == "/p/.previews/a_1_vf.jpg", "the preview's place");
}

static void test_files()
{
    CaptureList l; View v(l);
    QAbstractItemModelTester check(&l, QAbstractItemModelTester::FailureReportingMode::Fatal);
    touch(jp("a_20261229_100000.jpg")); touch(jp("a_20261229_110000.jpg")); touch(jp("a_20261229_120000.jpg"));
    touch(dp("a_20261229_110000.dng")); touch(jp("holiday.jpg")); touch(jp("old_abc.jpg"), 1000000000);
    l.setJpgDir(root + "/j"); l.setDngDir(root + "/d");
    wait(l);
    CHECK(names(l) == "a_20261229_120000.jpg a_20261229_110000.jpg a_20261229_110000.dng a_20261229_100000.jpg old_abc.jpg", "newest first, a file without a date by its own: %s", qPrintable(names(l)));
    CHECK(v.asked == QVector<int>{ 0 } && l.newestJpg() == QUrl::fromLocalFile(jp("a_20261229_120000.jpg")), "the first filling shows the newest; the cover too");

    /* a new photo: one row, and shown since the newest was */
    v.asked.clear();
    touch(jp("a_20261229_130000.jpg")); l.fileWritten("jpeg", jp("a_20261229_130000.jpg"));
    CHECK(l.count() == 6 && v.shown() == "a_20261229_130000.jpg", "a new photo, shown: %s", qPrintable(v.shown()));
    l.fileWritten("jpeg", jp("a_20261229_130000.jpg"));
    CHECK(l.count() == 6, "told twice: once in the list");
    /* while an older one is looked at: that one stays */
    v.cur = 2; l.setShown(2);
    const QString seen = v.shown();
    touch(jp("a_20261229_140000.jpg")); l.fileWritten("jpeg", jp("a_20261229_140000.jpg"));
    CHECK(v.shown() == seen && l.count() == 7, "looking at %s: still there, %s", qPrintable(seen), qPrintable(v.shown()));

    /* deleting: the next older one shows before the row goes */
    v.removedShown = false;
    const QString older = l.get(v.cur + 1).value("fileName").toString();
    QFile::remove(l.get(v.cur).value("filePath").toString()); l.fileGone(seen.endsWith(".dng") ? dp(qPrintable(seen)) : jp(qPrintable(seen)));
    CHECK(v.shown() == older && !v.removedShown && l.count() == 6, "deleted: %s, not %s", qPrintable(older), qPrintable(v.shown()));
    l.fileGone(jp("a_20261229_140000.jpg"));
    CHECK(l.count() == 6, "a file still there is not taken out");
    /* the oldest: the newer one */
    v.cur = l.count() - 1; l.setShown(v.cur);
    const QString newer = l.get(v.cur - 1).value("fileName").toString();
    QFile::remove(jp("old_abc.jpg")); l.fileGone(jp("old_abc.jpg"));
    CHECK(v.shown() == newer && !v.removedShown, "the oldest deleted: %s", qPrintable(v.shown()));

    /* a DNG with its JPG: listed, its preview, then named as the JPG, the view still on it */
    v.cur = 0; l.setShown(0);
    touch(dp("a_20261229_150000.dng")); l.fileWritten("dng", dp("a_20261229_150000.dng"));
    CHECK(l.index(0).data(CaptureList::IsDng).toBool() && l.index(0).data(CaptureList::Preview).toString().isEmpty(), "a DNG, no preview yet");
    int told = 0;
    QObject::connect(&l, &QAbstractItemModel::dataChanged, [&told] { ++told; });
    touch(dp(".previews/a_20261229_150000_vf.jpg")); l.fileWritten("preview", dp(".previews/a_20261229_150000_vf.ppm"));
    CHECK(told == 1 && l.index(0).data(CaptureList::Preview).toString().endsWith("a_20261229_150000_vf.jpg"), "its preview there: the row says so");
    QFile::rename(dp(".previews/a_20261229_150000_vf.jpg"), dp(".previews/a_x3_20261229_150000_vf.jpg"));
    QFile::rename(dp("a_20261229_150000.dng"), dp("a_x3_20261229_150000.dng"));
    const int n = l.count(), rev = l.revision(); v.asked.clear();
    l.fileRenamed(dp("a_20261229_150000.dng"), dp("a_x3_20261229_150000.dng"));
    CHECK(l.count() == n && v.shown() == "a_x3_20261229_150000.dng" && v.asked.isEmpty() && l.revision() > rev, "renamed in place: %s", qPrintable(v.shown()));
    CHECK(l.index(0).data(CaptureList::Preview).toString().endsWith("a_x3_20261229_150000_vf.jpg"), "with its preview");
    CHECK(l.newestJpg() == QUrl::fromLocalFile(jp("a_20261229_140000.jpg")), "the cover: a JPG");
    CHECK(l.indexOf(dp("a_x3_20261229_150000.dng")) == 0 && l.indexOf(dp("a_20261229_150000.dng")) == -1, "found by its path");

    /* changed elsewhere: only what differs, the view where it was */
    v.cur = 2; l.setShown(2);
    const QString keep = v.shown();
    QFile::remove(jp("a_20261229_100000.jpg")); touch(jp("20261229_143000.jpg"));
    int resets = 0;
    QObject::connect(&l, &QAbstractItemModel::modelReset, [&resets] { ++resets; });
    wait(l);
    CHECK(names(l).contains("20261229_143000.jpg") && !names(l).contains("_100000") && v.shown() == keep && !resets, "read again: %s, on %s", qPrintable(names(l)), qPrintable(v.shown()));
    const int r2 = l.revision(); wait(l);
    CHECK(l.revision() == r2, "nothing changed: nothing said");

    /* a photo taken and one deleted while the folders are being read */
    { QEventLoop e; QObject::connect(&l, &CaptureList::refreshed, &e, &QEventLoop::quit);
      l.refresh();
      touch(jp("a_20261229_160000.jpg")); l.fileWritten("jpeg", jp("a_20261229_160000.jpg"));
      QFile::remove(jp("20261229_143000.jpg")); l.fileGone(jp("20261229_143000.jpg"));
      e.exec(); }
    CHECK(names(l).count("_160000") == 1 && !names(l).contains("_143000"), "during a reading: %s", qPrintable(names(l)));
    /* an event cut at a space, or of a file not there: the folders say */
    { QEventLoop e; QObject::connect(&l, &CaptureList::refreshed, &e, &QEventLoop::quit);
      touch(jp("a_20261229_170000.jpg")); l.fileWritten("jpeg", "/run/media/My"); e.exec(); }
    CHECK(names(l).contains("_170000"), "a path cut short: read again");
    l.fileWritten("raw16", jp("a_20261229_180000.raw"));
    /* another folder */
    l.setJpgDir(root + "/none"); l.setDngDir(root + "/none"); wait(l);
    CHECK(l.count() == 0 && l.newestJpg().isEmpty(), "an empty folder: %d", l.count());
}

static void test_many()
{
    const int N = 10000;
    QElapsedTimer t;
    CaptureList l; View v(l);
    const QDateTime d0(QDate(2024, 1, 1), QTime(0, 0));
    double worst = 0, ms;
    for (int i = 0; i < N; ++i) touch(root + "/m/" + d0.addSecs(3000LL * i).toString("yyyyMMdd_HHmmss") + ".jpg");
    l.setJpgDir(root + "/m"); l.setDngDir(root + "/m");
    wait(l);
    CHECK(l.count() == N, "all there: %d", l.count());
    for (int i = 0; i < 20; ++i) {
        const QString p = root + "/m/" + QString("p_20261229_1000%1.jpg").arg(i, 2, 10, QChar('0'));
        touch(p); t.start(); l.fileWritten("jpeg", p); ms = t.nsecsElapsed() / 1e6;
        if (ms > worst) worst = ms;
        CHECK(l.indexOf(p) == 0 && v.cur == 0, "each new one first");
    }
    CHECK(l.count() == N + 20, "20 more");
    printf("  10000 captures: a new photo takes %.2f ms at most\n", worst);
    CHECK(worst < 50, "a new photo among 10000 must not hold the interface: %.1f ms", worst);
}

int main(int c, char **a)
{
    QCoreApplication app(c, a);
    QTemporaryDir tmp;
    root = tmp.path();
    for (const char *d : { "/j", "/d/.previews", "/m" }) QDir().mkpath(root + d);
    test_names(); test_files(); test_many();
    printf(fails ? "capturelist: %d FAILED\n" : "capturelist: OK\n", fails);
    return fails != 0;
}
