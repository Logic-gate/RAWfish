/* capturelist.h -- the captures the gallery and the cover show: the JPGs and the
 * DNGs of the two output folders, newest first, as a list model for QML.
 *
 * Why not Qt's FolderListModel, used until patch 0803: at every change of a
 * folder it read it again whole, asked the system for the details of each file,
 * and the gallery then went through all of them in QML, in the interface's thread.
 * With the thousands of photos of a shared folder (~/Pictures/Camera) the app
 * froze for some ten seconds after each photo (Jolla Phone 2, December 2026).
 *
 * Here:
 *   - the folders are read in another thread (refresh): the names alone, which
 *     give the date (nameTime); only a file whose name has none is asked for its
 *     details. When: at the start, when a folder changes, when the gallery opens;
 *   - a new photo, a deleted or a renamed one is one row changed (fileWritten,
 *     fileGone, fileRenamed): the folder is not read;
 *   - what a reading finds is brought in ROW BY ROW: a view stays on the picture it
 *     shows. When that one is the one gone, goTo says which to show instead,
 *     BEFORE it is removed (GalleryView.qml says why).
 *
 * Every method is for the interface's thread. Host test: tests/capturelist_test.cpp. */
#ifndef RAWFISH_IR_CAPTURELIST_H
#define RAWFISH_IR_CAPTURELIST_H

#include <QAbstractListModel>
#include <QSet>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <QVariantMap>
#include <QVector>

struct Capture {
    QString path;
    double t = 0;                /* ms since 1970, local time; a counter in the name adds a fraction */
    bool dng = false;
};
Q_DECLARE_TYPEINFO(Capture, Q_MOVABLE_TYPE);

class CaptureList : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QString jpgDir READ jpgDir WRITE setJpgDir NOTIFY dirsChanged)
    Q_PROPERTY(QString dngDir READ dngDir WRITE setDngDir NOTIFY dirsChanged)
    Q_PROPERTY(int count READ count NOTIFY changed)
    /* one more at every change: for a binding that reads the rows (get) */
    Q_PROPERTY(int revision READ revision NOTIFY changed)
    /* the row the view shows, told by it (goTo needs it) */
    Q_PROPERTY(int shown READ shown WRITE setShown NOTIFY shownChanged)
    /* the newest JPG, for the cover; empty: none */
    Q_PROPERTY(QUrl newestJpg READ newestJpg NOTIFY newestJpgChanged)

public:
    enum Role { FileName = Qt::UserRole + 1, FilePath, FileUrl, IsDng, Preview };

    explicit CaptureList(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString jpgDir() const { return m_jpgDir; }
    QString dngDir() const { return m_dngDir; }
    void setJpgDir(const QString &dir);
    void setDngDir(const QString &dir);
    int count() const { return m_rows.size(); }
    int revision() const { return m_revision; }
    int shown() const { return m_shown; }
    void setShown(int row);
    QUrl newestJpg() const { return m_newestJpg; }

    /* { fileName, filePath, isDng } of a row; empty outside. */
    Q_INVOKABLE QVariantMap get(int row) const;
    Q_INVOKABLE int indexOf(const QString &path) const;      /* -1: not there */
    /* Reads the folders, in another thread; asked again meanwhile: once more after. */
    Q_INVOKABLE void refresh();
    /* The engine's events: kind jpeg, dng, or preview (its .ppm, a JPG by now). */
    Q_INVOKABLE void fileWritten(const QString &kind, const QString &path);
    Q_INVOKABLE void fileRenamed(const QString &from, const QString &to);
    Q_INVOKABLE void fileGone(const QString &path);          /* ignored while the file is there */

    /* The capture's time from its name, -1 without one; whether the name is one of a
     * capture; the order of the list (newest first; the files of one moment by their
     * paths, always the same way); a DNG's preview, in .previews/. */
    static double nameTime(const QString &fileName);
    static bool wanted(const QString &fileName, bool *dng);
    static bool before(const Capture &a, const Capture &b);
    static QString previewOf(const QString &dng);

signals:
    void changed();
    void dirsChanged();
    void shownChanged();
    void newestJpgChanged();
    /* Show this row now: the one shown is about to go, or a newer capture came while
     * the newest was shown. */
    void goTo(int row);
    void refreshed();                                        /* a reading is in the list */

private slots:
    void scanned(int run, const QVector<Capture> &found);

private:
    void startScan();
    bool make(const QString &path, Capture *c) const;        /* false: not one of ours, or not there */
    int place(const Capture &c) const;                       /* where it is, or goes */
    int rowOf(const QString &path) const;
    void removeRows(const QVector<bool> &gone);
    void insertRows(const QVector<Capture> &sorted);
    void begin();
    void end();

    QVector<Capture> m_rows;
    QString m_jpgDir, m_dngDir;
    QUrl m_newestJpg;
    QTimer m_soon;                                           /* both folders set at once: one reading */
    QSet<QString> m_touched;                                 /* changed since the reading began: it may have missed it */
    int m_revision = 0, m_shown = 0, m_run = 0;
    bool m_scanning = false, m_again = false;
    bool m_wasEmpty = true, m_atNewest = true;               /* begin .. end */
    QString m_newest;
};

#endif
