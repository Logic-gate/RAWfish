/*
 * rawfish-ir-preview.h -- the viewfinder, a QQuickItem shown in QML.
 *
 * It launches the indraw engine in 'stream' mode as a child process, reads the
 * continuous frame stream from its stdout -- SF2Y (I420, converted to colour
 * by a shader on the GPU; asked with "vf yuv" since 0.3.11) or SF2P (RGB888,
 * an older engine) -- and draws it on the GPU. Commands (focus, capture, exposure...) are written to
 * the process's stdin; the engine's JSON replies go to its log, not here.
 *
 * This is the phase-3 skeleton: display the live viewfinder. Overlays (peaking,
 * zebra), the histogram and the controls come later. Note: unlike RAWfish, there
 * is NO render-exposure display gain -- the viewfinder shows the real frame.
 */
#ifndef INDRAWPREVIEW_H
#define INDRAWPREVIEW_H

#include "../sailfish/rolapoid.h"  /* rolapoid_tone_t: the Rolapoid filter's colours */
#include "../sailfish/super8.h"  /* super8_state_t: the filter's Super 8 film */
#include "../sailfish/leaks.h"   /* leaks_state_t: the filter's light leaks */
#include "../android/lensdist.h"   /* the lens distortion fix: the viewfinder drawn corrected */
#include "../sailfish/colourfix.h"   /* the colour shading fix, drawn in the viewfinder too */
#include <QVector4D>
#include <QImage>
#include <QAtomicInteger>
#include <QProcess>
#include <QPointer>
#include <QQuickItem>
#include <QSize>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QVariant>
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>

/* The zebra / peaking overlay is computed off the UI thread: OverlayWorker
 * lives in its own QThread, takes the latest frame and the aids' settings,
 * and hands the ARGB overlay back (ui 167). While it works, newer frames
 * only replace the one waiting: it never falls behind, it skips. */
struct OverlayParams {
    bool zebra = false, peaking = false, zebraLuma = false; int level = 250, edge = 40, width = 2;
    /* The RAW zebra (0.3.8): share >= 0 stripes that fraction (0..1) of the
     * brightest pixels (luminance) of `region` (frame pixels: the part the
     * interface shows) instead of a fixed level -- the share of the RAW that
     * reaches its own zebra level, measured by the engine ("zclip").
     * lostShare (<= share): the brightest part of it, where two channels or
     * three reach that level ("zlost"), striped fully; the rest of `share`
     * (one channel alone, which a developer rebuilds from the two others)
     * lightly. -1: everything striped fully. */
    double share = -1, lostShare = -1;
    bool faint = false;       /* the stripes faint (HDR: what is striped may be kept by the photo) */
    QRect region;
};
/* What the RAW zebra keeps from one frame to the next, so that it does not
 * flicker: its two levels, eased, and which pixels were striped (0 none, 1
 * light, 2 full) -- a pixel striped stays so until it falls a few levels
 * below (the viewfinder's noise played across the level frame after frame,
 * and the level itself jumped with each measure). Reset when the share
 * mode is off or the frame's size changes. */
struct OverlayState {
    double level = -1, lostLevel = -1;
    QVector<uchar> mask;
    QSize size;
};
class OverlayWorker : public QObject
{
    Q_OBJECT
public slots:
    /* frame: RGB888; or, when it is null, `i420` of `size` (read as it is). */
    void compute(const QImage &frame, const QByteArray &i420, const QSize &size, const OverlayParams &p);
    /* the engine's aids maps (SF2A) of `cells` (2x2 cells), `mask` the maps in them */
    void computeCells(const QByteArray &maps, const QSize &cells, int mask, const OverlayParams &p);
signals:
    void done(const QImage &overlay);
private:
    OverlayState m_state;          /* the worker's thread only */
};
/* The computation; `st` (may be null) carries the RAW zebra from frame to
 * frame. Safe on any thread with its own state. */
QImage computeOverlay(const QImage &frame, const OverlayParams &p, OverlayState *st = nullptr);
/* The same from an I420 frame of `size` (SF2Y), read where it lies: the
 * zebra and the peaking on its Y plane, the zebra on channels from the
 * pixel's colour (0.3.11). */
QImage computeOverlayI420(const QByteArray &i420, const QSize &size, const OverlayParams &p, OverlayState *st = nullptr);
/* An I420 frame (SF2Y: Y, then U and V at half resolution) as RGB888, with
 * the engine's arithmetic (android/yuv.h: BT.601 full range, chroma
 * nearest): what the aids, a saved preview and an RGB fallback read. A null
 * image when the bytes do not match the size. */
QImage i420ToRgb(const QByteArray &i420, const QSize &size);
/* The same from the engine's aids maps (SF2A: zero copy), one value per 2x2
 * cell (mask: 1 peaking, 2 luma max, 4 channel max, 8 2x2 mean luma, the
 * maps in that order): an overlay of the cells' size. */
QImage computeOverlayCells(const QByteArray &maps, const QSize &cells, int mask, const OverlayParams &p, OverlayState *st = nullptr);

class IndrawPreview : public QQuickItem
{
    Q_OBJECT
    /* active: start/stop the engine and the stream.                           */
    Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged)
    /* running: true once the engine process is up and frames are arriving.     */
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)
    /* cameraId / previewSize / captureSize: what to open the engine with.      */
    Q_PROPERTY(QString cameraId READ cameraId WRITE setCameraId NOTIFY cameraIdChanged)
    Q_PROPERTY(QSize previewSize READ previewSize WRITE setPreviewSize NOTIFY previewSizeChanged)
    Q_PROPERTY(QSize captureSize READ captureSize WRITE setCaptureSize NOTIFY captureSizeChanged)
    /* The image type's session, for a profile with "streams": "exclusive":
     * true opens RAW + viewfinder without JPEG, false JPEG + viewfinder.
     * Ignored by the engine on every other phone. */
    Q_PROPERTY(bool rawSession READ rawSession WRITE setRawSession NOTIFY rawSessionChanged)
    /* JPG is RAWfish-ir's own processing of a YUV stream at the photo's size
     * (yuv=jpeg), in every session. A session that dies with it before its
     * caps is retried without (yuvFellBack): JPG then takes the camera's JPEG. */
    Q_PROPERTY(bool yuvFellBack READ yuvFellBack NOTIFY yuvFellBackChanged)
    /* The streams the session needs beside the viewfinder, a comma list of
     * jpeg, raw, yuv (streams= to the engine): what the type and the settings
     * ask for, no more, because every stream costs the HAL (a 12-megapixel
     * YUV stream beside the JPEG one slowed the JP2's viewfinder by a second).
     * A change restarts the engine. */
    Q_PROPERTY(QString sessionStreams READ sessionStreams WRITE setSessionStreams NOTIFY sessionStreamsChanged)
    /* The size of the frames the engine streams (sensor orientation): their
     * proportions are the photo's; the page shapes the viewfinder on them. */
    Q_PROPERTY(QSize frameSize READ frameSize NOTIFY frameSizeChanged)
    /* fill: true = cover the item (crop), false = fit the whole frame inside.  */
    Q_PROPERTY(bool fill READ fill WRITE setFill NOTIFY fillChanged)
    /* viewWindow: the part of the SENSOR to show, normalised in the active
     * array (x, y, w, h; default the whole array). Each frame comes with the
     * crop it was really taken with (engine "fcrop", frameCrop); the item
     * maps the view window into THAT frame at paint time, so zoom, loupe and
     * pan stay exact even while the HAL is still catching up with a new crop
     * request (no zoom/unzoom jumps). The photo is never affected. */
    Q_PROPERTY(QRectF viewWindow READ viewWindow WRITE setViewWindow NOTIFY viewWindowChanged)
    Q_PROPERTY(QRectF frameCrop READ frameCrop NOTIFY viewWindowChanged)
    /* sensorOrientation: the camera's mounting angle in degrees clockwise
     * (0/90/180/270). The JP2 is 90. QML uses it, together with the screen
     * orientation, to rotate the image upright and to map touch points back to
     * sensor coordinates. Default 90; later read live from the engine. */
    Q_PROPERTY(int sensorOrientation READ sensorOrientation WRITE setSensorOrientation NOTIFY sensorOrientationChanged)
    /* displayRotation: the degrees (0/90/180/270) the QML rotates this item by,
     * so fit math can account for the swapped w/h at 90/270. */
    Q_PROPERTY(int displayRotation READ displayRotation WRITE setDisplayRotation NOTIFY displayRotationChanged)
    /* photoRotation: the degrees clockwise (0/90/180/270) a photo taken now
     * is shown at -- its Exif orientation: the camera's mounting and the
     * phone's physical rotation (gravity), whatever the screen does, its
     * orientation locked or not. The filter's Super 8 film takes "up" from
     * it, as the photo does (patch 0592). Set by the QML. */
    Q_PROPERTY(int photoRotation READ photoRotation WRITE setPhotoRotation NOTIFY photoRotationChanged)
    /* Where the whole frame is drawn, in fractions of the item as seen
     * (0,0,1,1: it fills it). Else, the Rolapoid's card is shown whole and
     * the picture is the middle square of this place (cardShown); what is
     * drawn over the picture and the touches go through it. */
    Q_PROPERTY(QRectF pictureRect READ pictureRect NOTIFY pictureRectChanged)
    Q_PROPERTY(bool cardShown READ cardShown NOTIFY pictureRectChanged)
    /* The focus loupe is open: the card steps aside. */
    Q_PROPERTY(bool loupeOpen READ loupeOpen WRITE setLoupeOpen NOTIFY loupeOpenChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorStringChanged)
    /* ~/.config/com.rawfish/rawfish-ir (settings, simple.json). */
    Q_PROPERTY(QString configDir READ configDir CONSTANT)
    /* Where captures go and how they are named: set by the QML from dconf
     * (/apps/rawfish-ir/output, edited in the system Settings app) through
     * setOutput(); absolute folders, "~/" for HOME; defaults
     * ~/Pictures/RAWfish-ir and "photo". Used at every engine start.
     * A folder on a memory card (/run/media/<user>/<card>/...) is used only
     * while that card is mounted; otherwise the default folder takes its
     * place (storageNote says so, and the log). */
    Q_PROPERTY(QString jpgDir READ jpgDir NOTIFY outputChanged)
    Q_PROPERTY(QString dngDir READ dngDir NOTIFY outputChanged)
    Q_PROPERTY(QString capturePrefix READ capturePrefix NOTIFY outputChanged)
    /* "" when the folders in use are the ones asked for; otherwise why not
     * (a memory card not mounted), in English, for the log. */
    Q_PROPERTY(QString storageNote READ storageNote NOTIFY outputChanged)
    /* The space left where the photos go (the smaller of the JPG and the
     * DNG folders), in MB; -1 unknown. Read at each engine start and after
     * each file written: the screen warns when it runs low. */
    Q_PROPERTY(int freeMb READ freeMb NOTIFY freeSpaceChanged)
    /* True between the stack command and its stack_done: the engine is kept
     * running through inactivity (screen off) until the stack ends. */
    Q_PROPERTY(bool stacking READ stacking NOTIFY stackingChanged)
    /* A photo is being computed: from its flash (the engine's "captured")
     * until its files are written (or the engine that took it has ended, after
     * a restart), at most 45 s after the shot. The UI turns dots round the
     * TYPE button meanwhile. */
    Q_PROPERTY(bool processing READ processing NOTIFY processingChanged)
    /* shotWaiting: a shutter press was sent to the engine and its photo is
     * not taken yet. The engine reads its next line once the photo in hand is
     * done, so presses made meanwhile used to pile up and fire one after the
     * other, with no way to stop them. At most one waits now: while this is
     * true the page ignores the shutter, and sendCommand() drops a further
     * "sh" (patch 0755). */
    Q_PROPERTY(bool shotWaiting READ shotWaiting NOTIFY shotWaitingChanged)
    /* keepScreenOn: the viewfinder is running and was touched less than
     * rawfish-ir.conf screenOnMinutes ago (the page keeps the display on,
     * DisplayBlanking). */
    Q_PROPERTY(bool keepScreenOn READ keepScreenOn NOTIFY keepScreenOnChanged)

    /* caps: the sensor limits from the engine's SF2M "caps" line (isoMin,
     * isoMax, isoAnalogMax, expMinNs, expMaxNs, shutterMaxNs, evMin, evMax,
     * evStep (EV per step), orientation, black, white). Empty until streaming. */
    Q_PROPERTY(QVariantMap caps READ caps NOTIFY capsChanged)
    /* live*: the preview's real exposure, from the SF2M "ae" line (~10 Hz):
     * the HAL's choice in auto, ours in manual. Nanoseconds as a double. */
    Q_PROPERTY(int liveIso READ liveIso NOTIFY liveChanged)
    Q_PROPERTY(qreal liveExposureNs READ liveExposureNs NOTIFY liveChanged)
    /* meter*: the RAW16 exposure meter (SF2M "meter"): linear centre-weighted
     * mean (0 black .. 1 white), the ISO/exposure of that frame, clipping %. */
    Q_PROPERTY(qreal meterMean READ meterMean NOTIFY meterChanged)
    Q_PROPERTY(int meterIso READ meterIso NOTIFY meterChanged)
    Q_PROPERTY(qreal meterExposureNs READ meterExposureNs NOTIFY meterChanged)
    /* vfMean: the same measure taken on the viewfinder frames (8-bit, gamma
     * removed with a nominal 2.2), for the jpg types, where the HAL's JPEG
     * shares the preview's processing. Refined by measurement later. */
    Q_PROPERTY(qreal vfMean READ vfMean NOTIFY vfMeterChanged)
    /* The white balance in force, estimated by the engine from the HAL's
     * colour gains and the sensor's calibration: correlated colour
     * temperature in kelvin (0 = unknown) and Duv (+ = green side). */
    Q_PROPERTY(int wbCct READ wbCct NOTIFY liveChanged)
    Q_PROPERTY(qreal wbDuv READ wbDuv NOTIFY liveChanged)
    /* The controller's exposure state ("xpstate" event, docs/ARCHITECTURE.md
     * step 3): what the wheels and indicators show. Keys: iso, expNs,
     * isoManual, shutterManual, fullAuto, fullManual, fixed, spot, ev,
     * offset, offsetValid, ev100 (NaN when unknown). */
    Q_PROPERTY(QVariantMap exposureState READ exposureState NOTIFY exposureStateChanged)
    /* The controller's focus state ("fcstate" event, step 4): mode (0 cont,
     * 1 once, 2 manual), diopters, circle (0 none, 1 searching, 4 sharp,
     * 5 unsure, 6 failed, 7 sun), searching, light. */
    Q_PROPERTY(QVariantMap focusState READ focusState NOTIFY focusStateChanged)
    /* The controller's view geometry ("vwstate", step 5): zoom, loupe, the
     * view window (array-normalised, applied to viewWindow by the item
     * itself), and the reference point in display-window coordinates
     * (hasRef, refU, refV). */
    Q_PROPERTY(QVariantMap viewState READ viewState NOTIFY viewStateChanged)
    /* Histogram: 64 bins per colour + clipped-pixel percentages, from the RAW
     * meter ("raw") or the viewfinder frames ("vf"), chosen by histogramSource. */
    Q_PROPERTY(QString histogramSource READ histogramSource WRITE setHistogramSource NOTIFY histogramSourceChanged)
    Q_PROPERTY(QVariantList histR READ histR NOTIFY histogramChanged)
    Q_PROPERTY(QVariantList histG READ histG NOTIFY histogramChanged)
    Q_PROPERTY(QVariantList histB READ histB NOTIFY histogramChanged)
    /* The spot's own histogram (the light reference's box), empty without one. */
    Q_PROPERTY(QVariantList spotHistR READ spotHistR NOTIFY histogramChanged)
    Q_PROPERTY(QVariantList spotHistG READ spotHistG NOTIFY histogramChanged)
    Q_PROPERTY(QVariantList spotHistB READ spotHistB NOTIFY histogramChanged)
    Q_PROPERTY(qreal histClipLow READ histClipLow NOTIFY histogramChanged)
    Q_PROPERTY(qreal histClipHigh READ histClipHigh NOTIFY histogramChanged)
    /* Preview aids, drawn over the frame (display only): zebra stripes on
     * pixels at/over zebraLevel (0..255), focus peaking on strong edges. */
    Q_PROPERTY(bool zebra READ zebra WRITE setZebra NOTIFY aidsChanged)
    Q_PROPERTY(bool peaking READ peaking WRITE setPeaking NOTIFY aidsChanged)
    Q_PROPERTY(int zebraLevel READ zebraLevel WRITE setZebraLevel NOTIFY aidsChanged)
    /* zebraLuma: a pixel is striped when its LUMINANCE reaches the level (a
     * pixel that comes out white), not when any one channel does. For a JPEG
     * that is what the eye calls burnt: a blue sky or a red folder saturates
     * one channel long before it looks overexposed. For RAW the channel test
     * stays: one channel lost is data lost. */
    Q_PROPERTY(bool zebraLuma READ zebraLuma WRITE setZebraLuma NOTIFY aidsChanged)
    /* zebraRawShare (type raw, 0.3.8): the stripes follow the RAW's own
     * clipping, not a level of the 8-bit viewfinder (whose tone curve puts
     * 255 well below the RAW's white): the engine's RAW meter says which
     * share of what is shown reaches the RAW zebra level ("zclip"), and that
     * share of the viewfinder's brightest pixels is striped. zebraLevel and
     * zebraLuma then do not apply. Nothing is striped until a first measure. */
    Q_PROPERTY(bool zebraRawShare READ zebraRawShare WRITE setZebraRawShare NOTIFY aidsChanged)
    /* Faint stripes, dark ones only (HDR; patch 0731). */
    Q_PROPERTY(bool zebraFaint READ zebraFaint WRITE setZebraFaint NOTIFY aidsChanged)
    /* The RAW zebra's share times this (rawfish-ir.conf zebraStrength: 130 %
     * = 1.3, a third more striped). */
    Q_PROPERTY(qreal zebraShareScale READ zebraShareScale WRITE setZebraShareScale NOTIFY aidsChanged)
    /* The focus point's magnifier: a disc of bubbleRadius (item pixels, 0 =
     * none) centred on bubbleCentre (item coordinates, the item's rotation
     * undone: QML maps the point with mapFromItem), showing the frame and
     * the aids around that point at twice the view's scale. */
    Q_PROPERTY(QPointF bubbleCentre READ bubbleCentre WRITE setBubbleCentre NOTIFY bubbleChanged)
    Q_PROPERTY(qreal bubbleRadius READ bubbleRadius WRITE setBubbleRadius NOTIFY bubbleChanged)
    Q_PROPERTY(int peakEdge READ peakEdge WRITE setPeakEdge NOTIFY aidsChanged)
    Q_PROPERTY(int peakWidth READ peakWidth WRITE setPeakWidth NOTIFY aidsChanged)

public:
    explicit IndrawPreview(QQuickItem *parent = nullptr);
    ~IndrawPreview() override;

    bool active() const;
    void setActive(bool active);

    bool running() const;

    QString cameraId() const;
    void setCameraId(const QString &id);

    QSize previewSize() const;
    void setPreviewSize(const QSize &size);

    QSize captureSize() const;
    void setCaptureSize(const QSize &size);
    bool rawSession() const { return m_rawSession; }
    void setRawSession(bool raw);
    bool yuvFellBack() const { return m_yuvFellBack; }
    QString sessionStreams() const { return m_sessionStreams; }
    void setSessionStreams(const QString &s);

    bool fill() const;
    void setFill(bool fill);

    QRectF viewWindow() const;
    void setViewWindow(const QRectF &w);
    QRectF frameCrop() const;

    int sensorOrientation() const;
    void setSensorOrientation(int degrees);

    int displayRotation() const;
    int photoRotation() const { return m_photoRotation; }
    void setPhotoRotation(int d);
    QRectF pictureRect() const { return m_pictureRect; }
    bool cardShown() const { return m_viewRolaOn && !m_loupeOpen; }
    bool loupeOpen() const { return m_loupeOpen; }
    void setLoupeOpen(bool open);
    void setDisplayRotation(int degrees);
    QString errorString() const;
    QString configDir() const;
    bool stacking() const;
    bool processing() const { return m_processing; }
    bool shotWaiting() const { return m_shotWaiting; }
    bool keepScreenOn() const { return m_keepScreenOn; }
    QString jpgDir() const;
    QString dngDir() const;
    QString storageNote() const { return m_storageNote; }
    int freeMb() const { return m_freeMb; }
    QString capturePrefix() const;

    QVariantMap caps() const;
    int liveIso() const;
    qreal liveExposureNs() const;
    qreal meterMean() const;
    int meterIso() const;
    qreal meterExposureNs() const;
    qreal vfMean() const;
    int wbCct() const;
    qreal wbDuv() const;
    QVariantMap exposureState() const;
    QSize frameSize() const;
    QVariantMap focusState() const;
    QVariantMap viewState() const;
    QString histogramSource() const;
    void setHistogramSource(const QString &source);
    QVariantList histR() const;
    QVariantList histG() const;
    QVariantList histB() const;
    qreal histClipLow() const;
    QVariantList spotHistR() const;
    QVariantList spotHistG() const;
    QVariantList spotHistB() const;
    qreal histClipHigh() const;
    bool zebra() const;
    void setZebra(bool on);
    bool peaking() const;
    void setPeaking(bool on);
    int zebraLevel() const;
    bool zebraLuma() const { return m_zebraLuma; }
    void setZebraLuma(bool on);
    bool zebraRawShare() const { return m_zebraRawShare; }
    void setZebraRawShare(bool on);
    QPointF bubbleCentre() const { return m_bubbleCentre; }
    void setBubbleCentre(const QPointF &p);
    qreal bubbleRadius() const { return m_bubbleRadius; }
    void setBubbleRadius(qreal r);
    qreal zebraShareScale() const { return m_zebraShareScale; }
    void setZebraShareScale(qreal s);
    bool zebraFaint() const { return m_zebraFaint; }
    void setZebraFaint(bool on);
    void setZebraLevel(int level);
    int peakEdge() const;
    void setPeakEdge(int edge);
    int peakWidth() const;
    void setPeakWidth(int w);

    /* Sends one command line to the engine's stdin (e.g. "focus 0.5m",
     * "jpeg photo off_noise"). Available from QML. */
    Q_INVOKABLE void sendCommand(const QString &command);
    /* Restarts the engine (new sizes take effect); no-op while inactive. */
    Q_INVOKABLE void restart();
    /* One "# stats ..." line in the engine's log now: CPU, memory and threads
     * of the app and the engine, the system's CPU, the battery (procstats.h).
     * rawfish-ir.conf statsLogEverySec=N writes one every N seconds. */
    Q_INVOKABLE void logStats();
    /* Asks the engine to stop a running stack at its next sub-frame (SIGUSR1):
     * it writes what it accumulated, labelled with the exposure reached. */
    Q_INVOKABLE void abortCapture();
    /* Runs "indraw probe" (a separate, short engine process: it only reads the
     * cameras' characteristics) to write the device profile files; returns
     * true when it exited cleanly. Requested from the system Settings page. */
    Q_INVOKABLE bool runProbe();
    /* Grabs the app's own window and writes it as a PNG at `path` (creating
     * the directory). Used for the volume double-press screenshot: inside the
     * Sailjail sandbox the app cannot reach lipstick's screenshot service, but
     * it can write under ~/Pictures. Returns true on success. */
    Q_INVOKABLE bool saveScreenshot(const QString &path);
    /* Saves the latest viewfinder frame, upright (rotated by `rotation`
     * degrees clockwise), as a JPEG at `path`: the preview written next to a
     * DNG so galleries (ours, the system's) can show something for it. */
    Q_INVOKABLE bool saveFramePreview(const QString &path, int rotation);
    /* Turns the engine's NAME_vf.ppm (a half-size RGB render of the DNG's own
     * pixels) into NAME_vf.jpg, rotated upright by the DNG's orientation
     * (TIFF 1..8), and deletes the .ppm. Returns true on success. */
    Q_INVOKABLE bool convertDngPreview(const QString &ppmPath, int orientation);
    /* UI preferences, persisted in ~/.config/com.rawfish/rawfish-ir/rawfish-ir.conf. */
    /* rawfish-ir.conf, a key by its name (its section added: confKey in the
     * .cpp), or "section/key" (the per-camera [camera_N] keys). */
    Q_INVOKABLE QVariant setting(const QString &key, const QVariant &def) const;
    Q_INVOKABLE void setSetting(const QString &key, const QVariant &value);
    /* rawfish-ir.conf back to the defaults: the file is first copied to
     * rawfish-ir.conf.bak (a previous .bak replaced), so nothing is lost,
     * then every key is set to the example's default. Returns the backup's
     * path, "" when there was no file (or the copy failed: nothing reset). */
    Q_INVOKABLE QString resetSettingsFile();
    static void writeDefaultSettings();      /* from main(), before any setting is read */
    /* At the first start of a newly installed version: the user's earlier
     * configuration and profile files moved to a dated backup folder.
     * Returns what was done, for the log ("" when nothing moved). */
    static QString archiveOnNewVersion();
    static QString s_archiveNote;          /* that text, written to the log once the engine runs */
    static QString s_confNote;             /* what writeDefaultSettings did to rawfish-ir.conf, for the log ("" nothing to say) */
    /* Output settings (validated here; invalid values fall back to the
     * defaults): the prefix charset is the engine's, folders are absolute. */
    Q_INVOKABLE void setOutput(const QString &prefix, const QString &jpgDir, const QString &dngDir);
    /* Deletes a capture (the gallery's delete action). */
    Q_INVOKABLE bool deleteFile(const QString &path);
    /* What a JPG or a DNG of ours is made from, by its description: "yuv" (our JPG),
     * "hdr" (the merged HDR frames, or a JPG of them), "raw" (a JPG of a plain DNG), else "". */
    Q_INVOKABLE QString photoKind(const QString &path) const;
    /* Reads a JSON object file (e.g. the simple-mode layout), {} if absent. */
    Q_INVOKABLE QVariantMap readJsonFile(const QString &path);
    /* The filter's bleach bypass, vignette, film grain, soft focus and
     * Super 8 film in the viewfinder, 0..100 % each. */
    Q_INVOKABLE void setViewLook(int bleach, int vignette, int grain, int soft, int super8, int leaks, bool super8On);
    /* The Rolapoid in the viewfinder (rolapoid.h): the square, its colours at
     * strength % and the card's colour around it. rolapoid.conf is read
     * again at each call. */
    Q_INVOKABLE void setViewRolapoid(bool on, int strength);
    /* The filter's sepia, toning and split toning in the viewfinder, 0..100 %
     * each; the toner and the pair by name (tones.h; patch 0589). */
    Q_INVOKABLE void setViewTone(int tone, const QString &toner, int split, const QString &pair);
    /* The adjustments in the viewfinder (android/adjust.h): haze 0..100,
     * contrast, vibrance and saturation -100..100. The haze removal is
     * approximate there: the veil read around each pixel, not mapped. */
    Q_INVOKABLE void setViewAdjust(int haze, int contrast, int vibrance, int saturation);
    /* The film grain's size, "100" .. "3200" (grain.h; patch 0611). */
    Q_INVOKABLE void setViewGrainSize(const QString &size);
    /* The moving effects (grain, Super 8, leaks) animated, or frozen on the
     * moment drawn when each was turned on (patch 0599; filtersAnimated). */
    Q_INVOKABLE void setViewAnimate(bool on);
    /* The commented reference files, next to the real ones, refreshed at each
     * start: rawfish-ir.conf.readme in the config dir, written from the app's
     * table (conftable.h: nothing reads it), and override-hal.example.jsonc
     * in device-profiles, copied from /usr/share/rawfish-ir/examples. The
     * real files are never touched here. */
    Q_INVOKABLE void installExamples();

signals:
    void bubbleChanged();
    void rawSessionChanged();
    void yuvFellBackChanged();
    void sessionStreamsChanged();
    void rawSessionFailed();       /* exclusive streams: the RAW session died, back to JPEG */

    void activeChanged();
    void runningChanged();
    void cameraIdChanged();
    void previewSizeChanged();
    void captureSizeChanged();
    void fillChanged();
    void viewWindowChanged();
    void sensorOrientationChanged();
    void displayRotationChanged();
    void photoRotationChanged();
    void errorStringChanged();
    /* Emitted when the engine reports a capture finished (SF2M "captured"),
     * before the file is written -- the UI flashes on this. */
    void captureFinished();
    /* A photo the engine could not take or save ("shotfailed"): why, in the
     * engine's words, and full = the storage is full. */
    void shotFailed(const QString &why, bool full);
    void freeSpaceChanged();
    /* Emitted when the engine reports a file on disk (SF2M "written"):
     * kind = jpeg | dng | raw16 | stack, path = the file. */
    void fileWritten(const QString &kind, const QString &path);
    void fileRenamed(const QString &from, const QString &to);
    /* A stack's progress: frame of n, elapsed ms (SF2M "progress"). */
    void stackStarted(int n);                  /* the engine began a stack of n frames */
    /* A white-balance pick's outcome: ok with the gains "R,Ge,Go,B", or the
     * reason it failed (clipped, dark, timeout, no_raw, apply). */
    /* awb: the camera's automatic white at the time of the measure ("R,Ge,Go,B"),
     * to carry the measured white to another camera as an offset (0.3.8). */
    void wbPicked(bool ok, const QString &gains, const QString &why, const QString &awb);
    /* A camera was opened: its default white from the device profile
     * ("wbbase" event; warmth and tint, % each), to be answered with the
     * user's (Settings) by "colourfix base W T". */
    void wbBaseDefault(const QString &camera, int warmth, int tint);
    /* This phone's default for the filters ("filterbase" event, at each start
     * of the engine): the Super 8 film animated in the viewfinder (its
     * device profile's film_animate), or frozen. */
    void filterDefaults(bool super8Animate);
    /* The lens-shading calibration (engine 'shading calibrate'): its
     * progress (captures done / total), the exposure it settled on, and
     * its outcome (the file written, or why it failed). */
    void calProgress(int done, int total);
    void calExposure(qint64 exposureNs, int iso);
    void calDone(bool ok, const QString &path, const QString &why);
    /* The lens distortion fix (SF2M "lensfix state="): "on", "off", or
     * "unavailable" (asked, but this camera has no lens profile).
     * anyProfile: this phone has a lens profile for some camera (false:
     * none, the menu hides the column). defaultOn: this camera's default
     * (its device profile's lens_fix_default; the menu's green ring, and
     * what "default" in its [camera_N] section means). */
    void lensFixState(const QString &state, bool anyProfile, bool defaultOn);
    void stackProgress(int frame, int n, int elapsedMs);
    /* A stack ended: frames added of n, aborted, total ms (SF2M "stack_done"). */
    void stackDone(int frames, int n, bool aborted, int ms);
    /* The HDR photo (android/hdrmerge.h): its frames began (n of them), each one
     * taken (frame of n), and all taken (the phone may move: the merge
     * follows), from the SF2M events hdr_start, progress kind=hdr and
     * hdr_captured. */
    void hdrStarted(int n);
    void hdrProgress(int frame, int n);
    void hdrCaptured();
    /* A photo of the gallery developed again (HdrTuner.qml). Its picture, as a JPEG at
     * path ("" when it could not be made), small or full; kind: "now" the sliders', "start" the
     * one with the values it was opened with. */
    void hdrPreview(const QString &kind, bool full, const QString &path, int ms);
    /* It is opened ("hdrload", patch 0769), or why not; hdr: made by the HDR; look: the
     * values it starts from, in the order of the "hdrlook" command. */
    void hdrLoaded(bool ok, bool hdr, const QVariantList &look, const QString &why);
    void stackingChanged();
    void processingChanged();
    void shotWaitingChanged();
    void keepScreenOnChanged();
    void outputChanged();
    void capsChanged();
    void liveChanged();
    void meterChanged();
    void vfMeterChanged();
    void exposureStateChanged();
    void frameSizeChanged();
    void pictureRectChanged();
    void loupeOpenChanged();
    void focusStateChanged();
    void viewStateChanged();
    void histogramSourceChanged();
    void histogramChanged();
    void aidsChanged();

protected:
    /* Qt calls this on the render thread to (re)build what is drawn. */
    QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override;
    void itemChange(ItemChange change, const ItemChangeData &value) override;
    bool eventFilter(QObject *watched, QEvent *event) override;

private slots:
    void onReadyRead();            /* bytes available on the engine's stdout    */
    void onProcessError(QProcess::ProcessError error);
    void onProcessFinished(int code, QProcess::ExitStatus status);

private:
    void start();                  /* launch the engine in stream mode          */
    void stop(bool wait = false);  /* quit the engine; wait only when closing   */
    void parseFrames();            /* pull whole SF2P / SF2Y frames out of m_buffer */
    bool hasFrame() const { return !m_frame.isNull() || !m_yuv.isEmpty() || m_hwbId != 0; }
    Q_INVOKABLE void syncVfMode(); /* asks the engine for the frames' format wanted now */
    QImage frameRgb() const;       /* the latest frame in RGB (converted from I420) */
    void parseEvent(const QByteArray &line);   /* one SF2M line                 */
    void scheduleRestart();        /* after an unexpected engine exit            */
    void buildOverlay();           /* asks the worker for m_frame's overlay      */
    void onOverlayDone(const QImage &overlay);
    void setRunning(bool running);
    void setError(const QString &error);

    QProcess *m_process = nullptr; /* the indraw engine                         */
    QByteArray m_buffer;           /* accumulates stdout until a full frame      */
    QImage m_frame;                /* the latest SF2P frame (RGB), or null       */
    QByteArray m_yuv;              /* the latest SF2Y frame (I420), or empty: one of
                                    * the two is set, of size m_frameSize        */
    QString m_vfModeSent;          /* "hwb" / "yuv" / "rgb" asked of this engine ("" none yet) */
    bool m_zeroCopy = true;        /* rawfish-ir.conf viewfinderZeroCopy        */
    bool m_vfYuvPref = true;       /* rawfish-ir.conf viewfinderYuv             */
    class HwFrames *m_hwframes = nullptr;  /* zero copy: the buffers' handles (hwframes.h) */
    quint64 m_hwbId = 0;           /* the latest frame is the camera's buffer m_hwbId (SF2H), or 0 */
    quint64 m_hwbShown = 0;        /* the buffer drawn last (written by the render thread) */
    /* The aids with zero copy (SF2A): the engine's maps of the latest frame,
     * their 2x2 cells and which maps they are; what was asked of it. */
    QByteArray m_aidMaps;
    QSize m_aidCells;
    int m_aidMask = 0;
    int m_aidsSent = -1;           /* "vf aids N" last sent (-1: not since the mode) */
    int m_aidsEvery = 2;           /* the maps of one frame in N (calculateZebraPeakFps) */
    int m_aidsEverySent = 0;       /* ... as last sent                         */
    bool m_aidsNew = false;        /* maps came in this read: the overlay is redrawn */
    quint64 m_aidSerial = 0;       /* counts the maps received (the GPU's upload) */
    bool m_aidsGpu = false;        /* the aids drawn by the GPU from the maps now */
    bool m_aidsGot = false;        /* maps came since the last ask             */
    bool m_aidsUnsupported = false;/* an engine that never sent any: the YUV pipe for the aids */
    QElapsedTimer m_aidsClock;     /* since the last ask                       */
    quint64 m_aidsSerial = 0;      /* m_frameSerial then                       */
    int aidsMask() const;          /* the maps the aids on now need            */
    void readLiveConf(bool announce);  /* statsLogEverySec, viewfinderZeroCopy, viewfinderYuv, applied at once */
    class ProcStats *m_stats = nullptr;
    class QTimer *m_statsTimer = nullptr;
    class QFileSystemWatcher *m_confWatch = nullptr;
    QTimer *m_confDebounce = nullptr;  /* rawfish-ir.conf read once the saving is over */
    /* The display kept on while the viewfinder is used: the last touch
     * anywhere in the window (an event filter on it), screenOnMinutes. */
    QElapsedTimer m_lastTouch;
    int m_screenOnMin = 5;
    bool m_keepScreenOn = false;
    QTimer *m_screenTimer = nullptr;
    void updateKeepScreenOn();
    int m_statsSecs = 0;           /* rawfish-ir.conf statsLogEverySec (0: off)         */
    quint64 m_statsSerial = 0;     /* m_frameSerial at the last stats line      */
    QElapsedTimer m_statsClock;    /* since the last stats line                 */
    QString m_liveConf;            /* the values last applied, to log changes   */
    quint64 m_frameSerial = 0;     /* counts the frames taken (m_frame / m_yuv)  */

    bool m_active = false;
    bool m_running = false;
    QString m_cameraId = QStringLiteral("0");
    QSize m_previewSize = QSize(1280, 960);
    QSize m_captureSize = QSize(4096, 3072);
    bool m_fill = true;
    QRectF m_viewWindow{0, 0, 1, 1};   /* what to show, array-normalised         */
    QRectF m_frameCrop{0, 0, 1, 1};    /* the next frames' real crop ("fcrop")    */
    /* The lens distortion fix (docs/LENS-DISTORTION.md): the frames are drawn
     * corrected by the GPU (a grid whose texture coordinates are where the
     * lens drew each point), from the model the CLI sends ("lensfix
     * state=on ..."); m_lensView: the correction of the frames now shown
     * (render thread, cached per frame size, crop and model). */
    /* The colour shading fix (colourfix.h): the viewfinder drawn with the
     * correction our JPG gets, from the CLI's "colourfix state=on ..."
     * (m_cfix.on 0: none); its red factor as a polynomial for the shader. */
    colourfix_t m_cfix;
    int m_lightK = 0;                                   /* the light, K, from the last "ae" line (0: unknown) */
    double m_sun = 0;                                   /* the sun's share in it, 0..1 */
    double m_cfixPoly[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    double m_cfixLum[8] = { 1, 0, 0, 0, 0, 0, 0, 0 };   /* the vignetting's factor (patch 0627) */
    bool m_lensOn = false;
    ld_model_t m_lensModel;
    int m_lensGen = 0;
    ld_view_t m_lensView;
    bool m_lensViewOk = false;
    QSize m_lensViewSize;
    QRectF m_lensViewCrop;
    int m_lensViewGen = -1;
    const ld_view_t *lensViewFor(const QSize &frameSize);
    int m_sensorOrientation = 90;  /* JP2 default; see the property doc above   */
    int m_displayRotation = 0;     /* QML item rotation, for fit math           */
    int m_photoRotation = 0;       /* a photo's orientation now (patch 0592)    */
    QString m_errorString;
    int m_restarts = 0;            /* unexpected exits restarted in a row        */
    bool m_gotCaps = false;        /* this engine reached its caps line          */
    bool m_rawSession = false;     /* what the page wants                          */
    bool m_yuvFellBack = false;    /* a session with the YUV stream died: without it */
    QString m_sessionStreams = QStringLiteral("jpeg,raw,yuv");   /* asked by the page */
    QString m_startedStreams;      /* what the running engine was started with */
    bool m_restartQueued = false;  /* a restart check waits for the end of this event-loop turn */
    QPointer<QProcess> m_retiring; /* the engine told to quit, until it has ended */
    bool m_startPending = false;   /* start() waits for m_retiring to end      */
    bool sessionOutdated() const;  /* what is asked differs from what the engine was started with */
    void restartIfOutdated();
    int m_yuvFails = 0;            /* such deaths in a row, before any caps         */
    bool m_sessionYuv = false;     /* what the running engine was started with     */
    bool m_sessionRaw = false;     /* what the running engine was started with     */
    bool m_rawFellBack = false;    /* a RAW session died before its caps: the next
                                      start is JPEG; if that one says "exclusive",
                                      the page is told (rawSessionFailed)          */
    bool m_sizeFallback = false;   /* the last engine died before its caps: the
                                    * next one opens at "max" (a size this camera
                                    * does not list stops the engine at open)    */
    bool m_stacking = false;       /* a stack is running in the engine          */
    bool m_processing = false;     /* a photo in progress (see "processing")    */
    bool m_shotPending = false;    /* "sh" sent, not done yet ("shotend")       */
    bool m_shotWaiting = false;    /* "sh" sent, its photo not taken yet (see shotWaiting) */
    bool m_shotBegun = false;      /* ... the engine is at it ("shotstart"): what it says is about that photo, not the one before */
    void setShotWaiting(bool on) { m_shotBegun = false; if (on != m_shotWaiting) { m_shotWaiting = on; emit shotWaitingChanged(); } }
    void shotTaken() { if (m_shotBegun) setShotWaiting(false); }   /* the next press may wait */
    bool m_retiringBusy = false;   /* the old engine is finishing a photo       */
    QTimer *m_procTimer = nullptr; /* ends "processing" should "shotend" never come: the 45 s cap */
    void setProcessing(bool on) { if (on != m_processing) { m_processing = on; emit processingChanged(); } }
    QString m_jpgDir, m_dngDir, m_prefix;   /* output settings in force         */
    qreal m_viewBleach = 0.0, m_viewVignette = 0.0;   /* setViewLook, 0..1 */
    qreal m_viewGrain = 0.0, m_viewSoft = 0.0;
    QVector4D m_viewAdjust;                 /* setViewAdjust: haze, contrast, vibrance, saturation, -1..1 */
    quint32 m_grainFrame = 0;               /* the grain's seed: a new one each frame when animated */
    bool m_grainReseed = true;              /* the grain turned on: a new pattern (patch 0599) */
    bool m_viewAnimate = false;             /* setViewAnimate: false, the moving effects frozen */
    qreal m_viewSuper8 = 0.0;               /* the Super 8 film (patch 0584): its strength, */
    bool m_viewSuper8On = false;            /* on (its gate even at 0 %; patch 0590),     */
    super8_state_t m_s8;                    /* its simulation (render thread),           */
    bool m_s8Started = false;
    quint64 m_s8Frame = 0;                  /* the camera frame it last stepped for      */
    bool m_viewRolaOn = false;              /* setViewRolapoid: on, */
    qreal m_viewRola = 0.0;                 /* its strength, 0..1, */
    rolapoid_tone_t m_rolaTone;             /* its colours and its card's, from rolapoid.conf */
    float m_rolaCard[3] = { 0, 0, 0 };      /* the card's colour, */
    int m_rolaEdge = 0;                     /* its dark edge (dark_edge), */
    QImage m_cardPaper;                     /* its paper: null, the plain colour, */
    QString m_cardFile;                     /* a shipped one's file (its outline, .rim, is beside it), */
    bool m_cardOwn = false;                 /* the user's scan, shown in its own colours, */
    quint32 m_cardSeed = 1;                 /* and the chance its edge is drawn with */
    quint64 m_cardSerial = 0;               /* another at each change of these: drawn again */
    bool m_loupeOpen = false, m_cardWas = false;
    QRectF m_pictureRect = QRectF(0, 0, 1, 1);
    void pickCard();
    void placePicture();
    qreal m_viewLeaks = 0.0;                /* the light leaks (patch 0586), the same way */
    qreal m_viewTone = 0.0, m_viewSplit = 0.0;   /* setViewTone (patch 0589), 0..1 */
    int m_viewGrainSize = 1;                /* setViewGrainSize: "400" (patch 0611) */
    int m_viewToner = 0, m_viewPair = 0;    /* the toner, the pair (tones.h indexes) */
    leaks_state_t m_lk;
    bool m_lkStarted = false;
    quint64 m_lkFrame = 0;
    /* the seeds the two simulations started from and the frames they
     * stepped (render thread writes, GUI thread reads): sent to the engine
     * before a shutter press ("fx moment", patch 0588), so that the photo
     * shows the frame the viewfinder showed (super8_replay, leaks_replay) */
    QAtomicInteger<quint32> m_s8Seed{0}, m_s8Steps{0}, m_lkSeed{0}, m_lkSteps{0};
    QAtomicInt m_s8Live{0}, m_lkLive{0};
    QString m_jpgWant, m_dngWant;  /* the folders asked for (setOutput), before the card check */
    QString m_storageNote;         /* see storageNote                            */
    int m_freeMb = -1;             /* see freeMb                                 */
    void updateFreeSpace();        /* m_freeMb from the folders in use           */
    /* m_jpgDir / m_dngDir from m_jpgWant / m_dngWant: each asked folder, or
     * the default one when it is on a memory card that is not mounted now.
     * Sets m_storageNote. True when either folder changed. */
    bool resolveFolders();
    bool m_stopWanted = false;     /* setActive(false) arrived during a stack   */
    qint64 m_lastRestartMs = 0;

    QVariantMap m_caps;
    /* The live pair, from the engine's "ae" line: the deck's fallback before
     * the controller's first state (the AE/AF states and the lens position
     * are the controller's business since steps 3-4). */
    int m_liveIso = -1;
    qreal m_liveExposureNs = -1;
    int m_wbCct = 0;
    qreal m_wbDuv = 0;
    qreal m_meterMean = -1, m_meterExposureNs = -1;
    int m_meterIso = -1;
    qreal m_vfMean = -1;
    QVariantMap m_exposureState;
    QSize m_frameSize;
    QVariantMap m_focusState;
    QVariantMap m_viewState;
    QString m_histogramSource = QStringLiteral("vf");
    QVariantList m_histR, m_histG, m_histB;
    QVariantList m_spotHistR, m_spotHistG, m_spotHistB;
    void takeHistogram(const QHash<QByteArray, QByteArray> &f);
    qreal m_histClipLow = 0, m_histClipHigh = 0;
    bool m_zebra = false, m_peaking = false;
    int m_zebraLevel = 250;
    bool m_zebraLuma = false;
    bool m_zebraRawShare = false;
    bool m_zebraFaint = false;
    QPointF m_bubbleCentre;
    qreal m_bubbleRadius = 0;
    qreal m_rawClipShare = -1;     /* the RAW meter's zclip, 0..1; -1 not measured yet */
    qreal m_rawLostShare = -1;     /* its zlost (two channels or more), 0..1; -1 not given */
    qreal m_zebraShareScale = 1;
    QRect sourceRectIn(const QSize &imageSize) const;   /* the part of a frame shown */
    int m_peakEdge = 40;
    int m_peakWidth = 2;
    QImage m_overlay;              /* half-resolution ARGB aids, or null         */
    QThread *m_overlayThread = nullptr;
    OverlayWorker *m_overlayWorker = nullptr;
    bool m_overlayBusy = false;    /* the worker is on a frame                   */
    bool m_overlayPending = false; /* a newer frame waits for it                 */
};

Q_DECLARE_METATYPE(OverlayParams)

#endif /* INDRAWPREVIEW_H */
