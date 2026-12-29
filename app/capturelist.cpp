/* capturelist.cpp -- see capturelist.h. */
#include "capturelist.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QRunnable>
#include <QThreadPool>

#include <algorithm>
#include <dirent.h>

/* ---- names ---------------------------------------------------------------- */

/* NAME_YYYYMMDD_HHMMSS.EXT, to the second, or NAME_YYYYMMDD_HHMMSS_mmm.EXT, to the
 * millisecond, when a shot in the same second came first: the plain name is the earlier
 * one; no NAME: the date first. A JPG developed again ("_dev", "_dev-2" at the end) comes
 * just after its photo. The name's time and not the file's: the three JPEGs of a bracket
 * are written by another thread, and their times do not follow the shots (14 Nov 2026). */
double CaptureList::nameTime(const QString &n)
{
    static thread_local const QRegularExpression re(QStringLiteral(      /* used by the reading's thread too */
        "(?:^|_)(\\d{4})(\\d{2})(\\d{2})_(\\d{2})(\\d{2})(\\d{2})(?:_(\\d{3})(?:-(\\d+))?)?(_dev(?:-(\\d+))?)?\\.[A-Za-z]+$"));
    const QRegularExpressionMatch m = re.match(n);
    if (!m.hasMatch()) return -1;
    const auto num = [&m](int i) { return m.capturedRef(i).toInt(); };
    const QDate d(num(1), num(2), num(3));
    const QTime h(num(4), num(5), num(6), num(7));
    if (!d.isValid() || !h.isValid()) return -1;             /* digits, but no date */
    double t = double(QDateTime(d, h).toMSecsSinceEpoch());
    if (m.capturedLength(8) > 0) t += num(8) / 100.0;        /* the same millisecond taken: a counter */
    if (m.capturedLength(9) > 0) t += 0.001 * qMin(9, m.capturedLength(10) > 0 ? num(10) : 1);
    return t;
}

/* The names FolderListModel was asked for: *_??????.EXT, *_???.EXT, *_???-*.EXT. The date
 * at the end is enough; the others are for older or renamed files. */
bool CaptureList::wanted(const QString &n, bool *dng)
{
    static thread_local const QRegularExpression re(QStringLiteral("_(?:.{6}|.{3}|.{3}-.*)\\.(jpe?g|dng)$"),
                                       QRegularExpression::CaseInsensitiveOption);
    if (n.startsWith(QLatin1Char('.'))) return false;        /* hidden, or being written */
    const QRegularExpressionMatch m = re.match(n);
    if (!m.hasMatch()) return false;
    *dng = m.captured(1).compare(QLatin1String("dng"), Qt::CaseInsensitive) == 0;
    return true;
}

bool CaptureList::before(const Capture &a, const Capture &b)
{
    return a.t != b.t ? a.t > b.t : a.path > b.path;
}

QString CaptureList::previewOf(const QString &dng)
{
    const int slash = dng.lastIndexOf(QLatin1Char('/')), dot = dng.lastIndexOf(QLatin1Char('.'));
    if (slash < 0 || dot < slash) return QString();
    return dng.left(slash) + QStringLiteral("/.previews/") + dng.mid(slash + 1, dot - slash - 1) + QStringLiteral("_vf.jpg");
}

static bool fill(const QString &dir, const QString &name, bool dng, Capture *c)
{
    c->path = dir + QLatin1Char('/') + name;
    c->dng = dng;
    c->t = CaptureList::nameTime(name);
    if (c->t < 0) {                                          /* no date in it: the file's */
        const QFileInfo fi(c->path);
        if (!fi.isFile()) return false;
        c->t = double(fi.lastModified().toMSecsSinceEpoch());
    }
    return true;
}

/* ---- the reading, in a thread of the pool --------------------------------- */

namespace {
class Scan : public QObject, public QRunnable
{
    Q_OBJECT
public:
    Scan(int run, const QString &jpgDir, const QString &dngDir) : m_run(run), m_jpgDir(jpgDir), m_dngDir(dngDir) {}
    void run() override
    {
        QVector<Capture> found;
        read(m_jpgDir, false, &found);
        read(m_dngDir, true, &found);
        std::sort(found.begin(), found.end(), CaptureList::before);
        emit done(m_run, found);
    }
signals:
    void done(int run, const QVector<Capture> &found);
private:
    /* The names alone (readdir): asking for each file's details was what took the time. */
    static void read(const QString &dir, bool dngs, QVector<Capture> *found)
    {
        DIR *d = dir.isEmpty() ? nullptr : opendir(QFile::encodeName(dir).constData());
        if (!d) return;
        while (const struct dirent *e = readdir(d)) {
            const QString name = QFile::decodeName(e->d_name);
            Capture c;
            bool dng;
            if (e->d_type == DT_DIR || !CaptureList::wanted(name, &dng) || dng != dngs) continue;
            if (fill(dir, name, dng, &c)) found->append(c);
        }
        closedir(d);
    }
    const int m_run;
    const QString m_jpgDir, m_dngDir;
};
}

/* ---- the model ------------------------------------------------------------ */

CaptureList::CaptureList(QObject *parent) : QAbstractListModel(parent)
{
    qRegisterMetaType<QVector<Capture>>("QVector<Capture>");
    m_soon.setSingleShot(true);
    m_soon.setInterval(0);
    connect(&m_soon, &QTimer::timeout, this, &CaptureList::refresh);
}

int CaptureList::rowCount(const QModelIndex &parent) const { return parent.isValid() ? 0 : m_rows.size(); }

QHash<int, QByteArray> CaptureList::roleNames() const
{
    return { { FileName, "fileName" }, { FilePath, "filePath" }, { FileUrl, "fileURL" }, { IsDng, "isDng" }, { Preview, "preview" } };
}

QVariant CaptureList::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) return QVariant();
    const Capture &c = m_rows.at(index.row());
    switch (role) {
    case FileName: return c.path.mid(c.path.lastIndexOf(QLatin1Char('/')) + 1);
    case FilePath: return c.path;
    case FileUrl:  return QUrl::fromLocalFile(c.path).toString();
    case IsDng:    return c.dng;
    case Preview: {                                          /* looked for when asked: a row shown, not the 10000 */
        const QString p = c.dng ? previewOf(c.path) : QString();
        return !p.isEmpty() && QFile::exists(p) ? QUrl::fromLocalFile(p).toString() : QString();
    }
    }
    return QVariant();
}

QVariantMap CaptureList::get(int row) const
{
    QVariantMap m;
    if (row < 0 || row >= m_rows.size()) return m;
    const Capture &c = m_rows.at(row);
    m.insert(QStringLiteral("fileName"), c.path.mid(c.path.lastIndexOf(QLatin1Char('/')) + 1));
    m.insert(QStringLiteral("filePath"), c.path);
    m.insert(QStringLiteral("isDng"), c.dng);
    return m;
}

int CaptureList::indexOf(const QString &path) const { return rowOf(path); }

void CaptureList::setJpgDir(const QString &dir)
{
    if (dir == m_jpgDir) return;
    m_jpgDir = dir;
    emit dirsChanged();
    m_soon.start();
}
void CaptureList::setDngDir(const QString &dir)
{
    if (dir == m_dngDir) return;
    m_dngDir = dir;
    emit dirsChanged();
    m_soon.start();
}
void CaptureList::setShown(int row)
{
    if (row == m_shown) return;
    m_shown = row;
    emit shownChanged();
}

/* Sorted: a search by halves. */
int CaptureList::place(const Capture &c) const
{
    return int(std::lower_bound(m_rows.constBegin(), m_rows.constEnd(), c, before) - m_rows.constBegin());
}
/* A name with a date says where; without, its time may have changed: all looked at. */
int CaptureList::rowOf(const QString &path) const
{
    Capture c;
    c.path = path;
    c.t = nameTime(path.mid(path.lastIndexOf(QLatin1Char('/')) + 1));
    if (c.t >= 0) {
        const int k = place(c);
        return k < m_rows.size() && m_rows.at(k).path == path ? k : -1;
    }
    for (int k = 0; k < m_rows.size(); ++k) if (m_rows.at(k).path == path) return k;
    return -1;
}

bool CaptureList::make(const QString &path, Capture *c) const
{
    const int slash = path.lastIndexOf(QLatin1Char('/'));
    const QString dir = path.left(slash), name = path.mid(slash + 1);
    bool dng;
    return slash > 0 && wanted(name, &dng) && dir == (dng ? m_dngDir : m_jpgDir) && QFileInfo(path).isFile()
        && fill(dir, name, dng, c);
}

/* Around every change. A new capture that comes while the newest is shown is shown, as
 * in Jolla Camera; so is the newest at the first filling. */
void CaptureList::begin()
{
    m_wasEmpty = m_rows.isEmpty();
    m_atNewest = m_wasEmpty || m_shown <= 0;
    m_newest = m_wasEmpty ? QString() : m_rows.first().path;
}
void CaptureList::end()
{
    QUrl jpg;
    for (const Capture &c : m_rows) if (!c.dng) { jpg = QUrl::fromLocalFile(c.path); break; }
    if (!m_rows.isEmpty() && (m_wasEmpty || (m_atNewest && m_rows.first().path != m_newest))) emit goTo(0);
    ++m_revision;
    emit changed();                                          /* last: who waits for a file moves to it (showFile) */
    if (jpg != m_newestJpg) { m_newestJpg = jpg; emit newestJpgChanged(); }
}

/* The rows whose file is gone, a run of them at a time, from the end (the rows before
 * keep their numbers). If the one shown is among them, first: the next older one that
 * stays, or the newer one if it was the oldest. */
void CaptureList::removeRows(const QVector<bool> &gone)
{
    const int n = m_rows.size(), cur = m_shown;
    if (cur >= 0 && cur < n && gone.at(cur)) {
        int to = -1;
        for (int k = cur + 1; k < n && to < 0; ++k) if (!gone.at(k)) to = k;
        for (int k = cur - 1; k >= 0 && to < 0; --k) if (!gone.at(k)) to = k;
        if (to >= 0) emit goTo(to);
    }
    for (int k = n - 1; k >= 0; --k) {
        if (!gone.at(k)) continue;
        const int last = k;
        while (k > 0 && gone.at(k - 1)) --k;
        beginRemoveRows(QModelIndex(), k, last);
        m_rows.remove(k, last - k + 1);
        endRemoveRows();
    }
}

/* New rows, in the list's order, a run of them at a time, each at its place. */
void CaptureList::insertRows(const QVector<Capture> &sorted)
{
    for (int a = 0; a < sorted.size();) {
        const int at = place(sorted.at(a));
        int b = a + 1;
        while (b < sorted.size() && (at == m_rows.size() || before(sorted.at(b), m_rows.at(at)))) ++b;
        beginInsertRows(QModelIndex(), at, at + b - a - 1);
        if (b - a == 1) m_rows.insert(at, sorted.at(a));
        else m_rows = m_rows.mid(0, at) + sorted.mid(a, b - a) + m_rows.mid(at);
        endInsertRows();
        a = b;
    }
}

/* ---- one file ------------------------------------------------------------- */

void CaptureList::fileWritten(const QString &kind, const QString &path)
{
    if (kind == QLatin1String("preview")) {                  /* ".previews/NAME_vf.ppm": its DNG's picture is there */
        QString dng = path;
        dng.replace(QStringLiteral("/.previews/"), QStringLiteral("/"));
        const int at = dng.lastIndexOf(QStringLiteral("_vf."));
        const int k = at > 0 ? rowOf(dng.left(at) + QStringLiteral(".dng")) : -1;
        if (k >= 0) emit dataChanged(index(k), index(k), { Preview });
        return;
    }
    if (kind != QLatin1String("jpeg") && kind != QLatin1String("dng")) return;
    Capture c;
    /* Not where it is said to be (an event's words are split at the spaces, and a memory
     * card's name may have some): the folders say. */
    if (!make(path, &c)) { refresh(); return; }
    m_touched.insert(path);
    if (rowOf(path) >= 0) return;
    begin();
    insertRows(QVector<Capture>() << c);
    end();
}

void CaptureList::fileGone(const QString &path)
{
    if (QFile::exists(path)) return;
    m_touched.insert(path);
    const int k = rowOf(path);
    if (k < 0) return;
    QVector<bool> gone(m_rows.size(), false);
    gone[k] = true;
    begin();
    removeRows(gone);
    end();
}

/* A DNG takes the name of its JPG once that one is written (../sailfish/dngpair.h), its
 * preview with it. Its row stays where it is when the order allows: the view does not move. */
void CaptureList::fileRenamed(const QString &from, const QString &to)
{
    Capture c;
    const int k = rowOf(from);
    if (!make(to, &c)) { refresh(); return; }
    m_touched.insert(from); m_touched.insert(to);
    if (k < 0 || rowOf(to) >= 0) { fileGone(from); fileWritten(c.dng ? QStringLiteral("dng") : QStringLiteral("jpeg"), to); return; }
    if ((k == 0 || before(m_rows.at(k - 1), c)) && (k + 1 == m_rows.size() || before(c, m_rows.at(k + 1)))) {
        begin();
        m_rows[k] = c;
        m_newest = m_rows.first().path;                      /* the same photo: not a new one to show */
        emit dataChanged(index(k), index(k));
        end();
        return;
    }
    const bool wasShown = k == m_shown;
    fileGone(from);
    fileWritten(c.dng ? QStringLiteral("dng") : QStringLiteral("jpeg"), to);
    if (wasShown && rowOf(to) >= 0) emit goTo(rowOf(to));
}

/* ---- the folders ---------------------------------------------------------- */

void CaptureList::refresh()
{
    m_soon.stop();
    if (m_scanning) { m_again = true; return; }
    startScan();
}

void CaptureList::startScan()
{
    m_scanning = true; m_again = false;
    m_touched.clear();
    Scan *s = new Scan(++m_run, m_jpgDir, m_dngDir);         /* the pool deletes it */
    connect(s, &Scan::done, this, &CaptureList::scanned, Qt::QueuedConnection);
    QThreadPool::globalInstance()->start(s);
}

/* What the reading found, against the rows: both in the same order, so one walk over the
 * two says what is gone and what is new. */
void CaptureList::scanned(int run, const QVector<Capture> &found)
{
    if (run != m_run) return;
    m_scanning = false;
    if (m_again) { startScan(); return; }                    /* a folder changed meanwhile: this one is of the former */
    QVector<Capture> now;
    const QVector<Capture> *f = &found;
    if (!m_touched.isEmpty()) {                              /* files that came or went while it read: as they are now */
        now.reserve(found.size() + m_touched.size());
        for (const Capture &c : found) if (!m_touched.contains(c.path)) now.append(c);
        for (const QString &p : m_touched) { Capture c; if (make(p, &c)) now.append(c); }
        std::sort(now.begin(), now.end(), before);
        f = &now;
        m_touched.clear();
    }
    QVector<bool> gone(m_rows.size(), false);
    QVector<Capture> fresh;
    int i = 0, k = 0, away = 0;
    while (i < m_rows.size() || k < f->size()) {
        if (k == f->size() || (i < m_rows.size() && before(m_rows.at(i), f->at(k)))) { gone[i++] = true; ++away; }
        else if (i == m_rows.size() || before(f->at(k), m_rows.at(i))) fresh.append(f->at(k++));
        else { ++i; ++k; }
    }
    if (away || !fresh.isEmpty()) {
        begin();
        if (away) removeRows(gone);
        if (!fresh.isEmpty()) insertRows(fresh);
        end();
    }
    emit refreshed();
}

#include "capturelist.moc"
