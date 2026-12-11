#include "appsettings.h"
#include "audioboost.h"
#include "browser.h"
#include "favoritesmanager.h"
#include "formatregistry.h"
#include "justifiedlayout.h"
#include "mediamodel.h"

#include <QGuiApplication>
#include <QAudioBuffer>
#include <QAudioFormat>
#include <QAudioOutput>
#include <QCursor>
#include <QScreen>
#include <QAbstractNativeEventFilter>
#include <QDataStream>
#include <QFile>
#include <QImage>
#include <QMediaPlayer>
#include <QQmlApplicationEngine>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QSettings>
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

} // namespace

class UiTest : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void singleClickAndSelection();
    void groupedGridAndTimeline();
    void viewerNavigationFitAndScrubber();
    void videoEndActions();
    void titleBarDoubleClick();
    void floatingLayersKeepWindowControls();
    void mediaSliderTrackSplit();
    void dragRangeSelection();
    void justifiedLayoutRows();
    void justifiedGridFollowsAspect();
    void cardQuickActionsAndDetailsPane();
    void folderRecursionModes();
    void folderRecursionPersists();
    void toolbarRefreshAndFolderFavorite();
    void folderMenuTogglesRecursion();
    void collectionFoldersInSidebar();

    void sidebarRailAndFolderOrder();
    void gridReflowGlidesCards();
    void externalOpenAndTempFolders();


    
    void videoCardDurationLining();
    void settingsTabsAndFileAssociation();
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
};

void UiTest::initTestCase()
{
    QVERIFY(m_directory.isValid());
    qputenv("PICVIEWER_DATA_DIR", m_directory.path().toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, m_directory.path());
    QCoreApplication::setOrganizationName(QStringLiteral("PicViewerUiTest"));
    QCoreApplication::setApplicationName(QStringLiteral("PicViewerUiTest"));
    pv::AppSettings::instance()->setVideoEndAction(QStringLiteral("loop"));
    m_video = m_directory.filePath(QStringLiteral("a.avi"));
    m_otherVideo = m_directory.filePath(QStringLiteral("b.avi"));
    QVERIFY(writeVideo(m_video));
    QVERIFY(QFile::copy(m_video, m_otherVideo));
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

    // Month marks: six days spread over at most two months -> labelled marks.
    const auto labels = visualItems(timeline, QStringLiteral("timelineLabel"));
    QVERIFY(!labels.isEmpty());
    QVERIFY(labels.first()->isVisible());
    QCOMPARE(labels.first()->property("text").toString(), QString::number(today.year()));

    // Dragging the timeline to the bottom jumps to the oldest dates.
    const QPointF top = timeline->mapToScene(QPointF(timeline->width() / 2, 4));
    const QPointF bottom = timeline->mapToScene(QPointF(timeline->width() / 2, timeline->height() - 4));
    QTest::mousePress(&window, Qt::LeftButton, Qt::NoModifier, top.toPoint());
    QTest::mouseMove(&window, bottom.toPoint());
    QTest::mouseRelease(&window, Qt::LeftButton, Qt::NoModifier, bottom.toPoint());
    QTRY_VERIFY(list->property("contentY").toReal() - list->property("originY").toReal() > 1500);
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, top.toPoint());
    QTRY_VERIFY(list->property("contentY").toReal() - list->property("originY").toReal() < 10);

    // The first tile sits under the first date header and opens row 0.
    QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(60, 52 + 60));
    QTRY_COMPARE(opened.count(), 1);
    QCOMPARE(opened.at(0).at(0).toInt(), 0);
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

    auto *engine = new QQmlApplicationEngine;
    engine->loadFromModule("PicViewer", "Main");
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

    auto *engine = new QQmlApplicationEngine;
    engine->loadFromModule("PicViewer", "Main");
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
    auto *engine = new QQmlApplicationEngine;
    engine->loadFromModule("PicViewer", "Main");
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
    auto *engine = new QQmlApplicationEngine;
    engine->loadFromModule("PicViewer", "Main");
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
    auto *engine = new QQmlApplicationEngine;
    engine->loadFromModule("PicViewer", "Main");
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
    auto *engine = new QQmlApplicationEngine;
    engine->loadFromModule("PicViewer", "Main");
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
    // Drop the default Pictures root.
    for (const QString &path : pathList(controller->property("roots")))
        QVERIFY(QMetaObject::invokeMethod(controller, "removeRoot", Q_ARG(QString, path)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 0);

    // "Don't remember": the folder only shows up as a temporary one.
    QVERIFY(QMetaObject::invokeMethod(controller, "openExternalPath",
                                      Q_ARG(QString, savedFile)));
    QTRY_COMPARE(pathList(controller->property("tempRoots")).size(), 1);
    QCOMPARE(pathList(controller->property("tempRoots")).first(), QDir::cleanPath(saved));
    QCOMPARE(pathList(controller->property("roots")).size(), 0);
    QVERIFY(settings->loadRoots().isEmpty());
    auto *tempRow = visualItems(window->contentItem(),
                                QStringLiteral("tempFolderRow_0")).value(0);
    QVERIFY(tempRow);
    QTRY_VERIFY(tempRow->isVisible());

    // Its row spells out the full path on hover, like the saved folder rows.
    auto *tempTip = tempRow->findChild<QObject *>(QStringLiteral("tempFolderPathTip"));
    QVERIFY(tempTip);
    QCOMPARE(tempTip->property("folderPath").toString(), QDir::cleanPath(saved));

    // Opening the same folder again does not duplicate it.
    QVERIFY(QMetaObject::invokeMethod(controller, "openExternalPath",
                                      Q_ARG(QString, saved)));
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 1);

    // Saving it moves it into the persisted folder list.
    QVERIFY(QMetaObject::invokeMethod(controller, "promoteTempRoot",
                                      Q_ARG(QString, saved)));
    QTRY_COMPARE(pathList(controller->property("roots")).size(), 1);
    QCOMPARE(pathList(controller->property("tempRoots")).size(), 0);
    QCOMPARE(settings->loadRoots().size(), 1);

    // Opening a folder that is already saved never lands in the temp area.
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

    const auto popupColor = [&]() {
        auto *background = popup->property("background").value<QQuickItem *>();
        return background ? background->property("color").value<QColor>() : QColor();
    };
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

    auto *selectAllImages = dialog->findChild<QObject *>(QStringLiteral("selectAllImages"));
    auto *registerButton = dialog->findChild<QObject *>(QStringLiteral("registerSelectedButton"));
    QVERIFY(selectAllImages);
    QVERIFY(registerButton);
    // The format lists are real checkboxes in the item tree.
    auto *content = qvariant_cast<QQuickItem *>(dialog->property("contentItem"));
    QVERIFY(content);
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
    QMetaObject::invokeMethod(dialog.get(), "close");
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
    auto *engine = new QQmlApplicationEngine;
    engine->loadFromModule("PicViewer", "Main");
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

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QQuickStyle::setStyle(QStringLiteral("Basic"));
    UiTest test;
    return QTest::qExec(&test, argc, argv);
}

#include "ui_test.moc"
