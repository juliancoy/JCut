#include "editor.h"
#include "playback_debug.h"
#include "startup_project_state.h"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFont>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMessageBox>
#include <QMenuBar>
#include <QMenu>
#include <QScreen>
#include <QSettings>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolTip>
#include <QWidget>
#include <QtConcurrent/QtConcurrentRun>

#include <cmath>

using namespace editor;

namespace {
constexpr int kMinApplicationFontPointSize = 8;
constexpr int kMaxApplicationFontPointSize = 96;
constexpr int kCompactLayoutWidth = 900;
constexpr int kPhoneLayoutWidth = 640;

bool restVulkanDiagnosticsModeEnabled()
{
    const QString value = qEnvironmentVariable("JCUT_REST_VULKAN_DIAGNOSTICS").trimmed().toLower();
    return value == QStringLiteral("1") ||
           value == QStringLiteral("true") ||
           value == QStringLiteral("yes") ||
           value == QStringLiteral("on");
}
}

void EditorWindow::setupWindowChrome()
{
    auto* fileMenu = menuBar()->addMenu(tr("&File"));
    auto* newWindow = fileMenu->addAction(tr("&New Window"));
    newWindow->setObjectName(QStringLiteral("action.new_window"));
    newWindow->setShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+N")));
    connect(newWindow, &QAction::triggered, this, &EditorWindow::openNewWindow);
    updateProjectWindowTitle();
    QScreen* targetScreen = screen();
    if (!targetScreen) {
        targetScreen = QGuiApplication::primaryScreen();
    }
    const QRect available = targetScreen ? targetScreen->availableGeometry()
                                         : QRect(0, 0, 1280, 800);
    const bool compactScreen = available.width() < kCompactLayoutWidth;
    const int edgeMargin = compactScreen ? 0 : 80;
    const int verticalMargin = compactScreen ? 0 : 120;
    const int maxWidth = qMax(360, available.width() - edgeMargin);
    const int maxHeight = qMax(520, available.height() - verticalMargin);
    const int width = compactScreen ? maxWidth : qMin(1500, maxWidth);
    const int height = compactScreen ? maxHeight : qMin(860, maxHeight);
    resize(width, height);
    move(available.center() - rect().center());
}

void EditorWindow::updateProjectWindowTitle(const QString& projectId, bool readOnly)
{
    QString title = QStringLiteral("JCut");
    if (!projectId.trimmed().isEmpty()) {
        title += QStringLiteral(" — %1").arg(projectId.trimmed());
    }
    title += QStringLiteral(" — PID %1").arg(QCoreApplication::applicationPid());
    if (readOnly) {
        title += QStringLiteral(" — Read Only");
    }
    setWindowTitle(title);
}

void EditorWindow::setupMainLayout(QElapsedTimer &ctorTimer)
{
    if (restVulkanDiagnosticsModeEnabled()) {
        qputenv("JCUT_PREVIEW_BACKEND", "vulkan");
        qputenv("JCUT_VULKAN_PREVIEW_PRESENTER", "direct");
        qputenv("JCUT_RENDER_BACKEND", "vulkan");
        qDebug() << "[STARTUP] REST Vulkan diagnostics mode enabled; forcing Vulkan preview path";
    }

    auto *central = new QWidget(this);
    auto *rootLayout = new QHBoxLayout(central);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    auto *splitter = new QSplitter(Qt::Horizontal, central);
    splitter->setObjectName(QStringLiteral("layout.main_splitter"));
    splitter->setChildrenCollapsible(false);
    splitter->setHandleWidth(6);
    splitter->setStyleSheet(QStringLiteral(
        "QSplitter::handle { background: #1e2a36; }"
        "QSplitter::handle:hover { background: #3a5068; }"));
    rootLayout->addWidget(splitter);

    qDebug() << "[STARTUP] Building explorer pane...";
    m_explorerPane = new ExplorerPane(this);
    m_explorerPane->setObjectName(QStringLiteral("column.explorer"));
    m_explorerPane->setMinimumWidth(220);
    m_explorerPane->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    splitter->addWidget(m_explorerPane);

    connect(m_explorerPane, &ExplorerPane::fileActivated, this, [this](const QString& filePath) {
        addFileToTimeline(filePath);
    });
    connect(m_explorerPane, &ExplorerPane::transcriptionRequested, this, &EditorWindow::openTranscriptionWindow);
    connect(m_explorerPane, &ExplorerPane::folderRootChosen, this, [this](const QString& path) {
        changeMediaRoot(path);
    });
    connect(m_explorerPane, &ExplorerPane::stateChanged, this, [this]() {
        scheduleSaveState();
        pushHistorySnapshot();
    });
    qDebug() << "[STARTUP] Explorer pane built in" << ctorTimer.elapsed() << "ms";
    startupProfileMark(QStringLiteral("layout.explorer_pane.done"),
                       QJsonObject{{QStringLiteral("ctor_elapsed_ms"), ctorTimer.elapsed()}});

    qDebug() << "[STARTUP] Building editor pane...";
    QElapsedTimer editorPaneTimer;
    editorPaneTimer.start();
    QWidget* editorPane = buildEditorPane();
    if (editorPane) {
        editorPane->setObjectName(QStringLiteral("column.editor"));
        editorPane->setMinimumWidth(280);
        editorPane->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    splitter->addWidget(editorPane);
    m_explorerPane->setPreviewWindow(m_preview);
    qDebug() << "[STARTUP] Editor pane built in" << editorPaneTimer.elapsed() << "ms";
    startupProfileMark(QStringLiteral("layout.editor_pane.done"),
                       QJsonObject{{QStringLiteral("elapsed_ms"), editorPaneTimer.elapsed()}});

    m_inspectorPane = new InspectorPane(this);
    m_inspectorPane->setObjectName(QStringLiteral("column.inspector"));
    m_inspectorPane->setMinimumWidth(260);
    m_inspectorPane->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Expanding);
    splitter->addWidget(m_inspectorPane);
    m_inspectorTabs = m_inspectorPane->tabs();
    if (m_inspectorPane) {
        QWidget* authHeader = new QWidget(m_inspectorPane);
        auto* authRow = new QHBoxLayout(authHeader);
        authRow->setContentsMargins(0, 0, 0, 0);
        authRow->setSpacing(4);

        m_profileAvatarButton = new QPushButton(authHeader);
        m_profileAvatarButton->setObjectName(QStringLiteral("tabs.profile_avatar_button"));
        m_profileAvatarButton->setCursor(Qt::PointingHandCursor);
        m_profileAvatarButton->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Fixed);
        m_profileAvatarButton->setMinimumHeight(30);
        m_profileAvatarButton->setToolTip(QStringLiteral("Sign in to sync purchases and licenses"));
        connect(m_profileAvatarButton, &QPushButton::clicked, this, [this]() {
            onProfileAvatarButtonClicked();
        });

        m_profileCopyLoginButton = new QToolButton(authHeader);
        m_profileCopyLoginButton->setObjectName(QStringLiteral("tabs.profile_copy_login_button"));
        m_profileCopyLoginButton->setCursor(Qt::PointingHandCursor);
        m_profileCopyLoginButton->setText(QStringLiteral("📋"));
        m_profileCopyLoginButton->setStyleSheet(QStringLiteral(
            "QToolButton#tabs\\.profile_copy_login_button {"
            " border: 1px solid #2e3b4a; border-radius: 6px; padding: 0; background: #1b2430; font-size: 14px; }"
            "QToolButton#tabs\\.profile_copy_login_button:hover { background: #233142; border-color: #4a5c71; }"));
        m_profileCopyLoginButton->setFixedSize(30, 30);
        m_profileCopyLoginButton->setToolTip(QStringLiteral("Copy browser sign-in URL"));
        connect(m_profileCopyLoginButton, &QToolButton::clicked, this, [this]() {
            copySupabaseSignInUrl();
        });

        authRow->addWidget(m_profileAvatarButton);
        authRow->addWidget(m_profileCopyLoginButton);
        m_inspectorPane->setHeaderWidget(authHeader);
        updateProfileAvatarButton();
    }
    if (m_inspectorTabs && m_preview) {
        const auto isTabNamed = [this](const QString& name) -> bool {
            if (!m_inspectorTabs) {
                return false;
            }
            const int index = m_inspectorTabs->currentIndex();
            return index >= 0 && m_inspectorTabs->tabText(index).compare(name, Qt::CaseInsensitive) == 0;
        };
        auto syncCorrectionOverlayVisibility = [this, isTabNamed]() {
            const bool show = isTabNamed(QStringLiteral("Corrections"));
            if (m_preview) {
                m_preview->setShowCorrectionOverlays(show);
            }
            if (!show && m_correctionsTab) {
                m_correctionsTab->stopDrawing();
            }
        };
        auto syncTranscriptOverlayInteraction = [this, isTabNamed]() {
            if (!m_preview) {
                return;
            }
            const bool enabled = isTabNamed(QStringLiteral("Transcript"));
            m_preview->setTranscriptOverlayInteractionEnabled(enabled);
        };
        auto syncTitleOverlayInteraction = [this, isTabNamed]() {
            if (!m_preview) {
                return;
            }
            const bool textOnly = isTabNamed(QStringLiteral("Text"));
            m_preview->setTitleOverlayInteractionOnly(textOnly);
        };
        connect(m_inspectorTabs, &QTabWidget::currentChanged, this, [this, syncCorrectionOverlayVisibility](int) {
            syncCorrectionOverlayVisibility();
            scheduleSaveState();
        });
        connect(m_inspectorTabs, &QTabWidget::currentChanged, this, [syncTranscriptOverlayInteraction](int) {
            syncTranscriptOverlayInteraction();
        });
        connect(m_inspectorTabs, &QTabWidget::currentChanged, this, [syncTitleOverlayInteraction](int) {
            syncTitleOverlayInteraction();
        });
        syncCorrectionOverlayVisibility();
        syncTranscriptOverlayInteraction();
        syncTitleOverlayInteraction();
    }

    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    splitter->setStretchFactor(2, 0);
    splitter->setCollapsible(0, true);
    splitter->setCollapsible(1, false);
    splitter->setCollapsible(2, true);

    const int shellWidth = width();
    if (shellWidth <= kPhoneLayoutWidth) {
        m_explorerPane->setMinimumWidth(0);
        m_inspectorPane->setMinimumWidth(0);
        splitter->setSizes({0, shellWidth, 0});
    } else if (shellWidth <= kCompactLayoutWidth) {
        m_explorerPane->setMinimumWidth(0);
        m_inspectorPane->setMinimumWidth(220);
        splitter->setSizes({0, qMax(1, shellWidth - 220), 220});
    } else {
        splitter->setSizes({300, 1040, 360});
    }

    setCentralWidget(central);
    startupProfileMark(QStringLiteral("layout.central_widget.done"));
}

void EditorWindow::setupPlaybackTimers()
{
    connect(&m_playbackTimer, &QTimer::timeout, this, [this]() {
        advanceFrame();
    });
    m_playbackTimer.setTimerType(Qt::PreciseTimer);
    updatePlaybackTimerInterval();
}

void EditorWindow::setupShortcuts()
{
    qApp->installEventFilter(this);

    auto *undoShortcut = new QShortcut(QKeySequence::Undo, this);
    connect(undoShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) {
            return;
        }
        undoHistory();
    });

    auto *redoShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+Shift+Z")), this);
    connect(redoShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) {
            return;
        }
        redoHistory();
    });

    auto *splitShortcut = new QShortcut(QKeySequence(QStringLiteral("Ctrl+B")), this);
    connect(splitShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) {
            return;
        }
        if (m_timeline && m_timeline->splitSelectedClipAtFrame(m_timeline->currentFrame())) {
            refreshTimelineStructureInspectorViews();
        }
    });

    auto *razorShortcut = new QShortcut(QKeySequence(QStringLiteral("B")), this);
    connect(razorShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) return;
        if (!m_timeline) return;
        m_timeline->setToolMode(
            m_timeline->toolMode() == TimelineWidget::ToolMode::Razor
                ? TimelineWidget::ToolMode::Select
                : TimelineWidget::ToolMode::Razor);
    });

    auto *escRazorShortcut = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escRazorShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) return;
        if (m_timeline && m_timeline->toolMode() != TimelineWidget::ToolMode::Select)
            m_timeline->setToolMode(TimelineWidget::ToolMode::Select);
    });

    auto *deleteShortcut = new QShortcut(QKeySequence::Delete, this);
    connect(deleteShortcut, &QShortcut::activated, this, [this]() {
        if (focusInTranscriptTable() || focusInKeyframeTable() || focusInGradingTable() || focusInOpacityTable() ||
            shouldBlockGlobalEditorShortcuts()) {
            return;
        }
        if (m_timeline && m_timeline->deleteSelectedClip()) {
            refreshTimelineStructureInspectorViews();
        }
    });

    auto *nudgeLeftShortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+Left")), this);
    connect(nudgeLeftShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) {
            return;
        }
        if (m_timeline) m_timeline->nudgeSelectedClip(-1);
    });

    auto *nudgeRightShortcut = new QShortcut(QKeySequence(QStringLiteral("Alt+Right")), this);
    connect(nudgeRightShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) {
            return;
        }
        if (m_timeline) m_timeline->nudgeSelectedClip(1);
    });

    auto *playbackShortcut = new QShortcut(QKeySequence(Qt::Key_Space), this);
    connect(playbackShortcut, &QShortcut::activated, this, [this]() {
        if (shouldBlockGlobalEditorShortcuts()) {
            return;
        }
        if (m_timeline) togglePlayback();
    });

    auto bindGlobalFontShortcut = [this](const QKeySequence &sequence, int deltaPoints) {
        auto *shortcut = new QShortcut(sequence, this);
        shortcut->setContext(Qt::ApplicationShortcut);
        shortcut->setAutoRepeat(true);
        const auto adjust = [this, deltaPoints]() {
            adjustGlobalFontSize(deltaPoints);
        };
        connect(shortcut, &QShortcut::activated, this, adjust);
        connect(shortcut, &QShortcut::activatedAmbiguously, this, adjust);
    };

    bindGlobalFontShortcut(QKeySequence::ZoomIn, +1);
    bindGlobalFontShortcut(QKeySequence::ZoomOut, -1);
    bindGlobalFontShortcut(QKeySequence(QStringLiteral("Ctrl++")), +1);
    bindGlobalFontShortcut(QKeySequence(QStringLiteral("Ctrl+=")), +1);
    bindGlobalFontShortcut(QKeySequence(QStringLiteral("Ctrl+KP_Add")), +1);
    bindGlobalFontShortcut(QKeySequence(QStringLiteral("Ctrl+-")), -1);
    bindGlobalFontShortcut(QKeySequence(QStringLiteral("Ctrl+_")), -1);
    bindGlobalFontShortcut(QKeySequence(QStringLiteral("Ctrl+KP_Subtract")), -1);
    bindGlobalFontShortcut(QKeySequence(Qt::CTRL | Qt::Key_Minus), -1);
    bindGlobalFontShortcut(QKeySequence(Qt::CTRL | Qt::Key_Underscore), -1);
}

void EditorWindow::adjustGlobalFontSize(int deltaPoints)
{
    if (deltaPoints == 0) {
        return;
    }
    QFont appFont = QApplication::font();
    int pointSize = appFont.pointSize();
    if (pointSize <= 0) {
        pointSize = 10;
    }
    pointSize = qBound(kMinApplicationFontPointSize,
                       pointSize + deltaPoints,
                       kMaxApplicationFontPointSize);
    appFont.setPointSize(pointSize);
    QSettings(QStringLiteral("PanelTalkEditor"), QStringLiteral("JCut"))
        .setValue(QStringLiteral("ui/fontPointSize"), pointSize);
    QApplication::setFont(appFont);
    QToolTip::setFont(appFont);
    for (QWidget* widget : QApplication::allWidgets()) {
        if (!widget) {
            continue;
        }
        widget->setFont(appFont);
        widget->style()->unpolish(widget);
        widget->style()->polish(widget);
        widget->updateGeometry();
        widget->update();
    }
}

void EditorWindow::setupHeartbeat()
{
    m_mainThreadHeartbeatTimer.setInterval(m_mainThreadHeartbeatIntervalMs);
    connect(&m_mainThreadHeartbeatTimer, &QTimer::timeout, this, [this]() {
        m_lastMainThreadHeartbeatMs.store(nowMs());
        const bool rubberBandGenerationActive =
            m_audioEngine && m_audioEngine->timeStretchGenerationActive();
        if (m_playbackAudioWarmupPending || m_retimingAudioForPlayback ||
            rubberBandGenerationActive ||
            m_rubberBandProgressDialog) {
            updatePlaybackStatusOverlay();
        }
    });
    m_lastMainThreadHeartbeatMs.store(nowMs());
    m_mainThreadHeartbeatTimer.start();

    m_fastCurrentFrame.store(0);
    m_fastPlaybackSyncTelemetryRevision.store(0);
    m_fastTransportTimelineSample.store(0);
    m_fastProjectedAudioFeedbackTimelineSample.store(-1);
    m_fastAudioClockAvailable.store(false);
    m_fastHasPlayableAudio.store(false);
    m_fastAudioPlaybackBlocked.store(false);
    m_fastPitchPreservingAudioBlocked.store(false);
    m_fastTimeStretchCacheMissCount.store(0);
    m_fastAudioUnderrunCount.store(0);
    m_fastPlaybackActive.store(false);
}

void EditorWindow::setupStateSaveTimer()
{
    m_stateSaveTimer.setSingleShot(true);
    m_stateSaveTimer.setInterval(m_stateSaveDebounceIntervalMs);
    connect(&m_stateSaveTimer, &QTimer::timeout, this, [this]() { saveStateNow(); });
    connect(&m_stateSaveWatcher, &QFutureWatcher<QByteArray>::finished, this, [this]() {
        const QByteArray savedState = m_stateSaveWatcher.result();
        if (!savedState.isEmpty()) {
            m_lastSavedState = savedState;
            m_pendingSaveAfterPlayback = false;
            if (m_projectManager) {
                m_projectManager->saveCurrentProjectMarker(false);
            }
        }
        if (!m_stateSavePending) {
            return;
        }
        m_stateSavePending = false;
        saveStateNow();
    });

    m_historySaveTimer.setSingleShot(true);
    m_historySaveTimer.setInterval(m_stateSaveDebounceIntervalMs);
    connect(&m_historySaveTimer, &QTimer::timeout, this, [this]() { saveHistoryNow(); });
    connect(&m_historySaveWatcher, &QFutureWatcher<bool>::finished, this, [this]() {
        if (!m_historySavePending) {
            return;
        }
        m_historySavePending = false;
        saveHistoryNow();
    });
}

void EditorWindow::setupDeferredSeekTimers()
{
    initializeDeferredTimelineSeek(&m_transcriptClickSeekTimer, &m_pendingTranscriptClickTimelineFrame);
    initializeDeferredTimelineSeek(&m_keyframeClickSeekTimer, &m_pendingKeyframeClickTimelineFrame);
    initializeDeferredTimelineSeek(&m_gradingClickSeekTimer, &m_pendingGradingClickTimelineFrame);
    initializeDeferredTimelineSeek(&m_syncClickSeekTimer, &m_pendingSyncClickTimelineFrame);
}

void EditorWindow::setupControlServer(quint16 controlPort, QElapsedTimer &ctorTimer)
{
    if (controlPort == 0) {
        qDebug() << "[STARTUP] ControlServer disabled (--no-rest)";
        return;
    }

    m_controlServer = std::make_unique<ControlServer>(
        this,
        [this]() {
            const qint64 now = nowMs();
            const qint64 heartbeatMs = m_lastMainThreadHeartbeatMs.load();
            const qint64 playheadMs = m_lastPlayheadAdvanceMs.load();
            const qint64 playheadAgeMs = playheadMs > 0 ? now - playheadMs : -1;
            const bool playbackIsActive = playbackActive();
            const bool playbackStalled = playbackIsActive &&
                                         playheadAgeMs > 500;
            qint64 transportTimelineSample = 0;
            qint64 projectedAudioSample = -1;
            bool audioClockAvailable = false;
            bool hasPlayableAudio = false;
            bool audioPlaybackBlocked = false;
            bool pitchPreservingAudioBlocked = false;
            qint64 timeStretchCacheMissCount = 0;
            int audioUnderrunCount = 0;
            for (;;) {
                const quint64 revisionBefore =
                    m_fastPlaybackSyncTelemetryRevision.load(
                        std::memory_order_acquire);
                if ((revisionBefore & 1U) != 0U) {
                    continue;
                }
                transportTimelineSample =
                    m_fastTransportTimelineSample.load(
                        std::memory_order_relaxed);
                projectedAudioSample =
                    m_fastProjectedAudioFeedbackTimelineSample.load(
                        std::memory_order_relaxed);
                audioClockAvailable =
                    m_fastAudioClockAvailable.load(std::memory_order_relaxed);
                hasPlayableAudio =
                    m_fastHasPlayableAudio.load(std::memory_order_relaxed);
                audioPlaybackBlocked =
                    m_fastAudioPlaybackBlocked.load(std::memory_order_relaxed);
                pitchPreservingAudioBlocked =
                    m_fastPitchPreservingAudioBlocked.load(
                        std::memory_order_relaxed);
                timeStretchCacheMissCount =
                    m_fastTimeStretchCacheMissCount.load(
                        std::memory_order_relaxed);
                audioUnderrunCount =
                    m_fastAudioUnderrunCount.load(std::memory_order_relaxed);
                const quint64 revisionAfter =
                    m_fastPlaybackSyncTelemetryRevision.load(
                        std::memory_order_acquire);
                if (revisionBefore == revisionAfter) {
                    break;
                }
            }
            const PreviewSurface::PresentationTelemetrySnapshot
                presentationTelemetry =
                    m_preview
                        ? m_preview->presentationTelemetrySnapshot()
                        : PreviewSurface::PresentationTelemetrySnapshot{};
            return QJsonObject{
                {QStringLiteral("ok"), true},
                {QStringLiteral("pid"), static_cast<qint64>(QCoreApplication::applicationPid())},
                {QStringLiteral("current_frame"), m_fastCurrentFrame.load()},
                {QStringLiteral("editor_current_frame"),
                 m_fastCurrentFrame.load()},
                {QStringLiteral("transport_timeline_sample"),
                 transportTimelineSample},
                {QStringLiteral("projected_audio_feedback_timeline_sample"),
                 projectedAudioSample},
                {QStringLiteral("projected_audio_feedback_timeline_frame"),
                 projectedAudioSample >= 0
                     ? static_cast<qint64>(std::floor(samplesToFramePosition(
                           projectedAudioSample)))
                     : static_cast<qint64>(-1)},
                {QStringLiteral("audio_clock_available"),
                 audioClockAvailable},
                {QStringLiteral("has_playable_audio"),
                 hasPlayableAudio},
                {QStringLiteral("audio_playback_blocked"),
                 audioPlaybackBlocked},
                {QStringLiteral("pitch_preserving_audio_blocked"),
                 pitchPreservingAudioBlocked},
                {QStringLiteral("time_stretch_cache_miss_count"),
                 timeStretchCacheMissCount},
                {QStringLiteral("audio_underrun_count"),
                 audioUnderrunCount},
                {QStringLiteral("presented_frames"),
                 presentationTelemetry.presentedFrames},
                {QStringLiteral("unique_presentation_misses"),
                 presentationTelemetry.uniquePresentationMisses},
                {QStringLiteral("preview_update_requests"),
                 presentationTelemetry.previewUpdateRequests},
                {QStringLiteral("preview_update_events_delivered"),
                 presentationTelemetry.previewUpdateEventsDelivered},
                {QStringLiteral("preview_updates_delivered"),
                 presentationTelemetry.previewUpdatesDelivered},
                {QStringLiteral("last_preview_update_request_ms"),
                 presentationTelemetry.lastPreviewUpdateRequestMs},
                {QStringLiteral("last_preview_update_event_ms"),
                 presentationTelemetry.lastPreviewUpdateEventMs},
                {QStringLiteral("last_preview_update_delivered_ms"),
                 presentationTelemetry.lastPreviewUpdateDeliveredMs},
                {QStringLiteral("last_presented_ms"),
                 presentationTelemetry.lastPresentedMs},
                {QStringLiteral("preview_update_posted"),
                 presentationTelemetry.previewUpdatePosted},
                {QStringLiteral("preview_frame_in_progress"),
                 presentationTelemetry.previewFrameInProgress},
                {QStringLiteral("preview_update_dirty"),
                 presentationTelemetry.previewUpdateDirty},
                {QStringLiteral("preview_window_exposed"),
                 presentationTelemetry.previewWindowExposed},
                {QStringLiteral("active_requested_source_frame"),
                 presentationTelemetry.activeRequestedSourceFrame},
                {QStringLiteral("active_presented_source_frame"),
                 presentationTelemetry.activePresentedSourceFrame},
                {QStringLiteral("state_revision"), m_stateRevision.load()},
                {QStringLiteral("playback_active"), playbackIsActive && !playbackStalled},
                {QStringLiteral("playback_timer_active"), playbackIsActive},
                {QStringLiteral("playback_stalled"), playbackStalled},
                {QStringLiteral("main_thread_heartbeat_ms"), heartbeatMs},
                {QStringLiteral("main_thread_heartbeat_age_ms"), heartbeatMs > 0 ? now - heartbeatMs : -1},
                {QStringLiteral("last_playhead_advance_ms"), playheadMs},
                {QStringLiteral("last_playhead_advance_age_ms"), playheadAgeMs},
                {QStringLiteral("startup_readiness"), startupReadinessSnapshot()}};
        },
        [this]() {
            QJsonObject state = buildStateJson();
            QJsonObject transcriptDebug;
            transcriptDebug[QStringLiteral("timeline_current_frame")] =
                static_cast<qint64>(m_timeline ? m_timeline->currentFrame() : 0);
            transcriptDebug[QStringLiteral("transport_timeline_sample")] =
                static_cast<qint64>(m_transportTimelineSample);
            transcriptDebug[QStringLiteral("transport_timeline_frame")] =
                static_cast<qint64>(std::floor(samplesToFramePosition(m_transportTimelineSample)));
            transcriptDebug[QStringLiteral("playback_active")] = m_playbackTimer.isActive();
            if (m_transcriptTab) {
                transcriptDebug[QStringLiteral("tab")] = m_transcriptTab->debugSnapshot();
            }
            state[QStringLiteral("transcriptDebug")] = transcriptDebug;
            return state;
        },
        [this]() {
            const QString projectId = m_projectManager
                ? m_projectManager->currentProjectIdOrDefault()
                : QStringLiteral("default");
            return QJsonObject{
                {QStringLiteral("currentProjectId"), projectId},
                {QStringLiteral("currentProjectName"), m_projectManager ? m_projectManager->currentProjectName() : QString()},
                {QStringLiteral("projectPath"), m_projectManager ? m_projectManager->projectPath(projectId) : QString()},
                {QStringLiteral("stateFilePath"), m_projectManager ? m_projectManager->stateFilePath() : QString()},
                {QStringLiteral("historyFilePath"), m_projectManager ? m_projectManager->historyFilePath() : QString()},
                {QStringLiteral("projectsDirPath"), m_projectManager ? m_projectManager->projectsDirPath() : QString()},
                {QStringLiteral("rootDirPath"), m_projectManager ? m_projectManager->rootDirPath() : QString()}
            };
        },
        [this]() {
            return QJsonObject{
                {QStringLiteral("index"), m_historyIndex},
                {QStringLiteral("entries"), m_historyEntries}
            };
        },
        [this]() { return profilingSnapshot(); },
        [this]() { return speakerUiPerformanceSnapshot(); },
        [this]() { return streamTimingSnapshot(); },
        [this](bool verbose) { return pipelineSnapshot(verbose); },
        [this]() {
            if (m_preview) m_preview->resetProfilingStats();
            m_lastSetCurrentPlaybackSampleDurationMs.store(0);
            m_maxSetCurrentPlaybackSampleDurationMs.store(0);
            m_setCurrentPlaybackSampleSlowCount.store(0);
            m_lastInspectorRefreshDurationMs.store(0);
            m_maxInspectorRefreshDurationMs.store(0);
            m_inspectorRefreshSlowCount.store(0);
            m_playbackClockStageMetric = {};
            m_playbackSampleApplyStageMetric = {};
            resetTranscriptSpeakerTrackingProfiling();
            m_uiActionProfiler.reset();
        },
        [this](int64_t frame) { setCurrentFrame(frame, false); },
        [this]() { return throttleConfigSnapshot(); },
        [this](const QJsonObject& patch) { return applyThrottleConfigPatch(patch); },
        [this]() { return playbackConfigSnapshot(); },
        [this](const QJsonObject& patch) { return applyPlaybackConfigPatch(patch); },
        [this]() { return audioDebugSnapshot(); },
        [this](const QJsonObject& patch) { return applyAudioConfigPatch(patch); },
        [this]() {
            const QJsonObject active = m_liveRenderProfile;
            const QJsonObject last = m_lastRenderProfile;
            const QJsonObject current = m_renderInProgress ? active : last;
            return QJsonObject{
                {QStringLiteral("active"), m_renderInProgress},
                {QStringLiteral("live"), active},
                {QStringLiteral("last"), last},
                {QStringLiteral("current"), current},
                {QStringLiteral("usedGpu"), current.value(QStringLiteral("using_gpu")).toBool(false)},
                {QStringLiteral("usedHardwareEncode"),
                 current.value(QStringLiteral("using_hardware_encode")).toBool(false)},
                {QStringLiteral("encoderLabel"), current.value(QStringLiteral("encoder_label")).toString()},
                {QStringLiteral("status"), current.value(QStringLiteral("status")).toString()},
                {QStringLiteral("outputPath"), current.value(QStringLiteral("output_path")).toString()},
                {QStringLiteral("framesCompleted"),
                 current.value(QStringLiteral("frames_completed")).toVariant().toLongLong()},
                {QStringLiteral("totalFrames"),
                 current.value(QStringLiteral("total_frames")).toVariant().toLongLong()}
            };
        },
        this);
    quint16 selectedPort = controlPort;
    bool started = m_controlServer->start(selectedPort);
    for (quint16 candidate = 40131; !started && candidate < 40200; ++candidate) {
        if (candidate == controlPort) {
            continue;
        }
        selectedPort = candidate;
        started = m_controlServer->start(selectedPort);
    }
    if (!started) {
        qWarning() << "[STARTUP] ControlServer disabled: no free port in 40130-40199";
        m_controlServer.reset();
    } else if (selectedPort != controlPort) {
        qInfo() << "[STARTUP] ControlServer port" << controlPort
                << "was busy; using" << selectedPort;
    }
    qDebug() << "[STARTUP] ControlServer started in" << ctorTimer.elapsed() << "ms";
}

void EditorWindow::setupAudioEngine()
{
    m_audioEngine = std::make_unique<AudioEngine>();
    const int bufferFrames =
        QSettings(QStringLiteral("PanelTalkEditor"), QStringLiteral("JCut"))
            .value(QStringLiteral("audio/bufferFrames"), 1024)
            .toInt();
    m_audioEngine->setBufferFrames(bufferFrames);
    m_audioEngine->setSpeechFilterFadeSamples(m_speechFilterFadeSamples);
    m_audioEngine->setSpeechFilterFadeMode(m_speechFilterFadeMode);
    m_audioEngine->setSpeechFilterCurveStrength(m_speechFilterCurveStrength);
    m_audioEngine->setPlaybackWarpMode(m_playbackAudioWarpMode);
    m_audioEngine->setPlaybackRate(effectiveAudioWarpRate());
    m_audioEngine->setTranscriptNormalizeEnabled(anyClipTranscriptNormalizeEnabled());
    m_audioEngine->setTranscriptNormalizeRanges(
        anyClipTranscriptNormalizeEnabled() ? effectiveTranscriptNormalizeRanges() : QVector<ExportRangeSegment>{});
    m_audioEngine->setAudioDynamicsSettings({});
    // Pre-warm audio backend and decode workers off the startup event loop so
    // first playback doesn't pay full initialization/decode startup latency.
    if (!restVulkanDiagnosticsModeEnabled()) {
        QTimer::singleShot(0, this, [this]() {
            AudioEngine* const audioEngine = m_audioEngine.get();
            if (audioEngine) {
                (void)QtConcurrent::run([audioEngine]() {
                    audioEngine->initialize();
                });
            }
        });
    } else {
        qDebug() << "[STARTUP] REST Vulkan diagnostics mode: skipping audio backend prewarm";
    }
}

void EditorWindow::scheduleDeferredStartupUiWarmup(bool refreshProjects)
{
    QTimer::singleShot(0, this, [this]() {
        refreshCurrentInspectorTab();
    });
    if (refreshProjects) {
        QTimer::singleShot(1000, this, [this]() {
            refreshProjectsList();
        });
    }
}

void EditorWindow::setupStartupLoad()
{
    startupProfileMark(QStringLiteral("startup_load.queue_posted"));
    QTimer::singleShot(0, this, [this]() {
        startupProfileMark(QStringLiteral("startup_load.begin"));
        if (restVulkanDiagnosticsModeEnabled()) {
            qDebug() << "[STARTUP] REST Vulkan diagnostics mode: skipping project/state startup load";
            setupAutosaveTimer();
            startupProfileMark(QStringLiteral("startup_load.autosave_ready"));
            m_startupProfileCompletedMs = m_startupProfileTimer.isValid()
                ? m_startupProfileTimer.elapsed()
                : 0;
            startupProfileMark(QStringLiteral("startup_load.complete"),
                               QJsonObject{{QStringLiteral("total_ms"), m_startupProfileCompletedMs},
                                           {QStringLiteral("diagnostic_mode"), true}});
            m_startupProfileCompleted = true;
            scheduleDeferredStartupUiWarmup(false);
            return;
        }
        if (m_projectManager) {
            m_projectManager->loadProjectsFromFolders();
            if (!m_startupProjectId.isEmpty() &&
                m_projectManager->availableProjectIds().contains(m_startupProjectId)) {
                m_projectManager->adoptLoadedProjectFromStartup(m_startupProjectId);
            }
            m_projectManager->saveCurrentProjectMarker();
        }
        const QString projectId = m_projectManager
            ? m_projectManager->currentProjectIdOrDefault()
            : QStringLiteral("default");
        const QString statePath = m_projectManager
            ? m_projectManager->stateFilePathForProject(projectId)
            : QString();
        const QString historyPath = m_projectManager
            ? m_projectManager->historyFilePathForProject(projectId)
            : QString();
        const QString projectRoot = m_projectManager
            ? m_projectManager->rootDirPath()
            : QString();
        updateProjectWindowTitle(projectId);
        QString lockError;
        if (!acquireProjectSessionLock(projectId, &lockError)) {
            updateProjectWindowTitle(projectId, true);
            QTimer::singleShot(0, this, [this, lockError]() {
                QMessageBox::warning(this, QStringLiteral("Project Opened Read-Only"), lockError);
            });
        }
        startupProfileMark(QStringLiteral("startup_load.state_parse.begin"),
                           QJsonObject{{QStringLiteral("project_id"), projectId}});
        m_startupStateLoadWatcher.setFuture(QtConcurrent::run([
            projectId, statePath, historyPath, projectRoot]() {
            QJsonObject result = editor_startup::loadStartupStatePayload(
                projectId, statePath, historyPath);
            result[QStringLiteral("state_path")] = statePath;
            result[QStringLiteral("history_path")] = historyPath;
            result[QStringLiteral("project_root")] = projectRoot;
            return result;
        }));
    });
}
namespace editor_startup {
QJsonObject loadStartupStatePayload(const QString& projectId,
                                    const QString& statePath,
                                    const QString& historyPath);
}
