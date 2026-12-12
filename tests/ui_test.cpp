#include "appsettings.h"
#include "audioboost.h"
#include "browser.h"
#include "favoritesmanager.h"
#include "fileassociation.h"
#include "formatregistry.h"
#include "justifiedlayout.h"
#include "mediamodel.h"
#include "systemimageprovider.h"
#include "shellintegration.h"
#include "systemimageurl.h"

#include <QGuiApplication>
#include <QAudioBuffer>
#include <QAudioFormat>
#include <QAudioOutput>
#include <QCursor>
#include <QScreen>
#include <QAbstractNativeEventFilter>
#include <QDataStream>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDesktopServices>
#include <QFile>
#include <QImage>
#include <QMediaPlayer>
#include <QMimeData>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
#include <QScopeGuard>
#include <QSqlDatabase>
#include <QTemporaryDir>
#include <QtTest>

#include <functional>
#include <memory>
#include <cmath>

#include <windows.h>

namespace {

// Keep hover-sensitive test windows away from the real mouse cursor: Windows
// sends genuine mouse-move events whenever the cursor lies over the window,
// which would interfere with synthetic QTest mouse positions.
void placeAwayFromCursor(QWindow &window)
{
    QScreen *screen = QGuiApplication::primaryScreen();
    if (!screen)
        return;
    const QRect area = screen->availableGeometry();
    const QPoint cursor = QCursor::pos();
    const int x = cursor.x() < area.center().x() ? area.right() - window.width() : area.left();
    const int y = cursor.y() < area.center().y() ? area.bottom() - window.height() : area.top();
    window.setPosition(x, y);
}

class SystemMenuObserver : public QAbstractNativeEventFilter
{
public:
    HWND window = nullptr;
    bool opened = false;

    bool nativeEventFilter(const QByteArray &, void *message, qintptr *) override
    {
        const auto *event = static_cast<MSG *>(message);
        if (event->hwnd == window && event->message == WM_ENTERMENULOOP) {
            opened = true;
            PostMessageW(window, WM_CANCELMODE, 0, 0);
        }
        return false;
    }
};

QByteArray chunk(const char *tag, const QByteArray &data)
{
    QByteArray result(tag, 4);
    QDataStream stream(&result, QIODevice::Append);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(data.size());
    result.append(data);
    if (data.size() % 2)
        result.append('\0');
    return result;
}

// A small, real video fixture, generated without external encoders/codecs.
bool writeVideo(const QString &path)
{
    constexpr int width = 64, height = 48, frames = 120, fps = 10;
    constexpr int frameSize = width * height * 3;
    QByteArray avih;
    QDataStream main(&avih, QIODevice::WriteOnly);
    main.setByteOrder(QDataStream::LittleEndian);
    for (quint32 value : {100000u, quint32(frameSize * fps), 0u, 0u, quint32(frames),
                          0u, 1u, quint32(frameSize), quint32(width), quint32(height),
                          0u, 0u, 0u, 0u})
        main << value;

    QByteArray strh("vidsDIB ", 8);
    QDataStream stream(&strh, QIODevice::Append);
    stream.setByteOrder(QDataStream::LittleEndian);
    stream << quint32(0) << quint16(0) << quint16(0);
    for (quint32 value : {0u, 1u, quint32(fps), 0u, quint32(frames),
                          quint32(frameSize), 0xffffffffu, 0u})
        stream << value;
    stream << qint16(0) << qint16(0) << qint16(width) << qint16(height);

    QByteArray strf;
    QDataStream format(&strf, QIODevice::WriteOnly);
    format.setByteOrder(QDataStream::LittleEndian);
    format << quint32(40) << qint32(width) << qint32(height) << quint16(1)
           << quint16(24) << quint32(0) << quint32(frameSize)
           << qint32(0) << qint32(0) << quint32(0) << quint32(0);

    const QByteArray header = chunk("LIST", QByteArray("hdrl") + chunk("avih", avih)
        + chunk("LIST", QByteArray("strl") + chunk("strh", strh) + chunk("strf", strf)));
    QByteArray movie("movi");
    for (int frame = 0; frame < frames; ++frame)
        movie.append(chunk("00db", QByteArray(frameSize, char(30 + frame))));
    const QByteArray avi = chunk("RIFF", QByteArray("AVI ") + header + chunk("LIST", movie));
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(avi) == avi.size();
}

pv::MediaItem media(const QString &path, pv::Kind kind)
{
    pv::MediaItem item;
    item.path = path;
    item.fileName = QFileInfo(path).fileName();
    item.suffix = QFileInfo(path).suffix();
    item.kind = kind;
    return item;
}

using MediaItemListHelper = pv::MediaItemList;

QList<QQuickItem *> visualItems(QQuickItem *parent, const QString &name)
{
    QList<QQuickItem *> result;
    for (QQuickItem *child : parent->childItems()) {
        if (child->objectName() == name)
            result.append(child);
        result.append(visualItems(child, name));
    }
    return result;
}

// Tiles appear once the sizes of the visible items are known.
bool waitForTiles(QQuickItem *grid, int item = 0)
{
    auto *layout = grid->findChild<pv::JustifiedLayout *>();
    if (!layout || !QTest::qWaitFor([&]() { return layout->isRealized(item); }, 5000))
        return false;
    QTest::qWait(50); // let the delegates of the new rows load
    return true;
}

// Label texts currently on the timeline, in strip order.
QStringList timelineLabelTexts(QQuickItem *timeline)
{
    QStringList texts;
    for (const QVariant &value : timeline->property("marks").toList())
        texts.append(value.toMap().value(QStringLiteral("text")).toString());
    return texts;
}

// Julian days named by the day labels, in strip order.
QList<qint64> timelineDayLabels(QQuickItem *timeline)
{
    QList<qint64> days;
    for (const QVariant &value : timeline->property("marks").toList()) {
        const QVariantMap mark = value.toMap();
        if (mark.value(QStringLiteral("text")).toString().endsWith(QStringLiteral("日")))
            days.append(qRound64(mark.value(QStringLiteral("day")).toDouble()));
    }
    return days;
}

// The app registers the system image provider before loading the UI (HEIC/HEIF
// and RAW decode through the Windows codecs); the tests have to do the same.
QQmlApplicationEngine *loadMainWindow()
{
    auto *engine = new QQmlApplicationEngine;
    engine->addImageProvider(QStringLiteral("system"), new pv::SystemImageProvider);
    engine->loadFromModule("PicViewer", "Main");
    return engine;
}

} // namespace

class UiTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void singleClickAndSelection();
    void groupedGridAndTimeline();
    void timelineYearsAndJumpAccuracy();
    void timelineCompressesGapsAndZooms();
    void timelineFlickCoasts();
    void timelineDayGranularity();
    void timelineDayLabelsSkipEmptyDates();
    void timelineSkipsMonthsWithoutPictures();
    void timelineWeightedPeriodsAndEqualDates();
    void timelineCoarseLevelsKeepWeightedSpacing();
    void timelineLabelDensityIsSmooth();
    void timelineFollowsSortOrder();
    void timelineKeepsStripSaneWithLongGaps();
    void maximizedReflowsOnce();
    void detailPaneSitsAboveStatusBar();
    void frostedPanelBlursWithinBounds();
    void addedFolderStartsUnpinned();
    void timelineSingleDayFolderHasLabels();
    void timelineLabelsFollowTheFolder();
    void timelineLabelsStayInsideTheFolderDates();
    void collectionFolderShowsTilesAtOnce();
    void timelineRealFolderProbe();
    void groupByTypePutsImagesFirst();
    void viewerNavigationFitAndScrubber();
    void videoEndActions();
    void titleBarDoubleClick();
    void floatingLayersKeepWindowControls();
    void mediaSliderTrackSplit();
    void dragRangeSelection();
    void justifiedLayoutRows();
    void virtualLayoutRealizesNearViewport();

    void systemDecoderFormatsInViewer();
    void justifiedGridFollowsAspect();
    void cardQuickActionsAndDetailsPane();
    void folderRecursionModes();
    void folderRecursionPersists();
    void toolbarRefreshAndFolderFavorite();
    void folderMenuTogglesRecursion();
    void folderMenuSkipsHiddenRows();
    void deleteAsksBeforeRemovingFiles_data();
    void deleteAsksBeforeRemovingFiles();
    void deletionKeepsScrollPosition_data();
    void deletionKeepsScrollPosition();
    void timelineKeepsYearHeaderClearOfDates();

    void collectionFoldersInSidebar();
    void collectionSinglesView();
    void collectionFolderTransfer();
    void excludedFilesViewToggles();
    void collectionFolderDragAcrossCollections();
    void collectionFolderReorder();

    void sidebarRailAndFolderOrder();
    void windowResizeGrips();
    void sidebarResizeGrip();
    void detailPaneStaysHiddenOnResize();
    void collectionExpansionIsRemembered();
    void gridReflowGlidesCards();
    void externalOpenAndTempFolders();
    void dragAndDropOpens();
    void sidebarDragAcrossSections();
    void folderDropsOntoCollection();


    
    void videoCardDurationLining();
    void settingsTabsAndFileAssociation();
    void fileAssociationDefaultSettingsDestination();
    void captureDefaultAppsUrl(const QUrl &url);
    void comboBoxPopupReadable();

    void videoPlaybackAndOverlay();
    void volumeBoost();
    void volumeBoostPlayback();
    void integratedWindow();
    void cleanupTestCase();

private:
    std::unique_ptr<QQuickItem> create(const QString &name);
    QTemporaryDir m_directory{QDir::currentPath() + QStringLiteral("/ui-test-XXXXXX")};
    QQmlEngine m_engine;
    QString m_video;
    QString m_otherVideo;
    QUrl m_defaultAppsUrl;
};

void UiTest::initTestCase()
{
    QVERIFY(m_directory.isValid());
    // The real-folder timeline probe runs against an existing data directory
    // (index and thumbnail cache), like the app the user is running.
    const QByteArray probeData = qgetenv("GLANCE_PROBE_DATA");
    qputenv("PICVIEWER_DATA_DIR", probeData.isEmpty() ? m_directory.path().toUtf8() : probeData);
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_directory.path());
    QCoreApplication::setOrganizationName(QStringLiteral("PicViewerUiTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PicViewerUiTest"));
    pv::AppSettings::instance()->setVideoEndAction(QStringLiteral("loop"));
    m_video = m_directory.filePath(QStringLiteral("a.avi"));
    m_otherVideo = m_directory.filePath(QStringLiteral("b.avi"));
    QVERIFY(writeVideo(m_video));
    QVERIFY(QFile::copy(m_video, m_otherVideo));
    // Components built by create() decode their pictures with the same provider
    // the app registers (HEIC/HEIF and RAW go through the Windows codecs).
    m_engine.addImageProvider(QStringLiteral("system"), new pv::SystemImageProvider);
}

std::unique_ptr<QQuickItem> UiTest::create(const QString &name)
{
    QQmlComponent component(&m_engine,
        QUrl(QStringLiteral("qrc:/qt/qml/PicViewer/qml/components/%1.qml").arg(name)));
    auto *item = qobject_cast<QQuickItem *>(component.create());
    if (!item)
        qWarning() << component.errors();
    return std::unique_ptr<QQuickItem>(item);
}

void UiTest::singleClickAndSelection()
{
    pv::MediaModel model;
    model.appendItems({media(m_video, pv::Kind::Video), media(m_otherVideo, pv::Kind::Video)});
    model.finishScan();
    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    QSignalSpy opened(grid.get(), SIGNAL(itemActivated(int)));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(waitForTiles(grid.get()));
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(80, 80));
    QTRY_COMPARE(opened.count(), 1);
    QCOMPARE(model.selectedCount(), 0);

    auto toggles = visualItems(grid.get(), QStringLiteral("selectionToggle"));
    QCOMPARE(toggles.size(), 2);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     toggles.at(0)->mapToScene(QPointF(17, 17)).toPoint());
    QCOMPARE(opened.count(), 1);
    QCOMPARE(model.selectedCount(), 1);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     toggles.at(1)->mapToScene(QPointF(17, 17)).toPoint());
    QCOMPARE(model.selectedCount(), 2);
    // Esc does not leave selection mode; only an explicit exit does.
    grid->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Escape);
    QCOMPARE(model.selectedCount(), 2);
    QVERIFY(grid->property("selectionMode").toBool());
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(600, 500));
    QCOMPARE(model.selectedCount(), 0);
    QVERIFY(!grid->property("selectionMode").toBool());

    // Selection mode: a plain click toggles instead of opening, and clicking
    // empty space clears the selection and leaves selection mode.
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     toggles.at(0)->mapToScene(QPointF(17, 17)).toPoint());
    QCOMPARE(model.selectedCount(), 1);
    const QPoint secondTile = toggles.at(1)->mapToScene(QPointF(-60, 60)).toPoint();
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, secondTile);
    QCOMPARE(opened.count(), 1);
    QCOMPARE(model.selectedCount(), 2);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(600, 500));
    QCOMPARE(model.selectedCount(), 0);
    QVERIFY(!grid->property("selectionMode").toBool());
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, secondTile);
    QTRY_COMPARE(opened.count(), 2);
}

void UiTest::timelineRealFolderProbe()
{
    // Opt-in check against a real, huge folder (GLANCE_PROBE_FOLDER): clicks the
    // timeline all along its length and reports, for every click, how far the
    // blue position marker ended up from the pointer, whether the rows on screen
    // were laid out, and how many of their thumbnails became ready.
    const QString folder = qEnvironmentVariable("GLANCE_PROBE_FOLDER");
    if (folder.isEmpty())
        QSKIP("GLANCE_PROBE_FOLDER not set");
    const bool ascending = qEnvironmentVariable("GLANCE_PROBE_ASCENDING") != QLatin1String("0");

    pv::Browser browser;
    pv::MediaModel *model = browser.model();
    model->setGroupMode(QStringLiteral("date"));
    model->setGroupByDate(true);
    browser.applySort(QStringLiteral("modified"), ascending);
    QElapsedTimer scan;
    scan.start();
    browser.openFolderPath(folder, true);
    QTRY_VERIFY_WITH_TIMEOUT(model->count() > 0, 600000);
    QTRY_VERIFY_WITH_TIMEOUT(!browser.busy(), 1200000);
    qInfo() << "scanned" << model->count() << "items in" << scan.elapsed() << "ms";

    QQuickWindow window;
    window.resize(1600, 1000);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(1600, 1000));
    grid->setProperty("rowHeight", 320);
    grid->setProperty("topInset", 56);
    grid->setProperty("model", QVariant::fromValue(model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    auto *indicator = grid->findChild<QQuickItem *>(QStringLiteral("timelinePositionIndicator"));
    auto *list = grid->findChild<QQuickItem *>(QStringLiteral("groupedList"));
    auto *layout = grid->findChild<pv::JustifiedLayout *>();
    QVERIFY(timeline && indicator && list && layout);
    QTRY_VERIFY_WITH_TIMEOUT(timeline->isVisible(), 10000);
    const qreal usable = timeline->property("usable").toReal();

    // Rows covering the viewport: how many are still placeholders, and how many
    // of their tiles already have a thumbnail.
    struct Screen
    {
        int rows = 0;
        int placeholders = 0;
        int tiles = 0;
        int ready = 0;
        QString label;
    };
    const auto screen = [&]() {
        Screen s;
        // The rows the list really shows, not where the layout thinks it is.
        const qreal contentY = list->property("contentY").toReal();
        int first = -1;
        int last = -1;
        QMetaObject::invokeMethod(list, "indexAt", Q_RETURN_ARG(int, first), Q_ARG(qreal, 10),
                                  Q_ARG(qreal, contentY + 58));
        QMetaObject::invokeMethod(list, "indexAt", Q_RETURN_ARG(int, last), Q_ARG(qreal, 10),
                                  Q_ARG(qreal, contentY + list->height() - 2));
        if (first < 0)
            return s;
        if (last < 0)
            last = layout->rowCount() - 1;
        for (int r = first; r <= last; ++r) {
            const QVariantMap row = layout->row(r);
            ++s.rows;
            if (row.value(QStringLiteral("header")).toBool())
                continue;
            if (row.value(QStringLiteral("placeholder")).toBool()) {
                ++s.placeholders;
                continue;
            }
            const int start = row.value(QStringLiteral("start")).toInt();
            const int count = row.value(QStringLiteral("count")).toInt();
            const QVariantList ws = row.value(QStringLiteral("ws")).toList();
            const QVariantList aspects = row.value(QStringLiteral("aspects")).toList();
            const int tileHeight = row.value(QStringLiteral("tileHeight")).toInt();
            for (int i = 0; i < count; ++i) {
                ++s.tiles;
                // The same size the cell asks for, so this adds no extra work.
                QVariant size;
                QMetaObject::invokeMethod(grid.get(), "thumbSizeFor", Q_RETURN_ARG(QVariant, size),
                                          Q_ARG(QVariant, ws.value(i)), Q_ARG(QVariant, tileHeight),
                                          Q_ARG(QVariant, aspects.value(i)));
                if (!model->thumbUrlAt(start + i, size.toInt()).isEmpty())
                    ++s.ready;
            }
        }
        s.label = grid->property("currentGroupLabel").toString();
        return s;
    };

    int worstMarker = 0;
    int wrongDate = 0;
    int clicksWithBlankScreen = 0;
    const QList<qreal> fractions = {0.05, 0.15, 0.3, 0.45, 0.6, 0.75, 0.9, 0.97, 0.5, 0.2};
    for (const qreal f : fractions) {
        const qreal y = 8 + f * usable;
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                          timeline->mapToScene(QPointF(timeline->width() / 2, y)).toPoint());
        QVariant day;
        QMetaObject::invokeMethod(timeline, "dayAtY", Q_RETURN_ARG(QVariant, day), Q_ARG(QVariant, y));
        QString log = QStringLiteral("click f=%1 y=%2 day=%3 |")
                          .arg(f).arg(y, 0, 'f', 0).arg(day.toInt());
        int markerOff = 0;
        Screen last;
        int waited = 0;
        for (const int at : {300, 1500, 5000}) {
            QTest::qWait(at - waited);
            waited = at;
            last = screen();
            markerOff = qRound(qAbs(indicator->y() + indicator->height() / 2 - y));
            log += QStringLiteral(" t=%1ms marker=%2px rows=%3 ph=%4 thumbs=%5/%6 [%7]")
                       .arg(at).arg(markerOff).arg(last.rows).arg(last.placeholders)
                       .arg(last.ready).arg(last.tiles).arg(last.label);
        }
        qInfo().noquote() << log;
        worstMarker = qMax(worstMarker, markerOff);
        QVariant group;
        QMetaObject::invokeMethod(timeline, "groupAtDay", Q_RETURN_ARG(QVariant, group),
                                  Q_ARG(QVariant, day));
        const QString expected = grid->property("groups").toList().value(group.toInt())
                                     .toMap().value(QStringLiteral("label")).toString();
        // At the very end of the list the last dates cannot reach the top.
        if (expected != last.label && !list->property("atYEnd").toBool()) {
            ++wrongDate;
            qInfo().noquote() << "  expected" << expected << "shown" << last.label;
        }
        if (last.tiles == 0 || last.placeholders > 0 || last.ready * 2 < last.tiles)
            ++clicksWithBlankScreen;
    }
    qInfo() << "worst marker offset" << worstMarker << "px, clicks with blank screen"
            << clicksWithBlankScreen << "wrong date" << wrongDate;

    // Long drags along the strip pass through dozens of dates; the tiles where
    // they stop must not wait behind every picture passed on the way.
    int slowDrags = 0;
    int worstDragMarker = 0;
    const QList<QPair<qreal, qreal>> drags = {{0.32, 0.83}, {0.95, 0.38}, {0.08, 0.66}};
    for (const auto &range : drags) {
        const qreal dragFrom = 8 + range.first * usable;
        const qreal dragTo = 8 + range.second * usable;
        const QPoint pressAt =
            timeline->mapToScene(QPointF(timeline->width() / 2, dragFrom)).toPoint();
        QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, pressAt);
        for (int step = 1; step <= 60; ++step) {
            const QPoint point = timeline->mapToScene(
                QPointF(timeline->width() / 2, dragFrom + (dragTo - dragFrom) * step / 60.0))
                                     .toPoint();
            QMouseEvent move(QEvent::MouseMove, QPointF(point), QPointF(point),
                             QPointF(window.mapToGlobal(point)), Qt::NoButton, Qt::LeftButton,
                             Qt::NoModifier);
            QCoreApplication::sendEvent(&window, &move);
            // Paced like a real hand drag.
            QTest::qWait(60);
        }
        const QPoint releaseAt =
            timeline->mapToScene(QPointF(timeline->width() / 2, dragTo)).toPoint();
        QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, releaseAt);
        QString dragLog = QStringLiteral("drag %1->%2").arg(range.first).arg(range.second);
        Screen afterDrag;
        int dragWaited = 0;
        for (const int at : {1500, 5000, 10000}) {
            QTest::qWait(at - dragWaited);
            dragWaited = at;
            afterDrag = screen();
            dragLog += QStringLiteral(" t=%1ms marker=%2px ph=%3 thumbs=%4/%5")
                           .arg(at)
                           .arg(qRound(qAbs(indicator->y() + indicator->height() / 2 - dragTo)))
                           .arg(afterDrag.placeholders).arg(afterDrag.ready).arg(afterDrag.tiles);
            if (at == 5000 && (afterDrag.tiles == 0 || afterDrag.ready * 2 < afterDrag.tiles))
                ++slowDrags;
        }
        qInfo().noquote() << dragLog;
        worstDragMarker = qMax(worstDragMarker,
                               qRound(qAbs(indicator->y() + indicator->height() / 2 - dragTo)));
    }
    QCOMPARE(slowDrags, 0);
    QVERIFY(worstDragMarker <= 6);
    QCOMPARE(wrongDate, 0);
    QVERIFY2(worstMarker <= 6, qPrintable(QStringLiteral("marker %1px off").arg(worstMarker)));
    QCOMPARE(clicksWithBlankScreen, 0);

    // Zoomed in, a flick leaves the strip gliding; on a folder this size every
    // frame of the glide still has to be cheap, or it stutters.
    auto *area = grid->findChild<QQuickItem *>(QStringLiteral("timelineDragArea"));
    QVERIFY(area);
    const QPointF middle = timeline->mapToScene(QPointF(timeline->width() / 2, 8 + usable / 2));
    for (int i = 0; i < 4; ++i) {
        QWheelEvent event(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(&window, &event);
    }
    QTRY_VERIFY(timeline->property("zoomed").toBool());
    const qreal flickFrom = 8 + usable * 0.8;
    const qreal flickTo = flickFrom - usable * 0.3;
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier,
                      timeline->mapToScene(QPointF(timeline->width() / 2, flickFrom)).toPoint());
    for (int step = 1; step <= 6; ++step) {
        const QPoint point = timeline->mapToScene(
            QPointF(timeline->width() / 2, flickFrom + (flickTo - flickFrom) * step / 6.0))
                                 .toPoint();
        QMouseEvent move(QEvent::MouseMove, QPointF(point), QPointF(point),
                         QPointF(window.mapToGlobal(point)), Qt::NoButton, Qt::LeftButton,
                         Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &move);
        QTest::qWait(8);
    }
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier,
                        timeline->mapToScene(QPointF(timeline->width() / 2, flickTo)).toPoint());
    const bool coasted = area->property("coasting").toBool();
    const qreal pxPerU = timeline->property("pxPerU").toReal();
    const qreal releasedAt = timeline->property("viewFrom").toReal();
    QElapsedTimer coastTimer;
    coastTimer.start();
    QList<QPair<qint64, qreal>> trace;
    while (area->property("coasting").toBool() && coastTimer.elapsed() < 8000) {
        trace.append({coastTimer.elapsed(), timeline->property("viewFrom").toReal() * pxPerU});
        QTest::qWait(5);
    }
    const qint64 coastMs = coastTimer.elapsed();
    qint64 maxGap = 0;
    int moves = 0;
    for (int i = 1; i < trace.size(); ++i) {
        maxGap = qMax(maxGap, trace.at(i).first - trace.at(i - 1).first);
        if (qAbs(trace.at(i).second - trace.at(i - 1).second) > 0.5)
            ++moves;
    }
    const qreal glided = (timeline->property("viewFrom").toReal() - releasedAt) * pxPerU;
    qInfo() << "zoomed flick coasted" << coasted << "for" << coastMs << "ms," << qRound(glided)
            << "px;" << moves << "moves, largest gap" << maxGap << "ms";
    QVERIFY(coasted);
    QVERIFY2(glided > 50, qPrintable(QStringLiteral("glided %1 px").arg(glided)));
    QVERIFY2(moves >= 10, qPrintable(QStringLiteral("only %1 moves").arg(moves)));
    QVERIFY2(maxGap <= 60, qPrintable(QStringLiteral("froze for %1 ms").arg(maxGap)));
    window.close();
    QCoreApplication::processEvents();
}

void UiTest::groupByTypePutsImagesFirst()
{
    MediaItemListHelper items;
    pv::MediaItem video =
        media(m_directory.filePath(QStringLiteral("type-group.mkv")), pv::Kind::Video);
    video.created = QDateTime(QDate::currentDate(), QTime(12, 0));
    pv::MediaItem image =
        media(m_directory.filePath(QStringLiteral("type-group.png")), pv::Kind::Image);
    image.created = QDateTime(QDate::currentDate().addDays(-5), QTime(12, 0));
    items.append(video);
    items.append(image);

    pv::MediaModel model;
    model.appendItems(items);
    model.finishScan();
    model.setGroupMode(QStringLiteral("type"));

    // Pictures come first even though the video is newer.
    const QVariantList groups = model.groupLayout();
    QCOMPARE(groups.size(), 2);
    QCOMPARE(groups.value(0).toMap().value(QStringLiteral("label")).toString(),
             QStringLiteral("图片"));
    QCOMPARE(groups.value(0).toMap().value(QStringLiteral("count")).toInt(), 1);
    QCOMPARE(groups.value(1).toMap().value(QStringLiteral("label")).toString(),
             QStringLiteral("视频"));
    QCOMPARE(model.groupLabelAt(0), QStringLiteral("图片"));
    QCOMPARE(model.groupLabelAt(1), QStringLiteral("视频"));
}

void UiTest::groupedGridAndTimeline()
{
    const QDate today = QDate::currentDate();
    MediaItemListHelper items;
    for (int day = 0; day < 6; ++day) {
        for (int i = 0; i < 10; ++i) {
            pv::MediaItem item = media(m_directory.filePath(QStringLiteral("g%1_%2.png").arg(day).arg(i)),
                                       pv::Kind::Image);
            item.created = QDateTime(today.addDays(-day * 3), QTime(12, i));
            item.size = (i * 7919) % 101;
            items.append(item);
        }
    }
    pv::MediaModel model;
    model.setSortKey(QStringLiteral("size"));
    model.setSortAscending(false);
    model.setGroupByDate(false);
    model.appendItems(items);
    model.finishScan();
    model.setGroupByDate(true);

    // Real grouping: newest day first, size order inside each day.
    const QVariantList groups = model.groupLayout();
    QCOMPARE(groups.size(), 6);
    QDate previousDay = today.addDays(1);
    for (const QVariant &value : groups) {
        const QVariantMap group = value.toMap();
        QCOMPARE(group.value(QStringLiteral("count")).toInt(), 10);
        const int start = group.value(QStringLiteral("start")).toInt();
        qint64 previousSize = std::numeric_limits<qint64>::max();
        for (int row = start; row < start + 10; ++row) {
            const QVariantMap entry = model.entryAt(row);
            const QDate day = entry.value(QStringLiteral("created")).toDateTime().date();
            QVERIFY(day < previousDay || row > start);
            QCOMPARE(day, model.entryAt(start).value(QStringLiteral("created")).toDateTime().date());
            const qint64 size = entry.value(QStringLiteral("fileSize")).toLongLong();
            QVERIFY(size <= previousSize);
            previousSize = size;
        }
        previousDay = model.entryAt(start).value(QStringLiteral("created")).toDateTime().date();
    }

    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    QSignalSpy opened(grid.get(), SIGNAL(itemActivated(int)));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    auto *list = grid->findChild<QQuickItem *>(QStringLiteral("groupedList"));
    QVERIFY(timeline && list);
    QTRY_VERIFY(timeline->isVisible());
    QVERIFY(list->isVisible());
    QTRY_VERIFY(list->property("contentHeight").toReal() > 2000);

    // Six days spread over a fortnight: at this zoom the axis is fine enough to
    // label single days, so the newest date is the first mark.
    const auto labels = visualItems(timeline, QStringLiteral("timelineLabel"));
    QVERIFY(!labels.isEmpty());
    QVERIFY(labels.first()->isVisible());
    const QString firstText = labels.first()->property("text").toString();
    QVERIFY2(firstText.endsWith(QStringLiteral("%1日").arg(today.day()))
                 || firstText == QStringLiteral("%1月").arg(today.month())
                 || firstText == QString::number(today.year()),
             qPrintable(firstText));

    // Dragging the timeline to the bottom jumps to the oldest dates.
    const QPointF top = timeline->mapToScene(QPointF(timeline->width() / 2, 4));
    const QPointF bottom = timeline->mapToScene(QPointF(timeline->width() / 2, timeline->height() - 4));
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, top.toPoint());
    QTest::mouseMove(&window, bottom.toPoint());
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, bottom.toPoint());
    QTRY_VERIFY(list->property("contentY").toReal() - list->property("originY").toReal() > 1500);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, top.toPoint());
    // Back at the top: the first date header may be scrolled away (the sticky
    // header shows the same date), so allow one header height here.
    QTRY_VERIFY(list->property("contentY").toReal() < 60);

    // The first tile sits under the first date header and opens row 0. The rows
    // around the top were only laid out for real by the jump, so wait for them.
    QVERIFY(waitForTiles(grid.get()));
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(60, 52 + 60));
    QTRY_COMPARE(opened.count(), 1);
    QCOMPARE(opened.at(0).at(0).toInt(), 0);
}

void UiTest::timelineYearsAndJumpAccuracy()
{
    // A big folder whose pictures are mostly recent: the timeline has to be
    // scaled by date, not by pixels or item counts. Scaling by item count
    // squeezed 2023-2025 into a few pixels at the top (only one year label was
    // left after the collision filter) and clicking jumped to whatever date the
    // estimated row heights happened to produce.
    pv::MediaModel model;
    MediaItemListHelper items;
    for (int year = 2023; year <= 2026; ++year) {
        const QDate first(year, 1, 1);
        const QDate last(year, 12, 31);
        // The newest year holds most of the pictures here, like a real folder.
        const int perDay = year == 2026 ? 24 : 2;
        for (QDate day = first; day <= last; day = day.addDays(1)) {
            for (int i = 0; i < perDay; ++i) {
                pv::MediaItem item = media(m_directory.filePath(
                                               QStringLiteral("tl_%1_%2.png")
                                                   .arg(day.toString(QStringLiteral("yyyyMMdd")))
                                                   .arg(i)),
                                           pv::Kind::Image);
                item.created = QDateTime(day, QTime(12, i % 60));
                items.append(item);
            }
        }
    }
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    auto *indicator = grid->findChild<QQuickItem *>(QStringLiteral("timelinePositionIndicator"));
    QVERIFY(timeline);
    QVERIFY(indicator);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 300);

    // Every year has to show up as a label, even though 2026 has ~10x the
    // pictures of any other year.
    QVariantList marks;
    QTRY_VERIFY_WITH_TIMEOUT(!(marks = timeline->property("marks").toList()).isEmpty(), 5000);
    QMap<QString, qreal> yearY;
    for (const QVariant &value : marks) {
        const QVariantMap mark = value.toMap();
        if (mark.value(QStringLiteral("isYear")).toBool())
            yearY.insert(mark.value(QStringLiteral("text")).toString(),
                         mark.value(QStringLiteral("y")).toReal());
    }
    for (const QString &year : {QStringLiteral("2023"), QStringLiteral("2024"),
                                QStringLiteral("2025"), QStringLiteral("2026")}) {
        QVERIFY2(yearY.contains(year), qPrintable(year + QStringLiteral(" has no label")));
    }
    // Dates, not content: three years apart means about a quarter of the height
    // each, and the newest year cannot sit at the very top.
    QVERIFY(qAbs(yearY.value(QStringLiteral("2026")) - yearY.value(QStringLiteral("2023")))
            > usable * 0.6);

    // The scale and the hit test have to be exact inverses of each other, so the
    // marker lands on the date the pointer points at. A pixel based scale did not
    // round-trip: it drifted by hundreds of days as rows were laid out.
    const auto dayAt = [timeline](qreal y) {
        QVariant day;
        QMetaObject::invokeMethod(timeline, "dayAtY", Q_RETURN_ARG(QVariant, day),
                                  Q_ARG(QVariant, y));
        return day.toInt();
    };
    const auto yForDay = [timeline](int day) {
        QVariant y;
        QMetaObject::invokeMethod(timeline, "yForDay", Q_RETURN_ARG(QVariant, y),
                                  Q_ARG(QVariant, day));
        return y.toReal();
    };
    for (const qreal y : {qreal(20), usable * 0.25, usable * 0.5, usable * 0.75, usable}) {
        const int day = dayAt(y);
        QVERIFY(day > 0);
        QVERIFY2(qAbs(yForDay(day) - y) < 2,
                 qPrintable(QStringLiteral("y=%1 day=%2 back=%3")
                                .arg(y).arg(day).arg(yForDay(day))));
    }

    // The model sorts newest first here, so the bottom of the timeline is the
    // oldest year and the top the newest one.
    const auto clickAt = [&](qreal y) {
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                          timeline->mapToScene(QPointF(timeline->width() / 2, y)).toPoint());
    };
    clickAt(usable * 0.75);
    QTRY_VERIFY_WITH_TIMEOUT(indicator->y() > usable * 0.5, 5000);
    // The marker has to sit where the pointer is: the blue bar and the white
    // hover bar are drawn from the same date, so they must not drift apart.
    auto *hover = grid->findChild<QQuickItem *>(QStringLiteral("timelineHoverMarker"));
    QVERIFY(hover);
    QTRY_VERIFY_WITH_TIMEOUT(qAbs(indicator->y() - hover->y()) < 20, 5000);

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::timelineCompressesGapsAndZooms()
{
    // A folder whose pictures stop for well over a year: the empty stretch must
    // not push everything else into a corner, and the wheel has to be able to
    // spread an interesting range over the whole strip.
    pv::MediaModel model;
    MediaItemListHelper items;
    const auto addDay = [&](const QDate &day, int count) {
        for (int i = 0; i < count; ++i) {
            pv::MediaItem item = media(m_directory.filePath(
                                           QStringLiteral("tc_%1_%2.png")
                                               .arg(day.toString(QStringLiteral("yyyyMMdd")))
                                               .arg(i)),
                                       pv::Kind::Image);
            item.created = QDateTime(day, QTime(12, i % 60));
            items.append(item);
        }
    };
    // Old cluster: 20 days in early 2023.
    for (int i = 0; i < 20; ++i)
        addDay(QDate(2023, 1, 1).addDays(i), 1);
    // Nearly two empty years, then a dense summer/autumn.
    for (int i = 0; i < 100; ++i)
        addDay(QDate(2026, 6, 1).addDays(i), 4);
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 300);

    const auto markY = [timeline](const QString &text) {
        const QVariantList marks = timeline->property("marks").toList();
        for (const QVariant &value : marks) {
            const QVariantMap mark = value.toMap();
            if (mark.value(QStringLiteral("text")).toString().startsWith(text))
                return mark.value(QStringLiteral("y")).toReal();
        }
        return -1.0;
    };
    QTRY_VERIFY_WITH_TIMEOUT(markY(QStringLiteral("2026")) > 0, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(markY(QStringLiteral("2023")) > 0, 5000);
    // The two clusters are two years apart. Scaled purely by date, that empty
    // stretch would take ~88% of the strip; capping it must bring it well down,
    // while still leaving the empty part visible.
    const QVariantList ticks = timeline->property("ticks").toList();
    QVERIFY(ticks.size() > 100);
    qreal gapShare = 0;
    for (int i = 1; i < ticks.size(); ++i) {
        const QVariantMap previous = ticks.at(i - 1).toMap();
        const QVariantMap current = ticks.at(i).toMap();
        if (qAbs(previous.value(QStringLiteral("day")).toInt()
                 - current.value(QStringLiteral("day")).toInt()) > 300) {
            gapShare = (current.value(QStringLiteral("y")).toReal()
                        - previous.value(QStringLiteral("y")).toReal()) / usable;
            break;
        }
    }
    QVERIFY2(gapShare > 0 && gapShare < 0.02,
             qPrintable(QStringLiteral("empty stretch takes %1 of the strip").arg(gapShare)));

    // The wheel zooms into the range under the pointer; here that is the 2026
    // cluster, which then fills the strip and shows its own month marks.
    const QPointF point = timeline->mapToScene(
        QPointF(timeline->width() / 2, markY(QStringLiteral("2026")) + 40));
    const auto wheel = [&](int angle) {
        QWheelEvent event(point, QPointF(window.mapToGlobal(point.toPoint())), QPoint(),
                          QPoint(0, angle), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(&window, &event);
    };
    wheel(120);
    wheel(120);
    wheel(120);
    QTRY_VERIFY(timeline->property("zoomed").toBool());
    const int fromDay = timeline->property("fromDay").toInt();
    const int toDay = timeline->property("toDay").toInt();
    QVERIFY(toDay > fromDay);
    // Zoomed to a couple of months around the pointer, not the whole folder.
    QVERIFY(toDay - fromDay < 400);
    auto *hint = grid->findChild<QQuickItem *>(QStringLiteral("timelineZoomHint"));
    QVERIFY(hint);
    QTRY_VERIFY(hint->isVisible());

    // Dragging the zoomed strip slides the visible range instead of jumping.
    const int beforeFrom = timeline->property("fromDay").toInt();
    const QPointF dragStart = timeline->mapToScene(
        QPointF(timeline->width() / 2, timeline->height() * 0.6));
    // Dragging up slides the window towards older dates; the zoomed window sits
    // at the newest end, so dragging the other way is (correctly) clamped.
    const QPointF dragEnd = dragStart - QPointF(0, 60);
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, dragStart.toPoint());
    for (int step = 1; step <= 6; ++step) {
        const QPoint point =
            (dragStart + (dragEnd - dragStart) * (step / 6.0)).toPoint();
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                              QPointF(window.mapToGlobal(point)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &moveEvent);
    }
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, dragEnd.toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(timeline->property("fromDay").toInt() < beforeFrom, 5000);
    QVERIFY(timeline->property("zoomed").toBool());

    // A double click on the strip restores the whole folder.
    QTest::mouseDClick(&window, Qt::LeftButton, Qt::NoModifier, point.toPoint());
    QTRY_VERIFY(!timeline->property("zoomed").toBool());
    QVERIFY(!hint->isVisible());

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::timelineFlickCoasts()
{
    // Zoomed in with the wheel, the timeline is a long strip; dragging it moves
    // the strip itself (labels included) and a quick flick leaves it gliding
    // with the filmstrip's inertia, so a far range can be reached fast.
    pv::MediaModel model;
    MediaItemListHelper items;
    for (int i = 0; i < 120; ++i) {
        const QDate day = QDate(2025, 1, 1).addDays(i * 3);
        for (int k = 0; k < 3; ++k) {
            pv::MediaItem item = media(
                m_directory.filePath(QStringLiteral("fl_%1_%2.png")
                                         .arg(day.toString(QStringLiteral("yyyyMMdd")))
                                         .arg(k)),
                pv::Kind::Image);
            item.created = QDateTime(day, QTime(12, k));
            items.append(item);
        }
    }
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 1000);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 1000));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    auto *area = grid->findChild<QQuickItem *>(QStringLiteral("timelineDragArea"));
    QVERIFY(timeline);
    QVERIFY(area);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 600);

    const auto coasting = [area]() { return area->property("coasting").toBool(); };
    const auto viewFrom = [timeline]() { return timeline->property("viewFrom").toReal(); };
    const auto pxPerU = [timeline]() { return timeline->property("pxPerU").toReal(); };
    // waitMs is the time between two moves, which is what the strip reads as the
    // flick speed.
    const auto dragAlong = [&](qreal from, qreal to, int steps, int waitMs) {
        QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier,
                          timeline->mapToScene(QPointF(timeline->width() / 2, from)).toPoint());
        for (int step = 1; step <= steps; ++step) {
            const QPoint point =
                timeline->mapToScene(QPointF(timeline->width() / 2,
                                             from + (to - from) * step / steps)).toPoint();
            QMouseEvent move(QEvent::MouseMove, QPointF(point), QPointF(point),
                             QPointF(window.mapToGlobal(point)), Qt::NoButton, Qt::LeftButton,
                             Qt::NoModifier);
            QCoreApplication::sendEvent(&window, &move);
            QTest::qWait(waitMs);
        }
        QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier,
                            timeline->mapToScene(QPointF(timeline->width() / 2, to)).toPoint());
    };

    // Unzoomed, a drag scrubs the grid as before and never glides.
    dragAlong(8 + usable * 0.1, 8 + usable * 0.6, 6, 8);
    QVERIFY(!coasting());
    QCOMPARE(viewFrom(), 0.0);

    // Zoom in around the middle of the strip.
    const QPointF middle = timeline->mapToScene(QPointF(timeline->width() / 2, 8 + usable / 2));
    for (int i = 0; i < 3; ++i) {
        QWheelEvent event(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(&window, &event);
    }
    QTRY_VERIFY(timeline->property("zoomed").toBool());
    QVERIFY(pxPerU() > usable * 3);

    // The labels are drawn on the strip: a drag moves each of them by exactly
    // the distance dragged, like the frames of a film strip.
    const auto labelYs = [timeline]() {
        QList<qreal> ys;
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            for (QQuickItem *child : item->childItems()) {
                if (child->objectName() == QStringLiteral("timelineLabel")) {
                    if (child->isVisible())
                        ys.append(child->mapToScene(QPointF(0, 0)).y());
                } else {
                    walk(child);
                }
            }
        };
        walk(timeline);
        return ys;
    };

    // A slow drag that is held still before letting go moves the strip by the
    // dragged distance and stops right there.
    const qreal slowFrom = 8 + usable * 0.7;
    const qreal before = viewFrom();
    const QList<qreal> labelsBefore = labelYs();
    QVERIFY(!labelsBefore.isEmpty());
    dragAlong(slowFrom, slowFrom - 60, 20, 30);
    QTest::qWait(150);
    QVERIFY(!coasting());
    const qreal slid = (viewFrom() - before) * pxPerU();
    QVERIFY2(qAbs(slid - 60) < 2, qPrintable(QStringLiteral("slid %1 px").arg(slid)));
    const qreal settledSlow = viewFrom();
    QTest::qWait(400);
    QCOMPARE(viewFrom(), settledSlow);
    const QList<qreal> labelsAfter = labelYs();
    bool labelFollowed = false;
    for (const qreal y : labelsAfter) {
        for (const qreal old : labelsBefore) {
            if (qAbs(old - 60 - y) <= 1.0)
                labelFollowed = true;
        }
    }
    QVERIFY(labelFollowed);

    // A quick flick keeps the strip sliding after the button is up, slowing
    // down until it stops.
    const qreal flickFrom = 8 + usable * 0.8;
    dragAlong(flickFrom, flickFrom - 300, 6, 8);
    const qreal released = viewFrom();
    QVERIFY(coasting());
    QTest::qWait(120);
    const qreal gliding = viewFrom();
    QVERIFY2((gliding - released) * pxPerU() > 20,
             qPrintable(QStringLiteral("glided %1 px").arg((gliding - released) * pxPerU())));
    QTRY_VERIFY_WITH_TIMEOUT(!coasting(), 5000);
    const qreal settled = viewFrom();
    QVERIFY(settled > gliding);
    QVERIFY(settled <= 1 - timeline->property("viewSpan").toReal() + 1e-9);
    QTest::qWait(200);
    QCOMPARE(viewFrom(), settled);

    // Flicking back the other way, a press catches the gliding strip.
    const qreal backFrom = 8 + usable * 0.2;
    dragAlong(backFrom, backFrom + 300, 6, 8);
    QVERIFY(coasting());
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier,
                      timeline->mapToScene(QPointF(timeline->width() / 2, backFrom)).toPoint());
    QVERIFY(!coasting());
    const qreal caught = viewFrom();
    QTest::qWait(150);
    QCOMPARE(viewFrom(), caught);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier,
                        timeline->mapToScene(QPointF(timeline->width() / 2, backFrom)).toPoint());

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::timelineDayGranularity()
{
    // Zoomed in until the whole column fits inside one month, the timeline used
    // to go blank: months were the smallest unit, and their labels all sat above
    // the zoomed window. Days have to take over.
    pv::MediaModel model;
    MediaItemListHelper items;
    for (int i = 0; i < 120; ++i) {
        const QDate day = QDate(2026, 4, 1).addDays(i);
        pv::MediaItem item = media(m_directory.filePath(
                                       QStringLiteral("dg_%1.png")
                                           .arg(day.toString(QStringLiteral("yyyyMMdd")))),
                                   pv::Kind::Image);
        item.created = QDateTime(day, QTime(12, 0));
        items.append(item);
    }
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 1000);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 1000));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 600);

    const auto texts = [timeline]() {
        QStringList out;
        for (const QVariant &value : timeline->property("marks").toList())
            out.append(value.toMap().value(QStringLiteral("text")).toString());
        return out;
    };

    // The whole folder on screen: months, no days yet.
    QTRY_VERIFY_WITH_TIMEOUT(!texts().isEmpty(), 5000);
    QVERIFY2(texts().join(QLatin1Char(' ')).contains(QStringLiteral("4月")),
             qPrintable(texts().join(QStringLiteral(", "))));

    const QPointF middle = timeline->mapToScene(QPointF(timeline->width() / 2, 8 + usable / 2));
    for (int i = 0; i < 4; ++i) {
        QWheelEvent event(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(&window, &event);
    }
    QTRY_VERIFY(timeline->property("zoomed").toBool());
    const int fromDay = timeline->property("fromDay").toInt();
    const int toDay = timeline->property("toDay").toInt();
    QVERIFY(toDay - fromDay > 0);
    // The visibility check: a window that no longer spans a whole month.
    QVERIFY(toDay - fromDay < 31);

    int dayLabels = 0;
    for (const QString &text : texts()) {
        if (text.endsWith(QStringLiteral("日")))
            ++dayLabels;
    }
    QVERIFY2(dayLabels >= 2, qPrintable(texts().join(QStringLiteral(", "))));

    // And they really are drawn in the column, not just in the model.
    int drawn = 0;
    std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
        for (QQuickItem *child : item->childItems()) {
            if (child->objectName() == QStringLiteral("timelineLabel")) {
                if (child->isVisible())
                    ++drawn;
            } else {
                walk(child);
            }
        }
    };
    walk(timeline);
    QVERIFY2(drawn >= 2, qPrintable(QStringLiteral("%1 labels drawn").arg(drawn)));

    // Back to the whole strip: months again.
    QTest::mouseDClick(&window, Qt::LeftButton, Qt::NoModifier, middle.toPoint());
    QTRY_VERIFY(!timeline->property("zoomed").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(timeline->property("viewSpan").toReal() == 1, 5000);

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::timelineDayLabelsSkipEmptyDates()
{
    // Zoomed down to days, the axis named every calendar day - including the
    // ones between pictures, so a folder with pictures every third day still
    // collected "日" labels on the empty days. Days without pictures have no
    // group to jump to, so they must not be named either.
    pv::MediaModel model;
    MediaItemListHelper items;
    const qint64 firstJulian = QDate(2026, 1, 1).toJulianDay();
    for (int i = 0; i < 21; ++i) {
        const QDate day = QDate(2026, 1, 1).addDays(i * 3);
        pv::MediaItem item = media(m_directory.filePath(
                                       QStringLiteral("skip_%1.png").arg(i)),
                                   pv::Kind::Image);
        item.created = QDateTime(day, QTime(12, 0));
        items.append(item);
    }
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 500);

    const QPointF middle = timeline->mapToScene(QPointF(timeline->width() / 2, 8 + usable / 2));
    const qreal minSpan = timeline->property("minZoomSpan").toReal();
    QVERIFY2(minSpan > 0 && minSpan < 1, qPrintable(QString::number(minSpan)));

    // Every day label sits on a day with pictures, and there are enough of them
    // to show the axis did not empty out.
    const auto verifyDayLabels = [&](const QString &when) {
        const QList<qint64> days = timelineDayLabels(timeline);
        const QString texts = timelineLabelTexts(timeline).join(QStringLiteral(", "));
        QVERIFY2(timeline->property("labelLevel").toString() == QStringLiteral("day/1"),
                 qPrintable(when + QStringLiteral(": level ")
                            + timeline->property("labelLevel").toString()));
        for (qint64 day : days) {
            QVERIFY2((day - firstJulian) % 3 == 0,
                     qPrintable(when + QStringLiteral(": day %1 is empty, labels %2")
                                           .arg(day).arg(texts)));
        }
        QVERIFY2(days.size() >= 8,
                 qPrintable(when + QStringLiteral(": %1 labels %2 px apart: %3")
                                       .arg(days.size())
                                       .arg(timeline->property("labelSpacing").toReal())
                                       .arg(texts)));
    };

    for (int i = 0; i < 40 && timeline->property("viewSpan").toReal() > minSpan + 1e-6; ++i) {
        const qreal before = timeline->property("viewSpan").toReal();
        QWheelEvent event(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(&window, &event);
        QTRY_VERIFY_WITH_TIMEOUT(timeline->property("viewSpan").toReal() < before - 1e-6, 5000);
    }
    QTRY_COMPARE(timeline->property("labelLevel").toString(), QStringLiteral("day/1"));
    // The zoom stops while the picture days still stand alone on the column. It
    // used to keep going by calendar days, blowing up the three-day spacing
    // between pictures until only a handful of dates were left on the strip.
    verifyDayLabels(QStringLiteral("descending"));

    // Ascending runs the strip the other way; the empty days stay unlabelled.
    model.setSortAscending(true);
    QTRY_COMPARE(timeline->property("labelLevel").toString(), QStringLiteral("day/1"));
    verifyDayLabels(QStringLiteral("ascending"));

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::timelineSkipsMonthsWithoutPictures()
{
    // Month and year labels get the same treatment as the days: a folder with
    // pictures in January and March names those two months, not the empty
    // February between them, and the years without pictures stay unnamed.
    pv::MediaModel model;
    MediaItemListHelper items;
    const auto addDay = [&](const QDate &day) {
        pv::MediaItem item = media(m_directory.filePath(
                                       QStringLiteral("sparse_%1.png")
                                           .arg(day.toString(QStringLiteral("yyyyMMdd")))),
                                   pv::Kind::Image);
        item.created = QDateTime(day, QTime(12, 0));
        items.append(item);
    };
    for (int i = 0; i < 3; ++i) {
        addDay(QDate(2023, 1, 5).addDays(i));
        addDay(QDate(2023, 3, 9).addDays(i));
    }
    for (int i = 0; i < 40; ++i)
        addDay(QDate(2026, 6, 2).addDays(i));
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());

    const auto waitForLabels = [&]() {
        for (int i = 0; i < 100; ++i) {
            QTest::qWait(50);
            if (!timeline->property("marks").toList().isEmpty())
                break;
        }
    };
    const auto verifyNoEmptyPeriod = [&](const QString &when) {
        const QString joined = timelineLabelTexts(timeline).join(QLatin1Char(' '));
        QVERIFY2(!joined.contains(QStringLiteral("2月")),
                 qPrintable(when + QStringLiteral(": ") + joined));
        QVERIFY2(!joined.contains(QStringLiteral("2024")),
                 qPrintable(when + QStringLiteral(": ") + joined));
        QVERIFY2(!joined.contains(QStringLiteral("2025")),
                 qPrintable(when + QStringLiteral(": ") + joined));
    };

    waitForLabels();
    verifyNoEmptyPeriod(QStringLiteral("whole folder"));
    const QString wholeFolder = timelineLabelTexts(timeline).join(QLatin1Char(' '));
    QVERIFY2(wholeFolder.contains(QStringLiteral("3月")), qPrintable(wholeFolder));
    QVERIFY2(wholeFolder.contains(QStringLiteral("6月")), qPrintable(wholeFolder));

    // Zoomed in, the header must not name a year without pictures either.
    const qreal usable = timeline->property("usable").toReal();
    const qreal minSpan = timeline->property("minZoomSpan").toReal();
    QVERIFY(minSpan < 0.9);
    const QPointF middle = timeline->mapToScene(QPointF(timeline->width() / 2, 8 + usable / 2));
    for (int i = 0; i < 6 && timeline->property("viewSpan").toReal() > minSpan + 1e-6; ++i) {
        const qreal before = timeline->property("viewSpan").toReal();
        QWheelEvent event(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(&window, &event);
        QTRY_VERIFY_WITH_TIMEOUT(timeline->property("viewSpan").toReal() < before - 1e-6, 5000);
    }
    waitForLabels();
    verifyNoEmptyPeriod(QStringLiteral("zoomed"));

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::timelineWeightedPeriodsAndEqualDates()
{
    pv::MediaModel model;
    model.setSortKey(QStringLiteral("created"));
    MediaItemListHelper items;
    const QList<QDate> dates = {QDate(2024, 12, 25), QDate(2024, 12, 31),
                               QDate(2025, 1, 3), QDate(2025, 1, 18),
                               QDate(2025, 3, 4), QDate(2025, 3, 27)};
    for (int d = 0; d < dates.size(); ++d) {
        for (int i = 0; i < (d < 2 ? 40 : 2); ++i) {
            auto item = media(m_directory.filePath(QStringLiteral("weighted-%1-%2.png").arg(d).arg(i)),
                              pv::Kind::Image);
            item.created = QDateTime(dates[d], QTime(12, 0));
            items.append(item);
        }
    }
    model.setSortAscending(true);
    model.appendItems(items);
    model.finishScan();
    QQuickWindow window;
    window.resize(900, 180);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 180));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_COMPARE(timeline->property("ticks").toList().size(), dates.size());
    for (bool ascending : {true, false}) {
        model.setSortAscending(ascending);
        QTRY_COMPARE(timeline->property("ticks").toList().first().toMap().value("day").toInt(),
                     int((ascending ? dates.first() : dates.last()).toJulianDay()));
        QVERIFY(QMetaObject::invokeMethod(timeline, "resetZoom"));
        // Use a compact coarse view to test file-count weighting without the
        // date-detail blend, then restore room for a few readable date nodes.
        grid->setHeight(24);
        QTRY_COMPARE(timeline->property("dateLayoutBlend").toReal(), 0.0);
        auto ticks = timeline->property("ticks").toList();
        qreal previous = 0;
        for (int i = 0; i < ticks.size(); ++i) {
            const qreal u = ticks[i].toMap().value("u").toReal();
            if (i > 0) {
                const QDate prior = QDate::fromJulianDay(ticks[i - 1].toMap().value("day").toInt());
                const qreal expected = prior.year() == 2024 ? 40.0 / 88 : 2.0 / 88;
                QVERIFY(qAbs(u - previous - expected) < 1e-6);
            }
            previous = u;
        }
        grid->setHeight(180);
        const qreal usable = timeline->property("usable").toReal();
        for (int i = 0; i < 12; ++i)
            QVERIFY(QMetaObject::invokeMethod(timeline, "zoomAt",
                                             Q_ARG(QVariant, 8 + usable / 2), Q_ARG(QVariant, 0.6)));
        QTRY_COMPARE(timeline->property("dateLayoutBlend").toReal(), 1.0);
        QTRY_COMPARE(timeline->property("labelLevel").toString(), QStringLiteral("day/1"));
        ticks = timeline->property("ticks").toList();
        const qreal pxPerU = timeline->property("pxPerU").toReal();
        for (int i = 1; i < ticks.size(); ++i)
            QVERIFY(qAbs((ticks[i].toMap().value("u").toReal()
                          - ticks[i - 1].toMap().value("u").toReal()) * pxPerU - 60) < 1e-6);
        // Pan over the whole strip: every visible date has exactly one label,
        // even when the next date is in another month or year. Years, months
        // and days keep their own labels ("2025", "3月", "4日"), never merged.
        QSet<QString> boundaryLabels;
        const QRegularExpression format(QStringLiteral("^(\\d{4}|\\d{1,2}月|\\d{1,2}日)$"));
        for (qreal fraction : {0.0, 0.5, 1.0}) {
            timeline->setProperty("viewFrom", fraction * (1 - timeline->property("viewSpan").toReal()));
            const qreal offset = timeline->property("offset").toReal();
            const auto marks = timeline->property("marks").toList();
            for (const auto &mark : marks) {
                const QString text = mark.toMap().value("text").toString();
                QVERIFY2(format.match(text).hasMatch(), qPrintable(text));
                if (!text.endsWith(QStringLiteral("日")))
                    boundaryLabels.insert(text);
            }
            for (const auto &tick : ticks) {
                const auto map = tick.toMap();
                const qreal y = 8 + map.value("u").toReal() * pxPerU - offset;
                if (y < 8 || y > 8 + usable)
                    continue;
                int matches = 0;
                for (const auto &mark : marks) {
                    const auto label = mark.toMap();
                    if (label.value("text").toString().endsWith(QStringLiteral("日"))
                            && label.value("day").toInt() == map.value("day").toInt())
                        ++matches;
                }
                QCOMPARE(matches, 1);
                QVariant mappedDay;
                QVERIFY(QMetaObject::invokeMethod(timeline, "dayAtY", Q_RETURN_ARG(QVariant, mappedDay),
                                                  Q_ARG(QVariant, y)));
                QCOMPARE(mappedDay.toInt(), map.value("day").toInt());
            }
        }
        const QStringList expectedBoundaries = ascending
            ? QStringList{QStringLiteral("2025"), QStringLiteral("1月"), QStringLiteral("3月")}
            : QStringList{QStringLiteral("2024"), QStringLiteral("12月"), QStringLiteral("1月")};
        for (const QString &text : expectedBoundaries)
            QVERIFY2(boundaryLabels.contains(text),
                     qPrintable(text + QStringLiteral(": ")
                                + QStringList(boundaryLabels.values()).join(u',')));
    }
}

void UiTest::timelineCoarseLevelsKeepWeightedSpacing()
{
    // Many dates over two years: the whole folder is labelled by months or
    // years. As long as it is, period lengths follow the file counts; only
    // once the axis names single dates does the strip ease into equal steps.
    pv::MediaModel model;
    model.setSortKey(QStringLiteral("created"));
    MediaItemListHelper items;
    QList<QDate> dates;
    for (int d = 0; d < 160; ++d)
        dates.append(QDate(2023, 1, 2).addDays(d * 4));
    int total = 0;
    for (int d = 0; d < dates.size(); ++d) {
        const int count = d % 5 == 0 ? 9 : 1;
        for (int i = 0; i < count; ++i) {
            auto item = media(m_directory.filePath(QStringLiteral("coarse-%1-%2.png").arg(d).arg(i)),
                              pv::Kind::Image);
            item.created = QDateTime(dates[d], QTime(12, 0));
            items.append(item);
        }
        total += count;
    }
    model.setSortAscending(true);
    model.appendItems(items);
    model.finishScan();
    QQuickWindow window;
    window.resize(900, 300);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 300));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_COMPARE(timeline->property("ticks").toList().size(), dates.size());

    const qreal usable = timeline->property("usable").toReal();
    bool sawCoarse = false;
    bool sawBlend = false;
    for (int step = 0; step < 40; ++step) {
        const QString level = timeline->property("labelLevel").toString();
        const qreal blend = timeline->property("dateLayoutBlend").toReal();
        if (!level.startsWith(QStringLiteral("day"))) {
            sawCoarse = true;
            QVERIFY2(blend == 0.0, qPrintable(QStringLiteral("%1 blend %2").arg(level).arg(blend)));
            const auto ticks = timeline->property("ticks").toList();
            qreal acc = 0;
            for (int i = 0; i < ticks.size(); ++i) {
                QVERIFY(qAbs(ticks[i].toMap().value("u").toReal() - acc / total) < 1e-6);
                acc += i % 5 == 0 ? 9 : 1;
            }
        } else if (blend > 0 && blend < 1) {
            sawBlend = true;
        }
        QVERIFY(QMetaObject::invokeMethod(timeline, "zoomAt",
                                         Q_ARG(QVariant, 8 + usable / 2), Q_ARG(QVariant, 0.85)));
    }
    QVERIFY(sawCoarse);
    QVERIFY(sawBlend);
    QCOMPARE(timeline->property("dateLayoutBlend").toReal(), 1.0);
    QCOMPARE(timeline->property("labelLevel").toString(), QStringLiteral("day/1"));
}

void UiTest::timelineKeepsStripSaneWithLongGaps()
{
    // A handful of days spread over two years: the empty stretches are capped,
    // but capping against a total that was itself shrinking collapsed the whole
    // strip (a 467 day folder came out as 0.03 "days" long), which left every
    // label piled onto the top edge - most obvious after switching the sort
    // order to ascending.
    pv::MediaModel model;
    MediaItemListHelper items;
    const auto addDay = [&](const QDate &day) {
        pv::MediaItem item = media(m_directory.filePath(
                                       QStringLiteral("gap_%1.png")
                                           .arg(day.toString(QStringLiteral("yyyyMMdd")))),
                                   pv::Kind::Image);
        item.created = QDateTime(day, QTime(12, 0));
        items.append(item);
    };
    for (int i = 0; i < 5; ++i)
        addDay(QDate(2024, 1, 1).addDays(i));
    addDay(QDate(2024, 3, 10));
    for (int i = 0; i < 5; ++i)
        addDay(QDate(2025, 11, 20).addDays(i));
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 500);

    const auto check = [&](const QString &when) {
        QVariantList ticks;
        QTRY_VERIFY_WITH_TIMEOUT((ticks = timeline->property("ticks").toList()).size() == 11, 5000);
        // The strip has to keep a sane length: the long stretches are shortened,
        // not collapsed to nothing.
        const qreal stripDays = timeline->property("stripDays").toReal();
        QVERIFY2(stripDays == 11,
                 qPrintable(when + QStringLiteral(": strip %1").arg(stripDays)));
        qreal previous = -1;
        for (const QVariant &value : ticks) {
            const qreal u = value.toMap().value(QStringLiteral("u")).toReal();
            QVERIFY2(u >= previous - 1e-9, qPrintable(when + QStringLiteral(": u not rising")));
            previous = u;
        }
        QVERIFY2(ticks.last().toMap().value(QStringLiteral("u")).toReal() >= 0.9,
                 qPrintable(when + QStringLiteral(": strip ends at u=%1")
                                       .arg(ticks.last().toMap().value(QStringLiteral("u")).toReal())));
        // And the labels are spread over the column instead of all sitting on
        // the top edge.
        const QVariantList marks = timeline->property("marks").toList();
        QVERIFY2(marks.size() >= 5,
                 qPrintable(when + QStringLiteral(": %1 marks").arg(marks.size())));
        const qreal top = marks.first().toMap().value(QStringLiteral("y")).toReal();
        const qreal bottom = marks.last().toMap().value(QStringLiteral("y")).toReal();
        QVERIFY2(bottom - top > usable * 0.6,
                 qPrintable(when + QStringLiteral(": labels span %1 of %2")
                                       .arg(bottom - top).arg(usable)));
    };
    check(QStringLiteral("descending"));

    model.setSortAscending(true);
    check(QStringLiteral("ascending"));
}

void UiTest::timelineFollowsSortOrder()
{
    // Flipping the sort order re-orders the days. The timeline has to be rebuilt
    // over the whole folder again, not keep a stale strip that only covers part
    // of the years.
    pv::MediaModel model;
    MediaItemListHelper items;
    const QDate firstDay(2022, 3, 1);
    for (int i = 0; i < 900; ++i) {
        const QDate day = firstDay.addDays(i);
        pv::MediaItem item = media(m_directory.filePath(
                                       QStringLiteral("so_%1.png")
                                           .arg(day.toString(QStringLiteral("yyyyMMdd")))),
                                   pv::Kind::Image);
        item.created = QDateTime(day, QTime(12, 0));
        items.append(item);
    }
    model.setSortKey(QStringLiteral("created"));
    model.setSortAscending(false);
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 500);
    const int oldest = firstDay.toJulianDay();
    const int newest = firstDay.addDays(899).toJulianDay();

    const auto checkCoversWholeFolder = [&](const QString &when) {
        QVariantList ticks;
        QTRY_VERIFY_WITH_TIMEOUT(!(ticks = timeline->property("ticks").toList()).isEmpty(), 5000);
        QVERIFY2(ticks.size() == 900,
                 qPrintable(when + QStringLiteral(": %1 ticks").arg(ticks.size())));
        const int firstTick = ticks.first().toMap().value(QStringLiteral("day")).toInt();
        const int lastTick = ticks.last().toMap().value(QStringLiteral("day")).toInt();
        QVERIFY2(qMin(firstTick, lastTick) == oldest && qMax(firstTick, lastTick) == newest,
                 qPrintable(when + QStringLiteral(": %1..%2").arg(firstTick).arg(lastTick)));
        // Both ends of the date range are reachable on the column.
        QVariant top;
        QVariant bottom;
        QMetaObject::invokeMethod(timeline, "yForDay", Q_RETURN_ARG(QVariant, top),
                                  Q_ARG(QVariant, newest));
        QMetaObject::invokeMethod(timeline, "yForDay", Q_RETURN_ARG(QVariant, bottom),
                                  Q_ARG(QVariant, oldest));
        QVERIFY2(qMin(top.toReal(), bottom.toReal()) <= 9
                     && qMax(top.toReal(), bottom.toReal()) >= usable - 1,
                 qPrintable(when + QStringLiteral(": %1 .. %2 of %3")
                                       .arg(top.toReal()).arg(bottom.toReal()).arg(usable)));
    };
    checkCoversWholeFolder(QStringLiteral("descending"));

    model.setSortAscending(true);
    checkCoversWholeFolder(QStringLiteral("ascending"));

    model.setSortAscending(false);
    checkCoversWholeFolder(QStringLiteral("descending again"));

    // Zoomed in first: the flip must hand the whole folder back, not leave the
    // timeline inside the window it was showing.
    const QPointF middle = timeline->mapToScene(QPointF(timeline->width() / 2,
                                                        8 + usable / 2));
    for (int i = 0; i < 3; ++i) {
        QWheelEvent event(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(&window, &event);
    }
    QTRY_VERIFY(timeline->property("zoomed").toBool());
    model.setSortAscending(true);
    QTRY_VERIFY_WITH_TIMEOUT(!timeline->property("zoomed").toBool(), 5000);
    checkCoversWholeFolder(QStringLiteral("ascending after zoom"));

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::addedFolderStartsUnpinned()
{
    // "Add folder" only browses the folder: it lands in the sidebar list without
    // a pin, and pinning it is what makes it part of the saved list.
    const QString rootDir = m_directory.filePath(QStringLiteral("unpinned-add"));
    QDir().mkpath(rootDir);
    {
        QImage image(24, 18, QImage::Format_RGB32);
        image.fill(QColor(80, 40, 160));
        QVERIFY(image.save(rootDir + QStringLiteral("/one.png")));
    }
    pv::AppSettings *settings = pv::AppSettings::instance();
    // One saved folder, so the "empty list falls back to Pictures" path does not
    // get in the way.
    const QString savedDir = m_directory.filePath(QStringLiteral("unpinned-saved"));
    QDir().mkpath(savedDir);
    settings->saveRoots({ QVariantMap{ { QStringLiteral("path"), savedDir } } });
    settings->setRememberOpenedFolder(true);

    const auto rootPaths = [](pv::Browser &b) {
        QStringList out;
        for (const QVariant &entry : b.roots())
            out.append(QDir::cleanPath(entry.toMap().value(QStringLiteral("path")).toString()));
        return out;
    };

    pv::Browser browser;
    QCOMPARE(rootPaths(browser), QStringList{ QDir::cleanPath(savedDir) });
    // The folder dialog hands over a url, so that is how the folder arrives here.
    browser.browseFolder(QUrl::fromLocalFile(rootDir));
    QTRY_COMPARE(browser.model()->count(), 1);
    QVERIFY2(!rootPaths(browser).contains(QDir::cleanPath(rootDir)),
             "an added folder must not be pinned");
    QCOMPARE(browser.tempRoots().size(), 1);

    QVariantList rows = browser.folderRows();
    QCOMPARE(rows.size(), 2);
    const auto rowFor = [&rows](const QString &path) {
        for (const QVariant &entry : rows) {
            const QVariantMap map = entry.toMap();
            if (QDir::cleanPath(map.value(QStringLiteral("path")).toString())
                == QDir::cleanPath(path))
                return map;
        }
        return QVariantMap();
    };
    QCOMPARE(rowFor(rootDir).value(QStringLiteral("pinned")).toBool(), false);
    QCOMPARE(rowFor(savedDir).value(QStringLiteral("pinned")).toBool(), true);

    // The pin button turns it into a saved folder.
    browser.promoteTempRoot(rootDir);
    QVERIFY(rootPaths(browser).contains(QDir::cleanPath(rootDir)));
    QVERIFY(browser.tempRoots().isEmpty());
    rows = browser.folderRows();
    QCOMPARE(rowFor(rootDir).value(QStringLiteral("pinned")).toBool(), true);

    // Clean up: the folders must not survive into the next test.
    settings->saveRoots({});
    settings->setRememberOpenedFolder(false);
}

void UiTest::frostedPanelBlursWithinBounds()
{
    QQmlComponent component(&m_engine);
    component.setData(R"(
        import QtQuick
        import "qrc:/qt/qml/PicViewer/qml/components"
        Item {
            width: 480; height: 400
            Item {
                id: background
                anchors.fill: parent
                Rectangle { anchors.fill: parent; color: "#e08040" }
                Repeater {
                    model: 120
                    Rectangle {
                        x: index * 4; width: 2; height: 400; color: "#4080e0"
                    }
                }
            }
            Item {
                id: host
                objectName: "glassHost"
                x: 80; y: 60; width: 260; height: 240
                FrostedPanel {
                    objectName: "glass"
                    anchors.fill: parent
                    backdropSource: background
                    tint: "transparent"
                }
            }
        }
    )", QUrl());
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    std::unique_ptr<QQuickItem> scene(qobject_cast<QQuickItem *>(component.create()));
    QVERIFY(scene);
    QQuickWindow window;
    window.resize(480, 400);
    scene->setParentItem(window.contentItem());
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    const auto check = [&](int bottom) {
        QTest::qWait(250);
        const QImage image = window.grabWindow();
        QVERIFY(!image.isNull());
        const qreal scale = image.width() / 480.0;
        const auto pixel = [&](int x, int y) {
            return image.pixelColor(qRound(x * scale), qRound(y * scale));
        };
        // Fine stripes must be blurred at the top and bottom of the surface.
        for (int y : { 100, bottom - 30 }) {
            int low = 255, high = 0;
            for (int x = 120; x < 220; ++x) {
                const int red = pixel(x, y).red();
                low = qMin(low, red);
                high = qMax(high, red);
            }
            QVERIFY2(high - low < 35, qPrintable(QStringLiteral("blur contrast: %1").arg(high - low)));
            QVERIFY2(low > 70, "The backdrop must not be replaced by a solid shadow surface");
        }
        // The shifted dark shadow must not change the pixels below the border.
        for (int y : { bottom + 2, bottom + 6, bottom + 12 }) {
            for (int x = 120; x < 220; x += 4)
                QCOMPARE(pixel(x, y), pixel(x, 350));
        }
    };
    check(300);
    auto *host = scene->findChild<QQuickItem *>(QStringLiteral("glassHost"));
    auto *glass = scene->findChild<QQuickItem *>(QStringLiteral("glass"));
    QVERIFY(host && glass);
    host->setX(100);
    QTRY_COMPARE(glass->property("backdropRect").toRectF().x(), 100.0);
    check(300);
    host->setHeight(200);
    check(260);
    host->setHeight(260);
    check(320);
    window.close();
}

void UiTest::detailPaneSitsAboveStatusBar()
{
    // The pane is anchored to the window with a 12 px gap above the status bar,
    // with and without the viewer, maximized or not.
    const QString rootDir = m_directory.filePath(QStringLiteral("pane-folder"));
    QDir().mkpath(rootDir);
    {
        QImage image(60, 40, QImage::Format_RGB32);
        image.fill(QColor(30, 120, 60));
        QVERIFY(image.save(rootDir + QStringLiteral("/shot.png")));
    }
    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({ rootDir });
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    QVERIFY(grid);
    QTRY_COMPARE_WITH_TIMEOUT(grid->property("count").toInt(), 1, 15000);
    const QString path = rootDir + QStringLiteral("/shot.png");

    auto *pane = window->findChild<QQuickItem *>(QStringLiteral("detailPane"));
    QVERIFY(pane);
    const auto measure = [&](const QString &when) {
        QTest::qWait(350);
        const qreal contentHeight = window->contentItem()->height();
        const qreal bottomGap = contentHeight - (pane->y() + pane->height());
        qDebug() << "PANE" << when << "y" << pane->y() << "h" << pane->height()
                 << "content" << contentHeight << "gap" << bottomGap
                 << "visible" << pane->isVisible();
        return bottomGap;
    };

    QVERIFY(QMetaObject::invokeMethod(window, "showDetails", Q_ARG(QVariant, QVariant(path))));
    QTRY_VERIFY(pane->isVisible());
    QVERIFY2(qAbs(measure(QStringLiteral("grid")) - 38) < 1.5, "grid");

    QVERIFY(QMetaObject::invokeMethod(window, "openViewer", Q_ARG(QVariant, 0)));
    QTest::qWait(500);
    QVERIFY2(qAbs(measure(QStringLiteral("viewer")) - 38) < 1.5, "viewer");
    QCOMPARE(pane->property("backdropSource").value<QQuickItem *>(),
             window->findChild<QQuickItem *>(QStringLiteral("viewerPage")));

    // The viewer's own info button opens and closes it too.
    QVERIFY(QMetaObject::invokeMethod(window, "showDetails", Q_ARG(QVariant, QVariant(path))));
    QTRY_VERIFY(!pane->isVisible());
    auto *infoButton = window->findChild<QQuickItem *>(QStringLiteral("infoButton"));
    QVERIFY(infoButton);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      infoButton->mapToScene(QPointF(infoButton->width() / 2,
                                                     infoButton->height() / 2)).toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(pane->isVisible(), 3000);
    QVERIFY2(qAbs(measure(QStringLiteral("viewer button")) - 38) < 1.5, "viewer button");

    window->showMaximized();
    QTest::qWait(600);
    QVERIFY2(qAbs(measure(QStringLiteral("maximized")) - 38) < 1.5, "maximized");

    window->showNormal();
    QTest::qWait(600);
    QVERIFY2(qAbs(measure(QStringLiteral("restored")) - 38) < 1.5, "restored");

    window->close();
    QCoreApplication::processEvents();
}

void UiTest::maximizedReflowsOnce()
{
    // Maximizing (and restoring) is a size jump like dragging the edge: the grid
    // holds its arrangement while the window settles and then reflows once, with
    // the card animation, instead of snapping to the new rows.
    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    QVERIFY(grid);
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("laidOutWidth").toReal() > 0, 5000);
    const qreal laidOut = grid->property("laidOutWidth").toReal();

    window->showMaximized();
    QTRY_VERIFY_WITH_TIMEOUT(window->property("maximizePending").toBool(), 2000);
    QCOMPARE(grid->property("frozenWidth").toReal(), laidOut);
    QTRY_VERIFY_WITH_TIMEOUT(!window->property("maximizePending").toBool(), 3000);
    QCOMPARE(grid->property("frozenWidth").toReal(), 0.0);

    window->showNormal();
    QTRY_VERIFY_WITH_TIMEOUT(window->property("maximizePending").toBool(), 2000);
    QVERIFY(grid->property("frozenWidth").toReal() > 0);
    QTRY_VERIFY_WITH_TIMEOUT(!window->property("maximizePending").toBool(), 3000);
    QCOMPARE(grid->property("frozenWidth").toReal(), 0.0);
    // The layout caught up with whatever width the window ended at.
    QTRY_COMPARE_WITH_TIMEOUT(grid->property("laidOutWidth").toReal(),
                              grid->property("availableWidth").toReal(), 5000);

    window->close();
    QCoreApplication::processEvents();
}

void UiTest::timelineLabelDensityIsSmooth()
{
    // Zooming in goes through the label spacings one step at a time — every 6th
    // month, every 3rd, every month, every 2nd week, every 3rd day, every day —
    // instead of jumping from a few month labels to thirty day labels at once.
    pv::MediaModel model;
    MediaItemListHelper items;
    const QDate firstDay(2024, 1, 1);
    for (int i = 0; i < 1095; ++i) {
        const QDate day = firstDay.addDays(i);
        pv::MediaItem item = media(m_directory.filePath(
                                       QStringLiteral("ls_%1.png")
                                           .arg(day.toString(QStringLiteral("yyyyMMdd")))),
                                   pv::Kind::Image);
        item.created = QDateTime(day, QTime(12, 0));
        items.append(item);
    }
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());
    const qreal usable = timeline->property("usable").toReal();
    QVERIFY(usable > 500);

    const QStringList ladder = { QStringLiteral("day/1"),
                                 QStringLiteral("day/2"), QStringLiteral("day/3"),
                                 QStringLiteral("day/5"), QStringLiteral("day/7"),
                                 QStringLiteral("day/10"), QStringLiteral("day/14"),
                                 QStringLiteral("day/21"), QStringLiteral("month/1"),
                                 QStringLiteral("month/2"), QStringLiteral("month/3"),
                                 QStringLiteral("month/4"), QStringLiteral("month/6"),
                                 QStringLiteral("year/1"), QStringLiteral("year/2"),
                                 QStringLiteral("year/3"), QStringLiteral("year/5"),
                                 QStringLiteral("year/10"), QStringLiteral("year/20"),
                                 QStringLiteral("year/50"), QStringLiteral("year/100") };
    int levelIndex = -1;
    QStringList visited;
    const auto record = [&]() {
        const QString level = timeline->property("labelLevel").toString();
        const qreal spacing = timeline->property("labelSpacing").toReal();
        const int index = ladder.indexOf(level);
        QVERIFY2(index >= 0, qPrintable(level));
        levelIndex = index;
        // Every level is as fine as it can be without touching: never sparse
        // (the next finer one would not fit) and never crowded. Past the finest
        // level (single days) the labels only spread out, so the upper bound
        // stops applying.
        const bool atFinest = level == ladder.first();
        const bool atCoarsest = level == ladder.last();
        QVERIFY2(spacing >= 21.0, qPrintable(QStringLiteral("%1 -> %2 px").arg(level).arg(spacing)));
        if (!atFinest && !atCoarsest)
            QVERIFY2(spacing <= 48.0,
                     qPrintable(QStringLiteral("%1 -> %2 px").arg(level).arg(spacing)));
        const QVariantList marks = timeline->property("marks").toList();
        QVERIFY(!marks.isEmpty());
        QVERIFY2(marks.size() <= int(usable / 20) + 2,
                 qPrintable(QStringLiteral("%1 labels").arg(marks.size())));
        qreal previous = -1000;
        for (const QVariant &value : marks) {
            const qreal y = value.toMap().value(QStringLiteral("y")).toReal();
            QVERIFY2(y - previous >= 20.0,
                     qPrintable(QStringLiteral("%1 and %2 are %3 px apart")
                                    .arg(previous).arg(y).arg(y - previous)));
            previous = y;
        }
        visited.append(level);
    };

    record();
    int previousIndex = levelIndex;
    const QPointF middle = timeline->mapToScene(QPointF(timeline->width() / 2, 8 + usable / 2));
    QVERIFY2(timeline->property("minZoomSpan").toReal() > 0
                 && timeline->property("minZoomSpan").toReal() < 1,
             qPrintable(QString::number(timeline->property("minZoomSpan").toReal())));
    // The floor moves while the axis turns into date labels (they keep room for
    // the year and month header), so it is read again on every step.
    for (int step = 0; step < 40; ++step) {
        const qreal floor = timeline->property("minZoomSpan").toReal();
        if (timeline->property("viewSpan").toReal() <= floor + 1e-6)
            break;
        const qreal before = timeline->property("viewSpan").toReal();
        QWheelEvent event(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                          QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase,
                          false);
        QCoreApplication::sendEvent(&window, &event);
        QTRY_VERIFY_WITH_TIMEOUT(timeline->property("viewSpan").toReal() < before - 1e-6, 5000);
        record();
        // Zooming in never makes the labels coarser, and never skips a level.
        QVERIFY2(levelIndex <= previousIndex,
                 qPrintable(visited.join(QStringLiteral(" -> "))));
        QVERIFY2(previousIndex - levelIndex <= 3,
                 qPrintable(visited.join(QStringLiteral(" -> "))));
        previousIndex = levelIndex;
    }
    // The axis bottoms out at single days, and the zoom stops right there: past
    // that the labels would only spread a handful of days over the column.
    QCOMPARE(timeline->property("labelLevel").toString(), QStringLiteral("day/1"));
    QVERIFY(qAbs(timeline->property("viewSpan").toReal()
                 - timeline->property("minZoomSpan").toReal()) < 1e-6);
    QVERIFY2(timeline->property("labelSpacing").toReal() <= 90.0,
             qPrintable(QString::number(timeline->property("labelSpacing").toReal())));
    // No hour labels: the grid groups by day, so the axis never goes finer.
    for (const QVariant &value : timeline->property("marks").toList()) {
        const QString text = value.toMap().value(QStringLiteral("text")).toString();
        QVERIFY2(!text.contains(QLatin1Char(':')), qPrintable(text));
    }
    // The hint names a date range, not a time of day.
    auto *hint = grid->findChild<QQuickItem *>(QStringLiteral("timelineZoomHint"));
    QVERIFY(hint);
    QVERIFY2(hint->property("text").toString().contains(QStringLiteral("-")),
             qPrintable(hint->property("text").toString()));
    QVERIFY2(!hint->property("text").toString().contains(QLatin1Char(':')),
             qPrintable(hint->property("text").toString()));
    QVERIFY2(visited.size() >= 6, qPrintable(visited.join(QStringLiteral(" -> "))));

    // Turning the wheel further at the finest zoom changes nothing.
    const qreal settled = timeline->property("viewSpan").toReal();
    QWheelEvent extra(middle, QPointF(window.mapToGlobal(middle.toPoint())), QPoint(),
                      QPoint(0, 120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&window, &extra);
    QTest::qWait(200);
    QCOMPARE(timeline->property("viewSpan").toReal(), settled);

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::viewerNavigationFitAndScrubber()
{
    QTemporaryDir imageDirectory(QDir::currentPath() + QStringLiteral("/ui-test-images-XXXXXX"));
    QVERIFY(imageDirectory.isValid());
    QStringList paths;
    for (int i = 0; i < 40; ++i) {
        const QString path = imageDirectory.filePath(QStringLiteral("img%1.png").arg(i, 2, 10, QLatin1Char('0')));
        QImage image(200, 100, QImage::Format_RGB32);
        image.fill(QColor::fromHsv(i * 9, 200, 220));
        QVERIFY(image.save(path));
        paths.append(path);
    }
    pv::MediaModel model;
    MediaItemListHelper items;
    for (const QString &path : paths)
        items.append(media(path, pv::Kind::Image));
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 600);
    auto viewer = create(QStringLiteral("ViewerPage"));
    QVERIFY(viewer);
    viewer->setParentItem(window.contentItem());
    viewer->setSize(QSizeF(900, 600));
    viewer->setProperty("model", QVariant::fromValue(&model));
    viewer->setProperty("currentIndex", 0);
    viewer->forceActiveFocus();
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    // Fit button toggles fit-to-window and actual size (200px image in a 900px canvas).
    auto *fit = viewer->findChild<QQuickItem *>(QStringLiteral("fitButton"));
    QVERIFY(fit);
    QTRY_VERIFY(viewer->property("zoomPercent").toInt() > 150);
    const int fitPercent = viewer->property("zoomPercent").toInt();
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     fit->mapToScene(QPointF(fit->width() / 2, fit->height() / 2)).toPoint());
    QTRY_COMPARE(viewer->property("zoomPercent").toInt(), 100);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     fit->mapToScene(QPointF(fit->width() / 2, fit->height() / 2)).toPoint());
    QTRY_COMPARE(viewer->property("zoomPercent").toInt(), fitPercent);

    // Side arrows appear on hover and navigate.
    auto *next = viewer->findChild<QQuickItem *>(QStringLiteral("nextButton"));
    auto *prev = viewer->findChild<QQuickItem *>(QStringLiteral("prevButton"));
    QVERIFY(next && prev);
    QTest::mouseMove(&window, QPoint(450, 250));
    QTRY_COMPARE(next->opacity(), 1.0);
    QCOMPARE(prev->opacity(), 0.0); // first item: no previous
    // Resting on the unusable button must not bring it back.
    QTest::mouseMove(&window, prev->mapToScene(QPointF(prev->width() / 2,
                                                       prev->height() / 2)).toPoint());
    QTest::qWait(250);
    QCOMPARE(prev->opacity(), 0.0);
    QVERIFY(!prev->isVisible());
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     next->mapToScene(QPointF(next->width() / 2, next->height() / 2)).toPoint());
    QCOMPARE(viewer->property("currentIndex").toInt(), 1);
    QTRY_COMPARE(prev->opacity(), 1.0);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     prev->mapToScene(QPointF(prev->width() / 2, prev->height() / 2)).toPoint());
    QCOMPARE(viewer->property("currentIndex").toInt(), 0);

    // "More" menu opens under its button, not in the top-left corner.
    auto *moreButton = viewer->findChild<QQuickItem *>(QStringLiteral("moreButton"));
    auto *moreMenu = viewer->findChild<QObject *>(QStringLiteral("moreMenu"));
    QVERIFY(moreButton && moreMenu);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     moreButton->mapToScene(QPointF(moreButton->width() / 2, moreButton->height() / 2)).toPoint());
    QTRY_VERIFY(moreMenu->property("opened").toBool());
    auto *menuBackground = qvariant_cast<QQuickItem *>(moreMenu->property("background"));
    QVERIFY(menuBackground);
    const QPointF menuPos = menuBackground->mapToScene(QPointF(0, 0));
    const QPointF buttonPos = moreButton->mapToScene(QPointF(0, 0));
    QVERIFY2(menuPos.x() > 450, qPrintable(QString::number(menuPos.x())));
    QVERIFY(qAbs(menuPos.y() - (buttonPos.y() + moreButton->height())) < 12);
    QTest::keyClick(&window, Qt::Key_Escape);
    QTRY_VERIFY(!moreMenu->property("visible").toBool());
    viewer->forceActiveFocus();

    // Filmstrip scrubber appears on hover and jumps anywhere in the list.
    auto *scrubber = viewer->findChild<QQuickItem *>(QStringLiteral("filmstripScrubber"));
    auto *scrubSlider = viewer->findChild<QQuickItem *>(QStringLiteral("filmstripScrubSlider"));
    auto *stripView = viewer->findChild<QQuickItem *>(QStringLiteral("filmstripStrip"));
    QVERIFY(scrubber && scrubSlider && stripView);
    QTest::mouseMove(&window, QPoint(450, 250));
    QTRY_COMPARE(scrubber->opacity(), 0.0);
    QTest::mouseMove(&window, QPoint(450, 560));
    QTRY_COMPARE(scrubber->opacity(), 1.0);

    // Scrolling the thumbnails drags the scrubber thumb along with it.
    QCOMPARE(scrubSlider->property("index").toInt(), 0);
    stripView->setProperty("contentX",
                           stripView->property("contentWidth").toReal() - stripView->width());
    QTRY_VERIFY(scrubSlider->property("index").toInt() >= 30);
    stripView->setProperty("contentX", 0.0);
    QTRY_COMPARE(scrubSlider->property("index").toInt(), 0);

    const QPoint target = scrubSlider->mapToScene(
        QPointF(scrubSlider->width() * 0.9, scrubSlider->height() / 2)).toPoint();
    QTest::mouseMove(&window, target);
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, target);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, target);
    QTRY_VERIFY(viewer->property("currentIndex").toInt() >= 32);

    // Switching images must not blank the canvas: the previous picture stays
    // painted until the next one has been decoded in the hidden buffer, and
    // the swap shows an already-decoded image.
    const auto currentImage = [&]() {
        return qvariant_cast<QQuickItem *>(viewer->property("currentImage"));
    };
    viewer->forceActiveFocus();
    QTRY_VERIFY(currentImage() && currentImage()->property("status").toInt() == 1);
    QQuickItem *shownBefore = currentImage();
    const QUrl sourceBefore = shownBefore->property("source").toUrl();
    QVERIFY(shownBefore->isVisible());
    const int indexBefore = viewer->property("currentIndex").toInt();
    // Every frame presented during the switch must contain a fully decoded picture.
    int blankFrames = 0;
    int framesSeen = 0;
    const auto frameCheck = connect(&window, &QQuickWindow::frameSwapped, viewer.get(), [&]() {
        ++framesSeen;
        QQuickItem *shown = currentImage();
        if (!shown || !shown->isVisible() || shown->property("status").toInt() != 1)
            ++blankFrames;
    });
    // A plain property write does not pump the event loop, so this observes the
    // state right after the switch: the old picture must still be painted.
    viewer->setProperty("currentIndex", indexBefore + 1);
    QCOMPARE(viewer->property("currentIndex").toInt(), indexBefore + 1);
    QCOMPARE(currentImage(), shownBefore);
    QCOMPARE(shownBefore->property("source").toUrl(), sourceBefore);
    QVERIFY(shownBefore->isVisible());
    QTRY_VERIFY(currentImage() != shownBefore);
    QCOMPARE(currentImage()->property("status").toInt(), 1);
    QVERIFY(currentImage()->property("source").toUrl() != sourceBefore);
    QVERIFY(currentImage()->isVisible());
    QVERIFY(!shownBefore->isVisible());
    QTRY_VERIFY(framesSeen >= 1);
    disconnect(frameCheck);
    QCOMPARE(blankFrames, 0);

    // The filmstrip behaves like it does while a video plays: it floats above
    // the picture (the canvas keeps the full height) and hides after 3 s.
    auto *canvas = viewer->findChild<QQuickItem *>(QStringLiteral("mediaCanvas"));
    auto *overlay = viewer->findChild<QQuickItem *>(QStringLiteral("playbackOverlay"));
    QVERIFY(canvas && overlay);
    QCOMPARE(qRound(canvas->height()), qRound(viewer->height()));
    QVERIFY(!viewer->property("displayIsVideo").toBool());
    QTest::mouseMove(&window, QPoint(450, 250));
    QTRY_VERIFY(overlay->isVisible());
    QVERIFY(viewer->property("chromeVisible").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!viewer->property("chromeVisible").toBool(), 6000);
    QTRY_VERIFY(!overlay->isVisible());
    // Moving the pointer brings it back.
    QTest::mouseMove(&window, QPoint(460, 260));
    QTRY_VERIFY(overlay->isVisible());
    QVERIFY(viewer->property("chromeVisible").toBool());

    // The next button hides on the last item even while the pointer rests on it.
    viewer->setProperty("currentIndex", 39);
    QTest::mouseMove(&window, QPoint(450, 250));
    QTRY_COMPARE(next->opacity(), 0.0);
    QTest::mouseMove(&window, next->mapToScene(QPointF(next->width() / 2,
                                                       next->height() / 2)).toPoint());
    QTest::qWait(250);
    QCOMPARE(next->opacity(), 0.0);
    QVERIFY(!next->isVisible());
}

void UiTest::videoEndActions()
{
    pv::MediaModel model;
    model.appendItems({media(m_video, pv::Kind::Video), media(m_otherVideo, pv::Kind::Video)});
    model.finishScan();
    QQuickWindow window;
    window.resize(900, 600);
    auto viewer = create(QStringLiteral("ViewerPage"));
    QVERIFY(viewer);
    viewer->setParentItem(window.contentItem());
    viewer->setSize(QSizeF(900, 600));
    viewer->setProperty("model", QVariant::fromValue(&model));
    viewer->setProperty("currentIndex", 0);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *player = qvariant_cast<QMediaPlayer *>(viewer->property("player"));
    QVERIFY(player);

    pv::AppSettings::instance()->setVideoEndAction(QStringLiteral("loop"));
    QTRY_COMPARE_WITH_TIMEOUT(player->playbackState(), QMediaPlayer::PlayingState, 10000);
    QTRY_VERIFY(player->duration() > 10000);
    player->setPosition(player->duration() - 400);
    QTRY_VERIFY_WITH_TIMEOUT(player->position() < 3000 && player->position() > 0, 5000);
    QCOMPARE(viewer->property("currentIndex").toInt(), 0);
    QCOMPARE(player->playbackState(), QMediaPlayer::PlayingState);

    pv::AppSettings::instance()->setVideoEndAction(QStringLiteral("nextVideo"));
    player->setPosition(player->duration() - 400);
    QTRY_COMPARE_WITH_TIMEOUT(viewer->property("currentIndex").toInt(), 1, 5000);
    player = qvariant_cast<QMediaPlayer *>(viewer->property("player"));
    QVERIFY(player);
    QTRY_COMPARE_WITH_TIMEOUT(player->playbackState(), QMediaPlayer::PlayingState, 10000);

    pv::AppSettings::instance()->setVideoEndAction(QStringLiteral("loop"));
}

void UiTest::titleBarDoubleClick()
{
    QQuickWindow window;
    window.setFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowSystemMenuHint
                    | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint);
    window.resize(900, 600);
    auto bar = create(QStringLiteral("TitleBar"));
    QVERIFY(bar);
    bar->setParentItem(window.contentItem());
    bar->setWidth(900);
    bar->setProperty("appWindow", QVariant::fromValue(&window));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *logo = bar->findChild<QObject *>(QStringLiteral("titleBarLogo"));
    QVERIFY(logo);
    QTRY_COMPARE(logo->property("status").toInt(), 1); // Image.Ready
    QVERIFY(logo->property("implicitWidth").toReal() > 0);
    QVERIFY(logo->property("source").toUrl().toString().contains(QStringLiteral("glance-")));
    const HMENU menu = GetSystemMenu(reinterpret_cast<HWND>(window.winId()), FALSE);
    QVERIFY(menu);
    QVERIFY(GetMenuState(menu, SC_CLOSE, MF_BYCOMMAND) != UINT(-1));
    QVERIFY(GetMenuState(menu, SC_MAXIMIZE, MF_BYCOMMAND) != UINT(-1));
    SystemMenuObserver observer;
    observer.window = reinterpret_cast<HWND>(window.winId());
    qApp->installNativeEventFilter(&observer);
    QTest::mouseClick(&window, Qt::RightButton, Qt::NoModifier, QPoint(180, 20));
    qApp->removeNativeEventFilter(&observer);
    QVERIFY(observer.opened);
    const QSize normalSize = window.size();
    QTest::mouseDClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(180, 20));
    QTRY_COMPARE(window.visibility(), QWindow::Maximized);
    QTest::mouseDClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(180, 20));
    QTRY_COMPARE(window.visibility(), QWindow::Windowed);
    QTRY_COMPARE(window.size(), normalSize);
}

void UiTest::floatingLayersKeepWindowControls()
{
    const QString folder = m_directory.filePath(QStringLiteral("floating"));
    QDir(folder).mkpath(QStringLiteral("."));
    const QString path = folder + QStringLiteral("/one.png");
    QImage image(64, 48, QImage::Format_RGB32);
    image.fill(QColor(30, 120, 90));
    QVERIFY(image.save(path));
    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(false);
    pv::Browser::setInitialPaths({});

    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1100, 760);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTest::mouseMove(window, QPoint(700, 500));
    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    for (const QVariant &entry : controller->property("roots").toList())
        QMetaObject::invokeMethod(controller, "removeRoot",
                                  Q_ARG(QString, entry.toMap().value(QStringLiteral("path")).toString()));
    QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, folder));

    auto *titleBar = window->findChild<QQuickItem *>(QStringLiteral("titleBar"));
    auto *pane = window->findChild<QObject *>(QStringLiteral("detailPane"));
    auto *settings = window->findChild<QObject *>(QStringLiteral("settingsDialog"));
    auto *maximize = window->findChild<QQuickItem *>(QStringLiteral("windowMaximizeButton"));
    auto *dismiss = window->findChild<QQuickItem *>(QStringLiteral("floatingDismissArea"));
    QVERIFY(titleBar && pane && settings && maximize && dismiss);
    const auto clickItem = [&](QQuickItem *item) {
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          item->mapToScene(QPointF(item->width() / 2, item->height() / 2)).toPoint());
    };
    const QPoint barBlank(160, 20);

    // Details pane: the caption buttons keep working, everything else closes it.
    QVERIFY(QMetaObject::invokeMethod(window, "showDetails", Q_ARG(QVariant, QVariant(path))));
    QTRY_VERIFY(pane->property("shown").toBool());
    QVERIFY(titleBar->property("passive").toBool());
    QVERIFY(dismiss->isVisible());
    // The click catcher starts below the bar, so the buttons are never covered.
    QVERIFY(dismiss->mapToScene(QPointF(0, 0)).y() >= titleBar->height() - 1);
    clickItem(maximize);
    QTRY_COMPARE(window->visibility(), QQuickWindow::Maximized);
    QVERIFY(pane->property("shown").toBool());
    clickItem(maximize);
    QTRY_COMPARE(window->visibility(), QQuickWindow::Windowed);
    QVERIFY(pane->property("shown").toBool());
    // The bar itself still dismisses instead of dragging the window.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, barBlank);
    QTRY_VERIFY(!pane->property("shown").toBool());
    QVERIFY(!titleBar->property("passive").toBool());
    QVERIFY(!dismiss->isVisible());

    // Settings dialog: same rule.
    QVERIFY(QMetaObject::invokeMethod(settings, "open"));
    QTRY_VERIFY(settings->property("visible").toBool());
    QVERIFY(titleBar->property("passive").toBool());
    clickItem(maximize);
    QTRY_COMPARE(window->visibility(), QQuickWindow::Maximized);
    QVERIFY(settings->property("visible").toBool());
    clickItem(maximize);
    QTRY_COMPARE(window->visibility(), QQuickWindow::Windowed);
    QVERIFY(settings->property("visible").toBool());
    // The window must not be closed by the click catcher: it only closes layers.
    // Aim left of the centred dialog so the click cannot land on it.
    const QPoint contentBlank(20, int(titleBar->height()) + 8);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, contentBlank);
    QTRY_VERIFY(!settings->property("visible").toBool());
    QVERIFY(!titleBar->property("passive").toBool());
    QVERIFY(window->isVisible());

    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::mediaSliderTrackSplit()
{
    auto slider = create(QStringLiteral("MediaSlider"));
    QVERIFY(slider);
    QQuickWindow window;
    window.resize(400, 60);
    slider->setParentItem(window.contentItem());
    slider->setWidth(220);
    slider->setProperty("from", 0);
    slider->setProperty("to", 100);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *track = visualItems(slider.get(), QStringLiteral("mediaSliderTrack")).value(0);
    auto *progress = visualItems(slider.get(), QStringLiteral("mediaSliderProgress")).value(0);
    auto *handle = visualItems(slider.get(), QStringLiteral("mediaSliderHandle")).value(0);
    QVERIFY(track && progress && handle);
    QVERIFY(track->width() > 0);
    QVERIFY(track->property("color") != progress->property("color"));

    slider->setProperty("value", 40);
    QTRY_VERIFY(qAbs(progress->width() - track->width() * 0.4) < 0.6);
    QTRY_VERIFY(qAbs(handle->x() + handle->width() / 2
                     - (track->mapToItem(slider.get(), 0, 0).x() + track->width() * 0.4)) < 0.6);

    slider->setProperty("value", 0);
    QTRY_COMPARE(progress->width(), 0.0);

    slider->setProperty("value", 100);
    QTRY_VERIFY(qAbs(progress->width() - track->width()) < 0.6);
}

void UiTest::cardQuickActionsAndDetailsPane()
{
    QDir(m_directory.path()).mkpath(QStringLiteral("cards"));
    const QString path = m_directory.filePath(QStringLiteral("cards/card-one.png"));
    {
        QImage image(320, 200, QImage::Format_RGB32);
        image.fill(QColor(40, 120, 200));
        QVERIFY(image.save(path));
    }
    pv::MediaModel model;
    model.appendItems({media(path, pv::Kind::Image)});
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    QSignalSpy infoSpy(grid.get(), SIGNAL(infoRequested(int)));
    QSignalSpy favoriteSpy(grid.get(), SIGNAL(favoriteRequested(int)));
    placeAwayFromCursor(window);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(waitForTiles(grid.get()));

    const auto infoButtons = visualItems(grid.get(), QStringLiteral("cardInfoButton"));
    const auto favoriteButtons = visualItems(grid.get(), QStringLiteral("cardFavoriteButton"));
    QVERIFY(!infoButtons.isEmpty());
    QVERIFY(!favoriteButtons.isEmpty());
    QQuickItem *infoButton = infoButtons.first();
    QQuickItem *favoriteButton = favoriteButtons.first();
    QQuickItem *actions = infoButton->parentItem();
    QVERIFY(actions);

    // The corner buttons stay hidden until the pointer enters the card.
    QTRY_COMPARE(actions->opacity(), 0.0);
    QTest::mouseMove(&window, infoButton->mapToScene(QPointF(infoButton->width() / 2,
                                                             infoButton->height() / 2)).toPoint());
    QTRY_COMPARE(actions->opacity(), 1.0);

    // The hover wash follows the card's rounded outline and stays inside the
    // frame, so hovering never squares off the corners or hides the border.
    const auto highlights = visualItems(grid.get(), QStringLiteral("cardHoverHighlight"));
    QVERIFY(!highlights.isEmpty());
    QQuickItem *highlight = highlights.first();
    QTRY_VERIFY(highlight->isVisible());
    QQuickItem *cardFrame = highlight->parentItem();
    QVERIFY(cardFrame);
    QVERIFY(highlight->property("radius").toReal() > 0);
    QVERIFY2(highlight->width() < cardFrame->width(),
             "the hover wash must stay inside the card border");

    // The frame is painted on top of the picture; drawn below it, the
    // thumbnail's own rounded corners would eat the border arc.
    const auto frames = visualItems(grid.get(), QStringLiteral("cardFrame"));
    QVERIFY(!frames.isEmpty());
    QQuickItem *frame = frames.first();
    QCOMPARE(frame->parentItem(), cardFrame);
    QVERIFY(frame->parentItem()->childItems().last() == frame);
    QVERIFY(frame->property("radius").toReal() > 0);

    // The info tooltip carries name, size and resolution. The first move only
    // reveals the corner buttons, so the hover lands on a second move.
    auto *tip = infoButton->findChild<QObject *>(QStringLiteral("cardInfoTip"));
    QVERIFY(tip);
    const QPointF buttonCenter = infoButton->mapToScene(QPointF(infoButton->width() / 2,
                                                                infoButton->height() / 2));
    QTest::mouseMove(&window, (buttonCenter + QPointF(1, 0)).toPoint());
    QTRY_COMPARE(infoButton->parentItem()->opacity(), 1.0);
    // quickActions row -> layer MouseArea -> ThumbCell
    QQuickItem *cell = actions->parentItem()->parentItem();
    QVERIFY(cell);
    QVERIFY(cell->property("hoverInfo").isValid());
    QTRY_VERIFY(!cell->property("hoverInfo").toMap().isEmpty());
    const QVariantMap hoverInfo = cell->property("hoverInfo").toMap();
    QCOMPARE(hoverInfo.value(QStringLiteral("name")).toString(), QStringLiteral("card-one.png"));
    QCOMPARE(hoverInfo.value(QStringLiteral("dimensions")).toString(), QStringLiteral("320 \u00D7 200"));
    QVERIFY(hoverInfo.value(QStringLiteral("size")).toString().length() > 0);

    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                      infoButton->mapToScene(QPointF(infoButton->width() / 2,
                                                     infoButton->height() / 2)).toPoint());
    QTRY_COMPARE(infoSpy.count(), 1);
    QCOMPARE(infoSpy.first().first().toInt(), 0);

    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                      favoriteButton->mapToScene(QPointF(favoriteButton->width() / 2,
                                                         favoriteButton->height() / 2)).toPoint());
    QTRY_COMPARE(favoriteSpy.count(), 1);
    QCOMPARE(favoriteSpy.first().first().toInt(), 0);

    // The details pane reports the file metadata for the same item.
    auto pane = create(QStringLiteral("DetailPane"));
    QVERIFY(pane);
    pane->setParentItem(window.contentItem());
    pane->setHeight(400);
    pane->setProperty("path", path);
    pane->setProperty("backdropSource", QVariant::fromValue(grid.get()));
    const QVariantMap info = pane->property("info").toMap();
    QCOMPARE(info.value(QStringLiteral("name")).toString(), QStringLiteral("card-one.png"));
    QCOMPARE(info.value(QStringLiteral("dimensions")).toString(), QStringLiteral("320 \u00D7 200"));
    QVERIFY(info.value(QStringLiteral("size")).toString().length() > 0);
    QCOMPARE(info.value(QStringLiteral("path")).toString(), QDir::toNativeSeparators(path));
    QTRY_VERIFY(!pane->isVisible());
    pane->setProperty("shown", true);
    QTRY_VERIFY(pane->isVisible());
}

void UiTest::folderRecursionModes()
{
    const QString rootDir = m_directory.filePath(QStringLiteral("recursion"));
    QDir(rootDir).mkpath(QStringLiteral("sub"));
    const auto writePng = [](const QString &path) {
        QImage image(40, 30, QImage::Format_RGB32);
        image.fill(QColor(30, 120, 60));
        return image.save(path);
    };
    QVERIFY(writePng(rootDir + QStringLiteral("/top.png")));
    QVERIFY(writePng(rootDir + QStringLiteral("/sub/nested.png")));

    pv::AppSettings::instance()->setRecursive(false);
    pv::Browser browser;
    browser.addRootPath(rootDir);
    // A new folder starts from the global default, stored for it explicitly.
    QCOMPARE(browser.rootRecursion(rootDir), 0);
    browser.openFolderPath(rootDir, false);
    QTRY_COMPARE(browser.model()->count(), 1); // subfolder not scanned

    // Changing the global default does not change a folder that was opened with
    // the other value.
    pv::AppSettings::instance()->setRecursive(true);
    QTRY_COMPARE(browser.rootRecursion(rootDir), 0);
    QTRY_COMPARE(browser.model()->count(), 1);

    // A folder can be set to include subfolders on its own.
    browser.setRootRecursion(rootDir, 1);
    QTRY_COMPARE(browser.model()->count(), 2);
    browser.setRootRecursion(rootDir, 0);
    QTRY_COMPARE(browser.model()->count(), 1);
    pv::AppSettings::instance()->setRecursive(false);

    browser.removeRoot(rootDir);
    QCOMPARE(browser.rootRecursion(rootDir), -1);
}

void UiTest::folderRecursionPersists()
{
    const QString rootDir = m_directory.filePath(QStringLiteral("persist"));
    QDir(rootDir).mkpath(QStringLiteral("albums"));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(60, 30, 120));
    QVERIFY(image.save(rootDir + QStringLiteral("/albums/one.png")));

    // A new folder follows the global switch until it gets its own setting.
    {
        QVariantMap root;
        root.insert(QStringLiteral("path"), rootDir);
        root.insert(QStringLiteral("recursion"), -1);
        root.insert(QStringLiteral("recursive"), false);
        pv::AppSettings::instance()->saveRoots({ root });

        pv::Browser browser;
        QCOMPARE(browser.rootRecursion(rootDir), -1);
        browser.openFolderPath(rootDir, false);
        QTRY_COMPARE(browser.model()->count(), 0);
        browser.setRootRecursion(rootDir, 1);
        QTRY_COMPARE(browser.model()->count(), 1);
    }

    // The choice survives a restart: a fresh browser reads it back.
    {
        pv::Browser restarted;
        QCOMPARE(restarted.rootRecursion(rootDir), 1);
        restarted.openFolderPath(rootDir, false);
        QTRY_COMPARE(restarted.model()->count(), 1);
        restarted.removeRoot(rootDir);
    }
}

void UiTest::toolbarRefreshAndFolderFavorite()
{
    const QString rootDir = m_directory.filePath(QStringLiteral("toolbar"));
    QDir(rootDir).mkpath(QStringLiteral("album"));
    const auto writePng = [](const QString &path) {
        QImage image(40, 30, QImage::Format_RGB32);
        image.fill(QColor(90, 60, 30));
        return image.save(path);
    };
    QVERIFY(writePng(rootDir + QStringLiteral("/album/one.png")));

    pv::AppSettings::instance()->saveRoots({});
    pv::Browser::setInitialPaths({ rootDir });

    auto *engine = loadMainWindow();
    QCOMPARE(engine->rootObjects().size(), 1);
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *model = qvariant_cast<pv::MediaModel *>(window->property("activeModel"));
    QVERIFY(model);
    QTRY_COMPARE(model->count(), 0);

    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    QVERIFY(QMetaObject::invokeMethod(controller, "includeSubfoldersInCurrentFolder"));
    QTRY_COMPARE_WITH_TIMEOUT(model->count(), 1, 5000);

    // Refreshing the toolbar rescans the folder, so a new file shows up.
    QVERIFY(writePng(rootDir + QStringLiteral("/album/two.png")));
    auto *refresh = qobject_cast<QQuickItem *>(
        window->findChild<QObject *>(QStringLiteral("refreshButton")));
    QVERIFY(refresh);
    QTRY_VERIFY(refresh->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      refresh->mapToScene(QPointF(refresh->width() / 2,
                                                  refresh->height() / 2)).toPoint());
    QTRY_COMPARE_WITH_TIMEOUT(model->count(), 2, 8000);

    // The folder menu collects the whole folder.
    const int collection = pv::FavoritesManager::instance()->createCollection(
        QStringLiteral("Folder collection"));
    QVERIFY(collection > 0);
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    auto *menu = window->findChild<QObject *>(QStringLiteral("folderMenu"));
    QVERIFY(menu);
    menu->setProperty("targetPath", rootDir);
    auto *favoriteItem = menu->findChild<QObject *>(QStringLiteral("folderMenuFavorite"));
    QVERIFY(favoriteItem);
    QVERIFY(QMetaObject::invokeMethod(favoriteItem, "triggered"));
    QTRY_VERIFY(window->property("pickerPaths").toList().size() == 1);
    auto *picker = window->findChild<QObject *>(QStringLiteral("collectionPicker"));
    QVERIFY(picker);
    QVERIFY(QMetaObject::invokeMethod(picker, "picked", Q_ARG(int, collection)));
    QVERIFY(QMetaObject::invokeMethod(picker, "close"));
    QTRY_COMPARE(pv::FavoritesManager::instance()->itemCount(collection), 1);
    const QVariantMap stored = pv::FavoritesManager::instance()->items(collection).value(0).toMap();
    QCOMPARE(stored.value(QStringLiteral("path")).toString(), rootDir);
    QVERIFY(pv::FavoritesManager::instance()->removeCollection(collection));

    // Details pane: the close button sits inside the surface, and a click
    // outside dismisses it.
    QVERIFY(QMetaObject::invokeMethod(window, "showDetails",
                                      Q_ARG(QVariant, QVariant(rootDir + QStringLiteral("/album/one.png")))));
    auto *pane = window->findChild<QObject *>(QStringLiteral("detailPane"));
    QVERIFY(pane);
    QTRY_VERIFY(pane->property("shown").toBool());
    auto *closeButton = window->findChild<QQuickItem *>(QStringLiteral("detailPaneClose"));
    QVERIFY(closeButton);
    QTRY_VERIFY(closeButton->isVisible());
    auto *paneItem = qobject_cast<QQuickItem *>(pane);
    QVERIFY(paneItem);
    const QRectF paneBounds(paneItem->mapToScene(QPointF(0, 0)), paneItem->size());
    QVERIFY(paneBounds.contains(closeButton->mapToScene(
        QPointF(closeButton->width() / 2, closeButton->height() / 2))));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(120, 260));
    QTRY_VERIFY(!pane->property("shown").toBool());

    window->close();
    QCoreApplication::processEvents();
}

void UiTest::videoCardDurationLining()
{
    pv::MediaModel model;
    model.appendItems({media(m_video, pv::Kind::Video)});
    model.finishScan();
    QQuickWindow window;
    window.resize(700, 400);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(700, 400));
    grid->setProperty("model", QVariant::fromValue(&model));
    placeAwayFromCursor(window);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(waitForTiles(grid.get()));

    const auto durationItems = visualItems(grid.get(), QStringLiteral("videoDuration"));
    QVERIFY(!durationItems.isEmpty());
    QQuickItem *duration = durationItems.first();
    QTRY_VERIFY(duration->isVisible());
    QTest::qWait(300);
    // The running time replaces the old "video" badge and matches the icons.
    QCOMPARE(duration->property("text").toString(), QStringLiteral("00:12"));

    const auto infoButtons = visualItems(grid.get(), QStringLiteral("cardInfoButton"));
    QVERIFY(!infoButtons.isEmpty());
    QQuickItem *infoButton = infoButtons.first();
    const auto centerY = [](const QQuickItem *item) {
        return item->mapToScene(QPointF(0, item->height() / 2)).y();
    };
    QVERIFY2(qAbs(centerY(duration) - centerY(infoButton)) <= 1.5,
             qPrintable(QString::number(centerY(duration)) + " vs "
                        + QString::number(centerY(infoButton))));
}

void UiTest::folderMenuTogglesRecursion()
{
    const QString rootDir = m_directory.filePath(QStringLiteral("menutoggle"));
    QDir(rootDir).mkpath(QStringLiteral("albums"));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(20, 90, 150));
    QVERIFY(image.save(rootDir + QStringLiteral("/albums/a.png")));
    QVERIFY(image.save(rootDir + QStringLiteral("/albums/b.png")));

    pv::AppSettings::instance()->setRecursive(false);
    pv::Browser::setInitialPaths({ rootDir });

    // Leaked on purpose: destroying the engine after the window closed hits a
    // crash inside Qt's focus handling, which is unrelated to what is tested.
    auto *engine = loadMainWindow();
    QCOMPARE(engine->rootObjects().size(), 1);
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *model = qvariant_cast<pv::MediaModel *>(window->property("activeModel"));
    QVERIFY(model);
    QTRY_COMPARE(model->count(), 0); // pictures only live in the subfolder

    // Add the folder as a root the way the sidebar does.
    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    QVERIFY(QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, rootDir)));
    QTRY_VERIFY(!controller->property("roots").toList().isEmpty());
    // Look at just this folder, as the sidebar does.
    QVERIFY(QMetaObject::invokeMethod(controller, "openFolderPath",
                                      Q_ARG(QString, rootDir), Q_ARG(bool, false)));
    QTRY_COMPARE(model->count(), 0);

    // The empty view offers to include the subfolders with one click.
    auto *action = qobject_cast<QQuickItem *>(
        window->findChild<QObject *>(QStringLiteral("emptyStateAction")));
    QVERIFY(action);
    QTRY_VERIFY(action->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      action->mapToScene(QPointF(action->width() / 2,
                                                 action->height() / 2)).toPoint());
    QTRY_COMPARE_WITH_TIMEOUT(model->count(), 2, 5000);
    QVERIFY(controller->property("currentFolderRecursive").toBool());

    // The folder context menu switches this folder to include subfolders.
    auto *menu = window->findChild<QObject *>(QStringLiteral("folderMenu"));
    QVERIFY(menu);
    menu->setProperty("targetPath", rootDir);
    auto *item = menu->findChild<QObject *>(QStringLiteral("folderMenuRecursive"));
    QVERIFY(item);
    // The item reflects the state that is really in effect for that folder.
    QTRY_VERIFY(item->property("checked").toBool());
    QVERIFY(QMetaObject::invokeMethod(item, "triggered"));
    QTRY_COMPARE_WITH_TIMEOUT(model->count(), 0, 5000);
    QTRY_VERIFY(!item->property("checked").toBool());

    // And on again through the menu.
    QVERIFY(QMetaObject::invokeMethod(item, "triggered"));
    QTRY_COMPARE_WITH_TIMEOUT(model->count(), 2, 5000);
    QTRY_VERIFY(item->property("checked").toBool());

    QVERIFY(QMetaObject::invokeMethod(controller, "removeRoot", Q_ARG(QString, rootDir)));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::folderMenuSkipsHiddenRows()
{
    // An unpinned folder has no "include subfolders" row, and the menu must not
    // leave an empty gap where it would have been.
    const QString rootDir = m_directory.filePath(QStringLiteral("menu-hidden-row"));
    QDir(rootDir).mkpath(QStringLiteral("."));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(150, 90, 20));
    QVERIFY(image.save(rootDir + QStringLiteral("/a.png")));

    pv::AppSettings::instance()->saveRoots({});
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    // Opening a folder the way "add folder" does leaves it unpinned.
    QVERIFY(QMetaObject::invokeMethod(controller, "browseFolderPath",
                                      Q_ARG(QString, rootDir)));
    QTRY_VERIFY(!controller->property("folderRows").toList().isEmpty());

    auto *menu = window->findChild<QObject *>(QStringLiteral("folderMenu"));
    auto *recursiveRow = window->findChild<QQuickItem *>(QStringLiteral("folderMenuRecursive"));
    QVERIFY(menu && recursiveRow);
    menu->setProperty("targetPath", rootDir);
    menu->setProperty("targetPinned", false);
    // The menu is a popup: its rows only lay out once it is open.
    QVERIFY(QMetaObject::invokeMethod(menu, "open"));
    QTRY_VERIFY(menu->property("visible").toBool());
    QTRY_VERIFY(!recursiveRow->isVisible());
    QCOMPARE(recursiveRow->height(), 0.0);

    // A pinned folder keeps the row, at a normal height.
    menu->setProperty("targetPinned", true);
    QTRY_VERIFY(recursiveRow->isVisible());
    QVERIFY(recursiveRow->height() > 0);
    QVERIFY(QMetaObject::invokeMethod(menu, "close"));

    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::deleteAsksBeforeRemovingFiles_data()
{
    QTest::addColumn<bool>("favorites");
    QTest::addColumn<bool>("onScreen");
    QTest::newRow("folder") << false << false;
    QTest::newRow("favorite-folder") << true << false;
    // The file the user right-clicked is on screen, in a date-grouped view.
    QTest::newRow("folder-visible") << false << true;
    QTest::newRow("favorite-folder-visible") << true << true;
}

void UiTest::deleteAsksBeforeRemovingFiles()
{
    QFETCH(bool, favorites);
    QFETCH(bool, onScreen);
    auto *settings = pv::AppSettings::instance();
    const QString oldSort = settings->sortKey();
    const bool oldAscending = settings->sortAscending();
    const QString oldGroup = settings->groupMode();
    const auto restoreSettings = qScopeGuard([&] {
        settings->setSortKey(oldSort);
        settings->setSortAscending(oldAscending);
        settings->setGroupMode(oldGroup);
    });
    settings->setSortKey(QStringLiteral("name"));
    settings->setSortAscending(true);
    settings->setGroupMode(onScreen ? QStringLiteral("date") : QStringLiteral("none"));
    int collection = 0;
    const auto removeCollection = qScopeGuard([&] {
        if (collection > 0 && !pv::FavoritesManager::instance()->removeCollection(collection))
            qWarning("Could not remove the deletion test collection");
    });
    // Deleting sends the files to the recycle bin, so a click on a selection has
    // to be confirmed first; the grid then drops the files that are gone.
    const QString rootDir = m_directory.filePath(QStringLiteral("delete-confirm"));
    QDir(rootDir).mkpath(QStringLiteral("."));
    QStringList paths;
    for (int i = 0; i < 120; ++i) {
        const QString path = rootDir + QStringLiteral("/pic%1.png").arg(i);
        QImage image(64, 48, QImage::Format_RGB32);
        image.fill(QColor(40 + i % 4 * 50, 90, 160));
        QVERIFY(image.save(path));
        paths.append(path);
    }

    pv::AppSettings::instance()->saveRoots({});
    pv::Browser::setInitialPaths({ rootDir });

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *browserModel = qvariant_cast<pv::MediaModel *>(window->property("activeModel"));
    QVERIFY(browserModel);
    QTRY_COMPARE_WITH_TIMEOUT(browserModel->count(), 120, 10000);
    pv::FavoritesItemModel *favoritesModel = nullptr;
    if (favorites) {
        auto *manager = pv::FavoritesManager::instance();
        collection = manager->createCollection(QStringLiteral("Delete scroll"));
        QVERIFY(collection > 0);
        QVERIFY(manager->addPaths(collection, { rootDir }));
        QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
        QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById",
                                          Q_ARG(QVariant, collection)));
        favoritesModel = qvariant_cast<pv::FavoritesItemModel *>(window->property("activeModel"));
        QVERIFY(favoritesModel);
        QTRY_COMPARE_WITH_TIMEOUT(favoritesModel->count(), 120, 10000);
        QTRY_VERIFY(!favoritesModel->scanning());
    }
    QObject *model = favorites ? static_cast<QObject *>(favoritesModel) : browserModel;
    const auto pathAt = [&](int row) {
        return favorites ? favoritesModel->entryAt(row).value(QStringLiteral("path")).toString()
                         : browserModel->pathAt(row);
    };
    const auto grids = visualItems(window->contentItem(), QStringLiteral("thumbGrid"));
    QVERIFY(!grids.isEmpty());
    auto *grid = grids.first();
    auto *list = grid->findChild<QQuickItem *>(QStringLiteral("groupedList"));
    QVERIFY(list);
    auto *layout = grid->findChild<pv::JustifiedLayout *>();
    QVERIFY(layout);
    QTRY_VERIFY(layout->rowCount() > 0);
    QVERIFY(QMetaObject::invokeMethod(grid, "setCurrentRow",
                                      Q_ARG(QVariant, 60), Q_ARG(QVariant, false)));
    QTest::qWait(250);
    if (onScreen) {
        // Leave the tile above the deleted one on screen as a reference.
        list->setProperty("contentY", list->property("contentY").toReal() - 200);
        QTest::qWait(250);
    }
    const int doomedRow = onScreen ? 60 : 0;
    const QString kept = pathAt(onScreen ? 59 : 60);
    const QString next = pathAt(61);
    const auto pointAt = [&](int row) {
        QVariant point;
        QMetaObject::invokeMethod(grid, "itemPoint", Q_RETURN_ARG(QVariant, point),
                                  Q_ARG(QVariant, row));
        return point.toPointF();
    };
    const QPointF before = pointAt(onScreen ? 59 : 60);
    const QPointF beforeNext = pointAt(61);
    const qreal contentBefore = list->property("contentY").toReal();
    QVERIFY(before.y() > 0 && before.y() < window->height());
    QVERIFY(contentBefore > 300);

    auto *dialog = window->findChild<QObject *>(QStringLiteral("deleteConfirmDialog"));
    auto *confirm = qobject_cast<QQuickItem *>(
        dialog ? dialog->findChild<QObject *>(QStringLiteral("deleteConfirmButton")) : nullptr);
    auto *cancel = qobject_cast<QQuickItem *>(
        dialog ? dialog->findChild<QObject *>(QStringLiteral("deleteCancelButton")) : nullptr);
    QVERIFY2(dialog && confirm && cancel,
             qPrintable(QStringLiteral("dialog=%1 confirm=%2 cancel=%3")
                            .arg(dialog != nullptr).arg(confirm != nullptr)
                            .arg(cancel != nullptr)));

    const auto clickItem = [&](QQuickItem *item) {
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          item->mapToScene(QPointF(item->width() / 2,
                                                   item->height() / 2)).toPoint());
    };

    const QString doomed = pathAt(doomedRow);
    QVERIFY(QFile::exists(doomed));
    QVERIFY(QMetaObject::invokeMethod(window, favorites ? "requestFileDeletion" : "deleteRows",
                                      Q_ARG(QVariant, favorites ? QVariantList{ doomed }
                                                                : QVariantList{ doomedRow })));
    QTRY_VERIFY(dialog->property("visible").toBool());
    QVERIFY(confirm->mapToScene(QPointF()).x() < cancel->mapToScene(QPointF()).x());
    auto *header = qvariant_cast<QQuickItem *>(dialog->property("header"));
    auto *title = qobject_cast<QQuickItem *>(
        dialog->findChild<QObject *>(QStringLiteral("deleteDialogTitle")));
    auto *message = qobject_cast<QQuickItem *>(
        dialog->findChild<QObject *>(QStringLiteral("deleteDialogMessage")));
    QVERIFY(header && title && message);
    // The title sits just below the top edge and keeps a clear gap above the
    // message: it used to be pushed down and crowd the text underneath.
    auto *bg = qvariant_cast<QQuickItem *>(dialog->property("background"));
    QVERIFY(bg);
    const qreal titleTop = title->mapToScene(QPointF(0, 0)).y()
                           - bg->mapToScene(QPointF(0, 0)).y();
    const qreal titleBottom = titleTop + title->height();
    const qreal messageTop = message->mapToScene(QPointF(0, 0)).y()
                             - bg->mapToScene(QPointF(0, 0)).y();
    QVERIFY2(titleTop >= 12 && titleTop <= 28,
             qPrintable(QStringLiteral("title top %1").arg(titleTop)));
    QVERIFY2(messageTop - titleBottom >= 14 && messageTop - titleBottom <= 26,
             qPrintable(QStringLiteral("gap %1").arg(messageTop - titleBottom)));
    QVERIFY(cancel->hasActiveFocus());
    // Nothing is gone yet.
    QVERIFY(QFile::exists(doomed));
    QCOMPARE(model->property("count").toInt(), 120);

    clickItem(cancel);
    QTRY_VERIFY(!dialog->property("visible").toBool());
    QVERIFY(QFile::exists(doomed));
    QCOMPARE(model->property("count").toInt(), 120);

    QVERIFY(QMetaObject::invokeMethod(window, favorites ? "requestFileDeletion" : "deleteRows",
                                      Q_ARG(QVariant, favorites ? QVariantList{ doomed }
                                                                : QVariantList{ doomedRow })));
    QTRY_VERIFY(dialog->property("visible").toBool());
    clickItem(confirm);
    QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(doomed), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(model->property("count").toInt(), 119, 10000);
    QTest::qWait(700);
    const int keptRow = favorites ? favoritesModel->rowOfPath(kept)
                                 : browserModel->rowOfPath(kept);
    QVERIFY(keptRow >= 0);
    const QPointF after = pointAt(keptRow);
    const qreal contentAfter = list->property("contentY").toReal();
    QVERIFY2(qAbs(after.y() - before.y()) < 2,
             qPrintable(QStringLiteral("visible tile moved from %1 to %2 (contentY %3 -> %4)")
                            .arg(before.y()).arg(after.y())
                            .arg(contentBefore).arg(contentAfter)));
    if (onScreen) {
        // The next file slides into the gap and stays on screen.
        const int nextRow = favorites ? favoritesModel->rowOfPath(next)
                                      : browserModel->rowOfPath(next);
        const QPointF nextAfter = pointAt(nextRow);
        QVERIFY2(nextAfter.y() > 0 && nextAfter.y() <= beforeNext.y() + 1,
                 qPrintable(QStringLiteral("next tile went from %1 to %2")
                                .arg(beforeNext.y()).arg(nextAfter.y())));
    }
    for (int row = 0; row < model->property("count").toInt(); ++row)
        QVERIFY(pathAt(row) != doomed);
    QVERIFY(!dialog->property("visible").toBool());

    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::timelineKeepsYearHeaderClearOfDates()
{
    // A folder of a few months at date-level labels: the year the view starts
    // in used to be an ordinary label sitting half above the top edge, so the
    // newest year was cut in half. It is a pinned header now, and the strip
    // keeps the room for it - the first date is never pushed off the axis.
    pv::MediaModel model;
    model.setSortKey(QStringLiteral("created"));
    MediaItemListHelper items;
    for (int d = 0; d < 127; ++d) {
        for (int i = 0; i < 3; ++i) {
            auto item = media(m_directory.filePath(QStringLiteral("headroom-%1-%2.png").arg(d).arg(i)),
                              pv::Kind::Image);
            item.created = QDateTime(QDate(2026, 6, 13).addDays(d), QTime(10, i));
            items.append(item);
        }
    }
    model.setSortAscending(false);
    model.appendItems(items);
    model.finishScan();
    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_COMPARE(timeline->property("ticks").toList().size(), 127);
    QTRY_VERIFY(timeline->property("labelLevel").toString().startsWith(QStringLiteral("day")));

    const auto marks = timeline->property("marks").toList();
    QVERIFY(marks.size() > 4);
    const auto headerYear = marks.at(0).toMap();
    const auto headerMonth = marks.at(1).toMap();
    QVERIFY(headerYear.value(QStringLiteral("pinned")).toBool());
    QVERIFY(headerMonth.value(QStringLiteral("pinned")).toBool());
    QCOMPARE(headerYear.value(QStringLiteral("text")).toString(), QStringLiteral("2026"));
    QCOMPARE(headerMonth.value(QStringLiteral("text")).toString(), QStringLiteral("10月"));
    // Pinned rows sit at the very top, on their own rows, fully inside the axis.
    QVERIFY(headerYear.value(QStringLiteral("pinRow")).toInt() == 0);
    QVERIFY(headerMonth.value(QStringLiteral("pinRow")).toInt() == 1);

    // The newest date keeps its label, below the two header rows.
    const auto newest = marks.at(2).toMap();
    QCOMPARE(newest.value(QStringLiteral("text")).toString(), QStringLiteral("17日"));
    QVERIFY(!newest.value(QStringLiteral("pinned")).toBool());
    const qreal newestY = newest.value(QStringLiteral("y")).toReal()
                          - timeline->property("offset").toReal() - 8;
    QVERIFY2(newestY >= 36, qPrintable(QString::number(newestY)));

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::deletionKeepsScrollPosition_data()
{
    QTest::addColumn<bool>("headerAtTop");
    QTest::newRow("tile-anchor") << false;
    QTest::newRow("date-header-anchor") << true;
}

void UiTest::deletionKeepsScrollPosition()
{
    QFETCH(bool, headerAtTop);
    // Deleting the file at the top of the viewport used to send the list back to
    // the very first row: the layout anchored on that file, and once it was
    // gone the anchor was lost. The item that took its place keeps the place.
    pv::MediaModel model;
    model.setSortKey(QStringLiteral("created"));
    MediaItemListHelper items;
    for (int i = 0; i < 120; ++i) {
        auto item = media(m_directory.filePath(QStringLiteral("keepscroll-%1.png").arg(i)),
                          pv::Kind::Image);
        item.dimensions = QSize(600 + (i % 4) * 200, 400);
        item.created = QDateTime(QDate(2026, 1, 1).addDays(i / 4), QTime(9, i % 4));
        items.append(item);
    }
    model.setSortAscending(true);
    model.setGroupByDate(true);
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    grid->setProperty("topInset", 48);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *list = grid->findChild<QQuickItem *>(QStringLiteral("groupedList"));
    auto *layout = grid->findChild<pv::JustifiedLayout *>();
    QVERIFY(list && layout);
    QTRY_VERIFY(list->property("contentHeight").toReal() > 3000);

    qreal scrolled = 1800;
    if (headerAtTop) {
        layout->ensureItem(48);
        QTest::qWait(100);
        const int header = layout->rowOfItem(48) - 1;
        QVERIFY(layout->row(header).value(QStringLiteral("header")).toBool());
        QVERIFY(QMetaObject::invokeMethod(grid.get(), "revealIndex",
                                          Q_ARG(QVariant, QVariant::fromValue(list)),
                                          Q_ARG(QVariant, header), Q_ARG(QVariant, 0)));
        QTest::qWait(150);
        QVariant point;
        QVERIFY(QMetaObject::invokeMethod(grid.get(), "itemPoint",
                                          Q_RETURN_ARG(QVariant, point), Q_ARG(QVariant, 48)));
        list->setProperty("contentY", list->property("contentY").toReal()
                                      + point.toPointF().y() - 48 - 48);
        QTest::qWait(150);
        scrolled = list->property("contentY").toReal();
    }
    list->setProperty("contentY", scrolled);
    QTRY_COMPARE(list->property("contentY").toReal(), scrolled);
    QTest::qWait(150);

    QVariant topResult;
    QVERIFY(QMetaObject::invokeMethod(grid.get(), "topDisplayRow",
                                      Q_RETURN_ARG(QVariant, topResult)));
    int topRow = topResult.toInt();
    if (headerAtTop) {
        QVERIFY2(layout->row(topRow).value(QStringLiteral("header")).toBool(),
                 qPrintable(QStringLiteral("topRow=%1 y=%2 origin=%3 rowY=%4 headerY=%5")
                                .arg(topRow).arg(list->property("contentY").toReal())
                                .arg(list->property("originY").toReal()).arg(layout->rowY(topRow))
                                .arg(layout->rowY(layout->rowOfItem(48) - 1))));
        ++topRow;
    }
    const QVariantMap row = layout->row(topRow);
    QVERIFY2(row.value(QStringLiteral("count")).toInt() > 0, "no row at the top of the viewport");
    const QString doomed = model.pathAt(row.value(QStringLiteral("start")).toInt());
    QVERIFY(!doomed.isEmpty());

    // What the window does right before the files go.
    QVERIFY(QMetaObject::invokeMethod(grid.get(), "rememberTop", Qt::DirectConnection));
    QCOMPARE(grid->property("pendingTopPath").toString(), doomed);
    QVERIFY(QMetaObject::invokeMethod(grid.get(), "captureRemovalTiles", Qt::DirectConnection));
    if (headerAtTop)
        QTest::qWait(3100);
    model.removePaths({ doomed });
    QVERIFY(QMetaObject::invokeMethod(grid.get(), "completeRemoval", Qt::DirectConnection));
    // The cards glide into their new places instead of the list snapping.
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("removalGhosts").toList().size() > 0, 1500);
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("removalGhosts").toList().isEmpty(), 3000);
    QTest::qWait(150);

    const qreal after = list->property("contentY").toReal();
    QVERIFY2(after > scrolled - 600,
             qPrintable(QStringLiteral("jumped to %1 from %2").arg(after).arg(scrolled)));
    QVERIFY(after > 200);
    QCOMPARE(model.count(), 119);
    if (headerAtTop) {
        QVERIFY(QMetaObject::invokeMethod(grid.get(), "topDisplayRow",
                                          Q_RETURN_ARG(QVariant, topResult)));
        QVERIFY(layout->row(topResult.toInt()).value(QStringLiteral("header")).toBool());
    }

    window.close();
    QCoreApplication::processEvents();
}

void UiTest::collectionFoldersInSidebar()
{
    const QString rootDir = m_directory.filePath(QStringLiteral("sidebarfolders"));
    const QString albumDir = rootDir + QStringLiteral("/album");
    QDir(rootDir).mkpath(QStringLiteral("album"));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(60, 110, 40));
    const QString first = albumDir + QStringLiteral("/a.png");
    const QString second = albumDir + QStringLiteral("/b.png");
    QVERIFY(image.save(first));
    QVERIFY(image.save(second));

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    QCOMPARE(engine->rootObjects().size(), 1);
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Sidebar folders"));
    QVERIFY(collection > 0);
    QVERIFY(manager->addPaths(collection, {albumDir }));
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, collection)));

    // The folder is expanded into the pictures it holds.
    auto *favorites = qvariant_cast<pv::FavoritesItemModel *>(window->property("activeModel"));
    QVERIFY(favorites);
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 2, 5000);

    // The title bar search stays available and the date timeline shows up.
    auto *searchField = qobject_cast<QQuickItem *>(
        window->findChild<QObject *>(QStringLiteral("searchField")));
    QVERIFY(searchField);
    QVERIFY(searchField->isVisible());
    const auto timeline = visualItems(window->contentItem(), QStringLiteral("dateTimeline"));
    QVERIFY(!timeline.isEmpty());
    // Date grouping shows the timeline here just like in the browser.
    pv::AppSettings::instance()->setGroupByDate(true);
    QTRY_VERIFY(timeline.first()->isVisible());
    auto *groupTip = qobject_cast<QQuickItem *>(
        window->findChild<QObject *>(QStringLiteral("commandBarTitle")));
    QVERIFY(groupTip);
    QTRY_VERIFY(groupTip->isVisible());
    pv::AppSettings::instance()->setGroupByDate(false);
    // Sorting applies to the collection as a whole.
    pv::AppSettings::instance()->setSortKey(QStringLiteral("name"));
    pv::AppSettings::instance()->setSortAscending(false);
    QTRY_COMPARE(favorites->entryAt(0).value(QStringLiteral("fileName")).toString(),
                 QStringLiteral("b.png"));
    pv::AppSettings::instance()->setSortAscending(true);
    QTRY_COMPARE(favorites->entryAt(0).value(QStringLiteral("fileName")).toString(),
                 QStringLiteral("a.png"));

    // Expanding the collection in the sidebar lists the favored folder.
    const auto twists = visualItems(window->contentItem(), QStringLiteral("collectionTwisty"));
    QCOMPARE(twists.size(), 1);
    QTRY_VERIFY(twists.at(0)->isVisible());
    QCOMPARE(visualItems(window->contentItem(), QStringLiteral("collectionFolderRemove")).size(), 0);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      twists.at(0)->mapToScene(QPointF(twists.at(0)->width() / 2,
                                                       twists.at(0)->height() / 2)).toPoint());
    const auto removeButtons = visualItems(window->contentItem(),
                                           QStringLiteral("collectionFolderRemove"));
    QTRY_COMPARE(removeButtons.size(), 1);

    auto *removeButton = qobject_cast<QQuickItem *>(removeButtons.at(0));
    QVERIFY(removeButton);
    auto *folderRowItem = visualItems(window->contentItem(),
                                      QStringLiteral("collectionFolderRowItem")).value(0);
    QVERIFY(folderRowItem);
    // The button is there without any hovering, so it cannot blink away, and it
    // covers the row's full height so there is no dead gap next to it.
    QVERIFY(removeButton->isVisible());
    QCOMPARE(removeButton->height(), folderRowItem->height());
    QCOMPARE(removeButton->mapToItem(folderRowItem, QPointF(0, 0)).y(), 0.0);
    // Sliding the pointer across the row keeps its highlight on.
    QTest::mouseMove(window, folderRowItem->mapToScene(QPointF(40, folderRowItem->height() / 2)).toPoint());
    QTRY_VERIFY(folderRowItem->property("rowHovered").toBool());
    QVERIFY(removeButton->isVisible());

    // Hovering the row spells out the full folder path it stands for.
    auto *pathTip = folderRowItem->findChild<QObject *>(QStringLiteral("collectionFolderPathTip"));
    QVERIFY(pathTip);
    QCOMPARE(pathTip->property("folderPath").toString(), QDir::cleanPath(albumDir));
    QTRY_VERIFY(pathTip->property("visible").toBool());

    // The remove button has its own tip, and only one tip shows at a time.
    auto *removeTip = folderRowItem->findChild<QObject *>(
        QStringLiteral("collectionFolderRemoveTip"));
    QVERIFY(removeTip);
    QCOMPARE(removeTip->property("text").toString(),
             QStringLiteral("\u4ece\u6536\u85cf\u5939\u79fb\u51fa"));
    QTest::mouseMove(window, removeButton->mapToScene(QPointF(removeButton->width() / 2,
                                                              removeButton->height() / 2)).toPoint());
    QTRY_VERIFY(removeTip->property("visible").toBool());
    QVERIFY(!pathTip->property("visible").toBool());
    // Back over the row itself, the path tip returns.
    QTest::mouseMove(window, folderRowItem->mapToScene(QPointF(40, folderRowItem->height() / 2)).toPoint());
    QTRY_VERIFY(pathTip->property("visible").toBool());
    QVERIFY(!removeTip->property("visible").toBool());

    // The star removes a single picture from the collection...
    QVERIFY(QMetaObject::invokeMethod(window, "toggleFavorite", Q_ARG(QVariant, first)));
    QTRY_COMPARE(favorites->count(), 1);
    QCOMPARE(favorites->entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(second));
    QVERIFY(!manager->isPathIncluded(collection, first));
    // ...and puts it back.
    QVERIFY(QMetaObject::invokeMethod(window, "toggleFavorite", Q_ARG(QVariant, first)));
    QTRY_COMPARE(favorites->count(), 2);

    // Right-clicking the favored folder offers its own actions, and removing it
    // that way keeps the picture that was starred on its own.
    auto *folderMenu = window->findChild<QObject *>(QStringLiteral("collectionFolderMenu"));
    QVERIFY(folderMenu);
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier,
                      folderRowItem->mapToScene(QPointF(40, folderRowItem->height() / 2)).toPoint());
    QTRY_COMPARE(folderMenu->property("targetPath").toString(), QDir::cleanPath(albumDir));
    QCOMPARE(folderMenu->property("targetCollectionId").toInt(), collection);
    auto *menuRemove = folderMenu->findChild<QObject *>(QStringLiteral("collectionFolderMenuRemove"));
    QVERIFY(menuRemove);
    QTRY_VERIFY(menuRemove->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(menuRemove, "triggered"));
    QTRY_COMPARE(favorites->count(), 1);
    QCOMPARE(favorites->entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(first));
    QVERIFY(manager->folders(collection).isEmpty());

    QVERIFY(manager->removeCollection(collection));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::collectionSinglesView()
{
    // Files added to a collection one by one are not part of a favored folder,
    // so the sidebar gives them a fixed row of their own: clicking it lists
    // exactly those files, without the folders' contents.
    const QString albumDir = m_directory.filePath(QStringLiteral("singles-album"));
    QVERIFY(QDir().mkpath(albumDir));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(120, 90, 40));
    const QString inFolder = albumDir + QStringLiteral("/inside.png");
    QVERIFY(image.save(inFolder));
    // Outside the favored folder, and outside the temporary directory root: the
    // other tests count the pictures sitting there.
    const QString looseDir = m_directory.filePath(QStringLiteral("singles-loose"));
    QVERIFY(QDir().mkpath(looseDir));
    const QString looseA = looseDir + QStringLiteral("/loose-a.png");
    const QString looseB = looseDir + QStringLiteral("/loose-b.png");
    QVERIFY(image.save(looseA));
    QVERIFY(image.save(looseB));

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::AppSettings::instance()->setGroupByDate(false);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Singles"));
    QVERIFY(collection > 0);
    QVERIFY(manager->addPaths(collection, { albumDir, looseA, looseB }));
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, collection)));

    auto *favorites = qvariant_cast<pv::FavoritesItemModel *>(window->property("activeModel"));
    QVERIFY(favorites);
    // The whole collection: the folder's picture plus the two loose files.
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 3, 5000);
    QVERIFY(!favorites->singlesOnly());
    QTRY_COMPARE(manager->singleFileCount(collection), 2);

    // Expand this collection's own tree row (other collections may be left over
    // from earlier tests, so the row is found by id rather than by position).
    const QVariantList collections = manager->collections();
    int collectionIndex = -1;
    for (int i = 0; i < collections.size(); ++i) {
        if (collections.at(i).toMap().value(QStringLiteral("id")).toInt() == collection)
            collectionIndex = i;
    }
    QVERIFY(collectionIndex >= 0);
    auto twists = visualItems(window->contentItem(), QStringLiteral("collectionTwisty"));
    QVERIFY(collectionIndex < twists.size());
    QTRY_VERIFY(twists.at(collectionIndex)->isVisible());
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      twists.at(collectionIndex)
                          ->mapToScene(QPointF(twists.at(collectionIndex)->width() / 2,
                                               twists.at(collectionIndex)->height() / 2))
                          .toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(
        visualItems(window->contentItem(), QStringLiteral("collectionFolderRowItem")).size() == 1,
        5000);

    // The row is there even though the collection's folders are listed above it,
    // and it says how many files it stands for.
    const auto singlesRow = [window]() {
        return visualItems(window->contentItem(),
                           QStringLiteral("collectionSinglesRow")).value(0);
    };
    QTRY_VERIFY_WITH_TIMEOUT(singlesRow() != nullptr, 5000);
    QVERIFY(singlesRow()->isVisible());
    auto *folderRow = visualItems(window->contentItem(),
                                 QStringLiteral("collectionFolderRowItem")).value(0);
    QVERIFY(folderRow);
    // Above the folders: the fixed row always sits first, so the folders keep
    // their own ordering below it.
    QVERIFY(singlesRow()->mapToItem(window->contentItem(), QPointF(0, 0)).y()
            + singlesRow()->height()
            <= folderRow->mapToItem(window->contentItem(), QPointF(0, 0)).y());
    auto *count = singlesRow()->findChild<QObject *>(QStringLiteral("collectionSinglesCount"));
    QVERIFY(count);
    QCOMPARE(count->property("text").toString(), QStringLiteral("2"));

    // Clicking it lists only the loose files.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      singlesRow()->mapToScene(QPointF(40, singlesRow()->height() / 2)).toPoint());
    QTRY_VERIFY(favorites->singlesOnly());
    QTRY_COMPARE(favorites->count(), 2);
    QStringList shown;
    for (int row = 0; row < favorites->count(); ++row)
        shown.append(favorites->entryAt(row).value(QStringLiteral("path")).toString());
    shown.sort();
    QStringList expected = {QDir::cleanPath(looseA), QDir::cleanPath(looseB)};
    expected.sort();
    QCOMPARE(shown, expected);
    QVERIFY(window->property("favoritesMode").toBool());
    // There is nothing removed to show for these files, so that toggle is gone.
    auto *excludedButton = visualItems(window->contentItem(),
                                       QStringLiteral("showExcludedButton")).value(0);
    QVERIFY(excludedButton);
    QTRY_VERIFY(!excludedButton->isVisible());

    // Removing one from here drops the entry itself, not a folder's preference.
    QVERIFY(QMetaObject::invokeMethod(window, "removeFromCollection",
                                      Q_ARG(QVariant, QVariantList{favorites->rowOfPath(looseA)})));
    QTRY_COMPARE(favorites->count(), 1);
    QTRY_COMPARE(manager->singleFileCount(collection), 1);
    QCOMPARE(manager->itemCount(collection), 2);  // the folder and the other file

    // The folder still browses on its own, and leaves the singles view.
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionFolder",
                                      Q_ARG(QVariant, collection), Q_ARG(QVariant, albumDir)));
    QTRY_VERIFY(!favorites->singlesOnly());
    QTRY_COMPARE(favorites->count(), 1);

    // Back to the whole collection, both parts are listed again.
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, collection)));
    QTRY_COMPARE(favorites->count(), 2);
    QVERIFY(!favorites->singlesOnly());

    QVERIFY(manager->removeCollection(collection));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}



void UiTest::windowResizeGrips()
{
    // The window is frameless: its edges are hit-tested by grips in QML, and the
    // ones the window manager will not handle (left, top) are resized by the
    // shell object from screen coordinates.
    QTemporaryDir imageDirectory(QDir::currentPath() + QStringLiteral("/ui-test-resize-XXXXXX"));
    QVERIFY(imageDirectory.isValid());
    for (int i = 0; i < 16; ++i) {
        const QString path = imageDirectory.filePath(QStringLiteral("img%1.png").arg(i, 2, 10, QLatin1Char('0')));
        QImage image(160, 120, QImage::Format_RGB32);
        image.fill(QColor::fromHsv(i * 15, 180, 200));
        QVERIFY(image.save(path));
    }
    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({ imageDirectory.path() });
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTest::qWait(200);

    auto *resizer = window->findChild<QQuickItem *>(QStringLiteral("windowResizer"));
    QVERIFY(resizer);
    QVERIFY(resizer->isVisible());
    // A real resize would grab the pointer; only the hit test is checked here.
    resizer->setProperty("live", false);
    QSignalSpy requested(resizer, SIGNAL(resizeRequested(int)));

    const int w = int(resizer->width());
    const int h = int(resizer->height());
    struct Grip
    {
        const char *name;
        QPoint point;
        int edges;
    };
    const QList<Grip> grips = {
        { "resizeLeft", { 2, h / 2 }, 1 },
        { "resizeRight", { w - 2, h / 2 }, 4 },
        { "resizeTop", { w / 2, 2 }, 2 },
        { "resizeBottom", { w / 2, h - 2 }, 8 },
        { "resizeTopLeft", { 2, 2 }, 1 | 2 },
        { "resizeBottomLeft", { 2, h - 2 }, 1 | 8 },
        { "resizeBottomRight", { w - 2, h - 2 }, 4 | 8 },
        { "resizeTopRight", { w - 2, 2 }, 2 | 4 },
    };
    for (const Grip &grip : grips) {
        const int before = requested.count();
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, grip.point);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, grip.point);
        QTest::qWait(20);
        QVERIFY2(requested.count() == before + 1,
                 qPrintable(QStringLiteral("%1 did not start a resize (at %2,%3)")
                                .arg(QLatin1String(grip.name))
                                .arg(grip.point.x()).arg(grip.point.y())));
        QCOMPARE(requested.last().at(0).toInt(), grip.edges);
    }

    // The close button keeps its area: only the outermost corner is a grip.
    const int before = requested.count();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, QPoint(w - 20, 15));
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, QPoint(w - 20, 15));
    QTest::qWait(20);
    QCOMPARE(requested.count(), before);

    // While the window is dragged the grid keeps its arrangement; the tiles are
    // reflowed once, with the usual card animation, when the button comes up.
    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    QVERIFY(grid);
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("laidOutWidth").toReal() > 0, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("count").toInt() >= 10, 8000);
    QTRY_COMPARE_WITH_TIMEOUT(grid->property("laidOutWidth").toReal(),
                              grid->property("availableWidth").toReal(), 5000);
    const qreal laidOut = grid->property("laidOutWidth").toReal();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, QPoint(2, h / 2));
    QVERIFY(window->property("windowResizing").toBool());
    QCOMPARE(grid->property("frozenWidth").toReal(), laidOut);
    // A width change during the drag (here: the sidebar taking more room, which
    // is the same preview width the window resize moves) must not re-arrange
    // anything.
    pv::AppSettings::instance()->setSidebarWidth(300);
    QTest::qWait(150);
    QCOMPARE(grid->property("availableWidth").toReal(), laidOut);
    QCOMPARE(grid->property("laidOutWidth").toReal(), laidOut);
    // The release is what the shell reports (the window manager owns the pointer
    // during a native resize, so the grip never sees it).
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, QPoint(2, h / 2));
    QVERIFY(QMetaObject::invokeMethod(pv::ShellIntegration::instance(), "resizeFinished"));
    QVERIFY(!window->property("windowResizing").toBool());
    QCOMPARE(grid->property("frozenWidth").toReal(), 0.0);
    // ...then it catches up with the new width, animated rather than jumping.
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("availableWidth").toReal() != laidOut, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("reflowing").toBool(), 5000);
    QTRY_COMPARE_WITH_TIMEOUT(grid->property("laidOutWidth").toReal(),
                              grid->property("availableWidth").toReal(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!grid->property("reflowing").toBool(), 5000);
    pv::AppSettings::instance()->setSidebarWidth(220);

    // Dragging the left edge really moves the window's left side and keeps the
    // right one where it is. The pointer is given in screen coordinates, the way
    // the shell follows it.
    auto *shell = pv::ShellIntegration::instance();
    const QRect start = window->geometry();
    const QPoint cursor = start.center();
    shell->beginManualResize(window, 1, cursor);
    shell->updateManualResizeCursor(cursor - QPoint(48, 0));
    shell->endManualResize();
    QTRY_COMPARE(window->x(), start.x() - 48);
    QCOMPARE(window->width(), start.width() + 48);
    QCOMPARE(window->y(), start.y());
    QCOMPARE(window->height(), start.height());

    // The top-left corner moves both sides; dragging it inwards stops at the
    // minimum size instead of flipping the window.
    const QRect beforeCorner = window->geometry();
    shell->beginManualResize(window, 1 | 2, cursor);
    shell->updateManualResizeCursor(cursor + QPoint(10000, 10000));
    shell->endManualResize();
    QTRY_COMPARE(window->width(), window->minimumWidth());
    QCOMPARE(window->height(), window->minimumHeight());
    QCOMPARE(window->x() + window->width(), beforeCorner.x() + beforeCorner.width());
    QCOMPARE(window->y() + window->height(), beforeCorner.y() + beforeCorner.height());

    // Dragging it outwards grows the window from those two sides only.
    shell->beginManualResize(window, 1 | 2, cursor);
    shell->updateManualResizeCursor(cursor - QPoint(120, 90));
    shell->endManualResize();
    QTRY_COMPARE(window->width(), window->minimumWidth() + 120);
    QCOMPARE(window->height(), window->minimumHeight() + 90);

    window->close();
    QCoreApplication::processEvents();
}

void UiTest::sidebarResizeGrip()
{
    // The sidebar's right edge is a splitter: dragging it makes the panel wider
    // and the width is remembered.
    pv::AppSettings *settings = pv::AppSettings::instance();
    settings->saveRoots({});
    settings->setSidebarPinned(true);
    settings->setSidebarWidth(220);
    pv::Browser::setInitialPaths({});
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *host = window->findChild<QQuickItem *>(QStringLiteral("sidebarHost"));
    QVERIFY(host);
    QTRY_COMPARE(qRound(host->width()), 220);

    auto *grip = window->findChild<QQuickItem *>(QStringLiteral("sidebarResizeGrip"));
    QVERIFY(grip);
    QTRY_VERIFY(grip->isVisible());
    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    QVERIFY(grid);
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("laidOutWidth").toReal() > 0, 5000);
    const qreal laidOut = grid->property("laidOutWidth").toReal();
    const QPoint start = grip->mapToScene(QPointF(grip->width() / 2, grip->height() / 2)).toPoint();
    const QPoint end = start + QPoint(80, 0);
    const auto move = [&](const QPoint &point) {
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                              QPointF(window->mapToGlobal(point)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &moveEvent);
    };
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    move(start + QPoint(20, 0));
    move(end);
    QTRY_COMPARE(window->property("sidebarFullWidth").toInt(), 300);
    // Like a window resize, the grid keeps its arrangement for the whole drag
    // and re-arranges once, with the card animation, when the edge is released.
    QVERIFY(window->property("sidebarResizing").toBool());
    QCOMPARE(grid->property("availableWidth").toReal(), laidOut);
    QCOMPARE(grid->property("laidOutWidth").toReal(), laidOut);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    QVERIFY(!window->property("sidebarResizing").toBool());
    // The drag is written once, on release.
    QTRY_COMPARE(settings->sidebarWidth(), 300);
    QCOMPARE(window->property("sidebarWidthDrag").toInt(), 0);
    QTRY_VERIFY_WITH_TIMEOUT(grid->property("availableWidth").toReal() != laidOut, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(grid->property("laidOutWidth").toReal(),
                              grid->property("availableWidth").toReal(), 5000);

    // The grid gives up exactly the extra width.
    QTRY_COMPARE(qRound(host->width()), 300);
    // The panel inside follows too: its rows used to keep the old width, which
    // left a strip of empty panel next to them.
    auto *full = window->findChild<QQuickItem *>(QStringLiteral("sidebarFull"));
    QVERIFY(full);
    QTRY_COMPARE(qRound(full->width()), 300);
    auto *importRow = window->findChild<QQuickItem *>(QStringLiteral("importFavoritesRow"));
    QVERIFY(importRow);
    QTRY_VERIFY2(importRow->width() > 270,
                 qPrintable(QStringLiteral("row width %1").arg(importRow->width())));
    auto *spacer = window->findChild<QQuickItem *>(QStringLiteral("sidebarSpacer"));
    QVERIFY(spacer);
    QTRY_COMPARE(qRound(spacer->width()), 300);

    // It stops at the limits instead of collapsing the panel.
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier,
                      grip->mapToScene(QPointF(grip->width() / 2, grip->height() / 2)).toPoint());
    move(grip->mapToScene(QPointF(grip->width() / 2, grip->height() / 2)).toPoint()
         - QPoint(600, 0));
    QTRY_COMPARE(window->property("sidebarFullWidth").toInt(), 170);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier,
                        grip->mapToScene(QPointF(grip->width() / 2, grip->height() / 2)).toPoint());
    QTRY_COMPARE(settings->sidebarWidth(), 170);

    settings->setSidebarWidth(220);
    settings->setSidebarPinned(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::detailPaneStaysHiddenOnResize()
{
    // The pane is parked off-screen while closed. Resizing the window must not
    // slide it into view for a moment, which is what a position bound to the
    // window width did.
    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTest::qWait(200);

    auto *pane = window->findChild<QQuickItem *>(QStringLiteral("detailPane"));
    QVERIFY(pane);
    QVERIFY(!pane->isVisible());

    for (const int width : {1000, 1400, 1100, 1240}) {
        window->resize(width, window->height());
        // Sampled across the time the pane would have needed to slide.
        for (int step = 0; step < 30; ++step) {
            QCoreApplication::processEvents();
            QVERIFY2(!pane->isVisible(),
                     qPrintable(QStringLiteral("details pane showed at width %1").arg(width)));
            QTest::qWait(5);
        }
    }

    // Shown on request, and gone again once closed.
    window->setProperty("detailPath", m_video);
    window->setProperty("detailShown", true);
    QTRY_VERIFY(pane->isVisible());
    window->setProperty("detailShown", false);
    QTRY_VERIFY(!pane->isVisible());

    window->close();
    QCoreApplication::processEvents();
}

void UiTest::collectionExpansionIsRemembered()
{
    // A collection left open comes back open next time, and the others stay
    // closed.
    const QString albumA = m_directory.filePath(QStringLiteral("expand-a"));
    const QString albumB = m_directory.filePath(QStringLiteral("expand-b"));
    for (const QString &dir : { albumA, albumB })
        QVERIFY(QDir().mkpath(dir));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(90, 60, 130));
    QVERIFY(image.save(albumA + QStringLiteral("/a.png")));
    QVERIFY(image.save(albumB + QStringLiteral("/b.png")));

    pv::AppSettings *settings = pv::AppSettings::instance();
    settings->saveRoots({});
    settings->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});

    auto *manager = pv::FavoritesManager::instance();
    const int first = manager->createCollection(QStringLiteral("Expand A"));
    const int second = manager->createCollection(QStringLiteral("Expand B"));
    QVERIFY(first > 0 && second > 0);
    QVERIFY(manager->addPaths(first, { albumA }));
    QVERIFY(manager->addPaths(second, { albumB }));
    QVERIFY(!settings->isCollectionExpanded(first));
    QVERIFY(!settings->isCollectionExpanded(second));

    {
        // Leaked on purpose: see folderMenuTogglesRecursion().
        auto *engine = loadMainWindow();
        auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
        QTest::qWait(300);
        const auto twists = visualItems(window->contentItem(),
                                        QStringLiteral("collectionTwisty"));
        QVERIFY(twists.size() >= 2);
        // Nothing is expanded yet.
        QVERIFY(visualItems(window->contentItem(),
                            QStringLiteral("collectionFolderRowItem")).isEmpty());
        // Expand the first collection through its twisty.
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          twists.at(0)->mapToScene(QPointF(twists.at(0)->width() / 2,
                                                           twists.at(0)->height() / 2)).toPoint());
        QTRY_VERIFY_WITH_TIMEOUT(
            !visualItems(window->contentItem(),
                         QStringLiteral("collectionFolderRowItem")).isEmpty(), 5000);
        QTRY_VERIFY(settings->isCollectionExpanded(first));
        QVERIFY(!settings->isCollectionExpanded(second));
        if (window->activeFocusItem())
            window->activeFocusItem()->setFocus(false);
        window->close();
        QCoreApplication::processEvents();
    }

    // A fresh window starts from the stored state.
    {
        auto *engine = loadMainWindow();
        auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
        QVERIFY(window);
        QVERIFY(QTest::qWaitForWindowExposed(window));
        QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
        // Only the first collection's folder row is out.
        QTRY_VERIFY_WITH_TIMEOUT(
            visualItems(window->contentItem(),
                        QStringLiteral("collectionFolderRowItem")).size() == 1, 5000);
        auto *row = visualItems(window->contentItem(),
                                QStringLiteral("collectionFolderRowItem")).value(0);
        QVERIFY(row);
        auto *tip = row->findChild<QObject *>(QStringLiteral("collectionFolderPathTip"));
        QVERIFY(tip);
        QCOMPARE(tip->property("folderPath").toString(), QDir::cleanPath(albumA));

        // Collapsing it again is remembered as well.
        const auto twists = visualItems(window->contentItem(),
                                        QStringLiteral("collectionTwisty"));
        QVERIFY(!twists.isEmpty());
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          twists.at(0)->mapToScene(QPointF(twists.at(0)->width() / 2,
                                                           twists.at(0)->height() / 2)).toPoint());
        QTRY_VERIFY(!settings->isCollectionExpanded(first));
        QTRY_VERIFY(visualItems(window->contentItem(),
                                QStringLiteral("collectionFolderRowItem")).isEmpty());
        if (window->activeFocusItem())
            window->activeFocusItem()->setFocus(false);
        window->close();
        QCoreApplication::processEvents();
    }

    QVERIFY(manager->removeCollection(first));
    QVERIFY(manager->removeCollection(second));
    settings->setSidebarPinned(false);
}



void UiTest::collectionFolderTransfer()
{
    const QString albumDir = m_directory.filePath(QStringLiteral("xfer-album"));
    QVERIFY(QDir().mkpath(albumDir));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(90, 40, 120));
    const QString kept = albumDir + QStringLiteral("/kept.png");
    const QString hidden = albumDir + QStringLiteral("/hidden.png");
    QVERIFY(image.save(kept));
    QVERIFY(image.save(hidden));

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    // The first click on an inactive window would only activate it.
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *manager = pv::FavoritesManager::instance();
    const int source = manager->createCollection(QStringLiteral("Transfer A"));
    const int target = manager->createCollection(QStringLiteral("Transfer B"));
    QVERIFY(source > 0 && target > 0);
    QVERIFY(manager->addPaths(source, { albumDir }));
    QVERIFY(manager->setPathIncluded(source, hidden, false));
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, source)));

    // Expand the first collection so its folder row shows up.
    auto twists = visualItems(window->contentItem(), QStringLiteral("collectionTwisty"));
    QCOMPARE(twists.size(), 2);
    const auto clickItem = [window](QQuickItem *item) {
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          item->mapToScene(QPointF(item->width() / 2,
                                                   item->height() / 2)).toPoint());
    };
    // The sidebar tree is rebuilt asynchronously, so always look rows up again.
    const auto folderRow = [window]() {
        return visualItems(window->contentItem(),
                           QStringLiteral("collectionFolderRowItem")).value(0);
    };
    QTest::mouseMove(window, QPoint(120, 200));
    QTest::qWait(250);
    clickItem(twists.at(0));
    QTRY_VERIFY_WITH_TIMEOUT(folderRow() != nullptr, 5000);
    QTRY_VERIFY(folderRow()->isVisible());

    // Clicking a favored folder browses that folder alone but stays inside the
    // collection, so the file removed from it stays hidden.
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      folderRow()->mapToScene(QPointF(40, folderRow()->height() / 2)).toPoint());
    QTRY_VERIFY(window->property("favoritesMode").toBool());
    QCOMPARE(window->property("scopedFolderPath").toString(), QDir::cleanPath(albumDir));
    auto *browserModel = qvariant_cast<pv::FavoritesItemModel *>(window->property("activeModel"));
    QVERIFY(browserModel);
    QTRY_COMPARE(browserModel->count(), 1);
    QCOMPARE(browserModel->entryAt(0).value(QStringLiteral("path")).toString(),
             QDir::cleanPath(kept));

    // Back in the collection, dragging the folder row onto the other collection
    // moves it there, its hidden file included.
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, source)));
    QTRY_VERIFY(window->property("favoritesMode").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(folderRow() != nullptr, 5000);
    QTRY_VERIFY(folderRow()->isVisible());
    const auto collectionRows = visualItems(window->contentItem(),
                                            QStringLiteral("collectionRow"));
    QCOMPARE(collectionRows.size(), 2);
    const QPoint start =
        folderRow()->mapToScene(QPointF(40, folderRow()->height() / 2)).toPoint();
    const QPoint end =
        collectionRows.at(1)->mapToScene(QPointF(60, collectionRows.at(1)->height() / 2)).toPoint();
    const auto dragMove = [&](const QPoint &point) {
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                              QPointF(window->mapToGlobal(point)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &moveEvent);
    };
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    dragMove(start + QPoint(0, 8));
    dragMove(end);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    QTRY_COMPARE(manager->folders(target).size(), 1);
    QTRY_COMPARE(manager->folders(source).size(), 0);
    QVERIFY(!manager->isPathIncluded(target, hidden));
    QVERIFY(manager->isPathIncluded(target, kept));

    // Dragging it back keeps the hidden file hidden.
    twists = visualItems(window->contentItem(), QStringLiteral("collectionTwisty"));
    QCOMPARE(twists.size(), 2);
    clickItem(twists.at(1));
    QTRY_VERIFY_WITH_TIMEOUT(folderRow() != nullptr, 5000);
    QTRY_VERIFY(folderRow()->isVisible());
    // The move rebuilt the tree; give the rows their places back before aiming
    // at them, or the drag ends in empty space.
    QTRY_VERIFY_WITH_TIMEOUT(folderRow()->y() > 0, 5000);
    QTest::qWait(150);
    const QPoint backStart =
        folderRow()->mapToScene(QPointF(40, folderRow()->height() / 2)).toPoint();
    // The tree was rebuilt by the move, so the rows have to be looked up again.
    const auto sourceRow = visualItems(window->contentItem(),
                                       QStringLiteral("collectionRow")).value(0);
    QVERIFY(sourceRow);
    QTRY_VERIFY_WITH_TIMEOUT(sourceRow->width() > 0, 5000);
    const QPoint backEnd =
        sourceRow->mapToScene(QPointF(60, sourceRow->height() / 2)).toPoint();
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, backStart);
    dragMove(backStart + QPoint(0, 8));
    dragMove(backEnd);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, backEnd);
    QTRY_COMPARE(manager->folders(target).size(), 0);
    QTRY_COMPARE(manager->folders(source).size(), 1);
    QVERIFY(!manager->isPathIncluded(source, hidden));

    // The collection grid shows the folder's media minus the hidden one.
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, source)));
    auto *favorites = qvariant_cast<pv::FavoritesItemModel *>(
        window->property("activeModel"));
    QVERIFY(favorites);
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 1, 5000);
    QCOMPARE(favorites->entryAt(0).value(QStringLiteral("path")).toString(),
             QDir::cleanPath(kept));

    // Right-click offers a copy into another collection, rules included.
    QTRY_VERIFY_WITH_TIMEOUT(folderRow() != nullptr, 5000);
    QTRY_VERIFY(folderRow()->isVisible());
    QTest::mouseClick(window, Qt::RightButton, Qt::NoModifier,
                      folderRow()->mapToScene(QPointF(40, folderRow()->height() / 2)).toPoint());
    auto *menu = window->findChild<QObject *>(QStringLiteral("collectionFolderMenu"));
    QVERIFY(menu);
    QTRY_COMPARE(menu->property("targetCollectionId").toInt(), source);
    auto *copyItem = menu->findChild<QObject *>(QStringLiteral("collectionFolderMenuCopy"));
    QVERIFY(copyItem);
    QVERIFY(QMetaObject::invokeMethod(copyItem, "triggered"));
    auto *picker = window->findChild<QObject *>(QStringLiteral("collectionPicker"));
    QVERIFY(picker);
    QTRY_VERIFY(picker->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(picker, "picked", Q_ARG(int, target)));
    QVERIFY(QMetaObject::invokeMethod(picker, "close"));
    QTRY_COMPARE(manager->folders(target).size(), 1);
    QCOMPARE(manager->folders(source).size(), 1);
    QVERIFY(!manager->isPathIncluded(target, hidden));

    QVERIFY(manager->removeCollection(source));
    QVERIFY(manager->removeCollection(target));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::excludedFilesViewToggles()
{
    const QString albumDir = m_directory.filePath(QStringLiteral("excluded-album"));
    QVERIFY(QDir().mkpath(albumDir));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(120, 60, 40));
    const QString kept = albumDir + QStringLiteral("/kept.png");
    const QString hidden = albumDir + QStringLiteral("/hidden.png");
    QVERIFY(image.save(kept));
    QVERIFY(image.save(hidden));

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Excluded view"));
    QVERIFY(collection > 0);
    QVERIFY(manager->addPaths(collection, { albumDir }));
    QVERIFY(manager->setPathIncluded(collection, hidden, false));
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, collection)));

    auto *favorites = qvariant_cast<pv::FavoritesItemModel *>(window->property("activeModel"));
    QVERIFY(favorites);
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 1, 5000);
    QCOMPARE(favorites->entryAt(0).value(QStringLiteral("path")).toString(), QDir::cleanPath(kept));

    // A collection can take its files back out and also delete them.
    auto *tools = window->findChild<QObject *>(QStringLiteral("gridTools"));
    QVERIFY(tools);
    auto *deleteFromCollection =
        window->findChild<QObject *>(QStringLiteral("deleteSelectionButton"));
    auto *deleteFiles = window->findChild<QObject *>(QStringLiteral("deleteFilesButton"));
    QVERIFY(deleteFromCollection && deleteFiles);
    favorites->selectRow(0);
    QTRY_VERIFY(tools->property("selectionMode").toBool());
    QTRY_VERIFY(deleteFromCollection->property("visible").toBool());
    QCOMPARE(deleteFromCollection->property("label").toString(), QStringLiteral("从收藏夹移除"));
    QTRY_VERIFY(deleteFiles->property("visible").toBool());
    QCOMPARE(deleteFiles->property("label").toString(), QStringLiteral("删除文件"));
    QVERIFY(QMetaObject::invokeMethod(window, "clearSelection"));

    // The button swaps the grid to the files removed from the collection.
    auto *button = window->findChild<QObject *>(QStringLiteral("showExcludedButton"));
    QVERIFY(button);
    QTRY_VERIFY(button->property("visible").toBool());
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 1, 5000);
    QCOMPARE(favorites->entryAt(0).value(QStringLiteral("path")).toString(),
             QDir::cleanPath(hidden));
    QVERIFY(button->property("checked").toBool());

    // Everything listed there is already out of the collection, so only
    // deleting the files is left.
    favorites->selectRow(0);
    QTRY_VERIFY(tools->property("selectionMode").toBool());
    QTRY_VERIFY(!deleteFromCollection->property("visible").toBool());
    QVERIFY(deleteFiles->property("visible").toBool());

    // Restoring the selected file puts it back into the collection, so it
    // leaves the removed view on its own.
    QVERIFY(QMetaObject::invokeMethod(tools, "addSelectionClicked"));
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 0, 5000);
    QVERIFY(manager->isPathIncluded(collection, hidden));

    // Back to the full list, which now shows both files.
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 2, 5000);
    QVERIFY(!button->property("checked").toBool());

    // Deleting a tile of a collection removes the file itself.
    QVERIFY(manager->setPathIncluded(collection, hidden, false));
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 1, 5000);
    QVERIFY(QMetaObject::invokeMethod(button, "clicked"));
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 1, 5000);
    QCOMPARE(favorites->entryAt(0).value(QStringLiteral("path")).toString(),
             QDir::cleanPath(hidden));
    favorites->selectRow(0);
    QTRY_VERIFY(tools->property("selectionMode").toBool());
    QVERIFY(QMetaObject::invokeMethod(deleteFiles, "clicked"));
    // Deleting asks first; the file only goes after the confirmation.
    auto *confirmDialog = window->findChild<QObject *>(QStringLiteral("deleteConfirmDialog"));
    auto *confirmButton = confirmDialog
        ? qobject_cast<QQuickItem *>(confirmDialog->findChild<QObject *>(
              QStringLiteral("deleteConfirmButton"))) : nullptr;
    QVERIFY(confirmDialog && confirmButton);
    QTRY_VERIFY(confirmDialog->property("visible").toBool());
    QVERIFY(QFile::exists(hidden));
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      confirmButton->mapToScene(QPointF(confirmButton->width() / 2,
                                                       confirmButton->height() / 2)).toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(!QFile::exists(hidden), 10000);
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 0, 10000);

    QVERIFY(manager->removeCollection(collection));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::collectionFolderDragAcrossCollections()
{
    const QString firstDir = m_directory.filePath(QStringLiteral("across-a"));
    const QString secondDir = m_directory.filePath(QStringLiteral("across-b"));
    QVERIFY(QDir().mkpath(firstDir));
    QVERIFY(QDir().mkpath(secondDir));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(50, 120, 90));
    const QString kept = firstDir + QStringLiteral("/kept.png");
    const QString hidden = firstDir + QStringLiteral("/hidden.png");
    QVERIFY(image.save(kept));
    QVERIFY(image.save(hidden));
    QVERIFY(image.save(secondDir + QStringLiteral("/other.png")));

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *manager = pv::FavoritesManager::instance();
    const int source = manager->createCollection(QStringLiteral("Across source"));
    const int target = manager->createCollection(QStringLiteral("Across target"));
    QVERIFY(source > 0 && target > 0);
    QVERIFY(manager->addPaths(source, { firstDir }));
    QVERIFY(manager->addPaths(target, { secondDir }));
    QVERIFY(manager->setPathIncluded(source, hidden, false));
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, source)));

    // Both trees expanded, so the target can also be hit on its folder row.
    QTest::mouseMove(window, QPoint(120, 200));
    QTest::qWait(250);
    auto twists = visualItems(window->contentItem(), QStringLiteral("collectionTwisty"));
    QTRY_COMPARE(twists.size(), 2);
    const auto clickItem = [window](QQuickItem *item) {
        QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                          item->mapToScene(QPointF(item->width() / 2,
                                                   item->height() / 2)).toPoint());
    };
    clickItem(twists.at(0));
    clickItem(twists.at(1));
    const auto folderRows = [window]() {
        return visualItems(window->contentItem(),
                           QStringLiteral("collectionFolderRowItem"));
    };
    QTRY_COMPARE_WITH_TIMEOUT(folderRows().size(), 2, 5000);
    QVERIFY(folderRows().at(1)->isVisible());

    auto *barObject = window->findChild<QObject *>(QStringLiteral("sidebar"));
    QVERIFY(barObject);
    // Start the drag by hand and hover the target's folder row: the blue line
    // has to leave the source collection and show up there.
    QVERIFY(QMetaObject::invokeMethod(barObject, "beginFolderEntryDrag",
                                      Q_ARG(QVariant, source),
                                      Q_ARG(QVariant, QDir::cleanPath(firstDir)),
                                      Q_ARG(QVariant, QPointF(0, 0)),
                                      Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, 1)));
    QQuickItem *targetFolderRow = nullptr;
    QTRY_VERIFY_WITH_TIMEOUT((targetFolderRow = folderRows().at(1)) != nullptr
                                 && targetFolderRow->isVisible(), 5000);
    QVERIFY(QMetaObject::invokeMethod(
        barObject, "updateFolderEntryDrag",
        Q_ARG(QVariant, targetFolderRow->mapToScene(QPointF(40,
                                                             targetFolderRow->height() / 2)))));
    QCOMPARE(barObject->property("folderEntryDropCollection").toInt(), target);
    QVERIFY(barObject->property("folderEntryReorderVisible").toBool());

    auto *indicator =
        window->findChild<QQuickItem *>(QStringLiteral("collectionFolderDropIndicator"));
    QVERIFY(indicator);
    QTRY_VERIFY(indicator->isVisible());
    // It marks the end of the target's folder list: at the bottom edge of that
    // row, not under the collection header any more.
    const double lineY = indicator->mapToScene(QPointF(0, 1)).y();
    const double rowBottom =
        targetFolderRow->mapToScene(QPointF(0, targetFolderRow->height())).y();
    QVERIFY(lineY > rowBottom - 3);
    QVERIFY(lineY > targetFolderRow->mapToScene(QPointF(0, 0)).y() + 10);

    QVERIFY(QMetaObject::invokeMethod(barObject, "endFolderEntryDrag"));
    QTRY_COMPARE(manager->folders(target).size(), 2);
    QCOMPARE(manager->folders(source).size(), 0);
    // The files removed from it travel along.
    QVERIFY(!manager->isPathIncluded(target, hidden));
    QVERIFY(manager->isPathIncluded(target, kept));

    QVERIFY(manager->removeCollection(source));
    QVERIFY(manager->removeCollection(target));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::collectionFolderReorder()
{
    QStringList dirs;
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(70, 110, 140));
    for (const QString &name : { QStringLiteral("srt-a"), QStringLiteral("srt-b"),
                                 QStringLiteral("srt-c") }) {
        const QString dir = m_directory.filePath(name);
        QVERIFY(QDir().mkpath(dir));
        QVERIFY(image.save(dir + QStringLiteral("/one.png")));
        dirs << QDir::cleanPath(dir);
    }

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QVERIFY(QTest::qWaitForWindowActive(window));

    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Reorder collection"));
    QVERIFY(collection > 0);
    QVERIFY(manager->addPaths(collection, dirs));
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, collection)));

    // Expand the collection so its three folder rows show up.
    auto twists = visualItems(window->contentItem(), QStringLiteral("collectionTwisty"));
    QCOMPARE(twists.size(), 1);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      twists.at(0)->mapToScene(QPointF(twists.at(0)->width() / 2,
                                                       twists.at(0)->height() / 2)).toPoint());
    const auto folderRows = [window]() {
        return visualItems(window->contentItem(),
                           QStringLiteral("collectionFolderRowItem"));
    };
    QTRY_COMPARE_WITH_TIMEOUT(folderRows().size(), 3, 5000);
    QTRY_VERIFY(folderRows().at(2)->isVisible());

    // Dragging the first row past the last one reorders the collection.
    auto *first = folderRows().at(0);
    auto *last = folderRows().at(2);
    const QPoint start = first->mapToScene(QPointF(40, first->height() / 2)).toPoint();
    const QPoint end = last->mapToScene(QPointF(40, last->height() / 2)).toPoint();
    const auto move = [&](const QPoint &point) {
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                              QPointF(window->mapToGlobal(point)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &moveEvent);
    };
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    move(start + QPoint(0, 10));
    move(end);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);

    const auto order = [&]() {
        QStringList paths;
        for (const QVariant &entry : manager->folders(collection))
            paths << entry.toMap().value(QStringLiteral("path")).toString();
        return paths;
    };
    QTRY_COMPARE(order(), (QStringList{ dirs.at(1), dirs.at(2), dirs.at(0) }));

    QVERIFY(manager->removeCollection(collection));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::sidebarRailAndFolderOrder()
{
    const QString first = m_directory.filePath(QStringLiteral("order-a"));
    const QString second = m_directory.filePath(QStringLiteral("order-b"));
    QDir(first).mkpath(QStringLiteral("."));
    QDir(second).mkpath(QStringLiteral("."));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(60, 120, 90));
    QVERIFY(image.save(first + QStringLiteral("/a.png")));
    QVERIFY(image.save(second + QStringLiteral("/b.png")));

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(false);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTest::mouseMove(window, QPoint(700, 400));

    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    const auto rootPaths = [&]() {
        QStringList paths;
        for (const QVariant &entry : controller->property("roots").toList())
            paths << entry.toMap().value(QStringLiteral("path")).toString();
        return paths;
    };
    // Drop the default Pictures root so the list only holds the test folders.
    for (const QString &path : rootPaths())
        QVERIFY(QMetaObject::invokeMethod(controller, "removeRoot", Q_ARG(QString, path)));
    QTRY_COMPARE(rootPaths().size(), 0);
    QVERIFY(QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, first)));
    QVERIFY(QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, second)));
    QTRY_COMPARE(rootPaths().size(), 2);
    const QStringList original{ QDir::cleanPath(first), QDir::cleanPath(second) };
    QCOMPARE(rootPaths(), original);

    // Collapsed, the sidebar is a rail of section icons.
    const auto railIcons = visualItems(window->contentItem(),
                                       QStringLiteral("railCollections"));
    QVERIFY(!railIcons.isEmpty());
    QTRY_VERIFY(railIcons.first()->isVisible());

    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    auto *spacer = window->findChild<QQuickItem *>(QStringLiteral("sidebarSpacer"));
    QVERIFY(grid && spacer);
    auto *layout = grid->findChild<pv::JustifiedLayout *>();
    QVERIFY(layout);
    QTest::qWait(300);
    const qreal unpinnedWidth = grid->width();
    QSignalSpy widthChanges(grid, &QQuickItem::widthChanged);
    QSignalSpy layoutChanges(layout, &pv::JustifiedLayout::layoutChanged);

    // The settings gear has to stay put while the sidebar widens, otherwise it
    // slides or blinks under the pointer that just clicked it.
    auto *railGear = visualItems(window->contentItem(),
                                 QStringLiteral("railSettings")).value(0);
    QVERIFY(railGear);
    QTRY_VERIFY(railGear->isVisible());
    auto *gear = visualItems(window->contentItem(),
                             QStringLiteral("sidebarSettingsGlyph")).value(0);
    QVERIFY(gear);
    QTRY_VERIFY(gear->isVisible());
    const auto centerOf = [](QQuickItem *item) {
        return item->mapToScene(QPointF(item->width() / 2, item->height() / 2));
    };
    const QPointF collapsedGear = centerOf(gear);
    // Collapsed, the gear shares the icon rail's axis with the section icons
    // and sits inside its own hit area.
    QCOMPARE(centerOf(railIcons.first()).x(), collapsedGear.x());
    QCOMPARE(centerOf(railGear).x(), collapsedGear.x());
    QCOMPARE(centerOf(railGear).y(), collapsedGear.y());
    QCOMPARE(gear->opacity(), 1.0);
    // One glyph serves both states; two copies faded past each other and made
    // the icon blink.
    QCOMPARE(visualItems(window->contentItem(),
                         QStringLiteral("sidebarSettingsGlyph")).size(), 1);

    // Across a resize the glyph must not drift or dim, which is what made the
    // toggle look like it stuttered. The preview must never be squeezed to fake
    // an in-between width either: tiles keep their aspect ratio.
    const auto sceneWidthOf = [](QQuickItem *item) {
        const QPointF left = item->mapToScene(QPointF(0, 0));
        const QPointF right = item->mapToScene(QPointF(item->width(), 0));
        return right.x() - left.x();
    };
    auto *sidebarHost = window->findChild<QQuickItem *>(QStringLiteral("sidebarHost"));
    QVERIFY(sidebarHost);
    const auto sampleGlyph = [&](const char *what) {
        QElapsedTimer clock;
        clock.start();
        int samples = 0;
        while (clock.elapsed() < 240) {
            const QPointF now = centerOf(gear);
            QVERIFY2(now == collapsedGear,
                     qPrintable(QStringLiteral("%1: gear moved to %2,%3 from %4,%5")
                                    .arg(QLatin1String(what))
                                    .arg(now.x()).arg(now.y())
                                    .arg(collapsedGear.x()).arg(collapsedGear.y())));
            QCOMPARE(gear->opacity(), 1.0);
            QCOMPARE(railGear->opacity(), 1.0);
            // A horizontal Scale on the preview area would show up here: the
            // grid would then span more (or fewer) scene pixels than its own
            // width, and every thumbnail would be stretched.
            const qreal sceneWidth = sceneWidthOf(grid);
            QVERIFY2(qAbs(sceneWidth - grid->width()) < 0.5,
                     qPrintable(QStringLiteral("%1: preview scaled from %2 to %3 px")
                                    .arg(QLatin1String(what))
                                    .arg(grid->width()).arg(sceneWidth)));
            // Keeping the grid wide mid-slide must not open a hole: its right
            // edge has to stay past the window edge and its left edge flush with
            // the sidebar (only the grid's own 8px inset may show).
            const qreal gridLeft = grid->mapToScene(QPointF(0, 0)).x();
            const qreal hostRight = sidebarHost->mapToScene(
                QPointF(sidebarHost->width(), 0)).x();
            QVERIFY2(gridLeft - hostRight <= 9.0,
                     qPrintable(QStringLiteral("%1: hole of %2 px before the preview")
                                    .arg(QLatin1String(what)).arg(gridLeft - hostRight)));
            QVERIFY2(gridLeft + sceneWidth >= window->width() - 9.0,
                     qPrintable(QStringLiteral("%1: preview ends at %2, window is %3")
                                    .arg(QLatin1String(what))
                                    .arg(gridLeft + sceneWidth).arg(window->width())));
            ++samples;
            QTest::qWait(15);
        }
        QVERIFY(samples > 3);
    };

    // Open it through the pin toggle: stand-in cards glide into the new
    // arrangement while the re-bound cells stay hidden, then hand back.
    auto *cards = window->findChild<QQuickItem *>(QStringLiteral("groupedList"));
    auto *reflowLayer = window->findChild<QQuickItem *>(QStringLiteral("reflowLayer"));
    QVERIFY(cards && reflowLayer);
    QVERIFY(!reflowLayer->isVisible());
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    QVERIFY(window->property("sidebarPinned").toBool());
    QTRY_VERIFY(grid->property("reflowing").toBool());
    QVERIFY(reflowLayer->isVisible());
    QCOMPARE(visualItems(reflowLayer, QStringLiteral("reflowGhost")).size(), 2);
    QTRY_VERIFY(!grid->property("reflowing").toBool());
    QVERIFY(!reflowLayer->isVisible());
    QCOMPARE(cards->opacity(), 1.0);
    sampleGlyph("expanding");
    const auto row0 = visualItems(window->contentItem(), QStringLiteral("sidebarFolderRow_0"));
    const auto row1 = visualItems(window->contentItem(), QStringLiteral("sidebarFolderRow_1"));
    QVERIFY(!row0.isEmpty() && !row1.isEmpty());
    QTRY_VERIFY(row1.first()->isVisible());
    QTRY_VERIFY(!railIcons.first()->isVisible());
    QTRY_COMPARE(spacer->width(), qreal(220));
    QCOMPARE(grid->width(), unpinnedWidth - 173);
    QCOMPARE(widthChanges.count(), 1);
    QCOMPARE(layoutChanges.count(), 1);
    // The narrower preview keeps the configured card height - in every row,
    // including the short trailing one.
    {
        int rows = 0;
        for (int r = 0; r < layout->rowCount(); ++r) {
            const QVariantMap row = layout->row(r);
            if (row.value(QStringLiteral("header")).toBool())
                continue;
            ++rows;
            QCOMPARE(row.value(QStringLiteral("tileHeight")).toInt(),
                     pv::AppSettings::instance()->thumbRowHeight());
        }
        QVERIFY(rows > 0);
    }

    // Expanded, the same glyph must not move or dim: one item is shared by both
    // states instead of two copies fading past each other.
    QCOMPARE(centerOf(gear), collapsedGear);
    QCOMPARE(gear->opacity(), 1.0);

    // Importing belongs to the collections above the folder list.
    auto *importRow = visualItems(window->contentItem(),
                                  QStringLiteral("importFavoritesRow")).value(0);
    QVERIFY(importRow);
    QTRY_VERIFY(importRow->isVisible());
    QVERIFY(importRow->mapToScene(QPointF(0, 0)).y()
            < row0.first()->mapToScene(QPointF(0, 0)).y());

    // Hovering a folder row shows the whole path; the row only fits the name.
    auto *pathTip = row0.first()->findChild<QObject *>(QStringLiteral("sidebarFolderPathTip"));
    QVERIFY(pathTip);
    QCOMPARE(pathTip->property("folderPath").toString(), original.at(0));
    QTest::mouseMove(window, row0.first()->mapToScene(QPointF(40, row0.first()->height() / 2)).toPoint());
    QTRY_VERIFY_WITH_TIMEOUT(pathTip->property("visible").toBool(), 8000);
    QTest::mouseMove(window, QPoint(700, 400));
    QTRY_VERIFY(!pathTip->property("visible").toBool());

    // Dragging the second folder one row up reorders (and persists) the list.
    QTest::qWait(250);  // let the sidebar expansion settle
    const QPoint start = row1.first()->mapToScene(QPointF(row1.first()->width() / 2,
                                                          row1.first()->height() / 2)).toPoint();
    const QPoint end = start - QPoint(0, 40);
    const auto dragMove = [&](const QPoint &point) {
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                              QPointF(window->mapToGlobal(point)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &moveEvent);
    };
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    dragMove(start - QPoint(0, 12));
    dragMove(end);
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    QTRY_COMPARE(rootPaths(), QStringList({ original.at(1), original.at(0) }));
    const QVariantList saved = pv::AppSettings::instance()->loadRoots();
    QCOMPARE(saved.size(), 2);
    QCOMPARE(saved.value(0).toMap().value(QStringLiteral("path")).toString(), original.at(1));

    // Unpinning under the pointer keeps the sidebar floating until it leaves.
    auto *pin = visualItems(window->contentItem(), QStringLiteral("sidebarPin")).value(0);
    QVERIFY(pin);
    QTest::mouseMove(window, pin->mapToScene(QPointF(pin->width() / 2,
                                                    pin->height() / 2)).toPoint());
    // Reordering rescans the folders; let that settle before counting.
    QTRY_VERIFY(!controller->property("busy").toBool());
    QTest::qWait(300);
    widthChanges.clear();
    layoutChanges.clear();
    QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
    sampleGlyph("collapsing");
    QTRY_COMPARE(spacer->width(), qreal(48));
    QVERIFY(window->property("sidebarOpen").toBool());
    QCOMPARE(grid->width(), unpinnedWidth);
    QCOMPARE(widthChanges.count(), 1);
    QCOMPARE(layoutChanges.count(), 1);
    QTest::mouseMove(window, QPoint(700, 400));
    QTRY_VERIFY(!window->property("sidebarOpen").toBool());

    // A reversal mid-animation still reaches the final layout.
    pv::AppSettings::instance()->setSidebarPinned(true);
    QTest::qWait(40);
    pv::AppSettings::instance()->setSidebarPinned(false);
    QTRY_COMPARE(spacer->width(), qreal(48));
    QCOMPARE(grid->width(), unpinnedWidth);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::externalOpenAndTempFolders()
{
    const QString saved = m_directory.filePath(QStringLiteral("open-saved"));
    const QString other = m_directory.filePath(QStringLiteral("open-other"));
    QDir(saved).mkpath(QStringLiteral("."));
    QDir(other).mkpath(QStringLiteral("."));
    QImage image(120, 90, QImage::Format_RGB32);
    image.fill(QColor(70, 110, 150));
    const QString savedFile = saved + QStringLiteral("/one.png");
    QVERIFY(image.save(savedFile));
    QVERIFY(image.save(other + QStringLiteral("/two.png")));

    pv::AppSettings *settings = pv::AppSettings::instance();
    settings->saveRoots({});
    settings->setSidebarPinned(true);
    settings->setRememberOpenedFolder(false);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    const auto pathList = [](const QVariant &value) {
        QStringList paths;
        for (const QVariant &entry : value.toList())
            paths << entry.toMap().value(QStringLiteral("path")).toString();
        return paths;
    };
    // Drop the default Pictures root.
    for (const QString &path : pathList(controller->property("roots")))
        QVERIFY(QMetaObject::invokeMethod(controller, "removeRoot", Q_ARG(QString, path)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 0);

    // "Don't remember": the folder joins the list unpinned, so it goes away with
    // the app instead of being saved.
    QVERIFY(QMetaObject::invokeMethod(controller, "openExternalPath",
                                      Q_ARG(QString, savedFile)));
    QTRY_COMPARE(pathList(controller->property("tempRoots")).size(), 1);
    QCOMPARE(pathList(controller->property("tempRoots")).first(), QDir::cleanPath(saved));
    QCOMPARE(pathList(controller->property("roots")).size(), 0);
    QVERIFY(settings->loadRoots().isEmpty());

    const auto rowByName = [window](const QString &name) {
        return visualItems(window->contentItem(), name).value(0);
    };
    auto *folderRow = rowByName(QStringLiteral("sidebarFolderRow_0"));
    QVERIFY(folderRow);
    QTRY_VERIFY(folderRow->isVisible());

    // The pin is found on the row itself: while the folder is not saved it is
    // hidden until the row is hovered, so it would not show up in a search for
    // visible items.
    const auto pinItem = [&]() -> QQuickItem * {
        auto *row = rowByName(QStringLiteral("sidebarFolderRow_0"));
        return row ? row->findChild<QQuickItem *>(QStringLiteral("folderPinButton_0")) : nullptr;
    };
    QTRY_VERIFY_WITH_TIMEOUT(pinItem() != nullptr, 5000);
    QVERIFY(!pinItem()->isVisible());
    const auto strikeVisible = [&]() {
        auto *strike = pinItem() ? pinItem()->findChild<QQuickItem *>(
                             QStringLiteral("folderPinStrike")) : nullptr;
        return strike && strike->isVisible();
    };

    // Its row spells out the full path on hover, like a saved folder row.
    auto *pathTip = folderRow->findChild<QObject *>(QStringLiteral("sidebarFolderPathTip"));
    QVERIFY(pathTip);
    QCOMPARE(pathTip->property("folderPath").toString(), QDir::cleanPath(saved));

    // Clicking the pin pins it: the pin then shows without hovering, filled, and
    // the list writes it down. (Sent through the pin's own signal: its place
    // depends on the sidebar finishing its slide, and hover cannot be driven
    // reliably from a test window, both covered by the rendering check instead.)
    QCOMPARE(pinItem()->property("glyph").toString(), QStringLiteral("\uE718"));
    QVERIFY(!pinItem()->property("pinned").toBool());
    QVERIFY(QMetaObject::invokeMethod(pinItem(), "clicked"));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 1);
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QCOMPARE(settings->loadRoots().size(), 1);
    QTRY_VERIFY_WITH_TIMEOUT(pinItem() && pinItem()->property("pinned").toBool(), 5000);
    QVERIFY(pinItem()->isVisible());
    QCOMPARE(pinItem()->property("glyph").toString(), QStringLiteral("\uE840"));
    // The struck-out pin is there for the hover, drawn across the pin: the pin
    // leans to the upper right, so the line goes the other way.
    auto *strike = pinItem()->findChild<QQuickItem *>(QStringLiteral("folderPinStrike"));
    QVERIFY(strike);
    QCOMPARE(strike->rotation(), 45.0);
    QVERIFY(!strikeVisible());

    // Clicking it again lets the folder go: it is not saved and the pin hides
    // again as soon as the row is not hovered.
    QVERIFY(QMetaObject::invokeMethod(pinItem(), "clicked"));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 0);
    QTRY_COMPARE(pathList(controller->property("tempRoots")).size(), 1);
    QVERIFY(settings->loadRoots().isEmpty());
    QTRY_VERIFY_WITH_TIMEOUT(pinItem() && !pinItem()->property("pinned").toBool(), 5000);
    QTRY_VERIFY_WITH_TIMEOUT(!pinItem()->isVisible(), 5000);

    // The row's context menu collects the whole folder, like a saved one. (Only
    // invoked directly from here on: the picker is modal, and its close leaves
    // synthetic clicks going to it.)
    const int collection = pv::FavoritesManager::instance()->createCollection(
        QStringLiteral("Temp folder collection"));
    QVERIFY(collection > 0);
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    auto *menu = window->findChild<QObject *>(QStringLiteral("folderMenu"));
    QVERIFY(menu);
    menu->setProperty("targetPath", saved);
    menu->setProperty("targetPinned", false);
    auto *favorite = menu->findChild<QObject *>(QStringLiteral("folderMenuFavorite"));
    QVERIFY(favorite);
    QVERIFY(QMetaObject::invokeMethod(favorite, "triggered"));
    QTRY_VERIFY(window->property("pickerPaths").toList().size() == 1);
    auto *picker = window->findChild<QObject *>(QStringLiteral("collectionPicker"));
    QVERIFY(picker);
    QVERIFY(QMetaObject::invokeMethod(picker, "picked", Q_ARG(int, collection)));
    QVERIFY(QMetaObject::invokeMethod(picker, "close"));
    QTRY_COMPARE(pv::FavoritesManager::instance()->itemCount(collection), 1);
    const QVariantMap favorited =
        pv::FavoritesManager::instance()->items(collection).value(0).toMap();
    QCOMPARE(QDir::cleanPath(favorited.value(QStringLiteral("path")).toString()),
             QDir::cleanPath(saved));
    QVERIFY(pv::FavoritesManager::instance()->removeCollection(collection));
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 1);

    // Opening the same folder again does not duplicate it.
    QVERIFY(QMetaObject::invokeMethod(controller, "openExternalPath",
                                      Q_ARG(QString, saved)));
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 1);

    // Pinning through the same path the button uses keeps the list consistent.
    QVERIFY(QMetaObject::invokeMethod(controller, "promoteTempRoot",
                                      Q_ARG(QString, saved)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 1);
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QCOMPARE(settings->loadRoots().size(), 1);

    // Opening a folder that is already saved never lands in the temp list.
    QVERIFY(QMetaObject::invokeMethod(controller, "openExternalPath",
                                      Q_ARG(QString, saved)));
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QCOMPARE(pathList(controller->property("roots")).size(), 1);

    // "Remember" saves the folder straight away.
    settings->setRememberOpenedFolder(true);
    const QString otherFile = other + QStringLiteral("/two.png");
    QVERIFY(QMetaObject::invokeMethod(controller, "openExternalPath",
                                      Q_ARG(QString, otherFile)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 2);
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QVERIFY(pathList(controller->property("roots")).contains(QDir::cleanPath(other)));
    QCOMPARE(settings->loadRoots().size(), 2);

    settings->setRememberOpenedFolder(true);
    settings->setOpenInNewWindow(false);
    QVERIFY(!settings->openInNewWindow());
    settings->setOpenInNewWindow(true);
    QVERIFY(pv::AppSettings::instance()->openInNewWindow());
    settings->setOpenInNewWindow(false);
    settings->setSidebarPinned(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::dragAndDropOpens()
{
    const QString extraDir = m_directory.filePath(QStringLiteral("drop-extra"));
    const QString fileDir = m_directory.filePath(QStringLiteral("drop-file"));
    for (const QString &dir : {extraDir, fileDir})
        QVERIFY(QDir().mkpath(dir));
    const auto writePng = [](const QString &path, QRgb color) {
        QImage image(40, 30, QImage::Format_RGB32);
        image.fill(QColor(color));
        return image.save(path);
    };
    QVERIFY(writePng(extraDir + QStringLiteral("/three.png"), qRgb(10, 80, 40)));
    const QString droppedFile = fileDir + QStringLiteral("/other.png");
    QVERIFY(writePng(droppedFile, qRgb(200, 120, 10)));

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::AppSettings::instance()->setRememberOpenedFolder(false);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    auto *model = qvariant_cast<pv::MediaModel *>(window->property("activeModel"));
    QVERIFY(model);
    const auto pathList = [](const QVariant &value) {
        QStringList paths;
        for (const QVariant &entry : value.toList())
            paths << entry.toMap().value(QStringLiteral("path")).toString();
        return paths;
    };
    // Drop the default Pictures root so only the dropped folder is left.
    for (const QString &path : pathList(controller->property("roots")))
        QVERIFY(QMetaObject::invokeMethod(controller, "removeRoot", Q_ARG(QString, path)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 0);
    QTRY_COMPARE(model->count(), 0);

    // Runs the whole gesture Explorer performs: enter, move, then drop.
    const auto drop = [window](const QString &path, bool release) {
        QMimeData mime;
        mime.setUrls({ QUrl::fromLocalFile(path) });
        const QPointF at(window->width() / 2.0, window->height() / 2.0);
        QDragEnterEvent enter(at.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton,
                              Qt::NoModifier);
        QCoreApplication::sendEvent(window, &enter);
        QDragMoveEvent move(at.toPoint(), Qt::CopyAction, &mime, Qt::LeftButton,
                            Qt::NoModifier);
        QCoreApplication::sendEvent(window, &move);
        if (!release)
            return;
        QDropEvent dropped(at, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &dropped);
    };

    // Hovering marks the whole window as the drop target.
    drop(extraDir, false);
    auto *hint = window->findChild<QQuickItem *>(QStringLiteral("dropHint"));
    QVERIFY(hint);
    QTRY_VERIFY(hint->isVisible());

    // A dropped folder opens in the temporary area instead of being saved.
    drop(extraDir, true);
    QTRY_VERIFY(pathList(controller->property("tempRoots")).contains(QDir::cleanPath(extraDir)));
    QCOMPARE(pathList(controller->property("roots")).size(), 0);
    QTRY_COMPARE(model->count(), 1);

    // Dragging between the two sections converts the folder either way.
    QVERIFY(QMetaObject::invokeMethod(controller, "promoteTempRoot", Q_ARG(QString, extraDir)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 1);
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QVERIFY(QMetaObject::invokeMethod(controller, "demoteRoot", Q_ARG(QString, extraDir)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 0);
    QTRY_VERIFY(pathList(controller->property("tempRoots")).contains(QDir::cleanPath(extraDir)));
    QTRY_COMPARE(model->count(), 1);

    // A file dropped while the viewer fills the window replaces what is shown.
    QVERIFY(QMetaObject::invokeMethod(window, "openViewer", Q_ARG(QVariant, 0)));
    QTRY_VERIFY(window->property("viewerOpen").toBool());
    auto *viewerPage = window->findChild<QQuickItem *>(QStringLiteral("viewerPage"));
    QVERIFY(viewerPage);
    QTRY_COMPARE(viewerPage->property("mediaPath").toString(),
                 QDir::cleanPath(extraDir + QStringLiteral("/three.png")));

    drop(droppedFile, true);
    QTRY_COMPARE_WITH_TIMEOUT(model->count(), 1, 5000);
    QTRY_COMPARE(viewerPage->property("mediaPath").toString(), QDir::cleanPath(droppedFile));
    QVERIFY(window->property("viewerOpen").toBool());
    QTRY_VERIFY(pathList(controller->property("tempRoots")).contains(QDir::cleanPath(fileDir)));

    pv::AppSettings::instance()->setSidebarPinned(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::sidebarDragAcrossSections()
{
    // The folder list is one order: rows can be dragged anywhere, and the pin
    // only decides whether the folder is saved in that position or is just open
    // for now.
    const QString dirA = m_directory.filePath(QStringLiteral("sect-a"));
    const QString dirB = m_directory.filePath(QStringLiteral("sect-b"));
    const QString dirC = m_directory.filePath(QStringLiteral("sect-c"));
    for (const QString &dir : {dirA, dirB, dirC})
        QVERIFY(QDir().mkpath(dir));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(70, 90, 110));
    QVERIFY(image.save(dirA + QStringLiteral("/a.png")));
    QVERIFY(image.save(dirB + QStringLiteral("/b.png")));
    QVERIFY(image.save(dirC + QStringLiteral("/c.png")));

    pv::AppSettings *settings = pv::AppSettings::instance();
    settings->saveRoots({});
    settings->setSidebarPinned(true);
    settings->setRememberOpenedFolder(false);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    const auto pathList = [](const QVariant &value) {
        QStringList paths;
        for (const QVariant &entry : value.toList())
            paths << entry.toMap().value(QStringLiteral("path")).toString();
        return paths;
    };
    const auto rowPaths = [controller]() {
        QStringList paths;
        for (const QVariant &entry : controller->property("folderRows").toList())
            paths << entry.toMap().value(QStringLiteral("path")).toString();
        return paths;
    };
    for (const QString &path : pathList(controller->property("roots")))
        QVERIFY(QMetaObject::invokeMethod(controller, "removeRoot", Q_ARG(QString, path)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 0);
    QVERIFY(QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, dirA)));
    QVERIFY(QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, dirB)));
    // Opened from outside: it joins the list unpinned.
    QVERIFY(QMetaObject::invokeMethod(controller, "openExternalPath", Q_ARG(QString, dirC)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 2);
    QTRY_COMPARE(pathList(controller->property("tempRoots")).size(), 1);
    QTest::qWait(300);

    const auto rowByName = [window](const QString &name) {
        return visualItems(window->contentItem(), name).value(0);
    };
    const auto rowSceneY = [&rowByName](const QString &name) {
        auto *row = rowByName(name);
        return row ? row->mapToScene(QPointF(0, 0)).y() : -1.0;
    };
    const QStringList all{ QDir::cleanPath(dirA), QDir::cleanPath(dirB), QDir::cleanPath(dirC) };
    QTRY_COMPARE_WITH_TIMEOUT(rowPaths(), all, 5000);
    QTRY_VERIFY_WITH_TIMEOUT(rowSceneY(QStringLiteral("sidebarFolderRow_1"))
                             > rowSceneY(QStringLiteral("sidebarFolderRow_0")), 5000);
    auto *thirdPin = rowByName(QStringLiteral("folderPinButton_2"));
    QVERIFY(thirdPin);
    QVERIFY(!thirdPin->property("pinned").toBool());
    auto *firstPin = rowByName(QStringLiteral("folderPinButton_0"));
    QVERIFY(firstPin);
    QVERIFY(firstPin->property("pinned").toBool());

    // Dragging by hand is what the list does; the landing line follows.
    const auto dragRow = [&](const QString &name, int dy) {
        auto *row = rowByName(name);
        if (!row)
            return;
        const QPoint start =
            row->mapToScene(QPointF(row->width() / 2, row->height() / 2)).toPoint();
        const QPoint end = start + QPoint(0, dy);
        const auto move = [&](const QPoint &point) {
            QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                                  QPointF(window->mapToGlobal(point)), Qt::NoButton,
                                  Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(window, &moveEvent);
        };
        QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
        move(start + QPoint(0, 12));
        move(end);
        QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
        QTest::qWait(250);
    };

    // The first row of the list can be dragged down: it was the row that could
    // not move before, because the saved order only ever ranged over the saved
    // folders.
    const double pitch = rowByName(QStringLiteral("sidebarFolderRow_0"))
                             ->mapToScene(QPointF(0, 0)).y()
                         - rowByName(QStringLiteral("sidebarFolderRow_1"))->mapToScene(
                               QPointF(0, 0)).y();
    QVERIFY(qAbs(pitch) >= 30);
    dragRow(QStringLiteral("sidebarFolderRow_0"), 40);
    QTRY_COMPARE(rowPaths(), QStringList({ all.at(1), all.at(0), all.at(2) }));
    // The saved folders keep the order the list shows.
    QCOMPARE(pathList(controller->property("roots")),
             QStringList({ all.at(1), all.at(0) }));

    // The last row can be dragged up as well, even while it is not saved; the
    // saved order stays as it was, because that folder is not part of it.
    dragRow(QStringLiteral("sidebarFolderRow_2"), -40);
    QTRY_COMPARE(rowPaths(), QStringList({ all.at(1), all.at(2), all.at(0) }));
    QCOMPARE(pathList(controller->property("roots")),
             QStringList({ all.at(1), all.at(0) }));
    QCOMPARE(pathList(controller->property("tempRoots")), QStringList({ all.at(2) }));

    // Pinning the middle row keeps it where it is and writes it down in that
    // place.
    auto *middlePin = rowByName(QStringLiteral("folderPinButton_1"));
    QVERIFY(middlePin);
    QVERIFY(QMetaObject::invokeMethod(middlePin, "clicked"));
    QTRY_COMPARE(pathList(controller->property("roots")),
                 QStringList({ all.at(1), all.at(2), all.at(0) }));
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QCOMPARE(settings->loadRoots().size(), 3);

    // Unpinning the row that is now last keeps it last: the pin is not a sort
    // key any more.
    QTRY_VERIFY_WITH_TIMEOUT(rowSceneY(QStringLiteral("sidebarFolderRow_2")) > 0, 5000);
    auto *lastPin = rowByName(QStringLiteral("folderPinButton_2"));
    QVERIFY(lastPin);
    QVERIFY(QMetaObject::invokeMethod(lastPin, "clicked"));
    QTRY_COMPARE(pathList(controller->property("roots")),
                 QStringList({ all.at(1), all.at(2) }));
    QCOMPARE(pathList(controller->property("tempRoots")), QStringList({ all.at(0) }));
    QCOMPARE(rowPaths(), QStringList({ all.at(1), all.at(2), all.at(0) }));

    // The context menu offers the same switch, labelled for the current state.
    auto *menu = window->findChild<QObject *>(QStringLiteral("folderMenu"));
    QVERIFY(menu);
    auto *pinItem = menu->findChild<QObject *>(QStringLiteral("folderMenuPin"));
    QVERIFY(pinItem);
    menu->setProperty("targetPath", dirA);
    menu->setProperty("targetPinned", false);
    QTRY_COMPARE(pinItem->property("text").toString(),
                 QStringLiteral("\u56fa\u5b9a\u5230\u6587\u4ef6\u5939\u5217\u8868"));
    QVERIFY(QMetaObject::invokeMethod(pinItem, "triggered"));
    QTRY_COMPARE(pathList(controller->property("roots")),
                 QStringList({ all.at(1), all.at(2), all.at(0) }));
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QCOMPARE(rowPaths(), QStringList({ all.at(1), all.at(2), all.at(0) }));

    // Dropping a row further than the list is long lands at the end, and the
    // line shown while dragging is the one the row ends up at.
    auto *bar = window->findChild<QObject *>(QStringLiteral("sidebar"));
    QVERIFY(bar);
    auto *firstRow = rowByName(QStringLiteral("sidebarFolderRow_0"));
    QVERIFY(firstRow);
    QVERIFY(QMetaObject::invokeMethod(bar, "beginFolderDrag",
                                      Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, firstRow->y())));
    QVERIFY(QMetaObject::invokeMethod(bar, "updateFolderDrag",
                                      Q_ARG(QVariant, 0),
                                      Q_ARG(QVariant, firstRow->y() + 17),
                                      Q_ARG(QVariant, 400)));
    QCOMPARE(bar->property("folderDropIndex").toInt(), 2);
    QVERIFY(bar->property("dropLineVisible").toBool());
    QVERIFY(QMetaObject::invokeMethod(bar, "endFolderDrag"));
    QTRY_COMPARE(rowPaths(), QStringList({ all.at(2), all.at(0), all.at(1) }));

    settings->setSidebarPinned(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::folderDropsOntoCollection()
{
    const QString savedDir = m_directory.filePath(QStringLiteral("favdrop-saved"));
    const QString droppedDir = m_directory.filePath(QStringLiteral("favdrop-dropped"));
    for (const QString &dir : {savedDir, droppedDir})
        QVERIFY(QDir().mkpath(dir));
    QImage image(40, 30, QImage::Format_RGB32);
    image.fill(QColor(120, 80, 40));
    QVERIFY(image.save(savedDir + QStringLiteral("/saved.png")));
    QVERIFY(image.save(droppedDir + QStringLiteral("/dropped.png")));

    pv::AppSettings *settings = pv::AppSettings::instance();
    settings->saveRoots({});
    settings->setSidebarPinned(true);
    settings->setRememberOpenedFolder(false);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    QVERIFY(controller);
    const auto pathList = [](const QVariant &value) {
        QStringList paths;
        for (const QVariant &entry : value.toList())
            paths << entry.toMap().value(QStringLiteral("path")).toString();
        return paths;
    };
    for (const QString &path : pathList(controller->property("roots")))
        QVERIFY(QMetaObject::invokeMethod(controller, "removeRoot", Q_ARG(QString, path)));
    QVERIFY(QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, savedDir)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 1);

    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("拖入的文件夹"));
    QVERIFY(collection > 0);
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QTest::qWait(200);

    auto *bar = window->findChild<QObject *>(QStringLiteral("sidebar"));
    QVERIFY(bar);
    const auto collectionRowItem = [window]() {
        return visualItems(window->contentItem(), QStringLiteral("collectionRow")).value(0);
    };
    QTRY_VERIFY_WITH_TIMEOUT(collectionRowItem() != nullptr, 5000);
    QVERIFY(collectionRowItem()->isVisible());

    // The hit test the window's drop area uses to recognise a collection.
    const auto rowPoint = [&collectionRowItem]() {
        return collectionRowItem()->mapToScene(
            QPointF(collectionRowItem()->width() / 2, collectionRowItem()->height() / 2));
    };
    const auto collectionAt = [bar](const QPointF &point) {
        QVariant id;
        QMetaObject::invokeMethod(bar, "collectionIdAt", Q_RETURN_ARG(QVariant, id),
                                  Q_ARG(QVariant, QVariant::fromValue(point)));
        return id.toInt();
    };
    QCOMPARE(collectionAt(rowPoint()), collection);
    // A drag reports its pointer at the column's left edge, so that has to hit
    // as well.
    QCOMPARE(collectionAt(QPointF(8, rowPoint().y())), collection);
    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    QVERIFY(grid);
    QCOMPARE(collectionAt(grid->mapToScene(QPointF(grid->width() / 2, grid->height() / 2))), -1);

    // A folder dragged in from Explorer joins the collection under the pointer
    // instead of opening.
    const QVariant folderBefore = controller->property("currentFolder");
    const auto dropHint = [window]() {
        return visualItems(window->contentItem(), QStringLiteral("dropHint")).value(0);
    };
    {
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(droppedDir)});
        const QPoint point = rowPoint().toPoint();
        QDragEnterEvent enter(point, Qt::LinkAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &enter);
        QCOMPARE(window->property("dragOverCollectionId").toInt(), collection);
        // Over the collection the window-wide hint would promise the wrong
        // thing (opening), so only the row lights up.
        QVERIFY(dropHint());
        QVERIFY(!dropHint()->isVisible());
        // Anywhere else the drop opens the folder as before.
        QDragMoveEvent overGrid(grid->mapToScene(QPointF(grid->width() / 2,
                                                       grid->height() / 2)).toPoint(),
                                Qt::LinkAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &overGrid);
        QCOMPARE(window->property("dragOverCollectionId").toInt(), -1);
        QVERIFY(dropHint()->isVisible());
        QDragMoveEvent backOnRow(point, Qt::LinkAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &backOnRow);
        QCOMPARE(window->property("dragOverCollectionId").toInt(), collection);
        QDropEvent drop(point, Qt::LinkAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &drop);
    }
    QCOMPARE(window->property("dragOverCollectionId").toInt(), -1);
    QTRY_COMPARE(manager->folders(collection).size(), 1);
    QCOMPARE(manager->folders(collection).value(0).toMap().value(QStringLiteral("path")).toString(),
             QDir::cleanPath(droppedDir));
    QCOMPARE(controller->property("currentFolder"), folderBefore);

    // Dragging a folder from the folder list onto the collection adds it too.
    const auto folderRowItem = [window]() {
        return visualItems(window->contentItem(), QStringLiteral("sidebarFolderRow_0")).value(0);
    };
    QTRY_VERIFY_WITH_TIMEOUT(folderRowItem() != nullptr, 5000);
    QVERIFY(folderRowItem()->isVisible());
    QTRY_VERIFY_WITH_TIMEOUT(collectionRowItem() != nullptr, 5000);
    const QPoint start = folderRowItem()->mapToScene(
        QPointF(folderRowItem()->width() / 2, folderRowItem()->height() / 2)).toPoint();
    const QPoint end = rowPoint().toPoint();
    const auto move = [&](const QPoint &point) {
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                              QPointF(window->mapToGlobal(point)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(window, &moveEvent);
    };
    QTest::mousePress(window, Qt::LeftButton, Qt::NoModifier, start);
    move(start + QPoint(0, -10));
    // Several steps, like a real drag: the handler starts reporting its
    // translation only once it is active.
    for (int step = 1; step <= 6; ++step) {
        const QPoint point = start + QPoint(0, -10)
                             + QPoint(0, (end.y() - start.y() + 10) * step / 6);
        move(point);
    }

    // The row under the pointer lights up while the drag hovers the collection.
    QCOMPARE(bar->property("folderDragOverCollection").toInt(), collection);
    QVERIFY(!bar->property("dropLineVisible").toBool());
    QTest::mouseRelease(window, Qt::LeftButton, Qt::NoModifier, end);
    QTRY_COMPARE(manager->folders(collection).size(), 2);
    QStringList favored;
    for (const QVariant &entry : manager->folders(collection))
        favored << entry.toMap().value(QStringLiteral("path")).toString();
    QVERIFY(favored.contains(QDir::cleanPath(savedDir)));
    QCOMPARE(bar->property("folderDragOverCollection").toInt(), -1);

    settings->setSidebarPinned(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::comboBoxPopupReadable()
{
    // The Basic style used to paint a highlighted dropdown row almost white
    // while writing its text in white, so the current entry vanished in the
    // light theme. Both the highlighted and the plain rows must stay readable.
    const auto luminance = [](const QColor &color) {
        const auto channel = [](qreal value) {
            value /= 255.0;
            return value <= 0.03928 ? value / 12.92 : std::pow((value + 0.055) / 1.055, 2.4);
        };
        return 0.2126 * channel(color.red()) + 0.7152 * channel(color.green())
             + 0.0722 * channel(color.blue());
    };
    const auto over = [](const QColor &top, const QColor &bottom) {
        const qreal a = top.alphaF();
        return QColor::fromRgbF(top.redF() * a + bottom.redF() * (1 - a),
                                top.greenF() * a + bottom.greenF() * (1 - a),
                                top.blueF() * a + bottom.blueF() * (1 - a));
    };
    const auto ratio = [&](const QColor &a, const QColor &b) {
        const qreal la = luminance(a);
        const qreal lb = luminance(b);
        return (qMax(la, lb) + 0.05) / (qMin(la, lb) + 0.05);
    };

    QQuickWindow window;
    window.resize(1000, 700);
    QQmlComponent component(&m_engine,
        QUrl(QStringLiteral("qrc:/qt/qml/PicViewer/qml/components/SettingsDialog.qml")));
    QScopedPointer<QObject> dialog(component.create());
    QVERIFY(dialog);
    dialog->setProperty("parent", QVariant::fromValue(window.contentItem()));
    dialog->setProperty("blurTarget", QVariant::fromValue(window.contentItem()));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QMetaObject::invokeMethod(dialog.get(), "open");
    QTRY_VERIFY(dialog->property("visible").toBool());

    auto *combo = dialog->findChild<QQuickItem *>(QStringLiteral("themeCombo"));
    QVERIFY(combo);
    QCOMPARE(combo->property("count").toInt(), 3);
    // The frame is rounded like the rest of the app, not square like the style.
    auto *comboBackground = combo->property("background").value<QQuickItem *>();
    QVERIFY(comboBackground);
    QVERIFY(comboBackground->property("radius").toReal() > 0);

    // Click it like a user would: only that sets ComboBox.highlightedIndex.
    const QPoint at = combo->mapToScene(QPointF(combo->width() / 2, combo->height() / 2)).toPoint();
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, at);
    auto *popup = combo->property("popup").value<QObject *>();
    QVERIFY(popup);
    QTRY_VERIFY(popup->property("visible").toBool());
    QTRY_COMPARE(combo->property("highlightedIndex").toInt(), 0);
    auto *list = popup->property("contentItem").value<QQuickItem *>();
    QVERIFY(list);
    QTRY_VERIFY(!visualItems(list, QStringLiteral("comboBoxRowLabel")).isEmpty());

    // The rounded frame is not covered by the rows: they stay inside it.
    auto *popupBackground = popup->property("background").value<QQuickItem *>();
    QVERIFY(popupBackground);
    const qreal popupRadius = popupBackground->property("radius").toReal();
    QVERIFY(popupRadius > 0);
    QVERIFY2(list->x() >= popupRadius / 2, qPrintable(QString::number(list->x())));
    QVERIFY2(list->y() >= popupRadius / 2, qPrintable(QString::number(list->y())));
    QVERIFY2(list->x() + list->width() <= popupBackground->width() - popupRadius / 2,
             qPrintable(QString::number(list->x() + list->width())));
    QVERIFY2(list->y() + list->height() <= popupBackground->height() - popupRadius / 2,
             qPrintable(QString::number(list->y() + list->height())));

    const auto popupColor = [&]() {
        auto *background = popup->property("background").value<QQuickItem *>();
        return background ? background->property("color").value<QColor>() : QColor();
    };

    // The frame really is drawn rounded: its corner stays empty. The surface is
    // painted a loud colour first, so the check does not depend on how the glass
    // behind the popup happens to look.
    const QColor surfaceColor = popupColor();
    popupBackground->setProperty("color", QColor(QStringLiteral("#ff0000")));
    QTest::qWait(150);
    const QImage shot = window.grabWindow();
    QVERIFY(!shot.isNull());
    const qreal scale = shot.width() / qreal(window.width());
    const auto pixel = [&](QPointF point) {
        const QPointF scene = popupBackground->mapToScene(point);
        return shot.pixelColor(qRound(scene.x() * scale), qRound(scene.y() * scale));
    };
    const QColor middle = pixel(QPointF(popupBackground->width() / 2, 3));
    QVERIFY2(middle.red() > 200 && middle.green() < 60,
             qPrintable(QStringLiteral("middle %1").arg(middle.name())));
    const QColor corner = pixel(QPointF(1, 1));
    QVERIFY2(!(corner.red() > 200 && corner.green() < 60),
             qPrintable(QStringLiteral("corner %1").arg(corner.name())));
    popupBackground->setProperty("color", surfaceColor);
    QTest::qWait(120);

    const auto checkRows = [&](const char *theme) {
        const QColor surface = popupColor();
        QVERIFY(surface.isValid());
        int checked = 0;
        int highlighted = 0;
        for (QQuickItem *label : visualItems(list, QStringLiteral("comboBoxRowLabel"))) {
            QQuickItem *row = label->parentItem();
            QVERIFY(row);
            auto *background = row->property("background").value<QQuickItem *>();
            QVERIFY(background);
            const bool isHighlighted = row->property("highlighted").toBool();
            const QColor text = label->property("color").value<QColor>();
            const QColor back = over(background->property("color").value<QColor>(), surface);
            const qreal value = ratio(text, back);
            QVERIFY2(value >= 4.5,
                     qPrintable(QStringLiteral("%1 theme, %2 row: contrast %3 (text %4 on %5)")
                                    .arg(QLatin1String(theme))
                                    .arg(isHighlighted ? "highlighted" : "plain")
                                    .arg(value)
                                    .arg(text.name(), back.name())));
            highlighted += isHighlighted ? 1 : 0;
            ++checked;
        }
        QVERIFY(checked >= 3);
        QCOMPARE(highlighted, 1);
    };

    pv::AppSettings::instance()->setThemeMode(QStringLiteral("light"));
    QTest::qWait(120);
    checkRows("light");
    pv::AppSettings::instance()->setThemeMode(QStringLiteral("dark"));
    QTest::qWait(120);
    checkRows("dark");

    QVERIFY(QMetaObject::invokeMethod(popup, "close"));
    QVERIFY(QMetaObject::invokeMethod(dialog.get(), "close"));
    window.close();
    QCoreApplication::processEvents();
}

void UiTest::settingsTabsAndFileAssociation()
{
    QQuickWindow window;
    window.resize(1000, 700);
    QQmlComponent component(&m_engine,
        QUrl(QStringLiteral("qrc:/qt/qml/PicViewer/qml/components/SettingsDialog.qml")));
    QScopedPointer<QObject> dialog(component.create());
    QVERIFY(dialog);
    dialog->setProperty("parent", QVariant::fromValue(window.contentItem()));
    dialog->setProperty("blurTarget", QVariant::fromValue(window.contentItem()));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QMetaObject::invokeMethod(dialog.get(), "open");
    QTRY_VERIFY(dialog->property("visible").toBool());

    // Categories are listed down the left side and switch the page.
    QCOMPARE(dialog->property("currentTab").toInt(), 0);
    QCOMPARE(dialog->property("tabs").toList().size(), 5);

    // On and off read differently: the track fills with the accent color when
    // the switch is on, and is only an outline when it is off.
    auto *pinnedSwitch = dialog->findChild<QObject *>(QStringLiteral("sidebarPinnedSwitch"));
    QVERIFY(pinnedSwitch);
    QVERIFY(!pinnedSwitch->property("checked").toBool());
    const QColor offTrack = pinnedSwitch->property("trackColor").value<QColor>();
    QVERIFY(QMetaObject::invokeMethod(pinnedSwitch, "toggle"));
    QVERIFY(pinnedSwitch->property("checked").toBool());
    const QColor onTrack = pinnedSwitch->property("trackColor").value<QColor>();
    QVERIFY(offTrack != onTrack);
    QVERIFY(QMetaObject::invokeMethod(pinnedSwitch, "toggle"));
    QCOMPARE(pinnedSwitch->property("trackColor").value<QColor>(), offTrack);

    // Checking a format only changes the pending selection; group buttons work.
    const QStringList images = pv::FormatRegistry::imageSuffixes();
    QVERIFY(!images.isEmpty());
    dialog->setProperty("currentTab", 3);
    dialog->setProperty("selectedSuffixes", QStringList());
    QVERIFY(QMetaObject::invokeMethod(dialog.get(), "setGroup",
                                      Q_ARG(QVariant, QVariant(images)),
                                      Q_ARG(QVariant, QVariant(true))));
    QCOMPARE(dialog->property("selectedSuffixes").toStringList().size(), images.size());
    QVERIFY(QMetaObject::invokeMethod(dialog.get(), "setFormat",
                                      Q_ARG(QVariant, QVariant(images.first())),
                                      Q_ARG(QVariant, QVariant(false))));
    QCOMPARE(dialog->property("selectedSuffixes").toStringList().size(), images.size() - 1);
    QVERIFY(QMetaObject::invokeMethod(dialog.get(), "setGroup",
                                      Q_ARG(QVariant, QVariant(images)),
                                      Q_ARG(QVariant, QVariant(false))));
    QCOMPARE(dialog->property("selectedSuffixes").toStringList().size(), 0);

    auto *registerButton = dialog->findChild<QObject *>(QStringLiteral("registerSelectedButton"));
    QVERIFY(registerButton);
    auto *defaultButton = dialog->findChild<QQuickItem *>(QStringLiteral("defaultAssociationButton"));
    auto *formats = dialog->findChild<QQuickItem *>(QStringLiteral("associationFormats"));
    QVERIFY(defaultButton && formats);
    QVERIFY(!defaultButton->isEnabled());
    // The format lists are real checkboxes in the item tree.
    auto *content = qvariant_cast<QQuickItem *>(dialog->property("contentItem"));
    QVERIFY(content);
    const auto groups = visualItems(content, QStringLiteral("selectAllImages"));
    QVERIFY(!groups.isEmpty());
    auto *selectAllImages = groups.first();
    const auto boxes = visualItems(content, QStringLiteral("assocCheck_png"));
    QVERIFY(!boxes.isEmpty());
    QQuickItem *pngBox = boxes.first();
    QCOMPARE(pngBox->property("text").toString(), QStringLiteral(".png"));
    QVERIFY(!pngBox->property("checked").toBool());
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                      pngBox->mapToScene(QPointF(pngBox->width() / 2,
                                                 pngBox->height() / 2)).toPoint());
    QTRY_VERIFY(pngBox->property("checked").toBool());
    QVERIFY(dialog->property("selectedSuffixes").toStringList().contains(QStringLiteral("png")));
    QVERIFY(defaultButton->isEnabled());
    QCOMPARE(selectAllImages->property("checkState").toInt(), int(Qt::PartiallyChecked));
    QVERIFY(QMetaObject::invokeMethod(selectAllImages, "click"));
    QCOMPARE(selectAllImages->property("checkState").toInt(), int(Qt::Checked));
    QCOMPARE(dialog->property("selectedSuffixes").toStringList().size(), images.size());
    QVERIFY(QMetaObject::invokeMethod(selectAllImages, "click"));
    QCOMPARE(selectAllImages->property("checkState").toInt(), int(Qt::Unchecked));
    QCOMPARE(dialog->property("selectedSuffixes").toStringList().size(), 0);

    auto *saveItem = qobject_cast<QQuickItem *>(registerButton);
    QVERIFY(saveItem);
    const QPointF savePosition = saveItem->mapToScene(QPointF());
    const QPointF defaultPosition = defaultButton->mapToScene(QPointF());
    const QRectF panelBounds = content->mapRectToScene(content->boundingRect());
    QVERIFY(panelBounds.contains(saveItem->mapRectToScene(saveItem->boundingRect())));
    QVERIFY(panelBounds.contains(defaultButton->mapRectToScene(defaultButton->boundingRect())));
    QCOMPARE(savePosition.y(), defaultPosition.y());
    QTRY_VERIFY(formats->property("contentHeight").toReal() > formats->height());
    formats->setProperty("contentY", formats->property("contentHeight").toReal() - formats->height());
    QTest::qWait(30);
    QCOMPARE(saveItem->mapToScene(QPointF()), savePosition);
    QCOMPARE(defaultButton->mapToScene(QPointF()), defaultPosition);
    for (QQuickItem *button : {saveItem, defaultButton}) {
        auto *background = qvariant_cast<QQuickItem *>(button->property("background"));
        QVERIFY(background);
        QVERIFY(background->property("radius").toReal() > 0);
    }
    QMetaObject::invokeMethod(dialog.get(), "close");
}

void UiTest::captureDefaultAppsUrl(const QUrl &url)
{
    m_defaultAppsUrl = url;
}

void UiTest::fileAssociationDefaultSettingsDestination()
{
    struct UrlHandlerScope {
        ~UrlHandlerScope() {
            QDesktopServices::unsetUrlHandler(QStringLiteral("ms-settings"));
        }
    } scope;
    auto *association = pv::FileAssociation::instance();
    QDesktopServices::setUrlHandler(QStringLiteral("ms-settings"), this, "captureDefaultAppsUrl");
    QVERIFY(association->openDefaultAppsSettings());
    QCOMPARE(m_defaultAppsUrl.toString(),
             QStringLiteral("ms-settings:defaultapps?registeredAppUser=Glance"));
}

void UiTest::videoPlaybackAndOverlay()
{
    pv::MediaModel model;
    model.appendItems({media(m_video, pv::Kind::Video), media(m_otherVideo, pv::Kind::Video)});
    model.finishScan();
    QQuickWindow window;
    window.resize(900, 600);
    auto viewer = create(QStringLiteral("ViewerPage"));
    QVERIFY(viewer);
    viewer->setParentItem(window.contentItem());
    viewer->setSize(QSizeF(900, 600));
    viewer->setProperty("model", QVariant::fromValue(&model));
    viewer->setProperty("currentIndex", 0);
    viewer->forceActiveFocus();
    placeAwayFromCursor(window);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *player = qvariant_cast<QMediaPlayer *>(viewer->property("player"));
    auto *canvas = viewer->findChild<QQuickItem *>(QStringLiteral("mediaCanvas"));
    auto *overlay = viewer->findChild<QQuickItem *>(QStringLiteral("playbackOverlay"));
    auto *slider = viewer->findChild<QQuickItem *>(QStringLiteral("seekSlider"));
    QVERIFY(player && canvas && overlay && slider);
    // Transport buttons share the centre line of the progress bars.
    auto *playButton = viewer->findChild<QQuickItem *>(QStringLiteral("playButton"));
    auto *muteButton = viewer->findChild<QQuickItem *>(QStringLiteral("muteButton"));
    auto *volumeSlider = viewer->findChild<QQuickItem *>(QStringLiteral("volumeSlider"));
    QVERIFY(playButton && muteButton && volumeSlider);
    const auto centerY = [](const QQuickItem *item) {
        return qRound(item->mapToScene(QPointF(0, item->height() / 2)).y());
    };
    QCOMPARE(centerY(playButton), centerY(slider));
    QCOMPARE(centerY(muteButton), centerY(volumeSlider));
    QCOMPARE(centerY(slider), centerY(volumeSlider));
    QTRY_COMPARE_WITH_TIMEOUT(player->playbackState(), QMediaPlayer::PlayingState, 10000);
    QTRY_VERIFY(player->duration() > 10000);
    QTRY_VERIFY(viewer->property("displayIsVideo").toBool());
    // The volume slider reaches past the system volume; above 100% the
    // player's own sink is silenced (still pacing decoding) and the amplified
    // samples go through a second sink.
    QCOMPARE(volumeSlider->property("to").toReal(), 200.0);
    const int savedVolume = pv::AppSettings::instance()->videoVolume();
    auto *boost = viewer->findChild<QObject *>(QStringLiteral("audioBoost0"));
    QVERIFY(boost);
    pv::AppSettings::instance()->setVideoVolume(150);
    QTRY_COMPARE(boost->property("gain").toReal(), 1.5);
    if (boost->property("available").toBool()) {
        QTRY_COMPARE(player->audioOutput()->volume(), 0.0);
        QCOMPARE(boost->property("active").toBool(), true);
    }
    pv::AppSettings::instance()->setVideoVolume(savedVolume);
    QTRY_VERIFY(qAbs(player->audioOutput()->volume() - savedVolume / 100.0) < 0.01);
    QCOMPARE(boost->property("active").toBool(), false);
    const QSizeF videoSize = canvas->size();
    const qreal controlsHeight = overlay->height();

    player->pause();
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier,
                     slider->mapToScene(QPointF(slider->width() * 0.2, slider->height() / 2)).toPoint());
    QTRY_COMPARE(player->playbackState(), QMediaPlayer::PlayingState);
    QTRY_VERIFY(player->position() > 1000);
    const qint64 before = player->position();
    QTest::keyClick(&window, Qt::Key_Right, Qt::AltModifier);
    QCOMPARE(viewer->property("currentIndex").toInt(), 0);
    QTRY_VERIFY(player->position() >= before + 4500);
    QTest::keyClick(&window, Qt::Key_Right);
    QCOMPARE(viewer->property("currentIndex").toInt(), 1);
    // The previous video's last frame stays on screen until the next video
    // has produced a frame in the other output.
    const QString shownLayer = viewer->property("displayLayer").toString();
    QVERIFY(shownLayer.startsWith(QStringLiteral("video")));
    QTRY_VERIFY(viewer->property("displayLayer").toString() != shownLayer);
    QVERIFY(viewer->property("displayLayer").toString().startsWith(QStringLiteral("video")));
    player = qvariant_cast<QMediaPlayer *>(viewer->property("player"));
    QVERIFY(player);
    QTRY_COMPARE(player->playbackState(), QMediaPlayer::PlayingState);
    QTest::mouseMove(&window,
                    slider->mapToScene(QPointF(slider->width() / 2, slider->height() / 2)).toPoint());
    QVERIFY(!slider->property("pressed").toBool());
    QTRY_VERIFY_WITH_TIMEOUT(!viewer->property("chromeVisible").toBool(), 5000);
    QCOMPARE(canvas->size(), videoSize);
    QCOMPARE(overlay->height(), controlsHeight);
    QTest::mouseMove(&window, QPoint(430, 250));
    QTRY_VERIFY(viewer->property("chromeVisible").toBool());
    QCOMPARE(canvas->size(), videoSize);
    viewer->setVisible(false);
    QTRY_COMPARE(player->playbackState(), QMediaPlayer::StoppedState);
    viewer->setVisible(true);
    player = qvariant_cast<QMediaPlayer *>(viewer->property("player"));
    QVERIFY(player);
    QTRY_COMPARE(player->playbackState(), QMediaPlayer::PlayingState);
}

void UiTest::volumeBoost()
{
    // 200% is the new ceiling; QAudioOutput itself stops at the system volume.
    pv::AppSettings *settings = pv::AppSettings::instance();
    const int savedVolume = settings->videoVolume();
    settings->setVideoVolume(250);
    QCOMPARE(settings->videoVolume(), 200);
    settings->setVideoVolume(savedVolume);

    QAudioFormat format;
    format.setSampleRate(48000);
    format.setChannelCount(2);
    format.setSampleFormat(QAudioFormat::Int16);
    QByteArray pcm(4 * int(sizeof(qint16)), Qt::Uninitialized);
    auto *samples = reinterpret_cast<qint16 *>(pcm.data());
    samples[0] = 1000;
    samples[1] = -1000;
    samples[2] = 20000;
    samples[3] = -20000;
    const QAudioBuffer buffer(pcm, format, 0);
    QCOMPARE(pv::AudioBoostOutput::amplify(buffer, 1.0), pcm);

    const QByteArray louder = pv::AudioBoostOutput::amplify(buffer, 2.0);
    QCOMPARE(louder.size(), pcm.size());
    const auto *boosted = reinterpret_cast<const qint16 *>(louder.constData());
    QCOMPARE(boosted[0], qint16(2000));
    QCOMPARE(boosted[1], qint16(-2000));
    // Clipped, not wrapped around into noise.
    QCOMPARE(boosted[2], qint16(32767));
    QCOMPARE(boosted[3], qint16(-32768));

    QAudioFormat floatFormat;
    floatFormat.setSampleRate(48000);
    floatFormat.setChannelCount(1);
    floatFormat.setSampleFormat(QAudioFormat::Float);
    QByteArray floatPcm(2 * int(sizeof(float)), Qt::Uninitialized);
    auto *floatSamples = reinterpret_cast<float *>(floatPcm.data());
    floatSamples[0] = 0.25f;
    floatSamples[1] = -0.8f;
    const QAudioBuffer alone(floatPcm, floatFormat, 0);
    const QByteArray floatLouder = pv::AudioBoostOutput::amplify(alone, 2.0);
    const auto *floatBoosted = reinterpret_cast<const float *>(floatLouder.constData());
    QCOMPARE(floatBoosted[0], 0.5f);
    QCOMPARE(floatBoosted[1], -1.0f);

    // Formats we cannot scale are reported instead of being played wrongly.
    QAudioFormat u8Format;
    u8Format.setSampleRate(48000);
    u8Format.setChannelCount(1);
    u8Format.setSampleFormat(QAudioFormat::UInt8);
    const QAudioBuffer u8Buffer(QByteArray(4, '\0'), u8Format, 0);
    QVERIFY(pv::AudioBoostOutput::amplify(u8Buffer, 2.0).isEmpty());
}

void UiTest::volumeBoostPlayback()
{
    // End to end: decoded audio from a real stream reaches the boost sink even
    // though the player's own output is silent. The samples are pure silence,
    // so the test stays quiet.
    const QString wav = m_directory.filePath(QStringLiteral("silence.wav"));
    const int rate = 48000;
    const int channels = 2;
    const QByteArray pcm(rate * channels * int(sizeof(qint16)), '\0');
    {
        QFile file(wav);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QDataStream out(&file);
        out.setByteOrder(QDataStream::LittleEndian);
        const auto dataSize = quint32(pcm.size());
        out.writeRawData("RIFF", 4);
        out << quint32(36 + dataSize);
        out.writeRawData("WAVEfmt ", 8);
        out << quint32(16) << quint16(1) << quint16(channels) << quint32(rate)
            << quint32(rate * channels * 2) << quint16(channels * 2) << quint16(16);
        out.writeRawData("data", 4);
        out << dataSize;
        out.writeRawData(pcm.constData(), int(dataSize));
    }

    QMediaPlayer player;
    QAudioOutput audioOutput;
    audioOutput.setVolume(0.0);
    player.setAudioOutput(&audioOutput);
    pv::AudioBoostOutput boost;
    boost.setPlayer(&player);
    boost.setGain(2.0);
    boost.setActive(true);
    player.setSource(QUrl::fromLocalFile(wav));
    player.play();

    QTRY_VERIFY_WITH_TIMEOUT(boost.renderedBytes() > 0, 5000);
    // Buffers arrived, so the boost stays enabled instead of falling back.
    QVERIFY(boost.available());
    player.stop();
    boost.setActive(false);
    QCOMPARE(boost.renderedBytes() > 0, true);
}

void UiTest::dragRangeSelection()
{
    MediaItemListHelper items;
    for (int i = 0; i < 200; ++i) {
        items.append(media(m_directory.filePath(QStringLiteral("drag-%1.png").arg(i)),
                           pv::Kind::Image));
    }
    pv::MediaModel model;
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    QSignalSpy opened(grid.get(), SIGNAL(itemActivated(int)));
    placeAwayFromCursor(window);
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    QVERIFY(waitForTiles(grid.get()));

    const auto toggles = visualItems(grid.get(), QStringLiteral("selectionToggle"));
    QVERIFY(toggles.size() >= 6);
    // Tile rectangles come from the grid, so positions do not depend on layout maths.
    const auto tileRect = [&](int index) {
        QVariant rect;
        QMetaObject::invokeMethod(grid.get(), "itemRect", Q_RETURN_ARG(QVariant, rect),
                                  Q_ARG(QVariant, index));
        return rect.toRectF();
    };
    const auto bodyPoint = [&](int index) {
        return tileRect(index).center().toPoint();
    };
    const auto circlePoint = [&](int index) {
        const QRectF rect = tileRect(index);
        return QPoint(qRound(rect.right() - 19), qRound(rect.top() + 19));
    };
    // QTest's mouseMove sends a hover event, so press-drag-release has to move
    // with an explicit pressed button state to reach the grabbed mouse area.
    const auto dragMove = [&](const QPoint &point) {
        QMouseEvent moveEvent(QEvent::MouseMove, QPointF(point), QPointF(point),
                              QPointF(window.mapToGlobal(point)), Qt::NoButton,
                              Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &moveEvent);
    };

    // Enter selection mode so the sweep has a state to apply.
    auto *list = qobject_cast<QQuickItem *>(
        grid->findChild<QObject *>(QStringLiteral("groupedList")));
    QVERIFY(list);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, circlePoint(0));
    QCOMPARE(model.selectedCount(), 1);
    QVERIFY(model.isRowSelected(0));
    // The grid still scrolls in selection mode: the sweep takes the drag away
    // from it, but the wheel and the scrollbar keep working.
    QVERIFY(list->property("interactive").toBool());
    QVERIFY(list->property("contentHeight").toReal() > list->height());

    // Sweeping from an unselected tile selects every tile it crosses.
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(1));
    dragMove(bodyPoint(3));
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(3));
    QCOMPARE(model.selectedCount(), 4);
    QVERIFY(model.isRowSelected(0));
    QVERIFY(model.isRowSelected(3));
    QCOMPARE(opened.count(), 0);

    // Starting on a selected tile sweeps the other way: everything it crosses,
    // the starting tile included, is deselected again.
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(3));
    dragMove(bodyPoint(1));
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(1));
    QCOMPARE(model.selectedCount(), 1);
    QVERIFY(model.isRowSelected(0));
    QVERIFY(!model.isRowSelected(1));
    QVERIFY(!model.isRowSelected(2));
    QVERIFY(!model.isRowSelected(3));
    QCOMPARE(opened.count(), 0);

    // Tiles that leave the swept range get their pre-drag state back.
    model.selectAll();
    const int allSelected = model.selectedCount();
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(2));
    dragMove(bodyPoint(5));
    dragMove(bodyPoint(3));
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(3));
    QCOMPARE(model.selectedCount(), allSelected - 2);
    QVERIFY(!model.isRowSelected(2));
    QVERIFY(!model.isRowSelected(3));
    QVERIFY(model.isRowSelected(4));
    QVERIFY(model.isRowSelected(5));
    QCOMPARE(opened.count(), 0);

    // Holding the button in the band along the bottom edge scrolls the grid,
    // even though the pointer is still inside it (a maximized window leaves no
    // room below), and keeps scrolling while the pointer rests there.
    const qreal beforeY = list->property("contentY").toReal();
    const QPoint inBottomBand(list->mapToScene(QPointF(40, list->height() - 12)).toPoint());
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(4));
    dragMove(inBottomBand);
    QTest::qWait(250);
    const qreal bandY = list->property("contentY").toReal();
    QVERIFY(bandY > beforeY);
    QTest::qWait(200);
    QVERIFY(list->property("contentY").toReal() > bandY);
    // Letting go stops it right away.
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, inBottomBand);
    QVERIFY(!grid->property("sweepActive").toBool());
    const qreal releasedY = list->property("contentY").toReal();
    QTest::qWait(300);
    QCOMPARE(list->property("contentY").toReal(), releasedY);

    // Moving the pointer back to the middle brakes and then stops.
    QMetaObject::invokeMethod(list, "positionViewAtBeginning");
    QTRY_VERIFY(tileRect(4).width() > 0);
    const QPoint middle(list->mapToScene(QPointF(40, list->height() / 2)).toPoint());
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(4));
    dragMove(QPoint(middle.x(), int(list->mapToScene(QPointF(0, list->height() + 60)).y())));
    QTest::qWait(200);
    dragMove(middle);
    QTest::qWait(300);
    const qreal settledY = list->property("contentY").toReal();
    QTest::qWait(250);
    QCOMPARE(list->property("contentY").toReal(), settledY);
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, middle);

    // The sweep survives the pressed tile scrolling away and being recycled:
    // the grid tracks the pointer itself, so scrolling runs on for many screens,
    // selecting everything on the way, and still stops on release.
    QMetaObject::invokeMethod(list, "positionViewAtBeginning");
    QTRY_VERIFY(tileRect(0).width() > 0);
    model.clearSelection();
    model.selectRow(0);
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(1));
    const QPoint farBelow(list->mapToScene(QPointF(40, list->height() + 300)).toPoint());
    dragMove(farBelow);
    QTRY_VERIFY_WITH_TIMEOUT(list->property("contentY").toReal() > list->height() * 3, 4000);
    QVERIFY(grid->property("sweepActive").toBool());
    {
        const int reached = grid->property("currentRow").toInt();
        QVERIFY(reached > 15);
        for (int i = 0; i <= reached; ++i)
            QVERIFY2(model.isRowSelected(i), qPrintable(QString::number(i)));
    }
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, farBelow);
    QVERIFY(!grid->property("sweepActive").toBool());
    const qreal stoppedY = list->property("contentY").toReal();
    QTest::qWait(300);
    QCOMPARE(list->property("contentY").toReal(), stoppedY);

    // The wheel scrolls the grid in selection mode as well, at the Windows
    // Photos rate: 0.4 rows per notch, whatever the platform scroll lines are.
    // Positive angleDelta means the wheel turned away from the user, which
    // scrolls back towards the first row.
    const qreal notch = grid->property("rowHeight").toReal() * 0.4;
    const QPoint overGrid(list->mapToScene(QPointF(40, list->height() / 2)).toPoint());
    list->setProperty("contentY", 400.0);
    QTRY_COMPARE(list->property("contentY").toReal(), 400.0);
    QWheelEvent wheelUp(QPointF(overGrid), QPointF(window.mapToGlobal(overGrid)),
                        QPoint(), QPoint(0, 120), Qt::NoButton, Qt::NoModifier,
                        Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&window, &wheelUp);
    const qreal afterUp = list->property("contentY").toReal();
    QVERIFY2(qAbs(afterUp - (400.0 - notch)) < 2,
             qPrintable(QStringLiteral("%1 vs %2").arg(afterUp).arg(400.0 - notch)));
    QWheelEvent wheelDown(QPointF(overGrid), QPointF(window.mapToGlobal(overGrid)),
                          QPoint(), QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                          Qt::NoScrollPhase, false);
    QCoreApplication::sendEvent(&window, &wheelDown);
    const qreal afterDown = list->property("contentY").toReal();
    QVERIFY2(qAbs(afterDown - 400.0) < 2,
             qPrintable(QStringLiteral("%1 vs 400").arg(afterDown)));
    QVERIFY(model.selectedCount() > 0);

    // Deselecting everything keeps selection mode on; only leaving it on
    // purpose (empty space, elsewhere, a bulk action) ends it.
    QMetaObject::invokeMethod(list, "positionViewAtBeginning");
    QTRY_VERIFY(tileRect(0).width() > 0);
    model.clearSelection();
    model.selectRow(0);
    QCOMPARE(model.selectedCount(), 1);
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(0));
    dragMove(bodyPoint(2));
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(2));
    QCOMPARE(model.selectedCount(), 0);
    QVERIFY(grid->property("selectionMode").toBool());
    QVERIFY(!grid->property("sweepActive").toBool());
    // Still in selection mode, so a click toggles instead of opening.
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, bodyPoint(1));
    QCOMPARE(model.selectedCount(), 1);
    QCOMPARE(opened.count(), 0);
    grid->forceActiveFocus();
    QTest::keyClick(&window, Qt::Key_Escape);
    QVERIFY(grid->property("selectionMode").toBool());
    QCOMPARE(model.selectedCount(), 1);
}
void UiTest::virtualLayoutRealizesNearViewport()
{
    MediaItemListHelper items;
    for (int i = 0; i < 20000; ++i) {
        pv::MediaItem item = media(QStringLiteral("C:/virtual/%1.jpg").arg(i, 5, 10, QLatin1Char('0')),
                                   pv::Kind::Image);
        item.dimensions = (i % 3) ? QSize(400, 300) : QSize(300, 400);
        items.append(item);
    }
    pv::MediaModel model;
    model.appendItems(items);
    model.finishScan();

    pv::JustifiedLayout layout;
    layout.compute(&model, false, 900, 200, 6, 52, false, -1, 600);
    // Only the first screens are laid out; the rest are placeholder rows.
    QVERIFY(layout.isRealized(0));
    QVERIFY(!layout.isRealized(15000));
    QVERIFY(layout.rowCount() < 20000 / 3);
    const int lastRow = layout.rowCount() - 1;
    QCOMPARE(layout.rowOfItem(19999), lastRow);
    QVERIFY(layout.row(lastRow).value(QStringLiteral("placeholder")).toBool());

    // Jumping to a far item lays out the rows around it without moving the
    // rows that were already there.
    const int firstHeight = layout.row(0).value(QStringLiteral("h")).toInt();
    const int row = layout.ensureItem(15000);
    QVERIFY(row >= 0);
    QVERIFY(layout.isRealized(15000));
    const QVariantMap target = layout.row(row);
    QVERIFY(!target.value(QStringLiteral("placeholder")).toBool());
    QVERIFY(15000 >= target.value(QStringLiteral("start")).toInt());
    QVERIFY(15000 < target.value(QStringLiteral("start")).toInt()
                        + target.value(QStringLiteral("count")).toInt());
    QCOMPARE(layout.row(0).value(QStringLiteral("h")).toInt(), firstHeight);

    // Scrolling realizes the rows that come into view and keeps rows contiguous.
    const qreal y = layout.rowY(row) + 3000;
    layout.realize(y, y + 600);
    const int visible = layout.rowAtY(y + 300);
    QVERIFY(!layout.row(visible).value(QStringLiteral("placeholder")).toBool());
    int expectedY = 0;
    int expectedStart = 0;
    for (int r = 0; r < layout.rowCount(); ++r) {
        const QVariantMap info = layout.row(r);
        QCOMPARE(info.value(QStringLiteral("y")).toInt(), expectedY);
        QCOMPARE(info.value(QStringLiteral("start")).toInt(), expectedStart);
        expectedY += info.value(QStringLiteral("h")).toInt();
        expectedStart += info.value(QStringLiteral("count")).toInt();
    }
    QCOMPARE(expectedStart, 20000);
    // Another folder replaces the contents: the layout starts at the top again.
    MediaItemListHelper other;
    for (int i = 0; i < 5000; ++i) {
        pv::MediaItem item = media(QStringLiteral("C:/other/%1.jpg").arg(i, 5, 10, QLatin1Char('0')),
                                   pv::Kind::Image);
        item.dimensions = QSize(400, 300);
        other.append(item);
    }
    model.clear();
    model.appendItems(other);
    model.finishScan();
    QTRY_COMPARE(layout.rowOfItem(4999), layout.rowCount() - 1);
    QVERIFY(layout.isRealized(0));
    QCOMPARE(layout.anchorY(), 0.0);
}

void UiTest::systemDecoderFormatsInViewer()
{
    // HEIC/HEIF, AVIF and camera RAW have no Qt image plugin, so they can only be
    // decoded by the Windows codecs. The viewer has to load them through the
    // system image provider: a file:// source reports Image.Error and showed
    // nothing at all.
    QVERIFY(pv::FormatRegistry::needsSystemDecoder(QStringLiteral("heic")));
    QVERIFY(pv::FormatRegistry::needsSystemDecoder(QStringLiteral("HEIF")));
    QVERIFY(pv::FormatRegistry::needsSystemDecoder(QStringLiteral("avif")));
    QVERIFY(pv::FormatRegistry::needsSystemDecoder(QStringLiteral("cr3")));
    QVERIFY(!pv::FormatRegistry::needsSystemDecoder(QStringLiteral("jpg")));
    QVERIFY(!pv::FormatRegistry::needsSystemDecoder(QStringLiteral("png")));
    QVERIFY(!pv::FormatRegistry::needsSystemDecoder(QStringLiteral("mp4")));

    // Spaces and non-ASCII characters must survive the provider URL untouched.
    const QString folder = m_directory.filePath(QStringLiteral("相册 test"));
    QVERIFY(QDir().mkpath(folder));
    const QString photo = folder + QStringLiteral("/图片 01.heic");
    // The bytes are a PNG: the test must not depend on the HEIF codec being
    // installed on the machine. What it checks is the routing, and the provider
    // decodes by content (Qt first, the system codecs otherwise).
    QImage image(320, 200, QImage::Format_RGB32);
    image.fill(QColor(90, 140, 60));
    QVERIFY(image.save(photo, "PNG"));
    const QString plain = folder + QStringLiteral("/plain.png");
    QVERIFY(image.save(plain));

    pv::MediaModel model;
    model.appendItems({media(photo, pv::Kind::Image), media(plain, pv::Kind::Image)});
    model.finishScan();
    QCOMPARE(model.count(), 2);

    const QVariantMap heicEntry = model.entryAt(model.rowOfPath(photo));
    QVERIFY(heicEntry.value(QStringLiteral("usesSystemDecoder")).toBool());
    const QString heicUrl = heicEntry.value(QStringLiteral("viewUrl")).toString();
    QVERIFY(heicUrl.startsWith(QStringLiteral("image://system/")));
    QCOMPARE(pv::systemImagePath(heicUrl), photo);
    // Formats Qt can read keep loading straight from the file.
    const QVariantMap plainEntry = model.entryAt(model.rowOfPath(plain));
    QVERIFY(!plainEntry.value(QStringLiteral("usesSystemDecoder")).toBool());
    QCOMPARE(plainEntry.value(QStringLiteral("viewUrl")).toString(),
             QUrl::fromLocalFile(plain).toString());

    // And the viewer really shows it, without the error overlay.
    QQuickWindow window;
    window.resize(900, 600);
    auto viewer = create(QStringLiteral("ViewerPage"));
    QVERIFY(viewer);
    viewer->setParentItem(window.contentItem());
    viewer->setSize(QSizeF(900, 600));
    viewer->setProperty("model", QVariant::fromValue(&model));
    viewer->setProperty("currentIndex", model.rowOfPath(photo));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));
    auto *imageA = viewer->findChild<QQuickItem *>(QStringLiteral("imageA"));
    auto *imageB = viewer->findChild<QQuickItem *>(QStringLiteral("imageB"));
    QVERIFY(imageA);
    QVERIFY(imageB);
    QTRY_VERIFY_WITH_TIMEOUT(imageA->isVisible() || imageB->isVisible(), 5000);
    QQuickItem *shown = imageA->isVisible() ? imageA : imageB;
    QTRY_COMPARE_WITH_TIMEOUT(shown->property("status").toInt(), 1 /* Image.Ready */, 5000);
    QCOMPARE(shown->property("sourceSize").toSize(), QSize(320, 200));
    QCOMPARE(viewer->property("errorText").toString(), QString());

    // The full window takes the same path: opening the HEIC from the grid shows
    // the picture instead of the error page.
    QCoreApplication::processEvents();
    window.close();
    pv::AppSettings::instance()->saveRoots({folder});
    pv::Browser::setInitialPaths({folder});
    auto *engine = loadMainWindow();
    auto *mainWindow = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(mainWindow);
    placeAwayFromCursor(*mainWindow);
    QVERIFY(QTest::qWaitForWindowExposed(mainWindow));
    auto *model2 = qvariant_cast<pv::MediaModel *>(mainWindow->property("activeModel"));
    QVERIFY(model2);
    QTRY_COMPARE_WITH_TIMEOUT(model2->count(), 2, 5000);
    const int heicRow = model2->rowOfPath(photo);
    QVERIFY(heicRow >= 0);
    QVERIFY(QMetaObject::invokeMethod(mainWindow, "openViewer", Q_ARG(QVariant, heicRow)));
    QTRY_VERIFY(mainWindow->property("viewerOpen").toBool());
    auto *page = mainWindow->findChild<QQuickItem *>(QStringLiteral("viewerPage"));
    QVERIFY(page);
    auto *pageImageA = page->findChild<QQuickItem *>(QStringLiteral("imageA"));
    auto *pageImageB = page->findChild<QQuickItem *>(QStringLiteral("imageB"));
    QVERIFY(pageImageA);
    QVERIFY(pageImageB);
    QTRY_VERIFY_WITH_TIMEOUT(pageImageA->isVisible() || pageImageB->isVisible(), 5000);
    QQuickItem *pageShown = pageImageA->isVisible() ? pageImageA : pageImageB;
    QTRY_COMPARE_WITH_TIMEOUT(pageShown->property("status").toInt(), 1 /* Image.Ready */, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(page->property("errorText").toString(), QString(), 5000);
    QVERIFY(pageShown->property("source").toString().startsWith(
                QStringLiteral("image://system/")));
    mainWindow->close();
    pv::AppSettings::instance()->saveRoots({});
}

void UiTest::justifiedLayoutRows()
{
    QList<qreal> aspects;
    const qreal samples[] = { 0.2, 4.0 / 3.0, 10.0, 1.0, 16.0 / 9.0, 0.75, 1.5, 0.5, 2.4 };
    for (int i = 0; i < 41; ++i)
        aspects.append(samples[i % 9]);
    const QList<pv::JustifiedLayout::Group> groups = { { 0, 17 }, { 17, 23 }, { 40, 1 } };
    constexpr int width = 886;
    constexpr int spacing = 6;
    constexpr int target = 200;

    pv::JustifiedLayout layout;
    layout.layout(aspects, groups, width, target, spacing, 52, false);
    QVERIFY(layout.rowCount() > 6);

    // Rows that end a date group keep the target height and leave the rest of
    // the line empty; every other row fills the width exactly.
    QVector<QPair<int, int>> groupRows(groups.size()); // group -> (first, last) row
    for (int r = 0; r < layout.rowCount(); ++r) {
        const QVariantMap row = layout.row(r);
        if (row.value(QStringLiteral("header")).toBool())
            continue;
        const int group = row.value(QStringLiteral("group")).toInt();
        if (groupRows.at(group).first == 0 && groupRows.at(group).second == 0)
            groupRows[group] = { r, r };
        else
            groupRows[group].second = r;
    }

    int expectedY = 0;
    int items = 0;
    for (int r = 0; r < layout.rowCount(); ++r) {
        const QVariantMap row = layout.row(r);
        QCOMPARE(row.value(QStringLiteral("y")).toInt(), expectedY);
        expectedY += row.value(QStringLiteral("h")).toInt();
        if (row.value(QStringLiteral("header")).toBool())
            continue;
        const QVariantList xs = row.value(QStringLiteral("xs")).toList();
        const QVariantList ws = row.value(QStringLiteral("ws")).toList();
        const QVariantList rowAspects = row.value(QStringLiteral("aspects")).toList();
        const qreal h = row.value(QStringLiteral("tileHeight")).toReal();
        QVERIFY(!xs.isEmpty());
        const int group = row.value(QStringLiteral("group")).toInt();
        const bool trailing = groupRows.at(group).second == r;

        QCOMPARE(xs.first().toInt(), 0);
        int used = 0;
        // Tiles are widened by one common factor per row instead of the row
        // height changing; the height is exactly what the settings ask for.
        qreal scale = -1;
        for (int i = 0; i < xs.size(); ++i) {
            if (i > 0)
                QCOMPARE(xs.at(i).toInt(), xs.at(i - 1).toInt() + ws.at(i - 1).toInt() + spacing);
            const qreal clamped = qBound(2.0 / 3.0, rowAspects.at(i).toReal(), 3.0);
            const qreal tileScale = (ws.at(i).toReal() / h) / clamped;
            if (scale < 0)
                scale = tileScale;
            else
                QVERIFY2(qAbs(tileScale - scale) < 0.02,
                         qPrintable(QStringLiteral("%1 vs %2").arg(tileScale).arg(scale)));
            QVERIFY(ws.at(i).toInt() <= width);
            used += ws.at(i).toInt();
        }
        QVERIFY2(scale > 0.75 && scale < 1.35, qPrintable(QString::number(scale)));
        const int rowWidth = used + (xs.size() - 1) * spacing;
        QVERIFY(rowWidth <= width);
        if (trailing) {
            // Same height as every other row; the line simply stays short.
            QCOMPARE(h, qreal(target));
            QVERIFY2(scale > 0.85 && scale <= 1.02, qPrintable(QString::number(scale)));
            QCOMPARE(xs.last().toInt() + ws.last().toInt(), rowWidth);
        } else {
            QCOMPARE(h, qreal(target));
            QCOMPARE(rowWidth, width);
            QCOMPARE(xs.last().toInt() + ws.last().toInt(), width);
        }
        items += xs.size();
    }
    QCOMPARE(items, aspects.size());
    QCOMPARE(int(layout.contentHeight()), expectedY);

    // A lone picture at the end keeps its own aspect ratio instead of being
    // stretched across the window and cropped.
    const QRectF lone = layout.itemRect(40);
    QCOMPARE(int(lone.height()), target);
    QVERIFY(lone.width() < width);
    QVERIFY(qAbs(lone.width() / lone.height() - 16.0 / 9.0) < 0.05);

    // Up / Down pick the nearest tile in the neighbouring row.
    const int below = layout.itemBelow(0);
    QVERIFY(below > 0);
    QCOMPARE(layout.rowOfItem(below), layout.rowOfItem(0) + 1);
    QCOMPARE(layout.itemAbove(below), 0);

    // Pinning the sidebar narrows the preview by 172 px. The cards must keep
    // the height chosen in the settings; only the number of columns changes.
    // This covers every row, the short trailing row of each group included:
    // that one used to shrink with the width instead of staying put.
    const int widths[] = { width - 172, 640, width, 1280, 1600 };
    for (int w : widths) {
        pv::JustifiedLayout narrow;
        narrow.layout(aspects, groups, w, target, spacing, 52, false);
        QVERIFY(narrow.rowCount() > 0);
        int rows = 0;
        for (int r = 0; r < narrow.rowCount(); ++r) {
            const QVariantMap row = narrow.row(r);
            if (row.value(QStringLiteral("header")).toBool())
                continue;
            ++rows;
            QVERIFY2(row.value(QStringLiteral("tileHeight")).toInt() == target,
                     qPrintable(QStringLiteral("width %1 row %2: height %3")
                                    .arg(w).arg(r)
                                    .arg(row.value(QStringLiteral("tileHeight")).toInt())));
            const QVariantList xs = row.value(QStringLiteral("xs")).toList();
            const QVariantList ws = row.value(QStringLiteral("ws")).toList();
            QVERIFY(xs.last().toInt() + ws.last().toInt() <= std::max(w, 1) + 1);
        }
        QVERIFY(rows > 1);
    }

    // Panoramic pictures at the shipped 320 px height: the trailing row still
    // gets moved up rather than shrunk, whatever the width.
    const QList<qreal> panoramas = { 3.0, 3.0, 1.78, 3.0, 0.75, 1.78, 3.0, 1.78, 1.0, 3.0 };
    const int tallWidths[] = { 1157, 1330, 1600 };
    for (int w : tallWidths) {
        pv::JustifiedLayout tall;
        tall.layout(panoramas, {}, w, 320, spacing, 52, true);
        QVERIFY(tall.rowCount() > 1);
        for (int r = 0; r < tall.rowCount(); ++r)
            QCOMPARE(tall.row(r).value(QStringLiteral("tileHeight")).toInt(), 320);
    }
}

void UiTest::justifiedGridFollowsAspect()
{
    // Sizes come from the file headers before any thumbnail exists.
    const QList<QSize> sizes = { QSize(300, 100), QSize(100, 300), QSize(200, 200) };
    // A subfolder keeps these files out of the folder scanned by integratedWindow.
    QDir(m_directory.path()).mkpath(QStringLiteral("aspect"));
    MediaItemListHelper items;
    for (int i = 0; i < sizes.size(); ++i) {
        const QString path = m_directory.filePath(QStringLiteral("aspect/%1.png").arg(i));
        QImage image(sizes.at(i), QImage::Format_RGB32);
        image.fill(Qt::darkCyan);
        QVERIFY(image.save(path));
        pv::MediaItem item = media(path, pv::Kind::Image);
        item.modified = QFileInfo(path).lastModified();
        items.append(item);
    }
    pv::MediaModel model;
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 600);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 600));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    const auto tileRect = [&](int index) {
        QVariant rect;
        QMetaObject::invokeMethod(grid.get(), "itemRect", Q_RETURN_ARG(QVariant, rect),
                                  Q_ARG(QVariant, index));
        return rect.toRectF();
    };
    // 3:1, 1:3 (shown as 2:3, cropped) and 1:1. A trailing row is never made
    // shorter than the configured height, so the two wide pictures fill the
    // first row and the square sits on a row of its own - both exactly 200 tall.
    QTRY_VERIFY(tileRect(0).width() > 2.5 * tileRect(2).width());
    const QRectF wide = tileRect(0);
    const QRectF tall = tileRect(1);
    const QRectF square = tileRect(2);
    QCOMPARE(wide.top(), tall.top());
    QCOMPARE(wide.height(), 200.0);
    QCOMPARE(tall.height(), 200.0);
    QCOMPARE(square.height(), 200.0);
    QVERIFY(square.top() > wide.top());
    QCOMPARE(square.width(), 200.0);
    // Cards follow each picture's aspect closely; a full row is widened a little
    // to fill the width (never stretched in height).
    QVERIFY(qAbs(wide.width() / wide.height() / 3.0 - 1.0) < 0.35);
    QVERIFY(qAbs(tall.width() / tall.height() / (2.0 / 3.0) - 1.0) < 0.35);
    const qreal available = grid->property("availableWidth").toReal();
    QCOMPARE(qRound(tall.right() - wide.left()), qRound(available));
}

void UiTest::integratedWindow()
{
    // Start unpinned so the test does not depend on what earlier tests did.
    pv::AppSettings::instance()->setSidebarPinned(false);
    pv::Browser::setInitialPaths({m_directory.path()});
    QQmlApplicationEngine engine;
    engine.addImageProvider(QStringLiteral("system"), new pv::SystemImageProvider);
    engine.loadFromModule("PicViewer", "Main");
    QCOMPARE(engine.rootObjects().size(), 1);
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst());
    QVERIFY(window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    // The sidebar lives on a 48px icon rail: it opens on hover without taking
    // space, and only the pinned state shrinks the grid.
    auto *host = window->findChild<QQuickItem *>(QStringLiteral("sidebarHost"));
    QVERIFY(host);
    auto *spacer = window->findChild<QQuickItem *>(QStringLiteral("sidebarSpacer"));
    QVERIFY(spacer);
    QTRY_COMPARE(qRound(host->width()), 48);
    QTRY_COMPARE(qRound(spacer->width()), 48);
    // Hovering the rail opens it over the grid, without moving the grid.
    QTest::mouseMove(window, QPoint(24, 200));
    QTRY_COMPARE_WITH_TIMEOUT(qRound(host->width()), 220, 2000);
    QTRY_COMPARE(qRound(spacer->width()), 48);
    // Pinning reserves layout space, so the grid shrinks with it.
    pv::AppSettings::instance()->setSidebarPinned(true);
    QTRY_COMPARE(qRound(host->width()), 220);
    QTRY_COMPARE(qRound(spacer->width()), 220);
    pv::AppSettings::instance()->setSidebarPinned(false);
    QTRY_COMPARE(qRound(spacer->width()), 48);
    // Walking away collapses the unpinned sidebar back to its rail.
    QTest::mouseMove(window, QPoint(700, 400));
    QTRY_COMPARE_WITH_TIMEOUT(qRound(host->width()), 48, 3000);
    // Pin it for the rest of the test: the sidebar content only exists while it
    // is open (it is either pinned or hovered).
    pv::AppSettings::instance()->setSidebarPinned(true);
    QTRY_COMPARE(qRound(host->width()), 220);
    auto *model = qvariant_cast<pv::MediaModel *>(window->property("activeModel"));
    QVERIFY(model);
    QTRY_COMPARE(model->count(), 2);
    auto *tools = window->findChild<QQuickItem *>(QStringLiteral("gridTools"));
    QVERIFY(tools);
    // Photos-style floating bar: grid content starts at the top and scrolls under it.
    QTRY_VERIFY(tools->width() > window->width() / 2.0);
    auto *gridItem = tools->parentItem()->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    QVERIFY(gridItem);
    QVERIFY(gridItem->property("topInset").toReal() >= tools->height());
    QVERIFY(gridItem->mapToScene(QPointF(0, 0)).y() < tools->mapToScene(QPointF(0, 0)).y());
    // Compact pill while browsing ungrouped, expands across the area while selecting.
    tools->setProperty("groupByDate", false);
    QTRY_VERIFY(tools->property("panelWidth").toReal() < tools->width() / 2.0);
    auto *settings = window->findChild<QQuickItem *>(QStringLiteral("sidebarSettings"));
    QVERIFY(settings);
    QVERIFY(settings->isVisible());
    const QPointF settingsPosition = settings->mapToScene(QPointF(0, 0));
    QVERIFY(settingsPosition.y() > window->height() - 100);
    QVERIFY(settingsPosition.x() < 220);
    model->selectAll();
    QTRY_COMPARE(tools->property("selectedCount").toInt(), 2);
    QTRY_COMPARE(tools->property("panelWidth").toReal(), tools->width());
    {
        // Selection circles of tiles under the expanded bar move below it.
        const qreal barBottom = tools->mapToScene(QPointF(0, tools->height())).y();
        const auto toggles = visualItems(gridItem, QStringLiteral("selectionToggle"));
        QVERIFY(!toggles.isEmpty());
        for (QQuickItem *toggle : toggles) {
            if (toggle->isVisible())
                QTRY_VERIFY(toggle->mapToScene(QPointF(0, 0)).y() >= barBottom - 0.5);
        }
    }
    // Clicking the sidebar leaves selection mode.
    model->selectAll();
    QTRY_COMPARE(model->selectedCount(), 2);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier, QPoint(110, 420));
    QTRY_COMPARE(model->selectedCount(), 0);
    QTRY_VERIFY(!gridItem->property("selectionMode").toBool());
    // Emptying the selection keeps selection mode on (bulk actions disabled);
    // a press outside the thumbnail area, here the status bar, leaves it.
    model->selectAll();
    QTRY_VERIFY(gridItem->property("selectionMode").toBool());
    model->clearSelection();
    QVERIFY(gridItem->property("selectionMode").toBool());
    QVERIFY(tools->property("selecting").toBool());
    {
        auto *deleteButton = tools->findChild<QQuickItem *>(QStringLiteral("deleteSelectionButton"));
        QVERIFY(deleteButton);
        QVERIFY(!deleteButton->isEnabled());
    }
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      QPoint(window->width() / 2, window->height() - 8));
    QTRY_VERIFY(!gridItem->property("selectionMode").toBool());
    QVERIFY(!tools->property("selecting").toBool());
    QVERIFY(QMetaObject::invokeMethod(window, "openViewer", Q_ARG(QVariant, 0)));
    QTRY_VERIFY(window->property("viewerOpen").toBool());
    {
        // The slideshow runs full screen and restores the window afterwards.
        auto *viewerPage = window->findChild<QQuickItem *>(QStringLiteral("viewerPage"));
        QVERIFY(viewerPage);
        viewerPage->setProperty("slideshowActive", true);
        QTRY_COMPARE(window->visibility(), QWindow::FullScreen);
        QVERIFY(!viewerPage->property("chromeVisible").toBool());
        // Stepping through the slideshow keeps the chrome hidden.
        viewerPage->setProperty("currentIndex", 1);
        QTRY_COMPARE(viewerPage->property("currentIndex").toInt(), 1);
        QVERIFY(!viewerPage->property("chromeVisible").toBool());
        viewerPage->setProperty("slideshowActive", false);
        QTRY_COMPARE(window->visibility(), QWindow::Windowed);
    }
    QVERIFY(QMetaObject::invokeMethod(window, "closeViewer"));
    QTRY_VERIFY(!window->property("viewerOpen").toBool());

    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Bulk selection"));
    QVERIFY(collection > 0);
    // A favored folder stands for its contents, so its file shows up as a tile.
    const QString bulkFolder = m_directory.filePath(QStringLiteral("bulk-folder"));
    QVERIFY(QDir().mkpath(bulkFolder));
    const QString bulkFile = bulkFolder + QStringLiteral("/bulk.png");
    {
        QFile file(bulkFile);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("stub");
    }
    QVERIFY(manager->addPaths(collection, {m_video, m_otherVideo, bulkFolder}));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollection",
                                    Q_ARG(QVariant, collection), Q_ARG(QVariant, "Bulk selection")));
    auto *favorites = qvariant_cast<pv::FavoritesItemModel *>(window->property("activeModel"));
    QVERIFY(favorites);
    QTRY_COMPARE(favorites->count(), 3);
    favorites->selectAll();
    QTRY_COMPARE(tools->property("selectedCount").toInt(), 3);
    QVERIFY(QMetaObject::invokeMethod(tools, "deleteSelectionClicked"));
    QTRY_COMPARE(favorites->count(), 0);
    // The folder's file is only hidden from the collection, not deleted.
    QVERIFY(!manager->isPathIncluded(collection, bulkFile));
    QVERIFY(QFile::exists(bulkFile));

    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::cleanupTestCase()
{
    for (const QString &name : QSqlDatabase::connectionNames()) {
        QSqlDatabase::database(name, false).close();
        QSqlDatabase::removeDatabase(name);
    }
}

void UiTest::gridReflowGlidesCards()
{
    const QString folder = m_directory.filePath(QStringLiteral("reflow"));
    QDir(folder).mkpath(QStringLiteral("."));
    const QSize sizes[] = { {400, 300}, {300, 400}, {600, 300}, {400, 400}, {320, 180}, {300, 450} };
    for (int i = 0; i < 40; ++i) {
        QImage image(sizes[i % 6], QImage::Format_RGB32);
        image.fill(QColor::fromHsv((i * 37) % 360, 140, 200));
        QVERIFY(image.save(folder + QStringLiteral("/%1.png").arg(i, 2, 10, QLatin1Char('0'))));
    }
    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(false);
    pv::Browser::setInitialPaths({});

    // Leaked on purpose: see folderMenuTogglesRecursion().
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    window->resize(1240, 820);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));
    QTest::mouseMove(window, QPoint(700, 400));
    auto *controller = window->findChild<QObject *>(QStringLiteral("browserController"));
    for (const QVariant &entry : controller->property("roots").toList())
        QMetaObject::invokeMethod(controller, "removeRoot",
                                  Q_ARG(QString, entry.toMap().value(QStringLiteral("path")).toString()));
    QMetaObject::invokeMethod(controller, "addRootPath", Q_ARG(QString, folder));
    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    auto *list = window->findChild<QQuickItem *>(QStringLiteral("groupedList"));
    auto *layer = window->findChild<QQuickItem *>(QStringLiteral("reflowLayer"));
    auto *animation = grid ? grid->findChild<QObject *>(QStringLiteral("reflowAnimation")) : nullptr;
    QVERIFY(grid && list && layer && animation);
    QTRY_COMPARE(grid->property("count").toInt(), 40);
    QVERIFY(waitForTiles(grid));
    QTest::qWait(400);

    // Visible cards by model row, in grid coordinates.
    const auto rectIn = [&](QQuickItem *item) {
        return item->mapRectToItem(grid, QRectF(0, 0, item->width(), item->height()));
    };
    const auto visibleCells = [&]() {
        QHash<int, QRectF> cells;
        const QRectF viewport(0, 0, list->width(), list->height());
        std::function<void(QQuickItem *)> walk = [&](QQuickItem *item) {
            for (QQuickItem *child : item->childItems()) {
                const QVariant row = child->property("row");
                if (row.isValid() && child->property("thumbSource").isValid()) {
                    if (child->isVisible() && rectIn(child).intersects(viewport))
                        cells.insert(row.toInt(), rectIn(child));
                } else {
                    walk(child);
                }
            }
        };
        walk(list);
        return cells;
    };
    const auto sameRect = [](const QRectF &a, const QRectF &b) {
        return qAbs(a.x() - b.x()) < 0.5 && qAbs(a.y() - b.y()) < 0.5
               && qAbs(a.width() - b.width()) < 0.5 && qAbs(a.height() - b.height()) < 0.5;
    };

    for (int round = 0; round < 2; ++round) {
        const QHash<int, QRectF> before = visibleCells();
        QVERIFY(before.size() > 8);
        QVERIFY(QMetaObject::invokeMethod(window, "toggleSidebar"));
        QTRY_VERIFY(grid->property("reflowing").toBool());
        animation->setProperty("paused", true);
        grid->setProperty("reflowProgress", 0.0);

        // First frame: every card that was on screen is exactly where it was,
        // so the hand-over to the ghosts cannot flash.
        const auto ghosts = visualItems(layer, QStringLiteral("reflowGhost"));
        int exits = 0;
        int enters = 0;
        for (QQuickItem *ghost : ghosts) {
            const QVariantMap data = ghost->property("modelData").toMap();
            const int row = data.value(QStringLiteral("item")).toInt();
            const int kind = data.value(QStringLiteral("kind")).toInt();
            exits += kind == 1;
            enters += kind == 2;
            if (kind != 2 && before.contains(row)) {
                QVERIFY2(sameRect(rectIn(ghost), before.value(row)),
                         qPrintable(QStringLiteral("round %1: card %2 starts away from its tile")
                                        .arg(round).arg(row)));
            }
        }
        // Narrowing pushes cards to the next row and widening pulls them back:
        // they leave one row and enter the other instead of flying across.
        QVERIFY(exits > 0);
        QVERIFY(enters > 0);

        // Last frame: every landing card covers its real cell exactly.
        grid->setProperty("reflowProgress", 1.0);
        animation->setProperty("paused", false);
        const QHash<int, QRectF> after = visibleCells();
        QVERIFY(after.size() > 8);
        for (QQuickItem *ghost : ghosts) {
            const QVariantMap data = ghost->property("modelData").toMap();
            const int row = data.value(QStringLiteral("item")).toInt();
            if (data.value(QStringLiteral("kind")).toInt() != 1 && after.contains(row)) {
                QVERIFY2(sameRect(rectIn(ghost), after.value(row)),
                         qPrintable(QStringLiteral("round %1: card %2 lands off its cell")
                                        .arg(round).arg(row)));
            }
        }
        QTRY_VERIFY(!grid->property("reflowing").toBool());
        QVERIFY(!layer->isVisible());
        QTest::qWait(400);
    }

    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::timelineSingleDayFolderHasLabels()
{
    // Every picture taken on the same day leaves the strip with a single tick.
    // The axis then has to fall back to that day instead of measuring zero
    // pixels per day and picking the coarsest level (a lone year in the corner).
    pv::MediaModel model;
    MediaItemListHelper items;
    for (int i = 0; i < 6; ++i) {
        pv::MediaItem item = media(m_directory.filePath(QStringLiteral("one-day-%1.png").arg(i)),
                                   pv::Kind::Image);
        item.created = QDateTime(QDate(2026, 5, 17), QTime(9 + i, 0));
        items.append(item);
    }
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());
    QTRY_COMPARE_WITH_TIMEOUT(timeline->property("ticks").toList().size(), 1, 5000);

    QVariantList marks;
    QTRY_VERIFY_WITH_TIMEOUT(!(marks = timeline->property("marks").toList()).isEmpty(), 5000);
    // The one day the folder is inside is named; the coarsest possible axis
    // (a single year in the corner) is not.
    QStringList texts;
    for (const QVariant &value : marks)
        texts.append(value.toMap().value(QStringLiteral("text")).toString());
    qInfo() << "single day labels" << timeline->property("labelLevel").toString() << texts;
    QVERIFY2(texts.join(QLatin1Char(' ')).contains(QStringLiteral("17")),
             qPrintable(texts.join(QLatin1Char(' '))));
    QCOMPARE(timeline->property("labelLevel").toString(), QStringLiteral("day/1"));
}

void UiTest::timelineLabelsFollowTheFolder()
{
    // Switching folders keeps the same axes settings: same label level, same
    // number of groups, same top date. The labels still have to be rebuilt for
    // the new strip, or they keep the previous folder's positions and vanish.
    const auto build = [&](const QString &name, const QList<QDate> &days) {
        auto *model = new pv::MediaModel();
        MediaItemListHelper items;
        int n = 0;
        for (const QDate &day : days) {
            pv::MediaItem item = media(m_directory.filePath(
                                           QStringLiteral("%1-%2.png").arg(name).arg(n++)),
                                       pv::Kind::Image);
            item.created = QDateTime(day, QTime(12, 0));
            items.append(item);
        }
        model->appendItems(items);
        model->finishScan();
        return model;
    };

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    const auto labelsFor = [&](pv::MediaModel *model) -> QStringList {
        grid->setProperty("model", QVariant::fromValue(model));
        for (int i = 0; i < 100; ++i) {
            QTest::qWait(50);
            if (timeline->isVisible() && !timeline->property("marks").toList().isEmpty())
                break;
        }
        QTest::qWait(150);
        const QVariantList marks = timeline->property("marks").toList();
        QStringList texts;
        for (const QVariant &value : marks)
            texts.append(value.toMap().value(QStringLiteral("text")).toString());
        return texts;
    };

    // Two folders with the same shape and the same top month but different days.
    std::unique_ptr<pv::MediaModel> first(build(QStringLiteral("a"), { QDate(2026, 5, 1),
                                                                     QDate(2026, 5, 3),
                                                                     QDate(2026, 5, 5),
                                                                     QDate(2026, 5, 7) }));
    std::unique_ptr<pv::MediaModel> second(build(QStringLiteral("b"), { QDate(2026, 6, 2),
                                                                      QDate(2026, 6, 4),
                                                                      QDate(2026, 6, 6),
                                                                      QDate(2026, 6, 8) }));
    labelsFor(first.get());
    const QStringList secondLabels = labelsFor(second.get());
    QVERIFY2(secondLabels.join(QLatin1Char(' ')).contains(QStringLiteral("6月")),
             qPrintable(secondLabels.join(QLatin1Char(' '))));
}

void UiTest::collectionFolderShowsTilesAtOnce()
{
    // Opening a folder from the collection shows its pictures right away: the
    // rows across the viewport are laid out, not placeholder rows that draw
    // nothing (which looked like an empty folder until a scroll).
    const QString big = m_directory.filePath(QStringLiteral("open-big"));
    const QString small = m_directory.filePath(QStringLiteral("open-small"));
    QVERIFY(QDir().mkpath(big));
    QVERIFY(QDir().mkpath(small));
    for (int i = 0; i < 40; ++i) {
        QImage image(80, 60, QImage::Format_RGB32);
        image.fill(QColor::fromHsv(i * 5, 160, 200));
        QVERIFY(image.save(big + QStringLiteral("/pic%1.png").arg(i, 2, 10, QLatin1Char('0'))));
    }
    for (int i = 0; i < 3; ++i) {
        QImage image(80, 60, QImage::Format_RGB32);
        image.fill(QColor::fromHsv(40 + i * 40, 200, 180));
        QVERIFY(image.save(small + QStringLiteral("/small%1.png").arg(i)));
    }

    pv::AppSettings::instance()->saveRoots({});
    pv::AppSettings::instance()->setSidebarPinned(true);
    pv::AppSettings::instance()->setGroupByDate(true);
    pv::Browser::setInitialPaths({});
    auto *engine = loadMainWindow();
    auto *window = qobject_cast<QQuickWindow *>(engine->rootObjects().constFirst());
    QVERIFY(window);
    placeAwayFromCursor(*window);
    QVERIFY(QTest::qWaitForWindowExposed(window));

    auto *manager = pv::FavoritesManager::instance();
    const int collection = manager->createCollection(QStringLiteral("Open"));
    QVERIFY(collection > 0);
    QVERIFY(manager->addPaths(collection, { big, small }));
    QVERIFY(QMetaObject::invokeMethod(window, "refreshCollections"));
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionById", Q_ARG(QVariant, collection)));

    auto *favorites = qvariant_cast<pv::FavoritesItemModel *>(window->property("activeModel"));
    QVERIFY(favorites);
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 43, 15000);

    auto *grid = window->findChild<QQuickItem *>(QStringLiteral("thumbGrid"));
    auto *list = window->findChild<QQuickItem *>(QStringLiteral("groupedList"));
    auto *layout = grid ? grid->findChild<pv::JustifiedLayout *>() : nullptr;
    QVERIFY(grid && list && layout);

    // Every row across the viewport holds real tiles, none of them a placeholder.
    const auto viewportIsLaidOut = [&]() {
        const qreal top = list->property("contentY").toReal()
                          - list->property("originY").toReal();
        const qreal bottom = top + list->height();
        bool any = false;
        for (int r = 0; r < layout->rowCount(); ++r) {
            const QVariantMap row = layout->row(r);
            const qreal y = row.value(QStringLiteral("y")).toReal();
            const qreal h = row.value(QStringLiteral("h")).toReal();
            if (y + h <= top || y >= bottom)
                continue;
            if (row.value(QStringLiteral("header")).toBool())
                continue;
            any = true;
            if (row.value(QStringLiteral("placeholder")).toBool())
                return false;
        }
        return any;
    };

    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionFolder", Q_ARG(QVariant, collection),
                                      Q_ARG(QVariant, big)));
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 40, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(viewportIsLaidOut(), 5000);

    // Scrolled to the end, then another folder: the viewport still shows laid
    // out rows, without waiting for the wheel.
    list->setProperty("contentY", list->property("originY").toReal() + 1600);
    QTest::qWait(300);
    QVERIFY(QMetaObject::invokeMethod(window, "openCollectionFolder", Q_ARG(QVariant, collection),
                                      Q_ARG(QVariant, small)));
    QTRY_COMPARE_WITH_TIMEOUT(favorites->count(), 3, 15000);
    QTRY_VERIFY_WITH_TIMEOUT(viewportIsLaidOut(), 5000);

    QVERIFY(manager->removeCollection(collection));
    if (window->activeFocusItem())
        window->activeFocusItem()->setFocus(false);
    window->close();
    QCoreApplication::processEvents();
}

void UiTest::timelineLabelsStayInsideTheFolderDates()
{
    // The axis keeps labels a little outside the window so they do not pop in
    // while it slides, but never outside the days the folder actually has
    // pictures on: a folder ending in December used to label the next January
    // as a new year (2027) in ascending order.
    pv::MediaModel model;
    model.setSortKey(QStringLiteral("created"));
    model.setSortAscending(false);
    MediaItemListHelper items;
    const QDate firstDay(2023, 7, 13);
    const QDate lastDay(2026, 12, 13);
    for (QDate day = firstDay; day <= lastDay; day = day.addDays(1)) {
        pv::MediaItem item = media(m_directory.filePath(
                                       QStringLiteral("edge_%1.png")
                                           .arg(day.toString(QStringLiteral("yyyyMMdd")))),
                                   pv::Kind::Image);
        item.created = QDateTime(day, QTime(12, 0));
        items.append(item);
    }
    model.appendItems(items);
    model.finishScan();

    QQuickWindow window;
    window.resize(900, 700);
    auto grid = create(QStringLiteral("ThumbGrid"));
    QVERIFY(grid);
    grid->setParentItem(window.contentItem());
    grid->setSize(QSizeF(900, 700));
    grid->setProperty("model", QVariant::fromValue(&model));
    window.show();
    QVERIFY(QTest::qWaitForWindowExposed(&window));

    auto *timeline = grid->findChild<QQuickItem *>(QStringLiteral("dateTimeline"));
    QVERIFY(timeline);
    QTRY_VERIFY(timeline->isVisible());

    struct Labels
    {
        QStringList texts;
        qint64 badDay = -1;
        bool empty = true;
    };
    const QDate firstMonth(firstDay.year(), firstDay.month(), 1);
    const QDate lastMonth(lastDay.year(), lastDay.month(), 1);
    const auto collect = [&]() {
        Labels out;
        QVariantList marks;
        for (int i = 0; i < 100; ++i) {
            QTest::qWait(50);
            marks = timeline->property("marks").toList();
            if (!marks.isEmpty())
                break;
        }
        out.empty = marks.isEmpty();
        for (const QVariant &value : marks) {
            const QVariantMap map = value.toMap();
            out.texts.append(map.value(QStringLiteral("text")).toString());
            // The label pinned to the top edge names the month or year the column
            // is inside, so it sits on that period's first day by design.
            if (map.value(QStringLiteral("pinned")).toBool())
                continue;
            const qint64 day = qRound64(map.value(QStringLiteral("day")).toDouble());
            const QDate date = QDate::fromJulianDay(day);
            // A label may sit on the first day of its month (the month the folder
            // starts in), but never name a month or year the folder has no
            // pictures in at all.
            const QDate period(date.year(), date.month(), 1);
            const bool isYear = map.value(QStringLiteral("isYear")).toBool();
            if (out.badDay < 0 && (isYear
                    ? date.year() < firstDay.year() || date.year() > lastDay.year()
                    : period < firstMonth || period > lastMonth))
                out.badDay = day;
        }
        return out;
    };
    const Labels descending = collect();
    QVERIFY2(!descending.empty, "no labels");
    QVERIFY2(descending.badDay < 0,
             qPrintable(QStringLiteral("level %1, day %2, labels %3")
                            .arg(timeline->property("labelLevel").toString())
                            .arg(descending.badDay)
                            .arg(descending.texts.join(QLatin1Char(' ')))));
    QVERIFY2(!descending.texts.join(QLatin1Char(' ')).contains(QStringLiteral("2027")),
             qPrintable(descending.texts.join(QLatin1Char(' '))));

    model.setSortAscending(true);
    QTRY_COMPARE(timeline->property("ticks").toList().first().toMap().value("day").toInt(),
                 int(firstDay.toJulianDay()));
    const Labels ascending = collect();
    QVERIFY2(!ascending.empty, "no labels");
    QVERIFY2(ascending.badDay < 0,
             qPrintable(QStringLiteral("level %1, day %2, labels %3")
                            .arg(timeline->property("labelLevel").toString())
                            .arg(ascending.badDay)
                            .arg(ascending.texts.join(QLatin1Char(' ')))));
    QVERIFY2(!ascending.texts.join(QLatin1Char(' ')).contains(QStringLiteral("2027")),
             qPrintable(ascending.texts.join(QLatin1Char(' '))));
    // The latest year remains named; coarser month steps may skip December.
    QVERIFY2(ascending.texts.join(QLatin1Char(' ')).contains(QStringLiteral("2026")),
             qPrintable(ascending.texts.join(QLatin1Char(' '))));
    QVERIFY2(descending.texts.join(QLatin1Char(' ')).contains(QStringLiteral("2026")),
             qPrintable(descending.texts.join(QLatin1Char(' '))));
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    UiTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "ui_test.moc"
