#include "editor/EditorWindow.hpp"

#include "common/AppContext.hpp"
#include "common/DiscordPresence.hpp"
#include "common/Preferences.hpp"
#include "common/ProjectUi.hpp"
#include "common/GameExporter.hpp"
#include "common/Snapshot.hpp"
#include "common/Theme.hpp"
#include "common/VulkanViewport.hpp"
#include "core/Log.hpp"
#include "core/Version.hpp"
#include "editor/ConsolePanel.hpp"
#include "editor/TimelinePanel.hpp"
#include "editor/GraphEditorPanel.hpp"
#include "editor/LandscapeEditorPanel.hpp"
#include "editor/TilemapPalettePanel.hpp"
#include "editor/UiEditorPanel.hpp"
#include "runtime/PlutoScript.hpp"
#include "runtime/VisualScript.hpp"
#include "editor/CodeEditorPanel.hpp"
#include "editor/ContentBrowserPanel.hpp"
#include "editor/EditorViewportClient.hpp"
#include "editor/EntityFactory.hpp"
#include "editor/InspectorPanel.hpp"
#include "editor/McpServer.hpp"
#include "editor/QuickOpen.hpp"
#include "editor/Thumbnails.hpp"
#include "scene/Camera.hpp"

#include <QBuffer>
#include <QFileSystemWatcher>
#include <QPointer>
#include <QThreadPool>
#include "editor/EntityFactory.hpp"

#include <QDirIterator>
#include "assets/Material.hpp"
#include "core/FileSystem.hpp"
#include "runtime/InputActions.hpp"
#include "scene/Particles.hpp"
#include "scene/Picking.hpp"
#include "editor/ProfilerPanel.hpp"
#include "editor/SceneHierarchyPanel.hpp"
#include "project/ProjectTemplates.hpp"
#include "renderer/RenderContext.hpp"
#include "renderer/RenderThread.hpp"
#include "renderer/LightProbes.hpp"
#include "renderer/ReflectionProbes.hpp"
#include "renderer/Renderer.hpp"
#include "runtime/AudioWorld.hpp"
#include "runtime/Scripting.hpp"
#include "runtime/Simulation.hpp"
#include "assets/AssetImport.hpp"
#include "assets/Image.hpp"
#include "collab/CollabClient.hpp"
#include "collab/CollabServer.hpp"
#include "collab/HostIdentity.hpp"
#include "collab/CollabSession.hpp"
#include "collab/CollabUi.hpp"
#include "renderer/MeshCache.hpp"
#include "renderer/TextureCache.hpp"
#include "scene/ScenePatch.hpp"
#include "scene/ModelInstance.hpp"
#include "scene/PhysicsHelpers.hpp"
#include "scene/Prefab.hpp"
#include "scene/SceneSerializer.hpp"

#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QProgressDialog>
#include <QDesktopServices>
#include <QCloseEvent>
#include <QDockWidget>
#include <QPushButton>
#include <QDialog>
#include <QLineEdit>
#include <QListWidget>
#include <unordered_set>
#include <QComboBox>
#include <QStandardItemModel>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFileDialog>
#include <QFileInfo>
#include <QRegularExpression>
#include <QContextMenuEvent>
#include <QEventLoop>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QLabel>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QScreen>
#include <QSettings>
#include <QSignalBlocker>
#include <QTabBar>
#include <QTabWidget>
#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>
#include <QUrl>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

namespace lumora::editor {

namespace {

bool isScriptFile(const QString& file) {
    const QString suffix = QFileInfo(file).suffix().toLower();
    return suffix == QLatin1String("Pluto") || suffix == QLatin1String("pluto") || suffix == QLatin1String("lua") || suffix == QLatin1String("lgraph");
}

bool isSpriteImageFile(const QString& file) {
    const QString suffix = QFileInfo(file).suffix().toLower();
    return suffix == QLatin1String("png") || suffix == QLatin1String("jpg") || suffix == QLatin1String("jpeg") ||
           suffix == QLatin1String("webp") || suffix == QLatin1String("tga") || suffix == QLatin1String("bmp");
}

/// Translucent drop-zone preview shown over the editor window while dragging a dock panel.
class DockDropOverlay final : public QWidget {
public:
    enum class Target { None, Left, Right, Top, Bottom, MainArea, Tabify };

    struct Hit {
        Target target = Target::None;
        QRect previewRect;
        QString label;
        QDockWidget* tabTarget = nullptr;
    };

    explicit DockDropOverlay(EditorWindow* window) : QWidget(window), window_(window) {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_TranslucentBackground);
        hide();
    }

    Hit updateForCursor(QDockWidget* dragged, const QPoint& globalPos, bool suppressSnap) {
        if (suppressSnap || dragged == nullptr || !window_->isVisible()) {
            clearHit();
            return {};
        }
        const QPoint local = window_->mapFromGlobal(globalPos);
        const QRect bounds = window_->rect();
        if (!bounds.contains(local)) {
            clearHit();
            return {};
        }

        // Compute the inner dockable region (below menu/toolbar, above status bar).
        const int topY = window_->menuBar()->height() + 44;
        const int bottomY = bounds.height() - window_->statusBar()->height();
        const QRect area(0, std::min(topY, bounds.height() / 3), bounds.width(), std::max(120, bottomY - topY));

        Hit hit;
        // 1. Outer edge snap bands (Left / Right / Top / Bottom).
        const int edgeW = std::clamp(area.width() / 6, 80, 220);
        const int edgeH = std::clamp(area.height() / 5, 70, 180);
        if (local.x() <= area.left() + edgeW) {
            hit = {Target::Left, QRect(area.left() + 6, area.top() + 6, std::max(240, area.width() / 5), area.height() - 12),
                   QObject::tr("Dock Left"), nullptr};
        } else if (local.x() >= area.right() - edgeW) {
            const int w = std::max(260, area.width() / 5);
            hit = {Target::Right, QRect(area.right() - w - 6, area.top() + 6, w, area.height() - 12),
                   QObject::tr("Dock Right"), nullptr};
        } else if (local.y() >= area.bottom() - edgeH) {
            const int h = std::max(200, area.height() / 4);
            hit = {Target::Bottom, QRect(area.left() + 6, area.bottom() - h - 6, area.width() - 12, h),
                   QObject::tr("Dock Bottom"), nullptr};
        } else if (local.y() >= area.top() && local.y() <= area.top() + std::min(72, edgeH / 2)) {
            const int h = std::max(160, area.height() / 5);
            hit = {Target::Top, QRect(area.left() + 6, area.top() + 6, area.width() - 12, h),
                   QObject::tr("Dock Top"), nullptr};
        } else {
            // 2. Check if hovering over another visible docked panel -> tabify with it.
            for (QDockWidget* other : window_->findChildren<QDockWidget*>()) {
                if (other == dragged || !other->isVisible() || other->isFloating() || window_->dockInMainArea(other)) continue;
                const QPoint topLeft = window_->mapFromGlobal(other->mapToGlobal(QPoint(0, 0)));
                const QRect r(topLeft, other->size());
                if (r.contains(local)) {
                    hit = {Target::Tabify, r.adjusted(4, 4, -4, -4),
                           QObject::tr("Tab with %1").arg(other->windowTitle()), other};
                    break;
                }
            }
            // 3. Otherwise, center region -> open in Main Area (tab next to the Scene).
            if (hit.target == Target::None) {
                QWidget* central = window_->centralWidget();
                if (central != nullptr) {
                    const QPoint tl = window_->mapFromGlobal(central->mapToGlobal(QPoint(0, 0)));
                    const QRect cr(tl, central->size());
                    if (cr.contains(local)) {
                        hit = {Target::MainArea, cr.adjusted(10, 10, -10, -10),
                               QObject::tr("Open in Main Area (Tab)"), nullptr};
                    }
                }
            }
        }

        hit_ = hit;
        if (hit_.target == Target::None) {
            hide();
        } else {
            setGeometry(window_->rect());
            raise();
            show();
            update();
        }
        return hit_;
    }

    void clearHit() {
        hit_ = {};
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (hit_.target == Target::None || hit_.previewRect.isEmpty()) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setBrush(QColor(79, 140, 255, 58));
        p.setPen(QPen(QColor(96, 165, 255, 230), 2.0));
        p.drawRoundedRect(hit_.previewRect, 8, 8);

        // Centered pill label describing the landing action.
        const QFont f = font();
        QFont bold = f;
        bold.setBold(true);
        p.setFont(bold);
        const QFontMetrics fm(bold);
        const QString hint = hit_.label + QStringLiteral("  ·  Shift: Float");
        const QRect textBox = fm.boundingRect(hint).adjusted(-14, -7, 14, 7);
        QRect pill(QPoint(0, 0), textBox.size());
        pill.moveCenter(hit_.previewRect.center());
        p.setBrush(QColor(18, 22, 30, 235));
        p.setPen(QPen(QColor(96, 165, 255, 220), 1.2));
        p.drawRoundedRect(pill, 6, 6);
        p.setPen(QColor(238, 242, 248));
        p.drawText(pill, Qt::AlignCenter, hint);
    }

private:
    EditorWindow* window_;
    Hit hit_;
};

/// Interactive dock title bar: drag anywhere (grip + title) to tear off, move across monitors,
/// snap into Left/Right/Top/Bottom/Tab/Main Area with a live drop-zone preview, double-click
/// to float/dock, or right-click for instant dock placement.
class DockTitleBar final : public QWidget {
public:
    ~DockTitleBar() override {
        if (dragging_) releaseMouse();
    }

    DockTitleBar(EditorWindow* window, QDockWidget* dock, DockDropOverlay* overlay, const QString& iconName)
        : QWidget(dock), window_(window), dock_(dock), overlay_(overlay) {
        setObjectName(QStringLiteral("dockTitle"));
        setAttribute(Qt::WA_StyledBackground);
        setCursor(Qt::OpenHandCursor);
        setToolTip(QObject::tr("Drag to move or dock · Hold Shift to float freely · Double-click to float/dock · Right-click for placement"));
        setStyleSheet(QStringLiteral(
            "#dockTitle { background: #16181d; border-bottom: 1px solid #23262e; }"
            "#dockTitle:hover { background: #1b1e25; }"
            "#dockTitle QLabel#dockGrip { color: #5b6270; font-weight: 700; letter-spacing: 1px; }"
            "#dockTitle QLabel#dockTitleText { color: #d3d7de; font-weight: 600; }"
            "#dockTitle QToolButton { border: none; padding: 2px; border-radius: 4px; }"
            "#dockTitle QToolButton:hover { background: #262a32; }"));

        auto* layout = new QHBoxLayout(this);
        layout->setContentsMargins(8, 5, 6, 5);
        layout->setSpacing(6);

        auto* grip = new QLabel(QStringLiteral("⋮⋮"));
        grip->setObjectName(QStringLiteral("dockGrip"));
        grip->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* icon = new QLabel;
        icon->setPixmap(app::theme::icon(iconName).pixmap(QSize(15, 15), devicePixelRatioF()));
        icon->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* title = new QLabel(dock->windowTitle());
        title->setObjectName(QStringLiteral("dockTitleText"));
        title->setAttribute(Qt::WA_TransparentForMouseEvents);

        layout->addWidget(grip);
        layout->addWidget(icon);
        layout->addWidget(title);
        layout->addStretch();

        auto* toMain = new QToolButton;
        toMain->setCursor(Qt::ArrowCursor);
        toMain->setIcon(app::theme::icon(QStringLiteral("scene")));
        toMain->setIconSize(QSize(12, 12));
        toMain->setToolTip(QObject::tr("Move to the main area (a tab next to the scene)"));
        layout->addWidget(toMain);
        QObject::connect(toMain, &QToolButton::clicked, window, [window, dock] { window->setDockInMainArea(dock, true); });

        for (const auto& [iconId, tip, isClose] : {std::tuple{"open", "Float / dock (or double-click title)", false},
                                                   std::tuple{"close", "Close panel", true}}) {
            auto* button = new QToolButton;
            button->setCursor(Qt::ArrowCursor);
            button->setIcon(app::theme::icon(QString::fromLatin1(iconId)));
            button->setIconSize(QSize(12, 12));
            button->setToolTip(QObject::tr(tip));
            layout->addWidget(button);
            if (isClose) {
                QObject::connect(button, &QToolButton::clicked, dock, &QDockWidget::close);
            } else {
                QObject::connect(button, &QToolButton::clicked, this, [this] { toggleFloating(); });
            }
        }
    }

protected:
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            pressed_ = true;
            dragging_ = false;
            pressGlobal_ = e->globalPosition().toPoint();
            dragOffset_ = e->position().toPoint();
            setCursor(Qt::ClosedHandCursor);
            e->accept();
            return;
        }
        QWidget::mousePressEvent(e);
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        if (!pressed_ || !(e->buttons() & Qt::LeftButton)) {
            QWidget::mouseMoveEvent(e);
            return;
        }
        const QPoint globalPos = e->globalPosition().toPoint();
        if (!dragging_) {
            if ((globalPos - pressGlobal_).manhattanLength() < QApplication::startDragDistance()) return;
            dragging_ = true;
            if (!dock_->isFloating()) {
                const QSize preferred(std::max(420, dock_->width()), std::max(300, dock_->height()));
                dock_->setFloating(true);
                dock_->resize(preferred);
                dragOffset_.setX(std::clamp(dragOffset_.x(), 24, std::max(24, dock_->width() - 80)));
                dragOffset_.setY(std::clamp(dragOffset_.y(), 8, std::max(8, height() - 4)));
            }
            dock_->raise();
            grabMouse();
        }
        dock_->move(globalPos - dragOffset_);
        if (overlay_ != nullptr) {
            const bool suppressSnap = (e->modifiers() & Qt::ShiftModifier) != 0;
            lastHit_ = overlay_->updateForCursor(dock_, globalPos, suppressSnap);
        }
        e->accept();
    }

    void mouseReleaseEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && pressed_) {
            pressed_ = false;
            setCursor(Qt::OpenHandCursor);
            if (dragging_) {
                dragging_ = false;
                releaseMouse();
                if (overlay_ != nullptr) overlay_->clearHit();
                const bool suppressSnap = (e->modifiers() & Qt::ShiftModifier) != 0;
                if (!suppressSnap && lastHit_.target != DockDropOverlay::Target::None) {
                    applyDrop(lastHit_);
                }
                lastHit_ = {};
            }
            e->accept();
            return;
        }
        QWidget::mouseReleaseEvent(e);
    }

    void mouseDoubleClickEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton) {
            toggleFloating();
            e->accept();
            return;
        }
        QWidget::mouseDoubleClickEvent(e);
    }

    void contextMenuEvent(QContextMenuEvent* e) override {
        QMenu menu(this);
        menu.addAction(QObject::tr("Dock Left"), [this] { snapToArea(Qt::LeftDockWidgetArea); });
        menu.addAction(QObject::tr("Dock Right"), [this] { snapToArea(Qt::RightDockWidgetArea); });
        menu.addAction(QObject::tr("Dock Bottom"), [this] { snapToArea(Qt::BottomDockWidgetArea); });
        menu.addAction(QObject::tr("Dock Top"), [this] { snapToArea(Qt::TopDockWidgetArea); });
        menu.addSeparator();
        menu.addAction(app::theme::icon(QStringLiteral("scene")), QObject::tr("Move to Main Area (Center Tab)"),
                       [this] { window_->setDockInMainArea(dock_, true); });
        menu.addAction(app::theme::icon(QStringLiteral("open")),
                       dock_->isFloating() ? QObject::tr("Re-dock Panel") : QObject::tr("Float Panel"),
                       [this] { toggleFloating(); });
        menu.addSeparator();
        menu.addAction(app::theme::icon(QStringLiteral("close")), QObject::tr("Close Panel"), dock_, &QDockWidget::close);
        menu.exec(e->globalPos());
    }

private:
    void toggleFloating() {
        if (!dock_->isFloating()) {
            const QSize preferred(std::max(460, dock_->width()), std::max(340, dock_->height()));
            dock_->setFloating(true);
            dock_->resize(preferred);
            if (QScreen* scr = QGuiApplication::screenAt(window_->geometry().center())) {
                const QRect avail = scr->availableGeometry();
                QRect r(dock_->pos(), dock_->size());
                if (!avail.intersects(r)) r.moveCenter(avail.center());
                dock_->move(r.topLeft());
            }
            dock_->raise();
        } else {
            dock_->setFloating(false);
        }
    }

    void snapToArea(Qt::DockWidgetArea area) {
        dock_->setFloating(false);
        window_->addDockWidget(area, dock_);
        dock_->show();
        dock_->raise();
        window_->update();
    }

    void applyDrop(const DockDropOverlay::Hit& hit) {
        switch (hit.target) {
            case DockDropOverlay::Target::Left: snapToArea(Qt::LeftDockWidgetArea); break;
            case DockDropOverlay::Target::Right: snapToArea(Qt::RightDockWidgetArea); break;
            case DockDropOverlay::Target::Top: snapToArea(Qt::TopDockWidgetArea); break;
            case DockDropOverlay::Target::Bottom: snapToArea(Qt::BottomDockWidgetArea); break;
            case DockDropOverlay::Target::MainArea:
                dock_->setFloating(false);
                window_->setDockInMainArea(dock_, true);
                window_->update();
                break;
            case DockDropOverlay::Target::Tabify:
                if (hit.tabTarget != nullptr) {
                    dock_->setFloating(false);
                    window_->tabifyDockWidget(hit.tabTarget, dock_);
                    dock_->show();
                    dock_->raise();
                    window_->update();
                }
                break;
            case DockDropOverlay::Target::None: break;
        }
    }

    EditorWindow* window_;
    QDockWidget* dock_;
    DockDropOverlay* overlay_;
    bool pressed_ = false;
    bool dragging_ = false;
    QPoint pressGlobal_;
    QPoint dragOffset_;
    DockDropOverlay::Hit lastHit_;
};

QDockWidget* makeDock(EditorWindow* window, DockDropOverlay* overlay, const QString& title, const QString& objectName,
                      const QString& iconName, QWidget* content) {
    auto* dock = new QDockWidget(title, window);
    dock->setObjectName(objectName);
    dock->setProperty("panelIcon", iconName);  // the tab's icon in the main area
    dock->setWidget(content);
#if defined(Q_OS_ANDROID)
    dock->setMinimumWidth(140);
    dock->setMinimumHeight(80);
#else
    dock->setMinimumWidth(180);
    dock->setMinimumHeight(100);
#endif
    dock->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                      QDockWidget::DockWidgetClosable);
    dock->setTitleBarWidget(new DockTitleBar(window, dock, overlay, iconName));
    QObject::connect(dock, &QDockWidget::dockLocationChanged, window, [window] { window->update(); });
    QObject::connect(dock, &QDockWidget::topLevelChanged, window, [window] { window->update(); });
    return dock;
}

} // namespace

EditorWindow::EditorWindow(app::AppContext& app, Project project, QWidget* parent)
    : QMainWindow(parent), app_(app), project_(std::move(project)), assets_(project_.rootDir()),
      client_(std::make_unique<EditorViewportClient>(ctx_)) {
    client_->assets = &assets_;
    client_->projectRoot = project_.rootDir();
    setWindowIcon(app::theme::icon(QStringLiteral("logo")));
    // Omit AnimatedDocks: animated dock geometry transitions smear native Vulkan/D3D12 child HWNDs
    // and leave QMainWindow separator trails while dragging dock splitters on Windows.
    setDockOptions(QMainWindow::AllowTabbedDocks | QMainWindow::AllowNestedDocks | QMainWindow::GroupedDragging);
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    dockOverlay_ = new DockDropOverlay(this);
#if defined(Q_OS_ANDROID)
    setMinimumSize(320, 400);
    resize(800, 480);
#else
    resize(1600, 960);
#endif

    client_->onSimulate = [this](float dt) {
        client_->pixelRatio = static_cast<float>(viewport_->devicePixelRatio());
        client_->viewportPixels = glm::vec2(viewport_->width(), viewport_->height()) * client_->pixelRatio;
        if (simulation_) {
            // Set HUD viewport dimensions BEFORE stepping scripts/UI so Frame 1 lays out at the real screen size.
            const qreal dpr = viewport_->devicePixelRatio();
            simulation_->hud().screenSize = glm::vec2(std::max(1.0, viewport_->width() * dpr),
                                                      std::max(1.0, viewport_->height() * dpr));
            simulation_->hud().pixelRatio = static_cast<float>(dpr);
        }
        if (simulation_ && !paused_ && !debugPaused_) {
            const std::uint64_t loads = simulation_->sceneLoads();
            simulation_->advance(dt);
            if (debugStopRequested_) {
                debugStopRequested_ = false;
                QTimer::singleShot(0, this, &EditorWindow::stop);
                return;
            }
            if (simulation_->sceneLoads() != loads) {
                // A script switched scenes: the hierarchy and inspector show the new one.
                ctx_.setScene(playScene_.get(), true);
                log::info("Editor", "play mode: now in {}", simulation_->loadedScene().generic_string());
            }
        }
        if (!simulation_ && editScene_ && !editScene_->registry().view<ParticleEmitterComponent>().empty()) {
            // Particle effects run in the editor too, so they can be tuned without playing.
            updateParticles(*editScene_, std::min(dt, 0.1f));
        }
        if (simulation_ && simulation_->audio() != nullptr) {
            simulation_->audio()->setListenerFromView(client_->viewportCamera(1.0f).view);  // hear from the camera
        }
    };
    client_->onShortcut = [this](int key, Qt::KeyboardModifiers mods) { return handleShortcut(key, mods); };
    client_->onAcceptsDrop = [](const QList<QUrl>& urls) {
        return std::ranges::any_of(urls, [](const QUrl& url) {
            const QString file = url.toLocalFile();
            const QString suffix = QFileInfo(file).suffix().toLower();
            return url.isLocalFile() && (isMaterialFile(app::toPath(file)) || isModelFile(app::toPath(file)) ||
                                         suffix == QLatin1String("lprefab") || suffix == QLatin1String("lui") ||
                                         suffix == QLatin1String("hdr") || isScriptFile(file) ||
                                         isSpriteImageFile(file));
        });
    };
    client_->onDrop = [this](const QList<QUrl>& urls, glm::vec2 ndc) {
        QStringList files;
        for (const QUrl& url : urls) {
            if (url.isLocalFile()) files << url.toLocalFile();
        }
        dropOnViewport(files, ndc);
    };
    ctx_.onComponentAdded = [this](Scene& scene, entt::entity e, const ComponentDesc& component) {
        // A new collider starts out matching the entity's mesh or 2D sprite.
        if (component.id == "Collider") {
            const auto* mesh = scene.registry().try_get<MeshRendererComponent>(e);
            if (mesh == nullptr) return;
            const Aabb* bounds = nullptr;
            if (!mesh->meshAsset.empty()) {
                if (auto asset = assets_.mesh(mesh->meshAsset)) bounds = &(*asset)->data.bounds;
            }
            fitColliderToMesh(scene.registry().get<ColliderComponent>(e), *mesh, bounds);
        } else if (component.id == "BoxCollider2D") {
            if (const auto* sprite = scene.registry().try_get<SpriteRendererComponent>(e)) {
                fitBoxCollider2DToSprite(scene.registry().get<BoxCollider2DComponent>(e), *sprite);
            }
        } else if (component.id == "CircleCollider2D") {
            if (const auto* sprite = scene.registry().try_get<SpriteRendererComponent>(e)) {
                fitCircleCollider2DToSprite(scene.registry().get<CircleCollider2DComponent>(e), *sprite);
            }
        }
    };

    buildActions();
    buildCentral();
    buildDocks();
    buildMenus();
    buildToolbar();
    buildStatusBar();
    defaultLayout_ = saveState();
    restoreLayout();

    connect(&ctx_, &EditorContext::dirtyChanged, this, &EditorWindow::updateTitle);
    connect(&ctx_, &EditorContext::selectionChanged, this, &EditorWindow::updateRemoteMarkers);

    // Load the project's default scene (or start a fresh one if it is missing).
    const QString defaultScene = app::toQString(project_.defaultScenePath());
    if (!QFileInfo::exists(defaultScene) || !openScene(defaultScene, false)) {
        log::warn("Editor", "default scene '{}' unavailable - starting with an empty scene", defaultScene.toStdString());
        setEditScene(createTemplateScene(project_.is2D() ? ProjectTemplate::Empty2D : ProjectTemplate::Empty), defaultScene);
        ctx_.setDirty(true);
    }
    setMode2D(project_.is2D());
#if !defined(Q_OS_ANDROID)
    // Discord Rich Presence, as chosen in Hub > Settings (needs a build with a Discord application id).
    const auto discordMode = app::Preferences::load().discordActivity;
    const QString discordApplication = app::discord::applicationId();
    if (discordMode != app::Preferences::DiscordActivity::Off && !discordApplication.isEmpty()) {
        discord_ = std::make_unique<app::DiscordPresence>(discordApplication);
        discordDetails_ = discordMode == app::Preferences::DiscordActivity::WithProject ? QString::fromStdString(project_.name())
                                                                                        : tr("Making a game");
        discord_->connectNow();
    }
#endif
    initMcpServer();
    updatePlayState();
    updateSessionUi();
    log::info("Editor", "opened project '{}'", project_.name());
}

void EditorWindow::updateDiscordActivity() {
    if (discord_ == nullptr) return;
    app::discord::Activity activity;
    activity.details = discordDetails_;
    if (simulation_ != nullptr) {
        activity.state = paused_ ? tr("Playtesting (paused)") : tr("Playtesting");
    } else {
        activity.state = collabServer_ != nullptr || collabClient_ != nullptr ? tr("Editing together") : tr("Editing");
    }
    activity.started = openedAt_;
    activity.largeText = QStringLiteral("%1 %2").arg(QString::fromLatin1(version::kEngineName), QString::fromLatin1(version::kString));
    activity.buttonLabel = tr("Visit website");
    activity.buttonUrl = QStringLiteral("https://lumoraengine.xyz");
    discord_->setActivity(activity);
}

EditorWindow::~EditorWindow() {
    if (render::RenderThread* thread = app_.renderThread()) thread->forget(this);
    if (mcpServer_) mcpServer_->stop();
    // End any live session first: it references the scene, the context and the panel.
    collabSession_.reset();
    collabClient_.reset();
    collabServer_.reset();
    // Tear down UI (including the native viewport and its swapchain) before the scenes and
    // context it references.
    for (QDockWidget* dock : findChildren<QDockWidget*>()) delete dock;
    delete takeCentralWidget();
    viewport_ = nullptr;
    simulation_.reset();
}

void EditorWindow::buildActions() {
    using app::theme::icon;
    auto make = [this](const QString& text, const QString& iconName, const QKeySequence& shortcut = {}) {
        auto* a = new QAction(iconName.isEmpty() ? QIcon() : icon(iconName), text, this);
        if (!shortcut.isEmpty()) a->setShortcut(shortcut);
        return a;
    };
    newScene_ = make(tr("New Scene"), QString(), QKeySequence::New);
    openScene_ = make(tr("Open Scene…"), QStringLiteral("open"), QKeySequence::Open);
    saveScene_ = make(tr("Save Scene"), QStringLiteral("save"), QKeySequence::Save);
    saveScene_->setShortcutContext(Qt::ApplicationShortcut);
    saveSceneAs_ = make(tr("Save Scene As…"), QString(), QKeySequence::SaveAs);
    importModel_ = make(tr("Import Model…"), QStringLiteral("cube"), QKeySequence(Qt::CTRL | Qt::Key_I));
    connect(importModel_, &QAction::triggered, this, &EditorWindow::importModelDialog);
    projectSettings_ = make(tr("Project Settings…"), QStringLiteral("settings"));
    exportGame_ = make(tr("Export Game…"), QStringLiteral("save"));
    connect(exportGame_, &QAction::triggered, this, &EditorWindow::exportGameDialog);
    hostSession_ = make(tr("Host Session…"), QStringLiteral("users"));
    joinSession_ = make(tr("Join Session…"), QString());
    leaveSession_ = make(tr("Leave Session"), QString());
    connect(hostSession_, &QAction::triggered, this, &EditorWindow::hostSession);
    connect(joinSession_, &QAction::triggered, this, [this] {
        if (prepareToClose()) emit joinSessionRequested();
    });
    connect(leaveSession_, &QAction::triggered, this, [this] {
        if (collabServer_ && collabServer_->clientCount() > 1 &&
            QMessageBox::question(this, tr("End Session"),
                                  tr("You are hosting. Leaving ends the session for everyone. Continue?")) !=
                QMessageBox::Yes) {
            return;
        }
        leaveSession(tr("You left the session."));
    });
    closeProject_ = make(tr("Close Project"), QStringLiteral("back"));
    exit_ = make(tr("Exit"), QString(), QKeySequence::Quit);
    undo_ = ctx_.undoStack().createUndoAction(this, tr("Undo"));
    undo_->setShortcut(QKeySequence::Undo);
    undo_->setIcon(icon(QStringLiteral("undo")));
    redo_ = ctx_.undoStack().createRedoAction(this, tr("Redo"));
    redo_->setShortcuts({QKeySequence::Redo, QKeySequence(Qt::CTRL | Qt::Key_Y)});
    redo_->setIcon(icon(QStringLiteral("redo")));
    duplicate_ = make(tr("Duplicate"), QString(), QKeySequence(Qt::CTRL | Qt::Key_D));
    delete_ = make(tr("Delete"), QStringLiteral("trash"), QKeySequence::Delete);
    frame_ = make(tr("Frame Selection"), QString(), QKeySequence(Qt::Key_F));
    savePrefab_ = make(tr("Save Selection as Prefab…"), QStringLiteral("save"));
    connect(savePrefab_, &QAction::triggered, this, [this] { saveSelectionAsPrefab(); });
    play_ = make(tr("Play"), QStringLiteral("play"), QKeySequence(Qt::Key_F5));
    pause_ = make(tr("Pause"), QStringLiteral("pause"), QKeySequence(Qt::Key_F6));
    stop_ = make(tr("Stop"), QStringLiteral("stop"), QKeySequence(Qt::SHIFT | Qt::Key_F5));
    pilot_ = make(tr("Look Through Scene Camera"), QStringLiteral("camera"), QKeySequence(Qt::Key_F8));
    pilot_->setCheckable(true);
    pilot_->setChecked(true);
    grid_ = make(tr("Show Grid"), QStringLiteral("grid"), QKeySequence(Qt::Key_G));
    grid_->setCheckable(true);
    grid_->setChecked(true);
    mode2D_ = make(tr("2D"), QString(), QKeySequence(Qt::CTRL | Qt::Key_2));
    mode2D_->setCheckable(true);
    mode2D_->setToolTip(tr("Toggle 2D orthographic / 3D perspective viewport (Ctrl+2)"));
    connect(mode2D_, &QAction::toggled, this, &EditorWindow::setMode2D);
    icons_ = make(tr("Show Scene Icons"), QStringLiteral("light"), QKeySequence(Qt::SHIFT | Qt::Key_G));
    icons_->setToolTip(tr("Floating icons for lights, cameras, sounds and particle emitters (Shift+G)"));
    icons_->setCheckable(true);
    icons_->setChecked(true);
    vsync_ = make(tr("V-Sync"), QString());
    vsync_->setCheckable(true);
    vsync_->setChecked(app_.options().vsync.value_or(true));
    resetLayout_ = make(tr("Reset Layout"), QString());
    newPlutoScript_ = make(tr("New Pluto Script…"), QStringLiteral("code"));
    newVisualScript_ = make(tr("New Visual Script…"), QStringLiteral("hierarchy"));
    openScripts_ = make(tr("Open Scripts Folder"), QStringLiteral("folder"));
    connect(newPlutoScript_, &QAction::triggered, this, &EditorWindow::newPlutoScript);
    connect(newVisualScript_, &QAction::triggered, this, &EditorWindow::newVisualScript);
    connect(openScripts_, &QAction::triggered, this, [this] {
        const QString scriptsDir = app::toQString(project_.rootDir() / "Scripts");
        QDir().mkpath(scriptsDir);
        QDesktopServices::openUrl(QUrl::fromLocalFile(scriptsDir));
    });
    // Gizmo tools. 1/2/3 are handled while the viewport has the keyboard (handleShortcut), so
    // they never collide with typing; WASDQE fly the camera.
    auto* tools = new QActionGroup(this);
    moveTool_ = make(tr("Move (1)"), QStringLiteral("move"));
    rotateTool_ = make(tr("Rotate (2)"), QStringLiteral("rotate"));
    scaleTool_ = make(tr("Scale (3)"), QStringLiteral("scale"));
    for (QAction* a : {moveTool_, rotateTool_, scaleTool_}) {
        a->setCheckable(true);
        tools->addAction(a);
    }
    moveTool_->setChecked(true);
    connect(moveTool_, &QAction::triggered, this, [this] { client_->gizmo().setMode(GizmoMode::Translate); });
    connect(rotateTool_, &QAction::triggered, this, [this] { client_->gizmo().setMode(GizmoMode::Rotate); });
    connect(scaleTool_, &QAction::triggered, this, [this] { client_->gizmo().setMode(GizmoMode::Scale); });

    for (QAction* a : {play_, pause_, stop_}) a->setShortcutContext(Qt::ApplicationShortcut);

    connect(newScene_, &QAction::triggered, this, &EditorWindow::newScene);
    connect(openScene_, &QAction::triggered, this, &EditorWindow::openSceneDialog);
    connect(saveScene_, &QAction::triggered, this, &EditorWindow::saveScene);
    connect(saveSceneAs_, &QAction::triggered, this, &EditorWindow::saveSceneAs);
    connect(projectSettings_, &QAction::triggered, this, [this] {
        app::ProjectSettingsDialog dialog(project_, this);
        if (dialog.exec() == QDialog::Accepted) {
            app_.recentProjects().touch(project_.descriptorPath(), project_.name());
            app_.saveRecentProjects();
            updateTitle();
        }
    });
    connect(closeProject_, &QAction::triggered, this, [this] {
        if (!maybeSave()) return;
        stop();
        saveLayout();
        emit closeProjectRequested();
    });
    connect(exit_, &QAction::triggered, this, &QWidget::close);
    connect(duplicate_, &QAction::triggered, &ctx_, &EditorContext::duplicateSelected);
    connect(delete_, &QAction::triggered, &ctx_, &EditorContext::deleteSelected);
    connect(frame_, &QAction::triggered, this, [this] { client_->frameSelection(); });
    connect(play_, &QAction::triggered, this, &EditorWindow::play);
    connect(pause_, &QAction::triggered, this, &EditorWindow::togglePause);
    connect(stop_, &QAction::triggered, this, &EditorWindow::stop);
    connect(pilot_, &QAction::toggled, this, [this](bool on) { client_->pilotSceneCamera = on; });
    connect(grid_, &QAction::toggled, this, [this](bool on) { client_->showGrid = on; });
    connect(icons_, &QAction::toggled, this, [this](bool on) { client_->showIcons = on; });
    connect(vsync_, &QAction::toggled, this, [this](bool on) {
        if (viewport_) viewport_->setVsync(on);
    });
    connect(resetLayout_, &QAction::triggered, this, &EditorWindow::resetLayout);
}

void EditorWindow::buildCentral() {
    viewportFrame_ = new QFrame;
    viewportFrame_->setObjectName(QStringLiteral("viewportFrame"));
    viewportFrame_->setAutoFillBackground(true);
    viewportFrame_->setStyleSheet(QStringLiteral("#viewportFrame { background: #121316; }"));
    auto* frameLayout = new QVBoxLayout(viewportFrame_);
    frameLayout->setContentsMargins(2, 2, 2, 2);
    viewportStack_ = new QStackedWidget;
    viewportStack_->setAutoFillBackground(true);
    viewportStack_->setStyleSheet(QStringLiteral("background: #121316;"));
    frameLayout->addWidget(viewportStack_);

    viewport_ = new app::VulkanViewport(app_, *client_);
    QWidget* container = QWidget::createWindowContainer(viewport_);
    container->setAutoFillBackground(true);
    container->setFocusPolicy(Qt::StrongFocus);
    container->setMinimumSize(320, 200);
    app::registerViewportContainer(container, viewport_);
    viewport_->setInputContainer(container);
    viewportStack_->addWidget(container);
    // Clicking the viewport takes focus away from text fields, so keys fly the camera; the
    // container also starts with focus instead of the first line edit in the tab chain.
    connect(viewport_, &app::VulkanViewport::pointerPressed, container,
            [container] { container->setFocus(Qt::MouseFocusReason); });

    viewportError_ = new QLabel;
    viewportError_->setAlignment(Qt::AlignCenter);
    viewportError_->setWordWrap(true);
    viewportError_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    viewportError_->setStyleSheet(QStringLiteral("background: #101114; color: #ec6a5e; padding: 40px; font-size: 11pt;"));
    viewportStack_->addWidget(viewportError_);
    // The middle of the window: the scene, and the code editor as a second tab when it is
    // moved there (the tab bar shows only then).
    centerTabs_ = new QTabWidget;
    centerTabs_->setDocumentMode(true);
    centerTabs_->setTabBarAutoHide(true);
    centerTabs_->setTabsClosable(true);
    centerTabs_->addTab(viewportFrame_, app::theme::icon(QStringLiteral("scene")), tr("Scene"));
    centerTabs_->tabBar()->setTabButton(0, QTabBar::RightSide, nullptr);  // the scene stays
    const auto dockOfTab = [this](int index) -> QDockWidget* {
        QWidget* panel = centerTabs_->widget(index);
        for (auto it = mainAreaPanels_.cbegin(); it != mainAreaPanels_.cend(); ++it) {
            if (it.value() == panel) return it.key();
        }
        return nullptr;
    };
    connect(centerTabs_, &QTabWidget::tabCloseRequested, this,
            [this, dockOfTab](int index) { setDockInMainArea(dockOfTab(index), false); });  // back to its dock
    centerTabs_->tabBar()->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(centerTabs_->tabBar(), &QWidget::customContextMenuRequested, this, [this, dockOfTab](const QPoint& at) {
        QDockWidget* dock = dockOfTab(centerTabs_->tabBar()->tabAt(at));
        if (dock == nullptr) return;
        QMenu menu;
        menu.addAction(tr("Back to Dock"), this, [this, dock] { setDockInMainArea(dock, false); });
        menu.addAction(tr("Float"), this, [this, dock] {
            setDockInMainArea(dock, false);
            dock->setFloating(true);
        });
        menu.exec(centerTabs_->tabBar()->mapToGlobal(at));
    });
    setCentralWidget(centerTabs_);
    container->setFocus();  // now inside this window, so it becomes the initial focus widget

    connect(viewport_, &app::VulkanViewport::renderFailed, this, &EditorWindow::onRenderFailed);
    if (viewport_->hasFailed()) {
        QTimer::singleShot(0, this, [this] { onRenderFailed(app_.rendererError()); });
    }
}

void EditorWindow::onRenderFailed(const QString& message) {
    viewportError_->setText(tr("Viewport unavailable\n\n%1").arg(message));
    viewportStack_->setCurrentWidget(viewportError_);
}

void EditorWindow::buildDocks() {
    auto* overlay = static_cast<DockDropOverlay*>(dockOverlay_);
    auto* hierarchyPanel = new SceneHierarchyPanel(ctx_);
    hierarchy_ = hierarchyPanel;
    auto* hierarchy = makeDock(this, overlay, tr("Hierarchy"), QStringLiteral("dock.hierarchy"), QStringLiteral("hierarchy"), hierarchyPanel);
    hierarchyDock_ = hierarchy;
    connect(hierarchyPanel, &SceneHierarchyPanel::filesDropped, this, [this](Uuid target, const QStringList& files) {
        // Materials go on the entity they are dropped on; anything else is placed or imported.
        QStringList others;
        for (const QString& file : files) {
            if (isMaterialFile(app::toPath(file))) {
                if (target.isValid()) assignMaterial(target, file);
            } else if (isScriptFile(file)) {
                if (target.isValid()) attachScript(target, file);
                else statusBar()->showMessage(tr("Drop the script onto an object"), 4000);
            } else if (project_.relativePath(std::filesystem::absolute(app::toPath(file))).starts_with("..")) {
                others << file;
            } else if (isModelFile(app::toPath(file)) || isPrefabFile(app::toPath(file))) {
                addModelToScene(file);
            }
        }
        if (!others.isEmpty()) importModels(others, {});
    });
    auto pickAsset = [this](QWidget* parent, const FieldDesc& field) -> std::optional<std::string> {
        // UI Editor fields
        if (field.id == "Picture") return pickTextureAsset(parent);
        if (field.id.starts_with("Font")) return pickContentFile(parent, tr("Choose Font"), tr("Fonts (*.ttf *.otf)"));
        return std::nullopt;
    };
    uiEditor_ = new UiEditorPanel(app::toQString(project_.rootDir()), pickAsset);
    connect(uiEditor_, &UiEditorPanel::saved, this, [this](const QString& file) {
        if (simulation_) {
            if (simulation_->reloadUi(app::toPath(file))) {
                statusBar()->showMessage(tr("Reloaded UI: %1").arg(QFileInfo(file).fileName()), 3000);
            } else if (!uiEditor_->document().root.children.empty() || uiEditor_->document().root.color.a > 0.0f) {
                std::string rel = project_.relativePath(std::filesystem::absolute(app::toPath(file)));
                std::ranges::replace(rel, '\\', '/');
                simulation_->openUiDocument(rel, uiEditor_->document());
                statusBar()->showMessage(tr("Updated live Play UI: %1").arg(QFileInfo(file).fileName()), 3000);
            }
        }
        broadcastProjectFile(file);
    });
    connect(uiEditor_, &UiEditorPanel::addToSceneRequested, this, [this](const QString& file) {
        if (ctx_.scene() == nullptr) return;
        std::string relKey = project_.relativePath(std::filesystem::absolute(app::toPath(file)));
        std::ranges::replace(relKey, '\\', '/');
        if (relKey.empty() || relKey.starts_with("..")) return;
        // Reuse existing UiScreen pointing to this file, otherwise create a new UI Screen entity.
        for (auto [e, ui] : ctx_.scene()->registry().view<UiScreenComponent>().each()) {
            if (ui.document == relKey) {
                if (!ui.showOnStart) {
                    ctx_.edit(tr("Show UI Screen"), [&](Scene& s) {
                        if (auto* comp = s.registry().try_get<UiScreenComponent>(e)) comp->showOnStart = true;
                    });
                }
                ctx_.select(ctx_.scene()->uuidOf(e));
                statusBar()->showMessage(tr("UI Screen '%1' is already active in the scene").arg(QFileInfo(file).fileName()), 3500);
                return;
            }
        }
        Uuid createdId;
        const std::string name = app::toPath(file).stem().string();
        ctx_.edit(tr("Add UI Screen %1").arg(QString::fromStdString(name)), [&](Scene& s) {
            const entt::entity e = s.createEntity(name.empty() ? "UI Screen" : name);
            auto& ui = s.registry().emplace<UiScreenComponent>(e);
            ui.document = relKey;
            ui.showOnStart = true;
            createdId = s.uuidOf(e);
        });
        if (createdId.isValid()) ctx_.select(createdId);
        statusBar()->showMessage(tr("Added UI Screen '%1' to scene (visible in Play mode)").arg(QFileInfo(file).fileName()), 4000);
    });
    connect(uiEditor_, &UiEditorPanel::localCursorMoved, this, [this](const QString& relPath, int x, int y) {
        if (!collabClient_) return;
        collab::CodePresence p;
        p.file = relPath;
        p.hasMouse = true;
        p.mouseLine = x;
        p.mouseCol = y;
        collabClient_->sendCodePresence(p);
    });
    uiEditorDock_ = makeDock(this, overlay, tr("UI Editor"), QStringLiteral("dock.uiEditor"), QStringLiteral("ui"), uiEditor_);
    inspector_ = new InspectorPanel(ctx_, [this](QWidget* parent, const FieldDesc& field) -> std::optional<std::string> {
                     if (field.id == "behaviour") {
                         const QString scriptsDir = app::toQString(project_.rootDir() / "Scripts");
                         const QString startDir = QFileInfo::exists(scriptsDir) ? scriptsDir : app::toQString(project_.rootDir());
                         const QString file = QFileDialog::getOpenFileName(
                             parent, tr("Choose Script"), startDir, tr("Scripts (*.pluto *.lua *.lgraph)"));
                         if (file.isEmpty()) return std::nullopt;
                         std::string relative = project_.relativePath(std::filesystem::absolute(app::toPath(file)));
                         std::ranges::replace(relative, '\\', '/');
                         if (relative.starts_with("..")) {
                             QMessageBox::warning(parent, tr("Choose Script"), tr("Choose a script inside the project folder."));
                             return std::nullopt;
                         }
                         return relative;
                     }
                     if (field.id == "skyHdr") return pickHdrAsset(parent);
                     if (field.id == "audioClip") return pickAudioAsset(parent);
                     if (field.id == "material") return pickMaterialAsset(parent);
                     if (field.id == "timeline") return pickContentFile(parent, tr("Choose Timeline"), tr("Timelines (*.ltimeline)"));
                     if (field.id == "uiDocument") return pickContentFile(parent, tr("Choose UI Document"), tr("UI Documents (*.lui)"));
                     if (field.id == "controller")
                         return pickContentFile(parent, tr("Choose Animator Controller"), tr("Animator Controllers (*.lanim)"));
                     if (field.id == "paintedFile")
                         return pickContentFile(parent, tr("Choose Painted Foliage"), tr("Painted Foliage (*.lfoliage)"));
                     const bool image = field.id.ends_with("Texture") || field.id == "texture" || field.id == "heightmap" ||
                                        field.id == "splatmap";
                     return image ? pickTextureAsset(parent) : pickMeshAsset(parent);
                 });
    inspector_->setProject(&assets_, app::toQString(project_.rootDir()));
    inspector_->setMaterialPreview([this](const QString& file, int size) { return renderPreview(file, size); });
    connect(inspector_, &InspectorPanel::materialEdited, this,
            [this](const QString& relKey) { broadcastProjectFile(relKey); });
    auto* inspector = makeDock(this, overlay, tr("Inspector"), QStringLiteral("dock.inspector"), QStringLiteral("settings"), inspector_);
    inspectorDock_ = inspector;
    auto* content = new ContentBrowserPanel(app::toQString(project_.rootDir()));
    content_ = content;
    thumbnails_ = new ThumbnailCache(app::toQString(project_.rootDir()), this);
    thumbnails_->setRenderer([this](const QString& path) { return renderPreview(path); });
    content->setThumbnails(thumbnails_);
    watchContent();
    auto* contentDock = makeDock(this, overlay, tr("Content Browser"), QStringLiteral("dock.content"), QStringLiteral("folder"), content);
    contentDock_ = contentDock;
    auto* consolePanel = new ConsolePanel(app_.logBridge());
    consolePanel->setCommandHandler([this](const QString& code, QString& error) -> bool {
        if (!simulation_) {
            error = tr("Start Play mode (F5) to execute live Pluto commands.");
            return false;
        }
        std::string err;
        if (!simulation_->runPluto(code.toStdString(), err)) {
            error = QString::fromStdString(err);
            return false;
        }
        return true;
    });
    auto* console = makeDock(this, overlay, tr("Console"), QStringLiteral("dock.console"), QStringLiteral("console"), consolePanel);
    consoleDock_ = console;
    code_ = new CodeEditorPanel;
    code_->setProjectRoot(app::toQString(project_.rootDir()));
    code_->setDynamicProviders(
        [this]() -> QStringList {
            QStringList out;
            if (const Scene* s = ctx_.scene()) {
                for (const std::string& t : s->tags()) out << QString::fromStdString(t);
            }
            return out;
        },
        [this]() -> QStringList {
            QStringList out;
            QSet<QString> seen;
            auto collect = [&](auto&& self, const UiWidget& w) -> void {
                if (!w.name.empty()) {
                    const QString q = QString::fromStdString(w.name);
                    if (!seen.contains(q)) {
                        seen.insert(q);
                        out << q;
                    }
                }
                for (const UiWidget& c : w.children) self(self, c);
            };
            if (uiEditor_ != nullptr) {
                collect(collect, uiEditor_->document().root);
            }
            std::error_code ec;
            const std::filesystem::path contentDir = project_.rootDir() / "Content";
            if (std::filesystem::exists(contentDir, ec)) {
                for (const auto& entry : std::filesystem::recursive_directory_iterator(contentDir, ec)) {
                    if (!entry.is_regular_file() || entry.path().extension() != ".lui") continue;
                    if (auto doc = loadUiDocument(entry.path())) {
                        collect(collect, doc->root);
                    }
                }
            }
            return out;
        },
        [this]() -> QStringList {
            QStringList out;
            if (const Scene* s = ctx_.scene()) {
                for (std::uint32_t i = 0; i < kMaxPhysicsLayers; ++i) {
                    const std::string_view n = s->layerName(static_cast<std::uint8_t>(i));
                    if (!n.empty()) out << QString::fromUtf8(n.data(), static_cast<int>(n.size()));
                }
            }
            return out;
        });
    codeDock_ = makeDock(this, overlay, tr("Code"), QStringLiteral("dock.code"), QStringLiteral("code"), code_);
    connect(code_, &CodeEditorPanel::placementToggled, this, [this] { setCodeInMainArea(!codeInMainArea()); });
    connect(code_, &CodeEditorPanel::fileSaved, this, [this](const QString& file) {
        if (inspector_) inspector_->refreshScript(file);
        if (simulation_ && simulation_->reloadScript(app::toPath(file))) {
            statusBar()->showMessage(tr("Hot-reloaded %1 in Play mode").arg(QFileInfo(file).fileName()), 3000);
        }
    });
    connect(code_, &CodeEditorPanel::localCodePresenceChanged, this,
            [this](const QString& relPath, int line, int col, int anchorLine, int anchorCol, bool hasMouse,
                   int mouseLine, int mouseCol, bool typing) {
                if (!collabClient_) return;
                collab::CodePresence p;
                p.file = relPath;
                p.line = line;
                p.col = col;
                p.anchorLine = anchorLine;
                p.anchorCol = anchorCol;
                p.hasMouse = hasMouse;
                p.mouseLine = mouseLine;
                p.mouseCol = mouseCol;
                p.typing = typing;
                collabClient_->sendCodePresence(p);
            });
    connect(code_, &CodeEditorPanel::localCodeEdited, this,
            [this](const QString& relPath, const QString& content, bool saved) {
                if (collabClient_) collabClient_->sendCodeEdit(relPath, content, saved);
            });
    profiler_ = new ProfilerPanel(app_.renderContext(), [this]() -> const render::FrameStats* {
        render::Renderer* r = app_.renderer();
        if (r == nullptr) return nullptr;
        profilerStats_ = r->stats();  // a copy: the render thread writes the next frame's
        return &profilerStats_;
    });
    profiler_->setScriptStatsProvider([this]() -> ProfilerPanel::ScriptMetrics {
        if (!simulation_) return {};
        const auto t = simulation_->scriptTelemetry();
        return {true, t.updateMs, t.gcMs, t.gcMemoryKiB, t.instanceCount};
    });
    auto* profilerDock = makeDock(this, overlay, tr("Profiler"), QStringLiteral("dock.profiler"), QStringLiteral("chart"), profiler_);
    profilerDock_ = profilerDock;
    landscape_ = new LandscapeEditorPanel(ctx_, project_.rootDir());
    landscapeDock_ = makeDock(this, overlay, tr("Landscape"), QStringLiteral("dock.landscape"), QStringLiteral("grid"), landscape_);
    client_->landscape = landscape_;
    connect(landscape_, &LandscapeEditorPanel::textureFileChanged, this, [this](const QString& absPath) {
        const std::filesystem::path file = app::toPath(absPath);
        render::Renderer* frames = app_.renderer();
        std::unique_lock<std::recursive_mutex> held;
        if (frames != nullptr) held = frames->lock();
        assets_.invalidateFile(file);
        if (frames != nullptr) frames->invalidateAssetFile(file);
    });
    connect(landscape_, &LandscapeEditorPanel::statusMessage, this,
            [this](const QString& text) { statusBar()->showMessage(text, 3500); });
    tilemap_ = new TilemapPalettePanel(ctx_, project_.rootDir());
    tilemapDock_ = makeDock(this, overlay, tr("Tilemap"), QStringLiteral("dock.tilemap"), QStringLiteral("grid"), tilemap_);
    client_->tilemap = tilemap_;

    addDockWidget(Qt::LeftDockWidgetArea, hierarchy);
    addDockWidget(Qt::RightDockWidgetArea, inspector);
    addDockWidget(Qt::RightDockWidgetArea, landscapeDock_);
    tabifyDockWidget(inspector, landscapeDock_);
    addDockWidget(Qt::RightDockWidgetArea, tilemapDock_);
    tabifyDockWidget(inspector, tilemapDock_);
    addDockWidget(Qt::RightDockWidgetArea, profilerDock);
    tabifyDockWidget(inspector, profilerDock);
    inspector->raise();
    addDockWidget(Qt::BottomDockWidgetArea, contentDock);
    addDockWidget(Qt::BottomDockWidgetArea, console);
    tabifyDockWidget(contentDock, console);
    addDockWidget(Qt::BottomDockWidgetArea, codeDock_);
    tabifyDockWidget(contentDock, codeDock_);
    timeline_ = new TimelinePanel(ctx_, app::toQString(project_.rootDir()));
    timelineDock_ = makeDock(this, overlay, tr("Timeline"), QStringLiteral("dock.timeline"), QStringLiteral("animation"), timeline_);
    graph_ = new GraphEditorPanel(app::toQString(project_.rootDir()));
    graphDock_ = makeDock(this, overlay, tr("Visual Script"), QStringLiteral("dock.graph"), QStringLiteral("hierarchy"), graph_);
    connect(graph_, &GraphEditorPanel::graphSaved, this, [this](const QString& file) { broadcastProjectFile(file); });
    connect(graph_, &GraphEditorPanel::localCursorMoved, this, [this](const QString& relPath, int x, int y) {
        if (!collabClient_) return;
        collab::CodePresence p;
        p.file = relPath;
        p.hasMouse = true;
        p.mouseLine = x;
        p.mouseCol = y;
        collabClient_->sendCodePresence(p);
    });
    materialGraph_ = new GraphEditorPanel(app::toQString(project_.rootDir()), GraphKind::Material);
    materialGraphDock_ = makeDock(this, overlay, tr("Material Graph"), QStringLiteral("dock.materialGraph"), QStringLiteral("sphere"), materialGraph_);
    materialGraph_->setMaterialPreview([this](const QString& file, int size) { return renderPreview(file, size); });
    connect(materialGraph_, &GraphEditorPanel::localCursorMoved, this, [this](const QString& relPath, int x, int y) {
        if (!collabClient_) return;
        collab::CodePresence p;
        p.file = relPath;
        p.hasMouse = true;
        p.mouseLine = x;
        p.mouseCol = y;
        collabClient_->sendCodePresence(p);
    });
    connect(materialGraph_, &GraphEditorPanel::materialSaved, this, [this](const QString& file) {
        // Every object using it picks it up now, not at the next file check.
        assets_.reloadMaterial(project_.relativePath(std::filesystem::absolute(app::toPath(file))));
        if (thumbnails_ != nullptr) thumbnails_->invalidate(file);
        broadcastProjectFile(file);
    });
    addDockWidget(Qt::BottomDockWidgetArea, timelineDock_);
    tabifyDockWidget(contentDock, timelineDock_);
    addDockWidget(Qt::BottomDockWidgetArea, graphDock_);
    tabifyDockWidget(contentDock, graphDock_);
    addDockWidget(Qt::BottomDockWidgetArea, materialGraphDock_);
    tabifyDockWidget(contentDock, materialGraphDock_);
    addDockWidget(Qt::BottomDockWidgetArea, uiEditorDock_);
    tabifyDockWidget(contentDock, uiEditorDock_);
    contentDock->raise();
    resizeDocks({hierarchy, inspector}, {240, 320}, Qt::Horizontal);
    resizeDocks({contentDock}, {210}, Qt::Vertical);

    collabPanel_ = new collab::CollabPanel;
    collabPanel_->entityName = [this](const QString& uuid) -> QString {
        const auto id = Uuid::parse(uuid.toStdString());
        const entt::entity e = id && editScene_ ? editScene_->findByUuid(*id) : entt::entity{entt::null};
        return e == entt::null ? QString() : QString::fromStdString(editScene_->nameOf(e));
    };
    collabDock_ = makeDock(this, overlay, tr("Session"), QStringLiteral("dock.session"), QStringLiteral("users"), collabPanel_);
    addDockWidget(Qt::RightDockWidgetArea, collabDock_);
    tabifyDockWidget(inspector, collabDock_);
    inspector->raise();
    connect(collabPanel_, &collab::CollabPanel::hostRequested, this, &EditorWindow::hostSession);
    connect(collabPanel_, &collab::CollabPanel::joinRequested, joinSession_, &QAction::trigger);
    connect(collabPanel_, &collab::CollabPanel::leaveRequested, leaveSession_, &QAction::trigger);
    connect(collabPanel_, &collab::CollabPanel::followParticipantRequested, this, &EditorWindow::followParticipant);
    connect(collabPanel_, &collab::CollabPanel::liveFollowToggled, this, [this](int participantId) {
        followingParticipantId_ = participantId;
        if (collabPanel_ != nullptr) collabPanel_->setFollowingParticipant(followingParticipantId_);
        updateFollowCamera();
    });
    connect(collabPanel_, &collab::CollabPanel::entityMentionClicked, this, &EditorWindow::mentionEntity);

    connect(content, &ContentBrowserPanel::openSceneRequested, this, [this](const QString& path) { openScene(path); });
    connect(content, &ContentBrowserPanel::addModelRequested, this, [this](const QString& path) { addModelToScene(path); });
    connect(content, &ContentBrowserPanel::importRequested, this, &EditorWindow::importModels);
    connect(content, &ContentBrowserPanel::openCodeRequested, this, [this](const QString& path) { openCode(path); });
    connect(content, &ContentBrowserPanel::openTimelineRequested, this, [this](const QString& path) {
        if (timeline_->isDirty() && QMessageBox::question(this, tr("Timeline"), tr("Save the changes to %1?").arg(QFileInfo(timeline_->file()).fileName())) ==
                                        QMessageBox::Yes) {
            timeline_->save();
        }
        if (timeline_->open(path)) revealDock(timelineDock_);
    });
    connect(content, &ContentBrowserPanel::openGraphRequested, this, [this](const QString& path) {
        if (graph_->isDirty() && QMessageBox::question(this, tr("Visual Script"),
                                                       tr("Save the changes to %1?").arg(QFileInfo(graph_->file()).fileName())) ==
                                     QMessageBox::Yes) {
            graph_->save();
        }
        if (graph_->open(path)) revealDock(graphDock_);
    });
    auto openMaterialGraph = [this](const QString& path) {
        if (materialGraph_->isDirty()) materialGraph_->save();  // material graphs save themselves
        if (materialGraph_->open(path)) revealDock(materialGraphDock_);
    };
    connect(content, &ContentBrowserPanel::openMaterialGraphRequested, this, openMaterialGraph);
    connect(content, &ContentBrowserPanel::openUiRequested, this, [this](const QString& path) {
        if (uiEditor_->isDirty() &&
            QMessageBox::question(this, tr("UI Editor"), tr("Save the changes to %1?").arg(QFileInfo(uiEditor_->file()).fileName())) ==
                QMessageBox::Yes) {
            uiEditor_->save();
        }
        if (uiEditor_->open(path)) revealDock(uiEditorDock_);
    });
    connect(inspector_, &InspectorPanel::openMaterialGraphRequested, this, openMaterialGraph);
    connect(inspector_, &InspectorPanel::openScriptRequested, this, [this](const QString& path) {
        if (!QFileInfo::exists(path)) {
            statusBar()->showMessage(tr("Script file not found: %1").arg(QFileInfo(path).fileName()), 5000);
            return;
        }
        if (path.endsWith(QLatin1String(".lgraph"), Qt::CaseInsensitive)) {
            if (graph_->isDirty() && QMessageBox::question(this, tr("Visual Script"),
                                                           tr("Save the changes to %1?").arg(QFileInfo(graph_->file()).fileName())) ==
                                         QMessageBox::Yes) {
                graph_->save();
            }
            if (graph_->open(path)) revealDock(graphDock_);
        } else {
            openCode(path);
        }
    });
    connect(content, &ContentBrowserPanel::assetSelected, inspector_, &InspectorPanel::showAsset);
    connect(content, &ContentBrowserPanel::applyMaterialRequested, this, [this](const QString& path) {
        if (!assignMaterial(ctx_.selectedUuid(), path)) statusBar()->showMessage(tr("Select an object first"), 4000);
    });
    connect(content, &ContentBrowserPanel::newSceneRequested, this, &EditorWindow::createSceneFile);
    connect(content, &ContentBrowserPanel::prefabFromSelectionRequested, this,
            [this](const QString& folder) { saveSelectionAsPrefab(folder); });
    connect(viewport_, &app::VulkanViewport::frameRendered, this,
            [this] { profiler_->onFrame(viewport_->frameIntervalMs()); });
}

void EditorWindow::buildMenus() {
    QMenu* file = menuBar()->addMenu(tr("&File"));
    file->addActions({newScene_, openScene_, saveScene_, saveSceneAs_});
    file->addSeparator();
    file->addAction(importModel_);
    file->addSeparator();
    file->addAction(projectSettings_);
    file->addAction(exportGame_);
    file->addSeparator();
    file->addActions({closeProject_, exit_});

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    edit->addActions({undo_, redo_});
    edit->addSeparator();
    edit->addActions({duplicate_, delete_});
    edit->addSeparator();
    edit->addAction(frame_);
    dropToFloor_ = edit->addAction(tr("Drop to Floor"), this, &EditorWindow::dropSelectedToFloor);
    dropToFloor_->setShortcut(QKeySequence(Qt::Key_End));
    edit->addSeparator();
    auto* cmdPalette = edit->addAction(app::theme::icon(QStringLiteral("search")), tr("Command Palette…"), this,
                                       &EditorWindow::openCommandPalette);
    cmdPalette->setShortcut(QKeySequence(QStringLiteral("Ctrl+K")));
    edit->addSeparator();
    edit->addAction(savePrefab_);
    edit->addAction(app::theme::icon(QStringLiteral("settings")), tr("Physics Layers && Collision Matrix…"), this,
                    [this] { openPhysicsLayersDialog(ctx_, this); });
    edit->addSeparator();
    QAction* quickOpen = edit->addAction(app::theme::icon(QStringLiteral("open")), tr("Go to File or Entity…"));
    quickOpen->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_P));
    quickOpen->setShortcutContext(Qt::ApplicationShortcut);
    connect(quickOpen, &QAction::triggered, this, [this] { showQuickOpen(); });

    createMenu_ = menuBar()->addMenu(tr("&Create"));
    populateCreateMenu(*createMenu_, ctx_, false);
    connect(createMenu_, &QMenu::aboutToShow, this, [this] { populateCreateMenu(*createMenu_, ctx_, false); });

    QMenu* view = menuBar()->addMenu(tr("&View"));
    for (QDockWidget* dock : findChildren<QDockWidget*>()) view->addAction(dock->toggleViewAction());
    view->addSeparator();
    view->addActions({mode2D_, grid_, icons_, vsync_});
    // Viewport resolution: below 100% the scene renders smaller and TAA upscales it (faster on
    // weak GPUs, sharpens over a few frames). Remembered per user.
    QMenu* resolution = view->addMenu(tr("Viewport Resolution"));
    auto* resolutions = new QActionGroup(resolution);
    const double savedScale = QSettings().value(QStringLiteral("viewport/renderScale"), 0.0).toDouble();
    {
        QAction* autoAction = resolution->addAction(tr("Auto (Dynamic 60 FPS · Default)"));
        autoAction->setCheckable(true);
        resolutions->addAction(autoAction);
        if (savedScale <= 0.01) {
            autoAction->setChecked(true);
            dynamicResolution_ = true;
            client_->renderScale = 0.67f;
        }
        connect(autoAction, &QAction::triggered, this, [this] {
            dynamicResolution_ = true;
            QSettings().setValue(QStringLiteral("viewport/renderScale"), 0.0);
        });
    }
    for (const int percent : {100, 85, 67, 50}) {
        const QString label = percent == 100  ? tr("100% (Native)")
                              : percent == 67 ? tr("67% (HD Upscaled)")
                                              : tr("%1% (Upscaled)").arg(percent);
        QAction* action = resolution->addAction(label);
        action->setCheckable(true);
        resolutions->addAction(action);
        const float scale = static_cast<float>(percent) / 100.0f;
        if (savedScale > 0.01 && std::abs(savedScale - scale) < 0.01) {
            action->setChecked(true);
            dynamicResolution_ = false;
            client_->renderScale = scale;
        }
        connect(action, &QAction::triggered, this, [this, scale] {
            dynamicResolution_ = false;
            client_->renderScale = scale;
            QSettings().setValue(QStringLiteral("viewport/renderScale"), static_cast<double>(scale));
        });
    }
    if (resolutions->checkedAction() == nullptr) resolutions->actions().front()->setChecked(true);
    QMenu* rendering = view->addMenu(tr("Rendering"));
    auto addRenderToggle = [&](const QString& label, const char* key, bool EditorViewportClient::*member, bool fallback) {
        const bool saved = QSettings().value(QString::fromLatin1(key), fallback).toBool();
        client_.get()->*member = saved;
        QAction* action = rendering->addAction(label);
        action->setCheckable(true);
        action->setChecked(saved);
        connect(action, &QAction::triggered, this, [this, member, key](bool on) {
            client_.get()->*member = on;
            QSettings().setValue(QString::fromLatin1(key), on);
        });
    };
#if defined(Q_OS_ANDROID)
    constexpr bool kDefaultSsr = false;
#else
    constexpr bool kDefaultSsr = true;
#endif
    addRenderToggle(tr("Screen-Space Reflections (SSR)"), "viewport/ssr", &EditorViewportClient::screenSpaceReflections, kDefaultSsr);
    addRenderToggle(tr("GPU Occlusion Culling (Hi-Z)"), "viewport/gpuOcclusionCulling",
                    &EditorViewportClient::gpuOcclusionCulling, false);
    addRenderToggle(tr("SDF Global Illumination"), "viewport/sdfGi", &EditorViewportClient::sdfGlobalIllumination, false);
    addRenderToggle(tr("ReSTIR Direct Lighting"), "viewport/restirDi", &EditorViewportClient::restirDirectLighting, false);
    rendering->addSeparator();
    QMenu* tonemapMenu = rendering->addMenu(tr("Tone Mapping"));
    auto* tonemapGroup = new QActionGroup(this);
    const int savedTonemap = QSettings().value(QStringLiteral("viewport/tonemapper"), 0).toInt();
    for (const auto& [label, mode] : {std::pair{tr("ACES Filmic"), render::Tonemapper::Aces},
                                      std::pair{tr("AgX Filmic (Punchy)"), render::Tonemapper::AgX},
                                      std::pair{tr("Khronos PBR Neutral"), render::Tonemapper::Neutral}}) {
        QAction* action = tonemapMenu->addAction(label);
        action->setCheckable(true);
        tonemapGroup->addAction(action);
        if (savedTonemap == static_cast<int>(mode)) {
            action->setChecked(true);
            client_->tonemapper = mode;
        }
        connect(action, &QAction::triggered, this, [this, mode] {
            client_->tonemapper = mode;
            QSettings().setValue(QStringLiteral("viewport/tonemapper"), static_cast<int>(mode));
        });
    }
    if (tonemapGroup->checkedAction() == nullptr) tonemapGroup->actions().front()->setChecked(true);
    view->addSeparator();
    QMenu* mainArea = view->addMenu(app::theme::icon(QStringLiteral("scene")), tr("Main Area"));
    for (QDockWidget* dock : findChildren<QDockWidget*>()) {
        QAction* action = mainArea->addAction(dock->windowTitle());
        action->setCheckable(true);
        action->setChecked(dockInMainArea(dock));
        connect(action, &QAction::toggled, this, [this, dock](bool on) { setDockInMainArea(dock, on); });
        mainAreaActions_.insert(dock, action);
    }
    codeInMainAreaAction_ = mainAreaActions_.value(codeDock_);
    codeInMainAreaAction_->setShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E));
    view->addAction(tr("Show Scene"), QKeySequence(Qt::CTRL | Qt::Key_1), this, &EditorWindow::showScene);
    view->addSeparator();
    QMenu* layouts = view->addMenu(tr("Workspace Layout"));
    layouts->addAction(tr("Default"), this, [this] { applyLayoutPreset(LayoutPreset::Default); });
    layouts->addAction(tr("Pluto Scripting"), this, [this] { applyLayoutPreset(LayoutPreset::Scripting); });
    layouts->addAction(tr("Level Design"), this, [this] { applyLayoutPreset(LayoutPreset::LevelDesign); });
    layouts->addAction(tr("Mobile / Touch"), this, [this] { applyLayoutPreset(LayoutPreset::Mobile); });
    layouts->addSeparator();
    layouts->addAction(resetLayout_);

    QMenu* playMenu = menuBar()->addMenu(tr("&Play"));
    playMenu->addActions({play_, pause_, stop_});
    playMenu->addSeparator();
    playMenu->addAction(pilot_);
    playMenu->addSeparator();
    playMenu->addAction(tr("Input Settings…"), this, &EditorWindow::openInputSettings);
    playMenu->addAction(tr("Clear Saved Game Data"), this, [this] {
        const auto saveFile = project_.rootDir() / "Saved" / "GameSave.json";
        std::error_code ec;
        std::filesystem::remove(saveFile, ec);
        statusBar()->showMessage(tr("Saved game data cleared"), 4000);
    });

    lightingMenu_ = menuBar()->addMenu(tr("&Lighting"));
    QMenu* lighting = lightingMenu_;
    lighting->addAction(app::theme::icon(QStringLiteral("light")), tr("Bake Light Probes"), this,
                        &EditorWindow::bakeLightProbes);
    lighting->addAction(app::theme::icon(QStringLiteral("sun")), tr("Bake Reflection Probes"), this,
                        &EditorWindow::bakeReflectionProbes);
    lighting->addSeparator();
    QMenu* envPresets = lighting->addMenu(app::theme::icon(QStringLiteral("sparkle")), tr("Environment Preset"));
    envPresets->addAction(tr("Sunny Day"), this, [this] { applyEnvironmentPreset(EnvironmentPreset::SunnyDay); });
    envPresets->addAction(tr("Golden Hour"), this, [this] { applyEnvironmentPreset(EnvironmentPreset::GoldenHour); });
    envPresets->addAction(tr("Rainy Storm (Wetness & Puddles)"), this,
                          [this] { applyEnvironmentPreset(EnvironmentPreset::RainyStorm); });
    envPresets->addAction(tr("Cyberpunk Night (Neon & Lens Optics)"), this,
                          [this] { applyEnvironmentPreset(EnvironmentPreset::CyberpunkNight); });
    envPresets->addAction(tr("Foggy Horror"), this, [this] { applyEnvironmentPreset(EnvironmentPreset::FoggyHorror); });

    QMenu* scriptsMenu = menuBar()->addMenu(tr("&Scripts"));
    scriptsMenu->addActions({newPlutoScript_, newVisualScript_});
    scriptsMenu->addSeparator();
    scriptsMenu->addAction(openScripts_);

    QMenu* collaborate = menuBar()->addMenu(tr("&Collaborate"));
    collaborate->addActions({hostSession_, joinSession_});
    collaborate->addSeparator();
    collaborate->addAction(leaveSession_);
    collaborate->addSeparator();
    collaborate->addAction(collabDock_->toggleViewAction());

    QMenu* aiMenu = menuBar()->addMenu(tr("&AI"));
    mcpToggle_ = aiMenu->addAction(app::theme::icon(QStringLiteral("sparkle")), tr("Enable MCP Server"));
    mcpToggle_->setCheckable(true);
    connect(mcpToggle_, &QAction::triggered, this, [this](bool on) {
        QSettings s;
        s.setValue(QStringLiteral("mcp/enabled"), on);
        if (!mcpServer_) return;
        if (on) {
            const auto savedPort = static_cast<std::uint16_t>(
                std::clamp(s.value(QStringLiteral("mcp/port"), static_cast<int>(McpServer::kDefaultPort)).toInt(), 1024, 65535));
            if (!mcpServer_->start(savedPort, true)) {
                statusBar()->showMessage(tr("MCP server failed to start: %1").arg(mcpServer_->lastError()), 6000);
            } else {
                statusBar()->showMessage(tr("MCP server listening on %1").arg(mcpServer_->endpointUrl()), 4000);
            }
        } else {
            mcpServer_->stop();
            statusBar()->showMessage(tr("MCP server stopped"), 3000);
        }
        updateMcpUi();
    });
    aiMenu->addAction(tr("Configure MCP Port…"), this, &EditorWindow::configureMcpPort);
    aiMenu->addAction(tr("Copy MCP Client Config JSON"), this, &EditorWindow::copyMcpConfig);
    aiMenu->addSeparator();
    mcpEndpointAction_ = aiMenu->addAction(tr("MCP: Stopped"));
    mcpEndpointAction_->setEnabled(false);

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("Viewport Controls"), this, &EditorWindow::showControls);
    help->addAction(tr("About Lumora"), this, [this] {
        QMessageBox::about(this, tr("About Lumora"),
                           tr("<b>%1</b> %2 (%3)<br>Qt %4 · Vulkan 1.4")
                               .arg(QString::fromLatin1(version::kEngineName), QString::fromLatin1(version::kString),
                                    QString::fromLatin1(version::kBuildType), QString::fromLatin1(qVersion())));
    });
}

void EditorWindow::buildToolbar() {
    auto* bar = addToolBar(tr("Main"));
    bar->setObjectName(QStringLiteral("toolbar.main"));
    bar->setMovable(false);
    bar->setIconSize(QSize(18, 18));
    bar->setStyleSheet(QStringLiteral("QToolBar { padding: 5px 10px; spacing: 6px; }"));

    // Left: brand + breadcrumb (project › scene).
    auto* logo = new QLabel;
    logo->setPixmap(app::theme::icon(QStringLiteral("logo")).pixmap(QSize(22, 22), devicePixelRatioF()));
    logo->setContentsMargins(2, 0, 6, 0);
    bar->addWidget(logo);
    auto* projectLabel = new QLabel(QString::fromStdString(project_.name()));
    projectLabel->setStyleSheet(QStringLiteral("font-weight: 650; color: #eef0f3;"));
    bar->addWidget(projectLabel);
    auto* chevron = new QLabel(QStringLiteral("›"));
    chevron->setStyleSheet(QStringLiteral("color: #5d6472; font-size: 13pt; padding: 0 4px;"));
    bar->addWidget(chevron);
    toolbarScene_ = new QLabel;
    toolbarScene_->setStyleSheet(QStringLiteral("color: #9aa1ad;"));
    bar->addWidget(toolbarScene_);
    bar->addSeparator();

    bar->addAction(saveScene_);
    bar->addAction(undo_);
    bar->addAction(redo_);
    auto* createButton = new QToolButton;
    createButton->setIcon(app::theme::icon(QStringLiteral("plus")));
    createButton->setToolTip(tr("Create entity"));
    createButton->setPopupMode(QToolButton::InstantPopup);
    auto* createMenu = new QMenu(createButton);
    populateCreateMenu(*createMenu, ctx_, false);
    createButton->setMenu(createMenu);
    bar->addWidget(createButton);
    bar->addSeparator();
    bar->addAction(moveTool_);
    bar->addAction(rotateTool_);
    bar->addAction(scaleTool_);
    bar->addSeparator();
    auto* mode2dBtn = new QToolButton;
    mode2dBtn->setDefaultAction(mode2D_);
    mode2dBtn->setText(tr("2D"));
    mode2dBtn->setToolButtonStyle(Qt::ToolButtonTextOnly);
    mode2dBtn->setStyleSheet(QStringLiteral(
        "QToolButton { font-weight: 700; padding: 3px 9px; border-radius: 5px; color: #b6bdc9; border: 1px solid #2b303a; }"
        "QToolButton:checked { background: #1d4e4f; color: #7ef0e4; border: 1px solid #38a89d; }"));
    bar->addWidget(mode2dBtn);
    bar->addAction(grid_);
    bar->addAction(pilot_);

    // Centre: play controls in a pill, plus a mode chip.
    auto* leftSpacer = new QWidget;
    leftSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(leftSpacer);
    auto* pill = new QFrame;
    pill->setObjectName(QStringLiteral("playPill"));
    pill->setStyleSheet(QStringLiteral("#playPill { background: #1c1f26; border: 1px solid #2a2e37; border-radius: 9px; }"
                                       "#playPill QToolButton { border: none; border-radius: 6px; padding: 5px 9px; }"
                                       "#playPill QToolButton:hover { background: #2a2f39; }"
                                       "#playPill QToolButton:disabled { background: transparent; }"));
    auto* pillLayout = new QHBoxLayout(pill);
    pillLayout->setContentsMargins(3, 3, 3, 3);
    pillLayout->setSpacing(2);
    for (QAction* a : {play_, pause_, stop_}) {
        auto* b = new QToolButton;
        b->setDefaultAction(a);
        b->setIconSize(QSize(16, 16));
        pillLayout->addWidget(b);
    }
    bar->addWidget(pill);
    modeChip_ = new QLabel;
    modeChip_->setContentsMargins(4, 0, 0, 0);
    bar->addWidget(modeChip_);
    auto* rightSpacer = new QWidget;
    rightSpacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(rightSpacer);

    bar->addAction(projectSettings_);
}

void EditorWindow::buildStatusBar() {
    statusScene_ = new QLabel;
    statusCamera_ = new QLabel;
    statusFps_ = new QLabel;
    statusGpu_ = new QLabel;
    for (QLabel* l : {statusCamera_, statusFps_, statusGpu_}) {
        l->setStyleSheet(QStringLiteral("background: #1b1e24; border: 1px solid #262a32; border-radius: 4px;"
                                        "padding: 1px 8px; color: #9aa1ad; margin: 2px 3px;"));
        statusBar()->addPermanentWidget(l);
    }
    statusCollab_ = new QLabel;
    statusCollab_->setStyleSheet(QStringLiteral("background: #16301f; border: 1px solid #2b5a3a; border-radius: 4px;"
                                                "padding: 1px 8px; color: #7be0a0; margin: 2px 3px; font-weight: 600;"));
    statusCollab_->hide();
    statusBar()->insertPermanentWidget(0, statusCollab_);
    statusMcp_ = new QLabel;
    statusMcp_->setObjectName(QStringLiteral("statusMcp"));
    statusMcp_->setStyleSheet(QStringLiteral("background: #192438; border: 1px solid #2b446c; border-radius: 4px;"
                                             "padding: 1px 8px; color: #8cb8ff; margin: 2px 3px; font-weight: 600;"));
    statusMcp_->hide();
    statusBar()->insertPermanentWidget(1, statusMcp_);
    statusScene_->setContentsMargins(6, 0, 0, 0);
    statusBar()->addWidget(statusScene_);
    if (render::RenderContext* rc = app_.renderContext()) {
        statusGpu_->setText(QString::fromStdString(rc->caps().name));
    }
    auto* timer = new QTimer(this);
    timer->setInterval(250);
    connect(timer, &QTimer::timeout, this, [this] {
        if (client_->mode2D) {
            statusCamera_->setText(tr("2D Ortho · size %1").arg(static_cast<double>(client_->orthoSize2D), 0, 'f', 1));
        } else {
            statusCamera_->setText(tr("Camera speed %1 m/s").arg(client_->camera().speed(), 0, 'f', 1));
        }
        if (viewport_ && viewport_->frameIntervalMs() > 0.0) {
            const double ms = viewport_->frameIntervalMs();
            if (dynamicResolution_ && !client_->mode2D) {
                if (ms > 18.5) {
                    client_->renderScale = std::max(0.50f, client_->renderScale - 0.04f);
                } else if (ms < 13.5) {
                    client_->renderScale = std::min(1.0f, client_->renderScale + 0.02f);
                }
                statusFps_->setText(tr("%1 fps · %2%").arg(1000.0 / ms, 0, 'f', 0).arg(qRound(client_->renderScale * 100.0f)));
            } else {
                statusFps_->setText(tr("%1 fps").arg(1000.0 / ms, 0, 'f', 0));
            }
        }
    });
    timer->start();
}

void EditorWindow::restoreLayout() {
    QSettings settings;
    restoreGeometry(settings.value(QStringLiteral("editor/geometry")).toByteArray());
    restoreState(settings.value(QStringLiteral("editor/state")).toByteArray());
    QStringList inMainArea = settings.value(QStringLiteral("editor/mainArea")).toStringList();
    if (!settings.contains(QStringLiteral("editor/mainArea")) &&
        settings.value(QStringLiteral("editor/codeInMainArea"), false).toBool()) {
        inMainArea << codeDock_->objectName();  // the setting before every panel could move
    }
    for (const QString& name : inMainArea) {
        if (auto* dock = findChild<QDockWidget*>(name)) setDockInMainArea(dock, true);
    }
    if (centerTabs_->count() > 0) centerTabs_->setCurrentIndex(0);  // start on the scene
#if defined(Q_OS_ANDROID)
    if (!settings.contains(QStringLiteral("editor/state"))) {
        // Keep the 3D viewport full-screen on phones by default; panels remain one tap away in View.
        for (QDockWidget* dock : findChildren<QDockWidget*>()) {
            dock->hide();
        }
    }
#endif
    // Self-heal saved layouts where a side dock (e.g. Inspector) was crushed/clipped off-screen
    // on HiDPI or smaller displays by older panel minimum widths.
    QTimer::singleShot(0, this, [this] {
        const int w = width();
        if (w < 800) return;
        const bool rightCrushed = inspectorDock_ != nullptr && inspectorDock_->isVisible() &&
                                  !inspectorDock_->isFloating() && inspectorDock_->width() < 240;
        const bool leftCrushed = hierarchyDock_ != nullptr && hierarchyDock_->isVisible() &&
                                 !hierarchyDock_->isFloating() && hierarchyDock_->width() < 160;
        if (rightCrushed || leftCrushed) {
            const int leftW = std::clamp(w / 6, 190, 260);
            const int rightW = std::clamp(w / 4, 280, 360);
            if (hierarchyDock_ != nullptr && inspectorDock_ != nullptr) {
                resizeDocks({hierarchyDock_, inspectorDock_}, {leftW, rightW}, Qt::Horizontal);
            } else if (inspectorDock_ != nullptr) {
                resizeDocks({inspectorDock_}, {rightW}, Qt::Horizontal);
            }
        }
    });
    update();
}

bool EditorWindow::event(QEvent* ev) {
    const bool handled = QMainWindow::event(ev);
    if (ev != nullptr) {
        const QEvent::Type t = ev->type();
        if (t == QEvent::LayoutRequest || t == QEvent::Resize || t == QEvent::MouseButtonRelease) {
            // Repaint QMainWindow & dock tab bars after splitter/dock geometry changes so Windows
            // backing-store moves next to the native Vulkan child HWND never leave ghost tab bars.
            QTimer::singleShot(0, this, [this] {
                for (QTabBar* bar : findChildren<QTabBar*>(QString(), Qt::FindDirectChildrenOnly)) {
                    if (bar->count() == 0) {
                        bar->hide();
                    } else if (bar->isVisible()) {
                        bar->update();
                    }
                }
                update();
            });
        }
    }
    return handled;
}

void EditorWindow::saveMainArea() const {
    QStringList names;
    for (int i = 0; i < centerTabs_->count(); ++i) {  // in tab order
        for (auto it = mainAreaPanels_.cbegin(); it != mainAreaPanels_.cend(); ++it) {
            if (it.value() == centerTabs_->widget(i)) names << it.key()->objectName();
        }
    }
    QSettings().setValue(QStringLiteral("editor/mainArea"), names);
}

void EditorWindow::saveLayout() {
    QSettings settings;
    settings.setValue(QStringLiteral("editor/geometry"), saveGeometry());
    settings.setValue(QStringLiteral("editor/state"), saveState());
}

void EditorWindow::resetLayout() {
    for (QDockWidget* dock : mainAreaPanels_.keys()) setDockInMainArea(dock, false);
    restoreState(defaultLayout_);
    for (QDockWidget* dock : findChildren<QDockWidget*>()) {
        dock->setFloating(false);
        dock->show();
    }
}

void EditorWindow::applyLayoutPreset(LayoutPreset preset) {
    resetLayout();
    switch (preset) {
        case LayoutPreset::Default:
            if (inspectorDock_) inspectorDock_->raise();
            if (contentDock_) contentDock_->raise();
            showScene();
            break;
        case LayoutPreset::Scripting:
            if (codeDock_) {
                setDockInMainArea(codeDock_, true);
                revealDock(codeDock_);
            }
            if (consoleDock_) consoleDock_->raise();
            if (hierarchyDock_ && inspectorDock_) resizeDocks({hierarchyDock_, inspectorDock_}, {240, 300}, Qt::Horizontal);
            if (contentDock_) resizeDocks({contentDock_}, {200}, Qt::Vertical);
            break;
        case LayoutPreset::LevelDesign:
            showScene();
            if (landscapeDock_) landscapeDock_->raise();
            if (contentDock_) contentDock_->raise();
            if (hierarchyDock_ && inspectorDock_) resizeDocks({hierarchyDock_, inspectorDock_}, {240, 340}, Qt::Horizontal);
            if (contentDock_) resizeDocks({contentDock_}, {190}, Qt::Vertical);
            break;
        case LayoutPreset::Mobile:
            // Maximize viewport area on phones/tablets: keep Inspector & Hierarchy tabbed on one side, hide bottom docks.
            showScene();
            if (contentDock_) contentDock_->hide();
            if (consoleDock_) consoleDock_->hide();
            if (codeDock_) codeDock_->hide();
            if (inspectorDock_ && hierarchyDock_) {
                tabifyDockWidget(inspectorDock_, hierarchyDock_);
                inspectorDock_->raise();
                resizeDocks({inspectorDock_}, {260}, Qt::Horizontal);
            }
            break;
    }
    saveLayout();
}

// ---- Scenes ---------------------------------------------------------------------------------

void EditorWindow::setEditScene(std::unique_ptr<Scene> scene, const QString& path) {
    stop();
    scene->updateWorldTransforms();
    std::unique_ptr<Scene> old = std::move(editScene_);
    editScene_ = std::move(scene);
    scenePath_ = path;
    ctx_.setScene(editScene_.get(), false);  // panels detach from `old` before it is destroyed
    old.reset();
    ctx_.resetHistory();

    // Start the editor camera where the scene's camera is, which frames the content nicely.
    if (const entt::entity cam = editScene_->primaryCamera(); cam != entt::null) {
        const auto& t = editScene_->registry().get<TransformComponent>(cam);
        const glm::vec3 camWorld(editScene_->worldMatrix(cam)[3]);
        client_->camera().setPosition(camWorld);
        client_->camera().setRotation(t.rotationDeg.y, t.rotationDeg.x);
        if (const auto* cc = editScene_->registry().try_get<CameraComponent>(cam); cc != nullptr && cc->orthographic) {
            client_->camera2DPos = {camWorld.x, camWorld.y};
            client_->orthoSize2D = std::clamp(cc->orthoSize, 0.25f, 200.0f);
        }
    }
    updateTitle();
}

void EditorWindow::setMode2D(bool enabled) {
    ctx_.setMode2D(enabled);
    if (client_ != nullptr) client_->setMode2D(enabled);
    if (mode2D_ != nullptr && mode2D_->isChecked() != enabled) {
        const QSignalBlocker block(mode2D_);
        mode2D_->setChecked(enabled);
    }
    // Disable 3D-only menus/tools in 2D mode and enable 2D tools (Tilemap Palette, 2D Create menu).
    if (importModel_ != nullptr) importModel_->setEnabled(!enabled);
    if (dropToFloor_ != nullptr) dropToFloor_->setEnabled(!enabled);
    if (lightingMenu_ != nullptr) {
        lightingMenu_->setEnabled(!enabled);
        lightingMenu_->menuAction()->setVisible(!enabled);
    }
    if (createMenu_ != nullptr) populateCreateMenu(*createMenu_, ctx_, false);
    if (tilemapDock_ != nullptr) {
        tilemapDock_->toggleViewAction()->setEnabled(enabled);
        tilemapDock_->toggleViewAction()->setVisible(enabled);
        if (enabled) {
            tilemapDock_->show();
        } else {
            tilemapDock_->hide();
        }
    }
    if (!enabled && tilemap_ != nullptr && tilemap_->isPaintActive()) {
        tilemap_->setPaintActive(false);
    }
}

bool EditorWindow::isMode2D() const noexcept {
    return client_ != nullptr && client_->mode2D;
}

bool EditorWindow::openScene(const QString& path, bool prompt) {
    if (inSession()) {
        QMessageBox::information(this, tr("Live Session"), tr("Leave the live session to open another scene."));
        return false;
    }
    if (prompt && !maybeSave()) return false;
    auto scene = SceneSerializer::load(app::toPath(path));
    if (!scene) {
        QMessageBox::critical(this, tr("Cannot open scene"), QString::fromStdString(scene.error().message));
        return false;
    }
    setEditScene(std::move(*scene), path);
    log::info("Editor", "opened scene {}", path.toStdString());
    return true;
}

void EditorWindow::newScene() {
    if (inSession() || !maybeSave()) return;
    setEditScene(createTemplateScene(ProjectTemplate::Empty), QString());
    editScene_->setName("Untitled");
    updateTitle();
}

void EditorWindow::importModelDialog() {
    const QStringList files = QFileDialog::getOpenFileNames(this, tr("Import Model"), QString(),
                                                            tr("Models (*.glb *.gltf *.fbx *.obj)"));
    if (!files.isEmpty()) importModels(files, app::toQString(project_.contentDir() / "Models"));
}

void EditorWindow::importModels(const QStringList& files, const QString& targetDir) {
    // Files land in the folder they were dropped on (when it is inside the project), else in the
    // usual place for their kind. Models and prefabs are also placed in the scene, HDR images
    // become the sky; other files (textures, sounds, scripts) are only copied.
    const std::filesystem::path target = app::toPath(targetDir);
    const bool targetInProject = !targetDir.isEmpty() && !project_.relativePath(target).starts_with("..");
    auto destination = [&](const char* fallback) { return targetInProject ? target : project_.contentDir() / fallback; };
    for (const QString& file : files) {
        const std::filesystem::path source = app::toPath(file);
        auto fail = [&](const std::string& message) {
            QMessageBox::critical(this, tr("Import failed"), QString::fromStdString(message));
        };
        if (isPrefabFile(source)) {
            auto copied = importFile(source, destination("Prefabs"));
            if (!copied) {
                fail(copied.error().message);
                continue;
            }
            addPrefabToScene(*copied);
            continue;
        }
        if (isHdrFile(source)) {
            // An HDR environment becomes the scene's sky (undoable like any environment edit).
            auto copied = importFile(source, destination("Textures"));
            if (!copied) {
                fail(copied.error().message);
                continue;
            }
            const std::string key = project_.relativePath(*copied);
            ctx_.setEnvironment(tr("Set HDR Sky"), [&key](EnvironmentSettings& env) { env.skyTexture = key; });
            log::info("Editor", "sky set to {}", key);
            continue;
        }
        if (isModelFile(source)) {
            auto imported = importModelFile(source, destination("Models"));
            if (!imported) {
                fail(imported.error().message);
                continue;
            }
            log::info("Editor", "imported {} -> {}", file.toStdString(), imported->string());
            addModelToScene(app::toQString(*imported));
            continue;
        }
        // Pluto and visual scripts belong in Scripts/ by default.
        const std::string ext = source.extension().string();
        const bool script = ext == ".pluto" || ext == ".lua" || ext == ".lgraph";
        const bool inScripts = targetInProject && project_.relativePath(target).starts_with("Scripts");
        auto copied = importFile(source, script && !inScripts ? project_.rootDir() / "Scripts" : destination("Textures"));
        if (!copied) {
            fail(copied.error().message);
            continue;
        }
        log::info("Editor", "imported {} -> {}", file.toStdString(), copied->string());
    }
}

void EditorWindow::createSceneFile(const QString& path) {
    auto scene = createTemplateScene(ProjectTemplate::Empty);
    scene->setName(QFileInfo(path).completeBaseName().toStdString());
    if (auto saved = SceneSerializer::save(*scene, app::toPath(path)); !saved) {
        QMessageBox::critical(this, tr("New Scene"), QString::fromStdString(saved.error().message));
        return;
    }
    openScene(path);
}

void EditorWindow::openCode(const QString& path, int line) {
    code_->openFile(path, line);
    revealDock(codeDock_);
}

bool EditorWindow::codeInMainArea() const { return dockInMainArea(codeDock_); }

void EditorWindow::setCodeInMainArea(bool inMainArea) { setDockInMainArea(codeDock_, inMainArea); }

bool EditorWindow::dockInMainArea(const QDockWidget* dock) const {
    return mainAreaPanels_.contains(const_cast<QDockWidget*>(dock));
}

void EditorWindow::setDockInMainArea(QDockWidget* dock, bool inMainArea) {
    if (dock == nullptr || centerTabs_ == nullptr || inMainArea == dockInMainArea(dock)) return;
    if (inMainArea) {
        QWidget* panel = dock->widget();
        dock->setWidget(new QWidget);  // takes the panel out of the dock
        dock->hide();
        mainAreaPanels_.insert(dock, panel);
        const int index = centerTabs_->addTab(panel, app::theme::icon(dock->property("panelIcon").toString()), dock->windowTitle());
        centerTabs_->setCurrentIndex(index);
    } else {
        QWidget* panel = mainAreaPanels_.take(dock);
        if (const int idx = centerTabs_->indexOf(panel); idx >= 0) centerTabs_->removeTab(idx);
        if (QWidget* placeholder = dock->widget()) {
            placeholder->hide();
            placeholder->deleteLater();
        }
        dock->setWidget(panel);
        dock->show();
        dock->raise();
        centerTabs_->setCurrentIndex(0);
    }
    // Hidden while its panel is a tab: showing the dock then would show an empty frame.
    dock->toggleViewAction()->setEnabled(!inMainArea);
    if (dock == codeDock_) code_->setInMainArea(inMainArea);
    if (QAction* action = mainAreaActions_.value(dock)) {
        const QSignalBlocker block(action);
        action->setChecked(inMainArea);
    }
    saveMainArea();
}

void EditorWindow::revealDock(QDockWidget* dock) {
    if (dockInMainArea(dock)) {
        centerTabs_->setCurrentWidget(mainAreaPanels_.value(dock));
        return;
    }
    dock->show();
    dock->raise();
}

void EditorWindow::showScene() { centerTabs_->setCurrentIndex(0); }

glm::vec3 EditorWindow::placementSpot() const {
    // Where the camera looks: on the ground plane if the view ray hits it nearby.
    const FlyCameraController& cam = client_->camera();
    glm::vec3 spot = cam.position() + cam.forward() * 5.0f;
    if (cam.forward().y < -0.05f) {
        const float t = -cam.position().y / cam.forward().y;
        if (t > 0.0f && t < 60.0f) spot = cam.position() + cam.forward() * t;
    }
    return spot;
}

entt::entity EditorWindow::addModelToScene(const QString& absolutePath, std::optional<glm::vec3> where) {
    const std::filesystem::path path = app::toPath(absolutePath);
    if (isPrefabFile(path)) return addPrefabToScene(path, where);
    const std::string relative = project_.relativePath(path);
    if (relative.empty() || relative.starts_with("..")) {
        QMessageBox::warning(this, tr("Add model"), tr("Only models inside the project can be placed. Use Import Model."));
        return entt::null;
    }
    auto model = assets_.model(std::filesystem::absolute(path));
    if (!model) {
        QMessageBox::critical(this, tr("Cannot load model"), QString::fromStdString(model.error().message));
        return entt::null;
    }
    const glm::vec3 spot = where.value_or(placementSpot());
    entt::entity root = entt::null;
    const std::string name = path.stem().string();
    ctx_.edit(tr("Add %1").arg(QString::fromStdString(name)), [&](Scene& scene) {
        root = instantiateModel(scene, **model, relative, name);
        scene.registry().get<TransformComponent>(root).position = spot;
    });
    if (root != entt::null) {
        ctx_.select(editScene_->uuidOf(root));
        const glm::vec3 size = ((*model)->boundsMax - (*model)->boundsMin) * (*model)->unitScale;
        const float largest = std::max({size.x, size.y, size.z});
        if (largest > 300.0f) {
            // Probably centimetres or inches written as metres: say so instead of guessing.
            statusBar()->showMessage(tr("%1 is %2 m across - its file may use centimetres (Scale 0.01) or inches "
                                        "(0.0254). Set the Scale of its root in the Inspector.")
                                         .arg(QString::fromStdString(name))
                                         .arg(static_cast<double>(largest), 0, 'f', 0),
                                     12000);
        } else {
            statusBar()->showMessage(tr("Added %1 (%2 meshes, %3 m tall)")
                                         .arg(QString::fromStdString(name))
                                         .arg((*model)->meshes.size())
                                         .arg(static_cast<double>(size.y), 0, 'f', 1),
                                     4000);
        }
    }
    return root;
}

std::optional<std::string> EditorWindow::pickMeshAsset(QWidget* parent) {
    QString file = QFileDialog::getOpenFileName(parent, tr("Choose Mesh"), app::toQString(project_.contentDir()),
                                                tr("Models (*.glb *.gltf *.fbx *.obj)"));
    if (file.isEmpty()) return std::nullopt;
    std::filesystem::path path = std::filesystem::absolute(app::toPath(file));
    std::string relative = project_.relativePath(path);
    if (relative.starts_with("..")) {
        // Outside the project: bring it in first so the reference stays portable.
        auto imported = importModelFile(path, project_.contentDir() / "Models");
        if (!imported) {
            QMessageBox::critical(parent, tr("Import failed"), QString::fromStdString(imported.error().message));
            return std::nullopt;
        }
        path = *imported;
        relative = project_.relativePath(path);
    }
    auto model = assets_.model(path);
    if (!model || (*model)->meshes.empty()) {
        QMessageBox::critical(parent, tr("Cannot use model"),
                              model ? tr("The file contains no meshes.") : QString::fromStdString(model.error().message));
        return std::nullopt;
    }
    int index = 0;
    if ((*model)->meshes.size() > 1) {
        QStringList names;
        for (const ImportedMesh& m : (*model)->meshes) names << QString::fromStdString(m.name);
        bool ok = false;
        const QString chosen = QInputDialog::getItem(parent, tr("Choose Mesh"), tr("Mesh"), names, 0, false, &ok);
        if (!ok) return std::nullopt;
        index = static_cast<int>(names.indexOf(chosen));
    }
    return AssetLibrary::meshKey(relative, index);
}

std::optional<std::string> EditorWindow::pickMaterialAsset(QWidget* parent) {
    const QString file = QFileDialog::getOpenFileName(parent, tr("Choose Material"), app::toQString(project_.contentDir()),
                                                      tr("Materials (*.lmat *.lmgraph)"));
    if (file.isEmpty()) return std::nullopt;
    std::filesystem::path path = std::filesystem::absolute(app::toPath(file));
    if (project_.relativePath(path).starts_with("..")) {
        auto imported = importFile(path, project_.contentDir() / "Materials");
        if (!imported) {
            QMessageBox::critical(parent, tr("Import failed"), QString::fromStdString(imported.error().message));
            return std::nullopt;
        }
        path = *imported;
    }
    if (auto material = loadMaterial(path); !material) {
        QMessageBox::critical(parent, tr("Cannot use material"), QString::fromStdString(material.error().message));
        return std::nullopt;
    }
    return project_.relativePath(path);
}

std::optional<std::string> EditorWindow::pickContentFile(QWidget* parent, const QString& title, const QString& filter) {
    const QString file = QFileDialog::getOpenFileName(parent, title, app::toQString(project_.contentDir()), filter);
    if (file.isEmpty()) return std::nullopt;
    const std::string relative = project_.relativePath(std::filesystem::absolute(app::toPath(file)));
    if (relative.starts_with("..")) {
        QMessageBox::warning(parent, title, tr("Choose a file inside the project."));
        return std::nullopt;
    }
    return relative;
}

QImage EditorWindow::renderPreview(const QString& path, int size) {
    render::Renderer* renderer = app_.renderer();
    if (renderer == nullptr) return {};
    const std::filesystem::path file = std::filesystem::absolute(app::toPath(path));
    const std::string relative = project_.relativePath(file);
    Scene scene("Preview");
    // Lit from the upper left like a product shot, on the default sky.
    const entt::entity sun = scene.createEntity("Sun");
    scene.registry().emplace<LightComponent>(sun).intensity = 3.0f;
    scene.registry().get<TransformComponent>(sun).rotationDeg = {-40.0f, -35.0f, 0.0f};
    scene.environment().fogDensity = 0.0f;
    if (isMaterialFile(file)) {
        auto& mesh = scene.registry().emplace<MeshRendererComponent>(scene.createEntity("Ball"));
        mesh.mesh = MeshPrimitive::Sphere;
        mesh.material = relative;
    } else if (isPrefabFile(file)) {
        auto prefab = loadPrefab(file);
        if (!prefab || !instantiatePrefab(scene, *prefab)) return {};
    } else {
        auto model = assets_.model(file);
        if (!model || (*model)->meshes.empty()) return {};
        instantiateModel(scene, **model, relative, file.stem().string());
    }
    scene.updateWorldTransforms();
    // Frame everything that renders.
    glm::vec3 lo(std::numeric_limits<float>::max()), hi(std::numeric_limits<float>::lowest());
    for (auto [e, mesh] : scene.registry().view<MeshRendererComponent>().each()) {
        const auto bounds = localBounds(scene, e, &assets_);
        if (!bounds) continue;
        const glm::mat4 world = scene.worldMatrix(e);
        for (int c = 0; c < 8; ++c) {
            const glm::vec3 corner((c & 1) ? bounds->max.x : bounds->min.x, (c & 2) ? bounds->max.y : bounds->min.y,
                                   (c & 4) ? bounds->max.z : bounds->min.z);
            const glm::vec3 p(world * glm::vec4(corner, 1.0f));
            lo = glm::min(lo, p);
            hi = glm::max(hi, p);
        }
    }
    if (lo.x > hi.x) return {};
    const glm::vec3 center = (lo + hi) * 0.5f;
    const float radius = std::max(glm::length(hi - lo) * 0.5f, 0.01f);
    FlyCameraController camera;
    const float fov = glm::radians(35.0f);
    camera.setPosition(center + glm::normalize(glm::vec3(1.0f, 0.75f, 1.3f)) * (radius / std::sin(fov * 0.5f)) * 1.05f);
    camera.lookAt(center);
    CameraView view = camera.view(1.0f);
    view.fovYRadians = fov;
    view.projection = perspectiveReverseZ(fov, 1.0f, std::max(0.01f, radius * 0.01f));
    view.nearPlane = std::max(0.01f, radius * 0.01f);
    render::RenderSettings settings;
    settings.assets = &assets_;
    settings.blockOnAssets = true;
    settings.shadows = false;
    settings.screenSpaceReflections = false;
    settings.ambientOcclusion = false;
    settings.temporalAntiAliasing = false;
    settings.bloom = false;
    const auto pixels = static_cast<std::uint32_t>(std::clamp(size, 16, 1024));
    auto image = renderer->capture(scene, view, {pixels, pixels}, settings);
    if (!image) return {};
    return QImage(image->rgba.data(), static_cast<int>(image->width), static_cast<int>(image->height),
                  QImage::Format_RGBA8888)
        .copy();
}

void EditorWindow::watchContent() {
    // Asset files changed by other programs (Blender, an image editor, git) reload by
    // themselves: every folder of the project is watched (Saved/ and dot folders aside).
    contentWatcher_ = new QFileSystemWatcher(this);
    const QString root = app::toQString(project_.rootDir());
    QStringList dirs{root};
    QDirIterator it(root, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext() && dirs.size() < 2000) {
        const QString dir = it.next();
        const QString relative = QDir(root).relativeFilePath(dir);
        if (relative.startsWith(QLatin1String("Saved")) || relative.startsWith(QLatin1Char('.')) ||
            relative.contains(QLatin1String("/."))) {
            continue;
        }
        dirs << dir;
    }
    contentWatcher_->addPaths(dirs);
    // Reading every file's time is disk work: on the thread pool, merged back here.
    QPointer<EditorWindow> self(this);
    QThreadPool::globalInstance()->start([self, dirs] {
        auto stamps = std::make_shared<QHash<QString, qint64>>();
        for (const QString& dir : dirs) {
            for (const QFileInfo& f : QDir(dir).entryInfoList(QDir::Files)) {
                stamps->insert(f.absoluteFilePath(), f.lastModified().toMSecsSinceEpoch());
            }
        }
        if (self.isNull()) return;
        QMetaObject::invokeMethod(self.data(), [self, stamps] {
            if (!self) return;
            for (auto s = stamps->cbegin(); s != stamps->cend(); ++s) {
                if (!self->fileStamps_.contains(s.key())) self->fileStamps_.insert(s.key(), s.value());
            }
        }, Qt::QueuedConnection);
    });
    connect(contentWatcher_, &QFileSystemWatcher::directoryChanged, this, [this](const QString& dir) {
        // Writers often replace a file in several steps: look once things settle.
        QTimer::singleShot(150, this, [this, dir] { reloadChangedIn(dir); });
    });
}

int EditorWindow::reloadChangedIn(const QString& dir) {
    int reloaded = 0;
    QDir folder(dir);
    for (const QFileInfo& sub : folder.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        if (!contentWatcher_->directories().contains(sub.absoluteFilePath()) && !sub.fileName().startsWith(QLatin1Char('.'))) {
            contentWatcher_->addPath(sub.absoluteFilePath());  // a new folder
        }
    }
    for (const QFileInfo& f : folder.entryInfoList(QDir::Files)) {
        const QString path = f.absoluteFilePath();
        const qint64 stamp = f.lastModified().toMSecsSinceEpoch();
        const auto known = fileStamps_.constFind(path);
        const bool changed = known != fileStamps_.constEnd() && *known != stamp;
        fileStamps_.insert(path, stamp);
        if (!changed) continue;
        const std::filesystem::path file = app::toPath(path);
        const QString suffix = f.suffix().toLower();
        // Skip locking the render thread for non-GPU text/scene/script files.
        const bool gpuAsset = suffix != QLatin1String("lscene") && suffix != QLatin1String("Pluto") &&
                              suffix != QLatin1String("pluto") &&
                              suffix != QLatin1String("lua") && suffix != QLatin1String("json") &&
                              suffix != QLatin1String("lumora") && suffix != QLatin1String("lgraph") &&
                              suffix != QLatin1String("lui") && suffix != QLatin1String("ltimeline") &&
                              suffix != QLatin1String("md") && suffix != QLatin1String("txt");
        if (gpuAsset) {
            render::Renderer* frames = app_.renderer();
            std::unique_lock<std::recursive_mutex> held;
            if (frames != nullptr) held = frames->lock();
            if (assets_.invalidateFile(file) > 0) {
                if (frames != nullptr) frames->invalidateAssetFile(file);
                log::info("Editor", "reloaded {}", project_.relativePath(file));
                ++reloaded;
            }
        } else if (suffix == QLatin1String("pluto") || suffix == QLatin1String("lua") ||
                   suffix == QLatin1String("lgraph")) {
            if (code_) code_->reloadFileIfClean(path);
            if (inspector_) inspector_->refreshScript(path);
            if (simulation_ && simulation_->reloadScript(file)) {
                statusBar()->showMessage(tr("Hot-reloaded %1 in Play mode").arg(f.fileName()), 3000);
            }
            ++reloaded;
        }
        thumbnails_->invalidate(path);
    }
    return reloaded;
}

QuickOpenDialog* EditorWindow::showQuickOpen() {
    std::vector<QuickOpenDialog::Item> items;
    // Entities of the open scene first: they are what one looks for most while editing.
    if (Scene* scene = ctx_.scene()) {
        scene->forEachDepthFirst([&](entt::entity e, int) {
            const Uuid id = scene->uuidOf(e);
            items.push_back({QString::fromStdString(scene->nameOf(e)), tr("Entity"), entityIcon(*scene, e), [this, id] {
                                 ctx_.select(id);
                                 if (Scene* s = ctx_.scene()) client_->frameEntity(s->findByUuid(id));
                             }});
        });
    }
    const QDir root(app::toQString(project_.rootDir()));
    QDirIterator it(root.path(), QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext() && items.size() < 20000) {
        const QString path = it.next();
        const QString relative = root.relativeFilePath(path);
        if (relative.startsWith(QLatin1String("Saved/")) || relative.startsWith(QLatin1Char('.')) ||
            relative.contains(QLatin1String("/."))) {
            continue;
        }
        const QString suffix = QFileInfo(path).suffix().toLower();
        QString kind = suffix.toUpper();
        std::function<void()> open = [this, path] {
            content_->navigate(QFileInfo(path).absolutePath());
            inspector_->showAsset(path);
        };
        if (suffix == QLatin1String("lscene")) {
            kind = tr("Scene");
            open = [this, path] { openScene(path); };
        } else if (suffix == QLatin1String("lgraph")) {
            kind = tr("Visual Script");
            open = [this, path] {
                if (graph_->open(path)) revealDock(graphDock_);
            };
        } else if (suffix == QLatin1String("lui")) {
            kind = tr("UI Document");
            open = [this, path] {
                if (uiEditor_->open(path)) revealDock(uiEditorDock_);
            };
        } else if (suffix == QLatin1String("lua") || suffix == QLatin1String("json") || suffix == QLatin1String("md") ||
                   suffix == QLatin1String("txt") || suffix == QLatin1String("lanim")) {
            open = [this, path] { openCode(path); };
        }
        items.push_back({relative, kind, QIcon(), std::move(open)});
    }
    auto* dialog = new QuickOpenDialog(std::move(items), this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->move(mapToGlobal(QPoint((width() - dialog->minimumWidth()) / 2, 80)));
    dialog->show();
    return dialog;
}

void EditorWindow::openInputSettings() {
    // The project's Config/Input.json, started from the built-in actions and axes.
    const auto file = project_.rootDir() / "Config" / "Input.json";
    std::error_code ec;
    if (!std::filesystem::exists(file, ec)) {
        std::filesystem::create_directories(file.parent_path(), ec);
        if (auto written = fs::writeTextFileAtomic(file, InputActions::defaults().toJson().dump(2) + "\n"); !written) {
            QMessageBox::critical(this, tr("Input Settings"), QString::fromStdString(written.error().message));
            return;
        }
    }
    openCode(app::toQString(file));
}

bool EditorWindow::assignMaterial(Uuid id, const QString& materialPath) {
    Scene* scene = ctx_.scene();
    const entt::entity target = scene != nullptr ? scene->findByUuid(id) : entt::entity{entt::null};
    if (target == entt::null) return false;
    const std::string key = project_.relativePath(std::filesystem::absolute(app::toPath(materialPath)));
    if (key.empty() || key.starts_with("..")) return false;
    // The entity and everything under it that renders a mesh (an imported model's parts).
    std::vector<Uuid> meshes;
    std::vector<entt::entity> stack{target};
    while (!stack.empty()) {
        const entt::entity e = stack.back();
        stack.pop_back();
        if (scene->registry().all_of<MeshRendererComponent>(e)) meshes.push_back(scene->uuidOf(e));
        for (entt::entity child : scene->childrenOf(e)) stack.push_back(child);
    }
    if (meshes.empty()) {
        statusBar()->showMessage(tr("%1 has no Mesh Renderer to give a material").arg(QString::fromStdString(scene->nameOf(target))), 4000);
        return false;
    }
    ctx_.edit(tr("Assign Material"), [&](Scene& s) {
        for (Uuid m : meshes) {
            const entt::entity e = s.findByUuid(m);
            if (e != entt::null) s.registry().get<MeshRendererComponent>(e).material = key;
        }
    });
    statusBar()->showMessage(tr("%1 now uses %2").arg(QString::fromStdString(scene->nameOf(target)), QFileInfo(materialPath).fileName()), 4000);
    return true;
}

bool EditorWindow::attachScript(Uuid id, const QString& scriptPath) {
    Scene* scene = ctx_.scene();
    const entt::entity target = scene != nullptr ? scene->findByUuid(id) : entt::entity{entt::null};
    if (target == entt::null) return false;
    if (!isScriptFile(scriptPath)) {
        statusBar()->showMessage(tr("%1 is not a Pluto (.pluto/.lua) or Visual Script (.lgraph) file").arg(QFileInfo(scriptPath).fileName()), 6000);
        return false;
    }
    const std::filesystem::path absolute = std::filesystem::absolute(app::toPath(scriptPath));
    std::string relative = project_.relativePath(absolute);
    std::ranges::replace(relative, '\\', '/');
    if (relative.starts_with("..")) {
        statusBar()->showMessage(tr("%1 is not inside the project").arg(QFileInfo(scriptPath).fileName()), 6000);
        return false;
    }
    const auto* existing = scene->registry().try_get<ScriptComponent>(target);
    if (existing != nullptr && existing->behaviour == relative) return true;
    ctx_.edit(tr("Attach Script"), [&](Scene& s) {
        const entt::entity e = s.findByUuid(id);
        if (e == entt::null) return;
        auto& script = s.registry().get_or_emplace<ScriptComponent>(e);
        if (script.behaviour != relative) script.parameters.clear();
        script.behaviour = relative;
    });
    statusBar()->showMessage(tr("%1 now runs %2").arg(QString::fromStdString(scene->nameOf(target)), QString::fromStdString(relative)), 4000);
    return true;
}

void EditorWindow::dropOnViewport(const QStringList& files, glm::vec2 ndc) {
    Scene* scene = ctx_.scene();
    if (scene == nullptr) return;
    const Ray ray = client_->rayAt(ndc);
    QStringList imports;
    for (const QString& file : files) {
        const std::filesystem::path path = std::filesystem::absolute(app::toPath(file));
        const bool inProject = !project_.relativePath(path).starts_with("..");
        if (isMaterialFile(path)) {
            const entt::entity hit = pickEntity(*scene, ray, &assets_);
            if (hit == entt::null) {
                statusBar()->showMessage(tr("Drop the material onto an object"), 4000);
            } else if (inProject) {
                assignMaterial(scene->uuidOf(hit), file);
            }
        } else if (isScriptFile(file)) {
            const entt::entity hit = pickEntity(*scene, ray, &assets_);
            if (hit == entt::null) {
                statusBar()->showMessage(tr("Drop the script onto an object"), 4000);
            } else {
                attachScript(scene->uuidOf(hit), file);
            }
        } else if (file.endsWith(QLatin1String(".lui"), Qt::CaseInsensitive) && !ctx_.isPlaying()) {
            if (!inProject) {
                statusBar()->showMessage(tr("Save the .lui UI document inside the project folder first"), 4000);
                continue;
            }
            std::string relKey = project_.relativePath(path);
            std::ranges::replace(relKey, '\\', '/');
            const std::string name = path.stem().string();
            Uuid createdId;
            ctx_.edit(tr("Add UI Screen %1").arg(QString::fromStdString(name)), [&](Scene& s) {
                const entt::entity e = s.createEntity(name.empty() ? "UI Screen" : name);
                auto& ui = s.registry().emplace<UiScreenComponent>(e);
                ui.document = relKey;
                ui.showOnStart = true;
                createdId = s.uuidOf(e);
            });
            if (createdId.isValid()) ctx_.select(createdId);
            statusBar()->showMessage(tr("Placed UI Screen %1 — visible automatically in Play mode").arg(QString::fromStdString(name)), 4000);
        } else if (client_->mode2D && isSpriteImageFile(file) && !ctx_.isPlaying()) {
            // Drop an image texture directly onto the 2D viewport -> create an entity with SpriteRendererComponent.
            std::filesystem::path spritePath = path;
            if (!inProject) {
                auto copied = importFile(path, project_.contentDir() / "Sprites");
                if (!copied) {
                    statusBar()->showMessage(tr("Import failed: %1").arg(QString::fromStdString(copied.error().message)), 5000);
                    continue;
                }
                spritePath = *copied;
            }
            std::string relKey = project_.relativePath(spritePath);
            std::ranges::replace(relKey, '\\', '/');
            glm::vec3 spot(client_->camera2DPos.x, client_->camera2DPos.y, 0.0f);
            if (std::abs(ray.direction.z) > 1e-6f) {
                const float t = -ray.origin.z / ray.direction.z;
                const glm::vec3 hitPos = ray.origin + ray.direction * t;
                spot = {hitPos.x, hitPos.y, 0.0f};
            }
            const std::string name = spritePath.stem().string();
            Uuid createdId;
            ctx_.edit(tr("Add Sprite %1").arg(QString::fromStdString(name)), [&](Scene& s) {
                const entt::entity e = s.createEntity(name.empty() ? "Sprite" : name);
                s.registry().get<TransformComponent>(e).position = spot;
                auto& sr = s.registry().emplace<SpriteRendererComponent>(e);
                sr.texture = relKey;
                createdId = s.uuidOf(e);
            });
            if (createdId.isValid()) ctx_.select(createdId);
            statusBar()->showMessage(tr("Added 2D sprite %1").arg(QString::fromStdString(name)), 3500);
        } else if (inProject && (isModelFile(path) || isPrefabFile(path)) && !ctx_.isPlaying()) {
            // On the ground under the cursor, or a few metres along the ray.
            glm::vec3 spot = ray.origin + ray.direction * 6.0f;
            if (ray.direction.y < -0.02f) {
                const float t = -ray.origin.y / ray.direction.y;
                if (t > 0.0f && t < 200.0f) spot = ray.origin + ray.direction * t;
            }
            addModelToScene(file, spot);
        } else {
            imports << file;
        }
    }
    if (!imports.isEmpty()) importModels(imports, {});
}

std::optional<std::string> EditorWindow::pickAudioAsset(QWidget* parent) {
    const QString file = QFileDialog::getOpenFileName(parent, tr("Choose Sound"), app::toQString(project_.contentDir()),
                                                      tr("Sounds (*.wav *.flac *.mp3)"));
    if (file.isEmpty()) return std::nullopt;
    std::filesystem::path path = std::filesystem::absolute(app::toPath(file));
    if (project_.relativePath(path).starts_with("..")) {
        auto imported = importFile(path, project_.contentDir() / "Audio");
        if (!imported) {
            QMessageBox::critical(parent, tr("Import failed"), QString::fromStdString(imported.error().message));
            return std::nullopt;
        }
        path = *imported;
    }
    return project_.relativePath(path);
}

std::optional<std::string> EditorWindow::pickHdrAsset(QWidget* parent) {
    const QString file = QFileDialog::getOpenFileName(parent, tr("Choose HDR Environment"),
                                                      app::toQString(project_.contentDir()),
                                                      tr("HDR image, equirectangular (*.hdr *.exr)"));
    if (file.isEmpty()) return std::nullopt;
    std::filesystem::path path = std::filesystem::absolute(app::toPath(file));
    if (project_.relativePath(path).starts_with("..")) {
        auto imported = importFile(path, project_.contentDir() / "Textures");
        if (!imported) {
            QMessageBox::critical(parent, tr("Import failed"), QString::fromStdString(imported.error().message));
            return std::nullopt;
        }
        path = *imported;
    }
    if (auto hdr = loadHdrFile(path); !hdr) {
        QMessageBox::critical(parent, tr("Cannot use image"), QString::fromStdString(hdr.error().message));
        return std::nullopt;
    }
    return project_.relativePath(path);
}

std::optional<std::string> EditorWindow::pickTextureAsset(QWidget* parent) {
    const QString file = QFileDialog::getOpenFileName(
        parent, tr("Choose Texture"), app::toQString(project_.contentDir()),
        tr("Images (*.png *.jpg *.jpeg *.tga *.bmp *.webp *.ktx2);;Images inside a model (*.glb *.gltf *.fbx *.obj)"));
    if (file.isEmpty()) return std::nullopt;
    std::filesystem::path path = std::filesystem::absolute(app::toPath(file));
    const bool model = isModelFile(path);
    if (project_.relativePath(path).starts_with("..")) {
        auto imported = model ? importModelFile(path, project_.contentDir() / "Models")
                              : importFile(path, project_.contentDir() / "Textures");
        if (!imported) {
            QMessageBox::critical(parent, tr("Import failed"), QString::fromStdString(imported.error().message));
            return std::nullopt;
        }
        path = *imported;
    }
    const std::string relative = project_.relativePath(path);
    if (!model) {
        auto image = assets_.texture(relative);
        if (!image) {
            QMessageBox::critical(parent, tr("Cannot use image"), QString::fromStdString(image.error().message));
            return std::nullopt;
        }
        return relative;
    }
    auto loaded = assets_.model(path);
    if (!loaded || (*loaded)->images.empty()) {
        QMessageBox::critical(parent, tr("Cannot use model"),
                              loaded ? tr("The model contains no images.") : QString::fromStdString(loaded.error().message));
        return std::nullopt;
    }
    QStringList names;
    for (const ImportedImage& image : (*loaded)->images) names << QString::fromStdString(image.name);
    bool ok = false;
    const QString chosen = QInputDialog::getItem(parent, tr("Choose Texture"), tr("Image"), names, 0, false, &ok);
    if (!ok) return std::nullopt;
    return AssetLibrary::textureKey(relative, static_cast<int>(names.indexOf(chosen)));
}

void EditorWindow::openSceneDialog() {
    const QString path = QFileDialog::getOpenFileName(this, tr("Open Scene"), app::toQString(project_.scenesDir()),
                                                      tr("Lumora scene (*.lscene)"));
    if (!path.isEmpty()) openScene(path);
}

bool EditorWindow::saveScene() {
    timeline_->setPreview(false);  // save the scene as it is, not posed by a timeline preview
    if (timeline_->isDirty()) timeline_->save();
    if (scenePath_.isEmpty()) return saveSceneAs();
    if (auto saved = SceneSerializer::save(*editScene_, app::toPath(scenePath_)); !saved) {
        QMessageBox::critical(this, tr("Save failed"), QString::fromStdString(saved.error().message));
        return false;
    }
    if (auto saved = project_.save(); !saved) {
        log::warn("Editor", "project descriptor not saved: {}", saved.error().message);
    }
    saveThumbnail();
    ctx_.markSaved();
    statusBar()->showMessage(tr("Saved %1").arg(QFileInfo(scenePath_).fileName()), 4000);
    log::info("Editor", "saved scene {}", scenePath_.toStdString());
    return true;
}

bool EditorWindow::saveSceneAs() {
    QString path = QFileDialog::getSaveFileName(this, tr("Save Scene As"), app::toQString(project_.scenesDir()),
                                                tr("Lumora scene (*.lscene)"));
    if (path.isEmpty()) return false;
    if (!path.endsWith(QLatin1String(".lscene"))) path += QStringLiteral(".lscene");
    scenePath_ = path;
    editScene_->setName(QFileInfo(path).completeBaseName().toStdString());
    return saveScene();
}

bool EditorWindow::maybeSave() {
    if (timeline_ != nullptr && timeline_->isDirty()) {
        const auto answer = QMessageBox::warning(
            this, tr("Unsaved timeline"), tr("Save changes to '%1'?").arg(QFileInfo(timeline_->file()).fileName()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (answer == QMessageBox::Cancel) return false;
        if (answer == QMessageBox::Save && !timeline_->save()) return false;
    }
    if (graph_ != nullptr && graph_->isDirty()) {
        const auto answer = QMessageBox::warning(
            this, tr("Unsaved visual script"), tr("Save changes to '%1'?").arg(QFileInfo(graph_->file()).fileName()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (answer == QMessageBox::Cancel) return false;
        if (answer == QMessageBox::Save && !graph_->save()) return false;
    }
    if (uiEditor_ != nullptr && uiEditor_->isDirty()) {
        const auto answer = QMessageBox::warning(
            this, tr("Unsaved UI document"), tr("Save changes to '%1'?").arg(QFileInfo(uiEditor_->file()).fileName()),
            QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
        if (answer == QMessageBox::Cancel) return false;
        if (answer == QMessageBox::Save && !uiEditor_->save()) return false;
    }
    if (!ctx_.isDirty()) return true;
    const auto answer = QMessageBox::warning(
        this, tr("Unsaved changes"), tr("Save changes to '%1'?").arg(QString::fromStdString(editScene_->name())),
        QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel) return false;
    if (answer == QMessageBox::Save) return saveScene();
    return true;
}

void EditorWindow::saveThumbnail() {
    render::Renderer* renderer = app_.renderer();
    if (renderer == nullptr || !editScene_) return;
    editScene_->updateWorldTransforms();
    const CameraView view = client_->viewportCamera(16.0f / 9.0f);
    const QString path = app::toQString(project_.thumbnailPath());
    render::RenderSettings settings;
    settings.assets = &assets_;
    settings.blockOnAssets = true;  // thumbnails must show every model
    settings.temporalAntiAliasing = false;

    if (render::RenderThread* thread = app_.renderThread()) {
        // Offload thumbnail capture and PNG encoding to the render thread so Ctrl+S never stalls the UI.
        auto snap = std::make_shared<render::RenderSnapshot>();
        snap->capture(*editScene_, view, settings);
        thread->post(this, [renderer, snap = std::move(snap), path] {
            try {
                auto image = renderer->capture(snap->scene, snap->camera, {640, 360}, snap->settings);
                if (!image) {
                    log::warn("Editor", "thumbnail capture failed: {}", image.error().message);
                    return;
                }
                const QImage qimg(image->rgba.data(), static_cast<int>(image->width), static_cast<int>(image->height),
                                  QImage::Format_RGBA8888);
                QDir().mkpath(QFileInfo(path).absolutePath());
                if (!qimg.save(path, "PNG")) log::warn("Editor", "could not write {}", path.toStdString());
            } catch (const std::exception& e) {
                log::error("Editor", "thumbnail capture failed: {}", e.what());
            }
        });
        return;
    }

    try {
        auto image = renderer->capture(*editScene_, view, {640, 360}, settings);
        if (!image) {
            log::warn("Editor", "thumbnail capture failed: {}", image.error().message);
            return;
        }
        const QImage qimg(image->rgba.data(), static_cast<int>(image->width), static_cast<int>(image->height),
                          QImage::Format_RGBA8888);
        QDir().mkpath(QFileInfo(path).absolutePath());
        if (!qimg.save(path, "PNG")) log::warn("Editor", "could not write {}", path.toStdString());
    } catch (const std::exception& e) {
        log::error("Editor", "thumbnail capture failed: {}", e.what());
    }
}

void EditorWindow::updateTitle() {
    const QString sceneName = editScene_ ? QString::fromStdString(editScene_->name()) : tr("No scene");
    setWindowTitle(QStringLiteral("%1%2 — %3 — Lumora Editor")
                       .arg(sceneName, ctx_.isDirty() ? QStringLiteral("*") : QString(),
                            QString::fromStdString(project_.name())));
    if (toolbarScene_ != nullptr) {
        toolbarScene_->setText(sceneName + (ctx_.isDirty() ? QStringLiteral("  •") : QString()));
    }
    statusScene_->setText(scenePath_.isEmpty() ? tr("Unsaved scene")
                                               : app::toQString(project_.relativePath(app::toPath(scenePath_))));
}

// ---- Play mode ------------------------------------------------------------------------------

void EditorWindow::play() {
    if (debugPaused_ && debugLoop_ != nullptr) {
        // Pressing Play / F5 while paused at a breakpoint continues execution.
        debugLoop_->exit(0);
        return;
    }
    timeline_->setPreview(false);  // play from the scene as edited
    showScene();  // playing happens in the viewport
    if (simulation_) {
        paused_ = false;
        updatePlayState();
        return;
    }
    auto copy = SceneSerializer::clone(*editScene_);
    if (!copy) {
        QMessageBox::critical(this, tr("Cannot start play mode"), QString::fromStdString(copy.error().message));
        return;
    }
    // Visual scripts report what runs, for the Visual Script panel's live view (only when graphs are used).
    if (landscape_ != nullptr) landscape_->endStroke();
    visual::trace::clear();
    bool hasVisualScripts = graph_ != nullptr && !graph_->file().isEmpty();
    if (!hasVisualScripts && editScene_) {
        for (auto [e, sc] : editScene_->registry().view<ScriptComponent>().each()) {
            if (sc.behaviour.ends_with(".lgraph")) {
                hasVisualScripts = true;
                break;
            }
        }
    }
    visual::trace::setEnabled(hasVisualScripts);
    debugStopRequested_ = false;
    pluto_debug::reset();
    visual::debug::reset();
    pluto_debug::setHandler([this](const pluto_debug::PauseState& state) -> pluto_debug::Action {
        if (debugStopRequested_) return pluto_debug::Action::Stop;
        debugPaused_ = true;
        code_->setDebugPaused(state);
        revealDock(codeDock_);
        updatePlayState();
        statusBar()->showMessage(tr("Debugger paused at %1:%2").arg(QFileInfo(QString::fromStdString(state.file)).fileName()).arg(state.line));
        QEventLoop loop;
        debugLoop_ = &loop;
        auto chosen = pluto_debug::Action::Continue;
        auto conn = connect(code_, &CodeEditorPanel::debugActionRequested, &loop, [&](pluto_debug::Action a) {
            chosen = a;
            loop.exit(1);
        });
        const int rc = loop.exec();
        disconnect(conn);
        debugLoop_ = nullptr;
        debugPaused_ = false;
        code_->clearDebugPaused();
        updatePlayState();
        if (debugStopRequested_) return pluto_debug::Action::Stop;
        return rc == 1 ? chosen : pluto_debug::Action::Continue;
    });
    visual::debug::setHandler([this](const visual::debug::PauseState& state) -> visual::debug::Action {
        if (debugStopRequested_) return visual::debug::Action::Stop;
        debugPaused_ = true;
        const QString file = QString::fromStdString(state.graphKey);
        if (QFileInfo::exists(file) && QFileInfo(graph_->file()).absoluteFilePath() != QFileInfo(file).absoluteFilePath()) {
            graph_->open(file);
        }
        graph_->setDebugPaused(state);
        revealDock(graphDock_);
        updatePlayState();
        statusBar()->showMessage(tr("Visual Script paused at %1").arg(QString::fromStdString(state.nodeTitle)));
        QEventLoop loop;
        debugLoop_ = &loop;
        auto chosen = visual::debug::Action::Continue;
        auto conn = connect(graph_, &GraphEditorPanel::debugActionRequested, &loop, [&](visual::debug::Action a) {
            chosen = a;
            loop.exit(1);
        });
        const int rc = loop.exec();
        disconnect(conn);
        debugLoop_ = nullptr;
        debugPaused_ = false;
        graph_->clearDebugPaused();
        updatePlayState();
        if (debugStopRequested_) return visual::debug::Action::Stop;
        return rc == 1 ? chosen : visual::debug::Action::Continue;
    });
    playScene_ = std::move(*copy);
    simulation_ = std::make_unique<Simulation>(*playScene_);
    simulation_->setProjectRoot(project_.rootDir());
    simulation_->setSaveFile(project_.rootDir() / "Saved" / "GameSave.json");  // kept between plays
    if (AudioWorld::sceneHasAudio(*playScene_)) {
        auto audio = AudioWorld::create(*playScene_, {project_.rootDir(), true});
        if (audio) {
            simulation_->setAudio(std::move(*audio));
        } else {
            log::warn("Editor", "{} - playing without sound", audio.error().message);
        }
    }
    if (uiEditor_ != nullptr && !uiEditor_->file().isEmpty() && uiEditor_->isDirty()) {
        uiEditor_->save();
    }
    simulation_->setScripts(&viewport_->input());  // Lua and visual scripts
    // Initialize HUD screen size immediately so frame 1 renders UI at full viewport resolution.
    if (viewport_ != nullptr) {
        const qreal dpr = viewport_->devicePixelRatio();
        simulation_->hud().screenSize = glm::vec2(std::max(1.0, viewport_->width() * dpr),
                                                  std::max(1.0, viewport_->height() * dpr));
        simulation_->hud().pixelRatio = static_cast<float>(dpr);
    }
    // If the user designed UI in the UI Editor but has not placed a UiScreenComponent in the scene yet,
    // display the active UI Editor document automatically during Play mode so UI is immediately visible.
    bool hasSceneUi = false;
    for (auto [e, ui] : playScene_->registry().view<UiScreenComponent>().each()) {
        if (ui.showOnStart && !ui.document.empty()) {
            hasSceneUi = true;
            break;
        }
    }
    if (!hasSceneUi && uiEditor_ != nullptr) {
        const UiDocument& editorDoc = uiEditor_->document();
        if (!editorDoc.root.children.empty() || editorDoc.root.color.a > 0.0f) {
            std::string key = "__editor_ui__";
            if (!uiEditor_->file().isEmpty()) {
                key = project_.relativePath(std::filesystem::absolute(app::toPath(uiEditor_->file())));
                std::ranges::replace(key, '\\', '/');
            }
            simulation_->openUiDocument(key, editorDoc);
        }
    }
    client_->hud = &simulation_->hud();
    client_->debug = &simulation_->debugDraw();
    paused_ = false;
    ctx_.setScene(playScene_.get(), true);
    updatePlayState();
    log::info("Editor", "play mode started");
}

void EditorWindow::togglePause() {
    if (!simulation_) return;
    paused_ = !paused_;
    if (simulation_->audio() != nullptr) simulation_->audio()->setPaused(paused_);
    updatePlayState();
}

void EditorWindow::stop() {
    if (!simulation_) return;
    if (debugPaused_ && debugLoop_ != nullptr) {
        // Exit the nested debugger loop first; onSimulate will invoke stop() once the step unwinds.
        debugStopRequested_ = true;
        debugLoop_->exit(0);
        return;
    }
    pluto_debug::setHandler({});
    visual::debug::setHandler({});
    code_->clearDebugPaused();
    graph_->clearDebugPaused();
    log::info("Editor", "play mode stopped after {:.2f} s simulated", simulation_->simulatedSeconds());
    client_->hud = nullptr;
    client_->debug = nullptr;
    simulation_.reset();
    visual::trace::setEnabled(false);
    visual::trace::clear();
    ctx_.setScene(editScene_.get(), false);
    playScene_.reset();
    paused_ = false;
    debugPaused_ = false;
    debugStopRequested_ = false;
    updatePlayState();
}

void EditorWindow::updatePlayState() {
    const bool playing = simulation_ != nullptr;
    const bool effectivelyPaused = paused_ || debugPaused_;
    play_->setEnabled(!playing || effectivelyPaused);
    pause_->setEnabled(playing && !debugPaused_);
    pause_->setText(paused_ ? tr("Resume") : tr("Pause"));
    stop_->setEnabled(playing);
    const char* border = !playing ? "#121316" : (effectivelyPaused ? "#e8b84a" : "#5fcf8a");
    const char* chipText = !playing ? "EDITING" : (debugPaused_ ? "DEBUG" : (paused_ ? "PAUSED" : "PLAYING"));
    const char* chipColor = !playing ? "#7c8494" : (effectivelyPaused ? "#e8b84a" : "#5fcf8a");
    modeChip_->setText(QString::fromLatin1(chipText));
    modeChip_->setStyleSheet(QStringLiteral("color: %1; font-weight: 700; font-size: 8pt; letter-spacing: 1.2px;"
                                            "border: 1px solid %1; border-radius: 9px; padding: 2px 9px;")
                                 .arg(QString::fromLatin1(chipColor)));
    viewportFrame_->setStyleSheet(QStringLiteral("#viewportFrame { background: %1; }").arg(QString::fromLatin1(border)));
    for (QAction* a : {newScene_, openScene_, saveSceneAs_}) a->setEnabled(!playing);
    ctx_.undoStack().setActive(!playing);
    undo_->setVisible(true);
    if (playing) {
        undo_->setEnabled(false);
        redo_->setEnabled(false);
    } else {
        undo_->setEnabled(ctx_.undoStack().canUndo());
        redo_->setEnabled(ctx_.undoStack().canRedo());
    }
    updateDiscordActivity();
}

bool EditorWindow::handleShortcut(int key, Qt::KeyboardModifiers mods) {
    // Keys typed while the viewport is engaged (hovered/clicked); WASDQE never get here.
    if (QGuiApplication::mouseButtons() & Qt::RightButton) return false;  // flying
    const bool ctrl = mods & Qt::ControlModifier;
    if (key == Qt::Key_Delete) {
        ctx_.deleteSelected();
    } else if (key == Qt::Key_D && ctrl) {
        ctx_.duplicateSelected();
    } else if (key == Qt::Key_Z && ctrl) {
        (mods & Qt::ShiftModifier) ? ctx_.undoStack().redo() : ctx_.undoStack().undo();
    } else if (key == Qt::Key_Y && ctrl) {
        ctx_.undoStack().redo();
    } else if (key == Qt::Key_F && !ctrl) {
        client_->frameSelection();
    } else if (key == Qt::Key_G && !ctrl) {
        (mods & Qt::ShiftModifier) ? icons_->toggle() : grid_->toggle();
    } else if (key == Qt::Key_1 && !ctrl) {
        moveTool_->trigger();
    } else if (key == Qt::Key_2 && ctrl) {
        mode2D_->toggle();
    } else if (key == Qt::Key_2 && !ctrl) {
        rotateTool_->trigger();
    } else if (key == Qt::Key_3 && !ctrl) {
        scaleTool_->trigger();
    } else if (key == Qt::Key_Escape) {
        ctx_.clearSelection();
    } else {
        return false;
    }
    return true;
}

void EditorWindow::showControls() {
    QMessageBox::information(this, tr("Viewport Controls"),
                             tr("<table cellspacing='6'>"
                                "<tr><td><b>W A S D / arrows</b></td><td>Fly (mouse over or click the viewport)</td></tr>"
                                "<tr><td><b>Q / E</b></td><td>Down / up</td></tr>"
                                "<tr><td><b>Shift</b></td><td>Move faster</td></tr>"
                                "<tr><td><b>Right mouse + drag</b></td><td>Look around</td></tr>"
                                "<tr><td><b>Right mouse + wheel</b></td><td>Change fly speed</td></tr>"
                                "<tr><td><b>Middle mouse + drag</b></td><td>Pan</td></tr>"
                                "<tr><td><b>Wheel</b></td><td>Dolly</td></tr>"
                                "<tr><td><b>Left click</b></td><td>Select</td></tr>"
                                "<tr><td><b>1 / 2 / 3</b></td><td>Move / rotate / scale gizmo (Ctrl snaps)</td></tr>"
                                "<tr><td><b>Esc</b></td><td>Clear selection</td></tr>"
                                "<tr><td><b>F</b></td><td>Frame selection</td></tr>"
                                "<tr><td><b>G</b></td><td>Toggle grid</td></tr>"
                                "<tr><td><b>Ctrl+Z / Ctrl+Shift+Z</b></td><td>Undo / redo</td></tr>"
                                "<tr><td><b>F5 / F6 / Shift+F5</b></td><td>Play / Pause / Stop</td></tr>"
                                "<tr><td><b>F8</b></td><td>Toggle scene camera in play mode</td></tr>"
                                "</table>"));
}

bool EditorWindow::prepareToClose() {
    if (!maybeSave()) return false;
    stop();
    return true;
}

void EditorWindow::closeEvent(QCloseEvent* event) {
    if (collabServer_ && collabServer_->clientCount() > 1 &&
        QMessageBox::question(this, tr("End Session"),
                              tr("You are hosting a live session. Closing ends it for everyone. Continue?")) !=
            QMessageBox::Yes) {
        event->ignore();
        return;
    }
    if (!maybeSave()) {
        event->ignore();
        return;
    }
    if (code_->hasUnsavedChanges()) {
        const auto answer = QMessageBox::question(this, tr("Unsaved Code"), tr("Save the changed code files?"),
                                                  QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
        if (answer == QMessageBox::Cancel || (answer == QMessageBox::Save && !code_->saveAll())) {
            event->ignore();
            return;
        }
    }
    leaveSession();
    stop();
    saveLayout();
    event->accept();
}

// ---- Live collaboration -------------------------------------------------------------------

void EditorWindow::hostSession() {
    if (collabClient_ || editScene_ == nullptr) return;
    collab::HostSessionDialog dialog(QString::fromStdString(project_.name()), this);
    if (dialog.exec() != QDialog::Accepted) return;
    if (auto started = startHosting({dialog.port(), dialog.displayName(), dialog.password(), dialog.publicAddress()});
        !started) {
        QMessageBox::warning(this, tr("Cannot Host Session"),
                             tr("%1\n\nIs another program (or another Lumora) using port %2? Pick a different port.")
                                 .arg(QString::fromStdString(started.error().message))
                                 .arg(dialog.port()));
    }
}

Result<> EditorWindow::startHosting(const HostOptions& host) {
    if (collabClient_ || editScene_ == nullptr) return makeError("already in a session");
    stop();
    const QString projectName = QString::fromStdString(project_.name());
    collab::CollabServer::Options options;
    options.port = host.port;
    options.password = host.password;
    options.projectName = projectName;
    options.sessionName = QStringLiteral("%1 · %2").arg(projectName, QString::fromStdString(editScene_->name()));
    options.projectRoot = app::toQString(project_.rootDir());
    // The same certificate every time, so guests who confirmed it once keep trusting this host.
    auto identity = collab::loadOrCreateHostIdentity(collab::defaultIdentityFolder());
    if (!identity) return std::unexpected(identity.error());
    options.identity = *identity;
    auto server = std::make_unique<collab::CollabServer>();
    if (auto started = server->start(options, SceneSerializer::toJson(*editScene_)); !started) return started;
    collabServer_ = std::move(server);
    collabClient_ = std::make_unique<collab::CollabClient>();
    collabClient_->setProjectRoot(options.projectRoot);
    const QString publicAddress = host.publicAddress;
    connect(collabClient_.get(), &collab::CollabClient::joined, this,
            [this, publicAddress](const nlohmann::json& scene, quint64 seq) { beginSession(true, publicAddress, scene, seq); });
    connect(collabClient_.get(), &collab::CollabClient::joinFailed, this, [this](const QString& reason) {
        retireClient();
        collabServer_.reset();
        updateSessionUi();
        QTimer::singleShot(0, this, [this, reason] { QMessageBox::warning(this, tr("Cannot Host Session"), reason); });
    });
    collabClient_->connectTo({QStringLiteral("127.0.0.1"), collabServer_->port(), options.identity.fingerprint}, host.name,
                             host.password);
    updateSessionUi();
    return {};
}

void EditorWindow::attachSession(std::unique_ptr<collab::CollabClient> client, const nlohmann::json& scene, quint64 seq) {
    leaveSession();
    collabClient_ = std::move(client);
    collabClient_->setProjectRoot(app::toQString(project_.rootDir()));
    beginSession(false, QString(), scene, seq);
    collabClient_->setReadPaused(false);
}

void EditorWindow::beginSession(bool hosting, const QString& publicAddress, const nlohmann::json& scene, quint64 seq) {
    stop();
    collab::CollabClient* client = collabClient_.get();
    client->disconnect(this);
    auto applier = [this](const ScenePatch& patch) {
        if (simulation_) {
            (void)patch.applyTo(*editScene_);  // play mode shows a copy; the edit scene still follows
        } else {
            ctx_.applyPatch(patch);
        }
    };
    collabSession_ = std::make_unique<collab::CollabSession>(*client, *editScene_, applier,
                                                             app::toQString(project_.rootDir()));
    collabSession_->poseSource = [this] {
        const glm::mat4 inv = glm::inverse(client_->camera().view(1.0f).view);
        const Uuid selected = ctx_.selectedUuid();
        return collab::CollabSession::Pose{glm::vec3(inv[3]), -glm::normalize(glm::vec3(inv[2])),
                                           selected.isValid() ? QString::fromStdString(selected.toString()) : QString()};
    };
    connect(collabSession_.get(), &collab::CollabSession::remoteChange, this, [this] {
        ctx_.setDirty(true);
        updateRemoteMarkers();
    });
    auto* assetRefreshTimer = new QTimer(collabSession_.get());
    assetRefreshTimer->setSingleShot(true);
    assetRefreshTimer->setInterval(120);
    connect(assetRefreshTimer, &QTimer::timeout, this, [this] {
        render::Renderer* renderer = app_.renderer();
        std::unique_lock<std::recursive_mutex> held;
        if (renderer != nullptr) held = renderer->lock();  // the render thread uses these caches
        assets_.forgetFailures();
        if (render::RenderContext* rc = app_.renderContext()) {
            rc->meshes().forgetFailures();
            rc->textures().forgetFailures();
        }
    });
    connect(collabSession_.get(), &collab::CollabSession::assetsArrived, assetRefreshTimer, [assetRefreshTimer] {
        if (!assetRefreshTimer->isActive()) assetRefreshTimer->start();
    });
    connect(collabSession_.get(), &collab::CollabSession::resyncing, this,
            [this] { statusBar()->showMessage(tr("Re-syncing the scene with the host…"), 3000); });
    connect(client, &collab::CollabClient::participantsChanged, this, &EditorWindow::updateRemoteMarkers);
    connect(client, &collab::CollabClient::participantsChanged, this, &EditorWindow::updateRemoteCodePresence);
    connect(client, &collab::CollabClient::participantsChanged, this, &EditorWindow::updateFollowCamera);
    connect(client, &collab::CollabClient::participantsChanged, this, &EditorWindow::updateSessionUi);
    connect(client, &collab::CollabClient::presenceChanged, this, &EditorWindow::updateRemoteMarkers);
    connect(client, &collab::CollabClient::presenceChanged, this, &EditorWindow::updateFollowCamera);
    connect(client, &collab::CollabClient::codePresenceChanged, this, &EditorWindow::updateRemoteCodePresence);
    connect(client, &collab::CollabClient::codeEditReceived, this,
            [this](int, const QString& relPath, const QString& content, bool saved) {
                if (code_ != nullptr) code_->applyRemoteCodeEdit(relPath, content, saved);
                if (!saved) return;
                const QString abs = QDir(app::toQString(project_.rootDir())).filePath(relPath);
                if (relPath.endsWith(QLatin1String(".lmat"), Qt::CaseInsensitive) ||
                    relPath.endsWith(QLatin1String(".lmgraph"), Qt::CaseInsensitive)) {
                    assets_.reloadMaterial(relPath.toStdString());
                    if (thumbnails_ != nullptr) thumbnails_->invalidate(abs);
                    if (inspector_ != nullptr && !inspector_->shownAsset().isEmpty() &&
                        QFileInfo(inspector_->shownAsset()) == QFileInfo(abs)) {
                        inspector_->showAsset(abs);
                    }
                } else if (relPath.endsWith(QLatin1String(".lui"), Qt::CaseInsensitive)) {
                    if (simulation_ != nullptr) simulation_->reloadUi(app::toPath(abs));
                }
            });
    connect(&ctx_, &EditorContext::structureChanged, collabSession_.get(),
            [s = collabSession_.get()] { s->notifyLocalEdit(); });
    connect(&ctx_, &EditorContext::valuesChanged, collabSession_.get(),
            [s = collabSession_.get()](QObject*) { s->notifyLocalEdit(); });
    connect(client, &collab::CollabClient::left, this, [this](const QString& reason) { leaveSession(reason); });

    collabSession_->begin(scene, seq);
    std::optional<collab::CollabPanel::HostInfo> host;
    if (hosting && collabServer_) host = collab::CollabPanel::HostInfo{collabServer_->port(), publicAddress, collabServer_->fingerprint()};
    collabPanel_->attach(client, host);
    revealDock(collabDock_);
    updateSessionUi();
    updateTitle();
    statusBar()->showMessage(hosting ? tr("Hosting a live session.") : tr("Joined the live session."), 4000);
}

void EditorWindow::retireClient() {
    if (!collabClient_) return;
    collabClient_->disconnect(this);
    collabClient_->disconnectFromHost();
    collabClient_.release()->deleteLater();  // we may be inside one of its signals
}

void EditorWindow::leaveSession(const QString& note) {
    if (!collabClient_ && !collabServer_) return;
    followingParticipantId_ = 0;
    collabSession_.reset();
    retireClient();
    collabServer_.reset();
    client_->remoteMarkers.clear();
    if (inspector_ != nullptr) inspector_->setRemoteCollaborators({});
    if (hierarchy_ != nullptr) hierarchy_->setRemoteSelections({});
    if (code_ != nullptr) code_->setRemoteCodePresence({});
    if (graph_ != nullptr) graph_->setRemoteCursors({});
    if (materialGraph_ != nullptr) materialGraph_->setRemoteCursors({});
    if (uiEditor_ != nullptr) uiEditor_->setRemoteCursors({});
    if (collabPanel_) collabPanel_->detach(note);
    if (!note.isEmpty()) statusBar()->showMessage(note, 6000);
    updateSessionUi();
}

void EditorWindow::updateSessionUi() {
    const bool busy = collabClient_ != nullptr;  // connecting or in a session
    const bool live = inSession();
    hostSession_->setEnabled(!busy);
    joinSession_->setEnabled(!busy);
    leaveSession_->setEnabled(busy);
    newScene_->setEnabled(!live);
    openScene_->setEnabled(!live);
    if (live && collabClient_) {
        const int people = static_cast<int>(collabClient_->participants().size());
        statusCollab_->setText(collabServer_ ? tr("● HOSTING · %n person(s)", nullptr, people)
                                             : tr("● LIVE · %n person(s)", nullptr, people));
        statusCollab_->show();
    } else {
        statusCollab_->hide();
    }
    updateDiscordActivity();
}

void EditorWindow::updateRemoteMarkers() {
    client_->remoteMarkers.clear();
    QStringList onSameSelection;
    std::unordered_map<Uuid, std::vector<std::pair<QString, QColor>>> byEntity;
    const Uuid localSel = ctx_.selectedUuid();
    if (collabClient_) {
        for (const auto& [id, p] : collabClient_->participants()) {
            if (id == collabClient_->id()) continue;
            EditorViewportClient::RemoteMarker marker;
            marker.position = p.position;
            marker.forward = p.forward;
            marker.hasPose = p.hasPose;
            marker.color = glm::vec4(static_cast<float>(p.color.redF()), static_cast<float>(p.color.greenF()),
                                     static_cast<float>(p.color.blueF()), 1.0f);
            if (auto uuid = Uuid::parse(p.selection.toStdString())) {
                marker.selection = *uuid;
                byEntity[*uuid].emplace_back(p.name, p.color);
                if (localSel.isValid() && *uuid == localSel) onSameSelection << p.name;
            }
            client_->remoteMarkers.push_back(marker);
        }
    }
    if (inspector_ != nullptr) inspector_->setRemoteCollaborators(onSameSelection);
    if (hierarchy_ != nullptr) hierarchy_->setRemoteSelections(byEntity);
}

void EditorWindow::updateRemoteCodePresence() {
    std::vector<RemoteCodeCursor> cursors;
    std::vector<RemoteGraphCursor> scriptGraphCursors;
    std::vector<RemoteGraphCursor> matGraphCursors;
    std::vector<RemoteUiCursor> uiCursors;
    auto relativeOf = [this](const QString& absPath) -> QString {
        if (absPath.isEmpty()) return {};
        QString rel = QDir(app::toQString(project_.rootDir())).relativeFilePath(absPath);
        rel.replace(QLatin1Char('\\'), QLatin1Char('/'));
        return rel;
    };
    const QString openGraphRel = graph_ ? relativeOf(graph_->file()) : QString();
    const QString openMatGraphRel = materialGraph_ ? relativeOf(materialGraph_->file()) : QString();
    const QString openUiRel = uiEditor_ ? relativeOf(uiEditor_->file()) : QString();

    if (collabClient_) {
        for (const auto& [id, p] : collabClient_->participants()) {
            if (id == collabClient_->id() || p.code.file.isEmpty()) continue;
            RemoteCodeCursor rc;
            rc.id = id;
            rc.name = p.name;
            rc.color = p.color;
            rc.file = p.code.file;
            rc.line = p.code.line;
            rc.col = p.code.col;
            rc.anchorLine = p.code.anchorLine;
            rc.anchorCol = p.code.anchorCol;
            rc.hasMouse = p.code.hasMouse;
            rc.mouseLine = p.code.mouseLine;
            rc.mouseCol = p.code.mouseCol;
            rc.typing = p.code.typing;
            cursors.push_back(std::move(rc));

            if (p.code.hasMouse) {
                if (!openGraphRel.isEmpty() && p.code.file == openGraphRel) {
                    scriptGraphCursors.push_back({id, p.name, p.color, QPointF(p.code.mouseLine, p.code.mouseCol)});
                } else if (!openMatGraphRel.isEmpty() && p.code.file == openMatGraphRel) {
                    matGraphCursors.push_back({id, p.name, p.color, QPointF(p.code.mouseLine, p.code.mouseCol)});
                } else if (!openUiRel.isEmpty() && p.code.file == openUiRel) {
                    uiCursors.push_back({id, p.name, p.color, QPointF(p.code.mouseLine, p.code.mouseCol)});
                }
            }
        }
    }
    if (code_ != nullptr) code_->setRemoteCodePresence(cursors);
    if (graph_ != nullptr) graph_->setRemoteCursors(std::move(scriptGraphCursors));
    if (materialGraph_ != nullptr) materialGraph_->setRemoteCursors(std::move(matGraphCursors));
    if (uiEditor_ != nullptr) uiEditor_->setRemoteCursors(std::move(uiCursors));
}

void EditorWindow::broadcastProjectFile(const QString& file) {
    if (!collabClient_ || file.isEmpty()) return;
    std::filesystem::path abs = app::toPath(file);
    if (abs.is_relative()) abs = project_.rootDir() / abs;
    std::string rel = project_.relativePath(std::filesystem::absolute(abs));
    std::ranges::replace(rel, '\\', '/');
    if (rel.empty() || rel.starts_with("..")) return;
    QFile f(app::toQString(abs));
    if (!f.open(QIODevice::ReadOnly)) return;
    collabClient_->sendCodeEdit(QString::fromStdString(rel), QString::fromUtf8(f.readAll()), true);
}

void EditorWindow::followParticipant(int participantId) {
    if (!collabClient_) return;
    const auto& people = collabClient_->participants();
    const auto it = people.find(participantId);
    if (it == people.end()) return;
    const collab::Participant& p = it->second;
    if (!p.code.file.isEmpty()) {
        const QString abs = QDir(app::toQString(project_.rootDir())).filePath(p.code.file);
        if (QFileInfo::exists(abs)) {
            openCode(abs, p.code.line);
            statusBar()->showMessage(tr("Jumped to %1 in %2:%3").arg(p.name, QFileInfo(abs).fileName()).arg(p.code.line),
                                     3500);
            return;
        }
    }
    if (p.hasPose) {
        client_->camera().setPosition(p.position);
        client_->camera().lookAt(p.position + p.forward);
        showScene();
        statusBar()->showMessage(tr("Jumped to %1's camera").arg(p.name), 3000);
    }
}

void EditorWindow::updateFollowCamera() {
    if (followingParticipantId_ == 0 || !collabClient_) return;
    const auto& people = collabClient_->participants();
    const auto it = people.find(followingParticipantId_);
    if (it == people.end()) {
        followingParticipantId_ = 0;
        if (collabPanel_ != nullptr) collabPanel_->setFollowingParticipant(0);
        return;
    }
    if (it->second.hasPose) {
        client_->camera().setPosition(it->second.position);
        client_->camera().lookAt(it->second.position + it->second.forward);
    }
}

void EditorWindow::mentionEntity(const QString& entityName) {
    if (!editScene_ || entityName.isEmpty()) return;
    const std::string target = entityName.toStdString();
    entt::entity exact = entt::null;
    entt::entity ci = entt::null;
    editScene_->forEachDepthFirst([&](entt::entity e, int) {
        const std::string& n = editScene_->nameOf(e);
        if (exact == entt::null && n == target) exact = e;
        if (ci == entt::null && QString::fromStdString(n).compare(entityName, Qt::CaseInsensitive) == 0) ci = e;
    });
    const entt::entity found = exact != entt::null ? exact : ci;
    if (found == entt::null) {
        statusBar()->showMessage(tr("Entity '@%1' not found in active scene").arg(entityName), 2500);
        return;
    }
    ctx_.setSelection({editScene_->uuidOf(found)});
    client_->frameEntity(found);
    showScene();
}

void EditorWindow::initMcpServer() {
    McpServer::Callbacks cb;
    cb.projectName = [this] { return QString::fromStdString(project_.name()); };
    cb.projectRoot = [this] { return project_.rootDir(); };
    cb.scenePath = [this] { return scenePath_; };
    cb.isPlaying = [this] { return isPlaying(); };
    cb.isPaused = [this] { return isPaused(); };
    cb.inCollabSession = [this] { return inSession(); };
    cb.saveScene = [this] { return saveScene(); };
    cb.play = [this] { play(); };
    cb.togglePause = [this] { togglePause(); };
    cb.stop = [this] { stop(); };
    cb.captureViewportPng = [this](int width, int height) -> QByteArray {
        render::Renderer* renderer = app_.renderer();
        if (renderer == nullptr || !editScene_) return {};
        std::unique_lock<std::recursive_mutex> held = renderer->lock();
        editScene_->updateWorldTransforms();
        render::RenderSettings settings;
        settings.assets = &assets_;
        settings.blockOnAssets = true;
        settings.temporalAntiAliasing = false;
        const float aspect = height > 0 ? static_cast<float>(width) / static_cast<float>(height) : 16.0f / 9.0f;
        auto image = renderer->capture(*editScene_, client_->camera().view(aspect),
                                       {static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height)}, settings);
        if (!image) {
            log::warn("MCP", "capture_viewport failed: {}", image.error().message);
            return {};
        }
        const QImage qimg(image->rgba.data(), static_cast<int>(image->width), static_cast<int>(image->height),
                          QImage::Format_RGBA8888);
        QByteArray bytes;
        QBuffer buf(&bytes);
        if (buf.open(QIODevice::WriteOnly)) qimg.save(&buf, "PNG");
        return bytes;
    };
    cb.setCamera = [this](const std::optional<glm::vec3>& position, const std::optional<glm::vec3>& lookAt,
                          const std::optional<Uuid>& focusEntity, float distance, glm::vec3* outPos,
                          glm::vec3* outTarget) -> bool {
        if (!client_) return false;
        if (focusEntity && editScene_) {
            const entt::entity e = editScene_->findByUuid(*focusEntity);
            if (e == entt::null) return false;
            if (distance > 0.0f) {
                editScene_->updateWorldTransforms();
                const glm::vec3 center = glm::vec3(editScene_->worldMatrix(e)[3]);
                const glm::vec3 camPos = center + glm::normalize(glm::vec3(0.6f, 0.45f, 1.0f)) * distance;
                client_->camera().setPosition(camPos);
                client_->camera().lookAt(center);
                if (outPos) *outPos = camPos;
                if (outTarget) *outTarget = center;
            } else {
                client_->frameEntity(e);
                const glm::mat4 inv = glm::inverse(client_->camera().view(1.0f).view);
                if (outPos) *outPos = glm::vec3(inv[3]);
                if (outTarget && editScene_) {
                    *outTarget = glm::vec3(editScene_->worldMatrix(e)[3]);
                }
            }
            return true;
        }
        if (position) client_->camera().setPosition(*position);
        if (lookAt) client_->camera().lookAt(*lookAt);
        const glm::mat4 inv = glm::inverse(client_->camera().view(1.0f).view);
        if (outPos) *outPos = glm::vec3(inv[3]);
        if (outTarget) *outTarget = lookAt ? *lookAt : (glm::vec3(inv[3]) - glm::normalize(glm::vec3(inv[2])));
        return true;
    };
    cb.onMaterialWritten = [this](const QString& relPath) {
        assets_.reloadMaterial(relPath.toStdString());
        const QString abs = QDir(app::toQString(project_.rootDir())).filePath(relPath);
        if (thumbnails_ != nullptr) thumbnails_->invalidate(abs);
        if (inspector_ != nullptr && !inspector_->shownAsset().isEmpty() &&
            QFileInfo(inspector_->shownAsset()) == QFileInfo(abs)) {
            inspector_->showAsset(abs);
        }
        broadcastProjectFile(relPath);
    };
    cb.runPlutoConsole = [this](const std::string& code, std::string& error) -> bool {
        if (!simulation_) {
            error = "not in play mode — call set_play_mode(mode='play') first";
            return false;
        }
        return simulation_->runPluto(code, error);
    };
    cb.logBridge = &app_.logBridge();
    mcpServer_ = std::make_unique<McpServer>(ctx_, std::move(cb), this);
    connect(mcpServer_.get(), &McpServer::stateChanged, this, [this](bool, quint16) { updateMcpUi(); });

    QSettings s;
    const bool enabled = s.value(QStringLiteral("mcp/enabled"), true).toBool();
    const auto savedPort = static_cast<std::uint16_t>(
        std::clamp(s.value(QStringLiteral("mcp/port"), static_cast<int>(McpServer::kDefaultPort)).toInt(), 1024, 65535));
    if (enabled) mcpServer_->start(savedPort, true);
    updateMcpUi();
}

void EditorWindow::configureMcpPort() {
    if (!mcpServer_) return;
    QSettings s;
    const int current = mcpServer_->isRunning()
                            ? static_cast<int>(mcpServer_->port())
                            : std::clamp(s.value(QStringLiteral("mcp/port"), static_cast<int>(McpServer::kDefaultPort)).toInt(),
                                         1024, 65535);
    bool ok = false;
    const int chosen = QInputDialog::getInt(this, tr("MCP Server Port"),
                                            tr("Localhost TCP port for AI agent connections (127.0.0.1):"), current, 1024,
                                            65535, 1, &ok);
    if (!ok) return;
    s.setValue(QStringLiteral("mcp/port"), chosen);
    s.setValue(QStringLiteral("mcp/enabled"), true);
    if (mcpServer_->start(static_cast<std::uint16_t>(chosen), false)) {
        statusBar()->showMessage(tr("MCP server listening on %1").arg(mcpServer_->endpointUrl()), 4000);
    } else {
        QMessageBox::warning(this, tr("MCP Server"),
                             tr("Could not bind 127.0.0.1:%1: %2").arg(chosen).arg(mcpServer_->lastError()));
    }
    updateMcpUi();
}

void EditorWindow::copyMcpConfig() {
    if (!mcpServer_) return;
    const QString cfg = mcpServer_->clientConfigJson();
    if (QClipboard* cb = QApplication::clipboard()) cb->setText(cfg);
    statusBar()->showMessage(tr("Copied MCP config (%1) to clipboard").arg(mcpServer_->endpointUrl()), 5000);
}

void EditorWindow::updateMcpUi() {
    const bool running = mcpServer_ && mcpServer_->isRunning();
    if (mcpToggle_ != nullptr) {
        const QSignalBlocker block(mcpToggle_);
        mcpToggle_->setChecked(running);
    }
    if (mcpEndpointAction_ != nullptr) {
        mcpEndpointAction_->setText(running ? tr("Endpoint: %1").arg(mcpServer_->endpointUrl()) : tr("MCP: Stopped"));
    }
    if (statusMcp_ != nullptr) {
        if (running) {
            statusMcp_->setText(tr("MCP :%1").arg(mcpServer_->port()));
            statusMcp_->setToolTip(tr("AI MCP server listening at %1\nUse AI > Copy MCP Client Config JSON to connect")
                                       .arg(mcpServer_->endpointUrl()));
            statusMcp_->show();
        } else {
            statusMcp_->hide();
        }
    }
}

// ---- Gameplay scripts ------------------------------------------------------------------------

void EditorWindow::newPlutoScript() {
    bool accepted = false;
    const QString name = QInputDialog::getText(this, tr("New Pluto Script"), tr("Script name:"),
                                               QLineEdit::Normal, QStringLiteral("Player"), &accepted)
                             .trimmed();
    if (!accepted || name.isEmpty()) return;
    const QString scriptsDir = app::toQString(project_.rootDir() / "Scripts");
    QDir().mkpath(scriptsDir);
    const QString previous = content_->currentFolder();
    content_->navigate(scriptsDir);
    const QString file = content_->createPlutoScript(name);
    if (file.isEmpty()) {
        content_->navigate(previous);
        QMessageBox::warning(this, tr("New Pluto Script"), tr("Could not create %1 (does it exist already?).").arg(name));
        return;
    }
    log::info("Script", "created {}", file.toStdString());
    if (collabClient_) {
        if (auto text = fs::readTextFile(app::toPath(file))) {
            std::string rel = project_.relativePath(std::filesystem::absolute(app::toPath(file)));
            std::ranges::replace(rel, '\\', '/');
            collabClient_->sendCodeEdit(QString::fromStdString(rel), QString::fromStdString(*text), true);
        }
    }
    openCode(file);
}

void EditorWindow::newVisualScript() {
    bool accepted = false;
    const QString name = QInputDialog::getText(this, tr("New Visual Script"), tr("Script name:"),
                                               QLineEdit::Normal, QStringLiteral("Logic"), &accepted)
                             .trimmed();
    if (!accepted || name.isEmpty()) return;
    const QString scriptsDir = app::toQString(project_.rootDir() / "Scripts");
    QDir().mkpath(scriptsDir);
    const QString previous = content_->currentFolder();
    content_->navigate(scriptsDir);
    const QString file = content_->createVisualScript(name);
    if (file.isEmpty()) {
        content_->navigate(previous);
        QMessageBox::warning(this, tr("New Visual Script"), tr("Could not create %1 (does it exist already?).").arg(name));
        return;
    }
    log::info("Script", "created {}", file.toStdString());
    if (graph_->open(file)) revealDock(graphDock_);
}

void EditorWindow::exportGameDialog() {
    if (ctx_.undoStack().isClean() == false || scenePath_.isEmpty()) {
        const auto answer = QMessageBox::question(this, tr("Export Game"),
                                                  tr("The exported game uses the saved scene. Save it now?"));
        if (answer == QMessageBox::Yes) saveScene();
    }
    // Platform and folder.
    const std::vector<app::ExportTarget> targets = app::exportTargets();
    auto title = [](const std::string& platform) {
        if (platform.starts_with("windows")) return tr("Windows");
        if (platform.starts_with("linux")) return tr("Linux");
        if (platform.starts_with("android")) return tr("Android (APK / Gradle)");
        if (platform.starts_with("web")) return tr("Web (WebGPU / Wasm)");
        return QString::fromStdString(platform);
    };
    QDialog dialog(this);
    dialog.setWindowTitle(tr("Export Game"));
    auto* form = new QFormLayout(&dialog);
    auto* platform = new QComboBox;
    for (const app::ExportTarget& t : targets) platform->addItem(title(t.platform), QString::fromStdString(t.platform));
    for (const char* known : {"linux-x64", "windows-x64"}) {
        if (std::ranges::any_of(targets, [&](const app::ExportTarget& t) { return t.platform == known; })) continue;
        platform->addItem(tr("%1 (add its build support in the Lumora Hub)").arg(title(known)), QString());
        auto* model = qobject_cast<QStandardItemModel*>(platform->model());
        if (model != nullptr) model->item(platform->count() - 1)->setEnabled(false);
    }
    form->addRow(tr("Platform"), platform);
    auto* folderRow = new QHBoxLayout;
    auto* folderEdit = new QLineEdit;
    folderEdit->setPlaceholderText(tr("An empty or new folder"));
    auto* browse = new QPushButton(tr("Browse…"));
    folderRow->addWidget(folderEdit, 1);
    folderRow->addWidget(browse);
    form->addRow(tr("Folder"), folderRow);
    auto* note = new QLabel(tr("Hub > Editors > Build Support adds the other platform to this editor version."));
    note->setWordWrap(true);
    note->setProperty("muted", true);
    form->addRow(note);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    buttons->button(QDialogButtonBox::Ok)->setText(tr("Export"));
    form->addRow(buttons);
    connect(browse, &QPushButton::clicked, &dialog, [&] {
        const QString chosen = QFileDialog::getExistingDirectory(&dialog, tr("Export Game To (an empty folder)"));
        if (!chosen.isEmpty()) folderEdit->setText(chosen);
    });
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    auto updateOk = [&] { buttons->button(QDialogButtonBox::Ok)->setEnabled(!folderEdit->text().trimmed().isEmpty()); };
    connect(folderEdit, &QLineEdit::textChanged, &dialog, updateOk);
    updateOk();
    if (dialog.exec() != QDialog::Accepted) return;
    const std::string target = platform->currentData().toString().toStdString();
    const QString folder = folderEdit->text().trimmed();
    if (target.empty()) return;

    std::vector<std::string> warnings;
    app::GameExport request{project_.rootDir(), project_.name(), app::toPath(folder), {}, target, &warnings};
    for (const app::ExportTarget& t : targets) {
        if (t.platform == target) request.runtimeRoot = t.runtimeRoot;
    }
    QProgressDialog progress(tr("Cooking textures…"), tr("Cancel"), 0, 1, this);
    progress.setWindowTitle(tr("Export Game"));
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(300);
    request.progress = [&](std::size_t done, std::size_t total, const std::string& key) {
        progress.setMaximum(static_cast<int>(std::max<std::size_t>(total, 1)));
        progress.setValue(static_cast<int>(done));
        if (!key.empty()) {
            const QString qKey = QString::fromStdString(key);
            if (qKey.startsWith(QLatin1String("Game.lpak:"))) {
                progress.setLabelText(tr("Packing & encrypting %1").arg(qKey));
            } else {
                progress.setLabelText(tr("Cooking textures…\n%1").arg(qKey));
            }
        }
        QCoreApplication::processEvents();
        return !progress.wasCanceled();
    };
    request.packAndEncrypt = true;
    auto launcher = app::exportGame(request);
    progress.reset();
    if (!launcher) {
        QMessageBox::critical(this, tr("Export failed"), QString::fromStdString(launcher.error().message));
        return;
    }
    QString text = tr("Exported for %1. Start the game with %2.").arg(title(target), app::toQString(*launcher));
    if (target.starts_with("linux") && app::hostPlatform().starts_with("windows")) {
        text += tr("\n\nOn Linux, start it with \"sh run.sh\" the first time (Windows drops the executable flag).");
    }
    for (const std::string& w : warnings) text += QStringLiteral("\n\n") + QString::fromStdString(w);
    if (warnings.empty()) {
        QMessageBox::information(this, tr("Export Game"), text);
    } else {
        QMessageBox::warning(this, tr("Export Game"), text);
    }
}

// ---- Prefabs ---------------------------------------------------------------------------------

void EditorWindow::saveSelectionAsPrefab(const QString& folder) {
    const entt::entity selected = ctx_.selectedEntity();
    if (ctx_.scene() == nullptr || selected == entt::null) {
        QMessageBox::information(this, tr("Save as Prefab"), tr("Select the entity to save (its children come along)."));
        return;
    }
    const QString name = QString::fromStdString(ctx_.scene()->nameOf(selected));
    const QString dir = folder.isEmpty() ? app::toQString(project_.contentDir() / "Prefabs") : folder;
    const QString suggested = QDir(dir).filePath(name + QStringLiteral(".lprefab"));
    QDir().mkpath(dir);
    const QString file = QFileDialog::getSaveFileName(this, tr("Save as Prefab"), suggested, tr("Lumora prefabs (*.lprefab)"));
    if (file.isEmpty()) return;
    std::filesystem::path path = app::toPath(file);
    if (path.extension() != ".lprefab") path += ".lprefab";
    if (auto saved = savePrefab(*ctx_.scene(), selected, path); !saved) {
        QMessageBox::critical(this, tr("Save as Prefab"), QString::fromStdString(saved.error().message));
        return;
    }
    statusBar()->showMessage(tr("Saved prefab %1").arg(app::toQString(path.filename())), 4000);
}

entt::entity EditorWindow::addPrefabToScene(const std::filesystem::path& path, std::optional<glm::vec3> where) {
    auto prefab = loadPrefab(path);
    if (!prefab) {
        QMessageBox::critical(this, tr("Cannot load prefab"), QString::fromStdString(prefab.error().message));
        return entt::null;
    }
    const glm::vec3 spot = where.value_or(placementSpot());
    entt::entity root = entt::null;
    QString error;
    ctx_.edit(tr("Add %1").arg(app::toQString(path.stem())), [&](Scene& scene) {
        auto created = instantiatePrefab(scene, *prefab);
        if (!created) {
            error = QString::fromStdString(created.error().message);
            return;
        }
        root = *created;
        scene.registry().get<TransformComponent>(root).position = spot;
    });
    if (!error.isEmpty()) QMessageBox::critical(this, tr("Cannot place prefab"), error);
    if (root != entt::null) ctx_.select(editScene_->uuidOf(root));
    return root;
}

void EditorWindow::bakeReflectionProbes() {
    if (ctx_.scene() == nullptr || ctx_.isPlaying()) {
        statusBar()->showMessage(tr("Stop playing to bake reflection probes"), 4000);
        return;
    }
    render::Renderer* renderer = app_.renderer();
    if (renderer == nullptr) {
        statusBar()->showMessage(tr("No renderer: %1").arg(app_.rendererError()), 6000);
        return;
    }
    QApplication::setOverrideCursor(Qt::WaitCursor);
    Result<int> baked = 0;
    ctx_.edit(tr("Bake Reflection Probes"), [&](Scene& scene) {
        baked = render::bakeReflectionProbes(*renderer, scene, assets_, {}, true);
    });
    QApplication::restoreOverrideCursor();
    if (!baked) {
        log::error("Editor", "baking reflection probes failed: {}", baked.error().message);
        statusBar()->showMessage(tr("Baking reflection probes failed: %1").arg(QString::fromStdString(baked.error().message)), 8000);
    } else if (*baked == 0) {
        statusBar()->showMessage(tr("The scene has no Reflection Probe (Create > Reflection Probe)"), 6000);
    } else {
        statusBar()->showMessage(tr("Baked %n reflection probe(s)", nullptr, *baked), 4000);
    }
}

void EditorWindow::bakeLightProbes() {
    if (ctx_.scene() == nullptr || ctx_.isPlaying()) {
        statusBar()->showMessage(tr("Stop playing to bake light probes"), 4000);
        return;
    }
    render::Renderer* renderer = app_.renderer();
    if (renderer == nullptr) {
        statusBar()->showMessage(tr("No renderer: %1").arg(app_.rendererError()), 6000);
        return;
    }
    QProgressDialog dialog(tr("Baking light probes…"), tr("Cancel"), 0, 1000, this);
    dialog.setWindowModality(Qt::WindowModal);
    dialog.setMinimumDuration(300);
    Result<int> baked = 0;
    ctx_.edit(tr("Bake Light Probes"), [&](Scene& scene) {
        baked = render::bakeLightProbeVolumes(*renderer, scene, assets_, {}, true, [&](float done) {
            dialog.setValue(static_cast<int>(done * 1000.0f));
            QCoreApplication::processEvents(QEventLoop::ExcludeUserInputEvents);
            return !dialog.wasCanceled();
        });
    });
    dialog.reset();
    if (!baked) {
        log::warn("Editor", "light probes: {}", baked.error().message);
        statusBar()->showMessage(QString::fromStdString(baked.error().message), 8000);
    } else if (*baked == 0) {
        statusBar()->showMessage(tr("The scene has no Light Probe Volume (Create > Light Probe Volume)"), 6000);
    } else {
        statusBar()->showMessage(tr("Baked %n light probe volume(s)", nullptr, *baked), 4000);
    }
}

void EditorWindow::openCommandPalette() {
    struct Entry {
        QString label;
        QString shortcut;
        QAction* action = nullptr;
    };
    std::vector<Entry> all;
    std::function<void(QMenu*, const QString&)> collect = [&](QMenu* menu, const QString& prefix) {
        if (!menu) return;
        for (QAction* a : menu->actions()) {
            if (!a || a->isSeparator() || !a->isVisible()) continue;
            QString text = a->text();
            text.remove(QLatin1Char('&'));
            const QString full = prefix.isEmpty() ? text : (prefix + QStringLiteral(" › ") + text);
            if (QMenu* sub = a->menu()) {
                collect(sub, full);
            } else if (a->isEnabled()) {
                all.push_back({full, a->shortcut().toString(QKeySequence::NativeText), a});
            }
        }
    };
    for (QAction* top : menuBar()->actions()) {
        if (QMenu* m = top->menu()) {
            QString t = top->text();
            t.remove(QLatin1Char('&'));
            collect(m, t);
        }
    }

    QDialog dlg(this);
    dlg.setWindowTitle(tr("Command Palette"));
    dlg.setMinimumSize(460, 340);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(8);
    auto* filter = new QLineEdit(&dlg);
    filter->setPlaceholderText(tr("Type a command (e.g. Play, Decal, Rainy Storm, Drop to Floor)…"));
    auto* list = new QListWidget(&dlg);
    lay->addWidget(filter);
    lay->addWidget(list, 1);

    std::vector<QAction*> shown;
    auto rebuild = [&](const QString& q) {
        list->clear();
        shown.clear();
        const QStringList terms = q.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const Entry& e : all) {
            bool match = true;
            for (const QString& term : terms) {
                if (!e.label.contains(term, Qt::CaseInsensitive)) {
                    match = false;
                    break;
                }
            }
            if (!match) continue;
            const QString display = e.shortcut.isEmpty() ? e.label : QStringLiteral("%1    [%2]").arg(e.label, e.shortcut);
            list->addItem(display);
            shown.push_back(e.action);
        }
        if (list->count() > 0) list->setCurrentRow(0);
    };
    rebuild({});
    connect(filter, &QLineEdit::textChanged, &dlg, rebuild);
    auto triggerSelected = [&] {
        const int row = list->currentRow();
        if (row >= 0 && row < static_cast<int>(shown.size())) {
            QAction* act = shown[static_cast<std::size_t>(row)];
            dlg.accept();
            act->trigger();
        }
    };
    connect(filter, &QLineEdit::returnPressed, &dlg, triggerSelected);
    connect(list, &QListWidget::itemActivated, &dlg, [&](QListWidgetItem*) { triggerSelected(); });
    filter->setFocus();
    dlg.exec();
}

void EditorWindow::dropSelectedToFloor() {
    Scene* scenePtr = ctx_.scene();
    if (!scenePtr || ctx_.selection().empty()) return;
    int moved = 0;
    ctx_.edit(tr("Drop to Floor"), [&](Scene& scene) {
        scene.updateWorldTransforms();
        auto& reg = scene.registry();
        std::unordered_set<entt::entity> selectedSet;
        for (const Uuid& id : ctx_.selection()) {
            const entt::entity e = scene.findByUuid(id);
            if (e != entt::null) selectedSet.insert(e);
        }
        for (const entt::entity e : selectedSet) {
            auto* tr = reg.try_get<TransformComponent>(e);
            const auto* wt = reg.try_get<WorldTransformComponent>(e);
            if (!tr || !wt) continue;
            const glm::vec3 pos(wt->matrix[3]);
            const float halfH = std::max(0.5f * std::abs(tr->scale.y), 0.0f);
            float floorY = 0.0f;
            for (auto [other, mesh, owt] : reg.view<MeshRendererComponent, WorldTransformComponent>().each()) {
                if (selectedSet.contains(other)) continue;
                const glm::vec3 oCenter(owt.matrix[3]);
                const glm::mat3 om(owt.matrix);
                const glm::vec3 oHalf = (glm::abs(om[0]) + glm::abs(om[1]) + glm::abs(om[2])) * 0.5f;
                const float topY = oCenter.y + oHalf.y;
                if (std::abs(pos.x - oCenter.x) <= oHalf.x && std::abs(pos.z - oCenter.z) <= oHalf.z &&
                    topY <= pos.y - halfH + 0.05f) {
                    floorY = std::max(floorY, topY);
                }
            }
            const float targetWorldY = floorY + halfH;
            const float deltaY = targetWorldY - pos.y;
            if (std::abs(deltaY) > 1e-4f) {
                tr->position.y += deltaY;
                ++moved;
            }
        }
        scene.updateWorldTransforms();
    });
    if (moved > 0) statusBar()->showMessage(tr("Dropped %n object(s) to floor", nullptr, moved), 2500);
}

void EditorWindow::applyEnvironmentPreset(EnvironmentPreset preset) {
    ctx_.edit(tr("Apply Environment Preset"), [&](Scene& scene) {
        EnvironmentSettings& env = scene.environment();
        switch (preset) {
            case EnvironmentPreset::SunnyDay:
                env.timeOfDayHours = 13.5f;
                env.skyZenithColor = {0.18f, 0.42f, 0.85f};
                env.skyHorizonColor = {0.72f, 0.84f, 0.96f};
                env.cloudCoverage = 0.25f;
                env.fogDensity = 0.003f;
                env.fogColor = {0.76f, 0.85f, 0.95f};
                env.rainWetness = 0.0f;
                env.bloomIntensity = 0.06f;
                env.chromaticAberration = 0.0f;
                env.lensFlare = 0.12f;
                env.filmGrain = 0.0f;
                env.exposure = 1.0f;
                break;
            case EnvironmentPreset::GoldenHour:
                env.timeOfDayHours = 17.8f;
                env.skyZenithColor = {0.16f, 0.24f, 0.52f};
                env.skyHorizonColor = {0.98f, 0.52f, 0.24f};
                env.cloudCoverage = 0.40f;
                env.fogDensity = 0.009f;
                env.fogColor = {0.95f, 0.62f, 0.36f};
                env.rainWetness = 0.0f;
                env.bloomIntensity = 0.16f;
                env.chromaticAberration = 0.08f;
                env.lensFlare = 0.45f;
                env.filmGrain = 0.04f;
                env.exposure = 1.05f;
                break;
            case EnvironmentPreset::RainyStorm:
                env.timeOfDayHours = 15.0f;
                env.skyZenithColor = {0.14f, 0.17f, 0.22f};
                env.skyHorizonColor = {0.34f, 0.38f, 0.44f};
                env.cloudCoverage = 0.82f;
                env.fogDensity = 0.018f;
                env.fogColor = {0.36f, 0.40f, 0.46f};
                env.rainWetness = 0.88f;
                env.bloomIntensity = 0.12f;
                env.chromaticAberration = 0.05f;
                env.lensFlare = 0.05f;
                env.filmGrain = 0.06f;
                env.exposure = 0.92f;
                break;
            case EnvironmentPreset::CyberpunkNight:
                env.timeOfDayHours = 23.0f;
                env.skyZenithColor = {0.02f, 0.03f, 0.09f};
                env.skyHorizonColor = {0.16f, 0.05f, 0.24f};
                env.cloudCoverage = 0.30f;
                env.fogDensity = 0.014f;
                env.fogColor = {0.14f, 0.06f, 0.22f};
                env.rainWetness = 0.65f;
                env.bloomIntensity = 0.28f;
                env.chromaticAberration = 0.22f;
                env.lensFlare = 0.55f;
                env.filmGrain = 0.10f;
                env.exposure = 1.15f;
                break;
            case EnvironmentPreset::FoggyHorror:
                env.timeOfDayHours = 21.5f;
                env.skyZenithColor = {0.03f, 0.04f, 0.05f};
                env.skyHorizonColor = {0.11f, 0.13f, 0.14f};
                env.cloudCoverage = 0.65f;
                env.fogDensity = 0.045f;
                env.fogColor = {0.14f, 0.16f, 0.17f};
                env.rainWetness = 0.35f;
                env.bloomIntensity = 0.08f;
                env.chromaticAberration = 0.12f;
                env.lensFlare = 0.0f;
                env.filmGrain = 0.16f;
                env.exposure = 0.85f;
                break;
        }
    });
    statusBar()->showMessage(tr("Applied environment preset"), 2500);
}

} // namespace lumora::editor

