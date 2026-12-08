// Drives the real Hub and Editor widgets (offscreen QPA). Rendering is not exercised here
// (the offscreen platform has no Vulkan surfaces); see RendererTests for GPU coverage.
#include "TestUtils.hpp"

#include "assets/AssetLibrary.hpp"
#include "collab/CollabClient.hpp"
#include "collab/CollabServer.hpp"
#include "common/AppContext.hpp"
#include "common/ProjectUi.hpp"
#include "common/VulkanViewport.hpp"
#include "editor/Commands.hpp"
#include "editor/EditorContext.hpp"
#include "editor/EditorWindow.hpp"
#include "editor/InspectorPanel.hpp"
#include "editor/LandscapeEditorPanel.hpp"
#include "editor/TilemapPalettePanel.hpp"
#include "editor/MaterialEditor.hpp"
#include "editor/McpServer.hpp"
#include "editor/ProfilerPanel.hpp"
#include "hub/HubWindow.hpp"
#include "main/Application.hpp"
#include "project/Project.hpp"
#include "renderer/Renderer.hpp"
#include "scene/Scene.hpp"
#include "scene/ScenePatch.hpp"
#include "scene/SceneSerializer.hpp"
#include "runtime/Simulation.hpp"

#include <QApplication>
#include <QBuffer>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QHostAddress>
#include <QPointer>
#include <QTcpSocket>
#include <QThread>
#include <QAction>
#include <QDockWidget>
#include <QEnterEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QLineEdit>
#include <QSettings>
#include <QToolButton>
#include <QTreeWidget>
#include <QUndoStack>

using namespace lumora;

namespace {

void processEvents() {
    for (int i = 0; i < 5; ++i) QApplication::processEvents();
}

bool waitFor(const std::function<bool()>& done, int timeoutMs = 5000) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeoutMs) return false;
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(1);
    }
    return true;
}

entt::entity findNamed(const Scene& scene, std::string_view name) {
    entt::entity found = entt::null;
    scene.forEachDepthFirst([&](entt::entity e, int) {
        if (scene.nameOf(e) == name) found = e;
    });
    return found;
}

class EditorUiTest : public ::testing::Test {
protected:
    void SetUp() override {
        auto created = Project::create(dir_.path() / "Demo", "Demo", ProjectTemplate::BasicScene);
        ASSERT_TRUE(created.has_value()) << created.error().message;
        descriptor_ = app::toQString(created->descriptorPath());
        context_ = std::make_unique<app::AppContext>(app::AppOptions{});
        application_ = std::make_unique<app::Application>(*context_);
    }
    void TearDown() override {
        if (auto* editor = application_ ? application_->editor() : nullptr) {
            editor->context().setDirty(false);  // no save prompt
        }
        application_.reset();
        context_.reset();
    }

    editor::EditorWindow* openEditor() {
        EXPECT_TRUE(application_->openEditor(descriptor_));
        processEvents();
        return application_->editor();
    }

    test::TempDir dir_;
    QString descriptor_;
    std::unique_ptr<app::AppContext> context_;
    std::unique_ptr<app::Application> application_;
};

} // namespace

TEST_F(EditorUiTest, HubToEditorTransitionInOneProcess) {
    application_->showHub();
    processEvents();
    ASSERT_NE(application_->hub(), nullptr);
    EXPECT_TRUE(application_->hub()->isVisible());

    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    EXPECT_TRUE(editor->isVisible());
    processEvents();
    EXPECT_EQ(application_->hub(), nullptr) << "hub closes once the editor is open";
    EXPECT_EQ(editor->project().name(), "Demo");
    ASSERT_NE(editor->editScene(), nullptr);
    EXPECT_GT(editor->editScene()->entityCount(), 3u);

    // Recent projects were updated.
    ASSERT_FALSE(context_->recentProjects().entries().empty());
    EXPECT_EQ(context_->recentProjects().entries().front().name, "Demo");

    // Closing the project returns to the hub.
    application_->closeEditor();
    processEvents();
    ASSERT_NE(application_->hub(), nullptr);
    EXPECT_TRUE(application_->hub()->isVisible());
}

TEST_F(EditorUiTest, OpeningInvalidProjectFallsBackToHub) {
    // QMessageBox would block; the error path is exercised through Project::load directly.
    EXPECT_FALSE(Project::load(dir_.path() / "missing").has_value());
}

TEST_F(EditorUiTest, HierarchyReflectsCreateRenameDelete) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor::EditorContext& ctx = editor->context();
    auto* tree = editor->findChild<QTreeWidget*>();
    ASSERT_NE(tree, nullptr);
    auto countItems = [&] {
        int n = 0;
        for (QTreeWidgetItemIterator it(tree); *it; ++it) ++n;
        return n;
    };
    const int before = countItems();
    EXPECT_EQ(before, static_cast<int>(editor->editScene()->entityCount()));

    const entt::entity e = ctx.createEntity(QStringLiteral("Probe"), [](Scene& s, entt::entity id) {
        s.registry().emplace<MeshRendererComponent>(id);
    });
    processEvents();
    EXPECT_EQ(countItems(), before + 1);
    EXPECT_EQ(ctx.selectedEntity(), e) << "new entities are selected";
    EXPECT_TRUE(ctx.isDirty());
    ASSERT_NE(tree->currentItem(), nullptr);
    EXPECT_EQ(tree->currentItem()->text(0), QStringLiteral("Probe"));

    ctx.renameEntity(editor->editScene()->uuidOf(e), QStringLiteral("Renamed"));
    processEvents();
    EXPECT_EQ(editor->editScene()->nameOf(e), "Renamed");
    EXPECT_EQ(tree->currentItem()->text(0), QStringLiteral("Renamed"));

    ctx.duplicateSelected();
    processEvents();
    EXPECT_EQ(countItems(), before + 2);
    ctx.deleteSelected();
    processEvents();
    EXPECT_EQ(countItems(), before + 1);
    EXPECT_EQ(ctx.selectedEntity(), entt::entity{entt::null});
}

TEST_F(EditorUiTest, ReparentAndSaveRoundTrip) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor::EditorContext& ctx = editor->context();
    Scene& scene = *editor->editScene();

    const entt::entity parent = ctx.createEntity(QStringLiteral("Parent"));
    const entt::entity child = ctx.createEntity(QStringLiteral("Child"));
    ASSERT_TRUE(ctx.reparent(scene.uuidOf(child), scene.uuidOf(parent), -1));
    EXPECT_EQ(scene.parentOf(child), parent);
    scene.registry().get<TransformComponent>(child).position = {1.0f, 2.0f, 3.0f};

    ASSERT_TRUE(editor->saveScene());
    EXPECT_FALSE(ctx.isDirty());
    auto loaded = SceneSerializer::load(app::toPath(editor->scenePath()));
    ASSERT_TRUE(loaded.has_value()) << loaded.error().message;
    const entt::entity loadedChild = (*loaded)->findByUuid(scene.uuidOf(child));
    ASSERT_NE(loadedChild, entt::entity{entt::null});
    EXPECT_EQ((*loaded)->uuidOf((*loaded)->parentOf(loadedChild)), scene.uuidOf(parent));
    EXPECT_EQ((*loaded)->registry().get<TransformComponent>(loadedChild).position, glm::vec3(1.0f, 2.0f, 3.0f));
}

TEST_F(EditorUiTest, PlayModeRunsOnACopyAndStopRestores) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor::EditorContext& ctx = editor->context();
    Scene* editScene = editor->editScene();
    // The BasicScene template has a cube with a RotatorComponent.
    entt::entity spinner = entt::null;
    for (auto [e, rot] : editScene->registry().view<RotatorComponent>().each()) spinner = e;
    ASSERT_NE(spinner, entt::entity{entt::null});
    const Uuid spinnerId = editScene->uuidOf(spinner);
    const glm::vec3 before = editScene->registry().get<TransformComponent>(spinner).rotationDeg;

    editor->play();
    EXPECT_TRUE(editor->isPlaying());
    EXPECT_TRUE(ctx.isPlaying());
    ASSERT_NE(ctx.scene(), editScene) << "play mode simulates a clone";

    // Advance the simulation through the same path the viewport uses.
    Scene* playScene = ctx.scene();
    Simulation sim(*playScene);
    for (int i = 0; i < 30; ++i) sim.step();
    const entt::entity playSpinner = playScene->findByUuid(spinnerId);
    EXPECT_NE(playScene->registry().get<TransformComponent>(playSpinner).rotationDeg, before);

    editor->togglePause();
    EXPECT_TRUE(editor->isPaused());
    editor->stop();
    EXPECT_FALSE(editor->isPlaying());
    EXPECT_EQ(ctx.scene(), editScene);
    EXPECT_EQ(editScene->registry().get<TransformComponent>(spinner).rotationDeg, before)
        << "play-mode changes never leak into the edited scene";
    EXPECT_FALSE(ctx.isDirty());
}

TEST_F(EditorUiTest, InspectorBuildsSectionsFromReflection) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor->resize(1600, 960);
    Scene& scene = *editor->editScene();
    entt::entity cube = entt::null;
    for (auto [e, rot] : scene.registry().view<RotatorComponent>().each()) cube = e;
    ASSERT_NE(cube, entt::entity{entt::null});
    editor->context().select(scene.uuidOf(cube));
    processEvents();

    QStringList sections;
    for (QToolButton* b : editor->findChildren<QToolButton*>()) {
        if (b->objectName() == QLatin1String("sectionTitle") && b->isVisible()) sections << b->text();
    }
    EXPECT_TRUE(sections.contains(QStringLiteral("Transform"))) << sections.join(',').toStdString();
    EXPECT_TRUE(sections.contains(QStringLiteral("Mesh Renderer")));
    EXPECT_TRUE(sections.contains(QStringLiteral("Rotator")));
    EXPECT_FALSE(sections.contains(QStringLiteral("Light")));

    if (const QString dir = qEnvironmentVariable("LUMORA_TEST_SNAPSHOT_DIR"); !dir.isEmpty()) {
        editor->grab().save(dir + QStringLiteral("/inspector.png"));
    }
}

TEST_F(EditorUiTest, UndoRedoStructuralEdits) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor::EditorContext& ctx = editor->context();
    Scene& scene = *editor->editScene();
    const std::size_t initial = scene.entityCount();
    EXPECT_FALSE(ctx.isDirty());

    const entt::entity e = ctx.createEntity(QStringLiteral("Undoable"));
    const Uuid id = scene.uuidOf(e);
    EXPECT_EQ(scene.entityCount(), initial + 1);
    EXPECT_TRUE(ctx.isDirty());

    ctx.undoStack().undo();
    EXPECT_EQ(scene.entityCount(), initial);
    EXPECT_EQ(scene.findByUuid(id), entt::entity{entt::null});
    EXPECT_FALSE(ctx.isDirty()) << "undoing back to the saved state is clean";
    EXPECT_FALSE(ctx.selectedUuid().isValid()) << "selection of a removed entity is cleared";

    ctx.undoStack().redo();
    EXPECT_EQ(scene.entityCount(), initial + 1);
    EXPECT_NE(scene.findByUuid(id), entt::entity{entt::null}) << "redo restores the same UUID";

    // Delete a subtree with components, then undo restores everything.
    entt::entity props = entt::null;
    for (entt::entity root : scene.roots()) {
        if (scene.nameOf(root) == "Props") props = root;
    }
    ASSERT_NE(props, entt::entity{entt::null});
    const Uuid propsId = scene.uuidOf(props);
    const std::size_t children = scene.childrenOf(props).size();
    ctx.select(propsId);
    ctx.deleteSelected();
    EXPECT_EQ(scene.findByUuid(propsId), entt::entity{entt::null});
    ctx.undoStack().undo();
    const entt::entity restored = scene.findByUuid(propsId);
    ASSERT_NE(restored, entt::entity{entt::null});
    EXPECT_EQ(scene.childrenOf(restored).size(), children);

    // Rejected re-parent (cycle) records nothing.
    const int depth = ctx.undoStack().index();
    EXPECT_FALSE(ctx.reparent(propsId, scene.uuidOf(scene.childrenOf(restored).front()), -1));
    EXPECT_EQ(ctx.undoStack().index(), depth);
}

TEST_F(EditorUiTest, FieldEditsMergeIntoOneUndoStep) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor::EditorContext& ctx = editor->context();
    Scene& scene = *editor->editScene();
    const entt::entity e = scene.roots().front();
    const Uuid id = scene.uuidOf(e);
    const ComponentDesc& transform = *ComponentRegistry::builtin().find("Transform");
    const FieldDesc& position = *transform.findField("position");
    const glm::vec3 original = scene.registry().get<TransformComponent>(e).position;

    // Scrubbing produces a burst of edits to the same field.
    for (int i = 1; i <= 5; ++i) {
        ctx.setField(id, transform, position, FieldValue(original + glm::vec3(static_cast<float>(i), 0.0f, 0.0f)));
    }
    EXPECT_EQ(scene.registry().get<TransformComponent>(e).position.x, original.x + 5.0f);
    EXPECT_EQ(ctx.undoStack().count(), 1) << "consecutive edits of one field merge";
    ctx.undoStack().undo();
    EXPECT_EQ(scene.registry().get<TransformComponent>(e).position, original);

    // Environment edits are undoable too.
    const float exposure = scene.environment().exposure;
    ctx.setEnvironment(QStringLiteral("Exposure"), [](EnvironmentSettings& env) { env.exposure = 3.0f; });
    EXPECT_FLOAT_EQ(scene.environment().exposure, 3.0f);
    ctx.undoStack().undo();
    EXPECT_FLOAT_EQ(scene.environment().exposure, exposure);
}

TEST_F(EditorUiTest, PlayModeEditsAreNotRecorded) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor::EditorContext& ctx = editor->context();
    editor->play();
    ctx.createEntity(QStringLiteral("Transient"));
    EXPECT_EQ(ctx.undoStack().count(), 0);
    editor->stop();
    EXPECT_FALSE(ctx.isDirty());
}

TEST_F(EditorUiTest, KeyboardReachingTheMainWindowFliesTheViewportCamera) {
    // On Wayland the embedded viewport never gets keyboard focus: keys arrive at the top-level
    // window. While the viewport is hovered (or was clicked) it must still take WASD.
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    app::VulkanViewport* viewport = nullptr;
    for (QWindow* w : QGuiApplication::allWindows()) {
        if (auto* v = qobject_cast<app::VulkanViewport*>(w)) viewport = v;
    }
    ASSERT_NE(viewport, nullptr);
    QWindow* top = editor->windowHandle();
    ASSERT_NE(top, nullptr);
    EXPECT_EQ(qobject_cast<QLineEdit*>(QApplication::focusWidget()), nullptr)
        << "the editor must not open with a text field holding the keyboard";

    auto send = [&](QEvent::Type type, int key) {
        QKeyEvent e(type, key, Qt::NoModifier);
        return QCoreApplication::sendEvent(top, &e);
    };

    // Not engaged: keys belong to the widgets.
    send(QEvent::KeyPress, Qt::Key_W);
    EXPECT_FALSE(viewport->input().isDown(Key::W));
    send(QEvent::KeyRelease, Qt::Key_W);

    QEnterEvent enter(QPointF(10, 10), QPointF(10, 10), QPointF(10, 10));
    QCoreApplication::sendEvent(viewport, &enter);
    send(QEvent::KeyPress, Qt::Key_W);
    EXPECT_TRUE(viewport->input().isDown(Key::W));
    send(QEvent::KeyRelease, Qt::Key_W);
    EXPECT_FALSE(viewport->input().isDown(Key::W));

    // Gizmo tools live on 1/2/3 (E flies up).
    QAction* rotate = nullptr;
    for (QAction* a : editor->findChildren<QAction*>()) {
        if (a->text() == QStringLiteral("Rotate (2)")) rotate = a;
    }
    ASSERT_NE(rotate, nullptr);
    send(QEvent::KeyPress, Qt::Key_2);
    EXPECT_TRUE(rotate->isChecked());

    // Leaving the viewport releases held keys so nothing stays stuck.
    send(QEvent::KeyPress, Qt::Key_D);
    EXPECT_TRUE(viewport->input().isDown(Key::D));
    QEvent leave(QEvent::Leave);
    QCoreApplication::sendEvent(viewport, &leave);
    EXPECT_FALSE(viewport->input().isDown(Key::D));
    send(QEvent::KeyPress, Qt::Key_S);
    EXPECT_FALSE(viewport->input().isDown(Key::S));
    send(QEvent::KeyRelease, Qt::Key_S);

    // Typing in a text field never moves the camera, even with the pointer over the viewport.
    auto* field = editor->findChild<QLineEdit*>();
    ASSERT_NE(field, nullptr);
    field->setFocus();
    processEvents();
    ASSERT_EQ(QApplication::focusWidget(), field);
    QCoreApplication::sendEvent(viewport, &enter);
    send(QEvent::KeyPress, Qt::Key_A);
    EXPECT_FALSE(viewport->input().isDown(Key::A));
}

TEST_F(EditorUiTest, TwoEditorsShareASceneLive) {
    editor::EditorWindow* host = openEditor();
    ASSERT_NE(host, nullptr);
    ASSERT_TRUE(host->startHosting({0, QStringLiteral("Host"), {}, {}}).has_value());
    ASSERT_TRUE(waitFor([&] { return host->inSession(); }));

    // A guest editor with a project of its own joins over loopback.
    auto guestProject = Project::create(dir_.path() / "Guest", "Guest", ProjectTemplate::Empty);
    ASSERT_TRUE(guestProject.has_value()) << guestProject.error().message;
    editor::EditorWindow guest(*context_, std::move(*guestProject));
    auto client = std::make_unique<collab::CollabClient>();
    collab::CollabClient* raw = client.get();
    QObject::connect(raw, &collab::CollabClient::joined, &guest, [&](const nlohmann::json& scene, quint64 seq) {
        guest.attachSession(std::move(client), scene, seq);  // synchronously, like Application
    });
    raw->connectTo({QStringLiteral("127.0.0.1"), host->sessionServer()->port(), host->sessionServer()->fingerprint()},
                   QStringLiteral("Guest"), {});
    ASSERT_TRUE(waitFor([&] { return guest.inSession(); }));
    EXPECT_EQ(SceneSerializer::toJson(*guest.editScene()), SceneSerializer::toJson(*host->editScene()));

    // Host creates, guest renames, host undoes its creation: everyone follows.
    host->context().createEntity(QStringLiteral("Shared Cube"));
    ASSERT_TRUE(waitFor([&] { return findNamed(*guest.editScene(), "Shared Cube") != entt::null; }));
    EXPECT_TRUE(guest.context().isDirty());
    const Uuid cube = guest.editScene()->uuidOf(findNamed(*guest.editScene(), "Shared Cube"));
    guest.context().renameEntity(cube, QStringLiteral("Guest's Cube"));
    ASSERT_TRUE(waitFor([&] { return findNamed(*host->editScene(), "Guest's Cube") != entt::null; }));

    // Both cameras are visible to the other side.
    ASSERT_TRUE(waitFor([&] {
        for (const auto& [id, p] : host->sessionClient()->participants()) {
            if (p.name == QStringLiteral("Guest") && p.hasPose) return true;
        }
        return false;
    }));

    host->context().undoStack().undo();  // the host undoes its creation; the guest's rename goes with it
    ASSERT_TRUE(waitFor([&] { return findNamed(*guest.editScene(), "Guest's Cube") == entt::null; }));

    guest.leaveSession();
    ASSERT_TRUE(waitFor([&] { return host->sessionClient()->participants().size() == 1; }));
    host->leaveSession();
    EXPECT_FALSE(host->inSession());
}

TEST_F(EditorUiTest, PointerPassThroughReachesTheViewport) {
    // On Wayland the viewport lets the pointer through to its container (so the cursor can be
    // locked on the main surface); the container's mouse events must drive the viewport.
    qputenv("LUMORA_POINTER_PASSTHROUGH", "1");
    editor::EditorWindow* editor = openEditor();
    qunsetenv("LUMORA_POINTER_PASSTHROUGH");
    ASSERT_NE(editor, nullptr);
    app::VulkanViewport* viewport = nullptr;
    for (QWindow* w : QGuiApplication::allWindows()) {
        if (auto* v = qobject_cast<app::VulkanViewport*>(w)) viewport = v;
    }
    ASSERT_NE(viewport, nullptr);
    EXPECT_TRUE(viewport->flags().testFlag(Qt::WindowTransparentForInput));
    QWidget* container = nullptr;
    for (QWidget* w : editor->findChildren<QWidget*>()) {
        if (QString::fromLatin1(w->metaObject()->className()) == QLatin1String("QWindowContainer")) container = w;
    }
    ASSERT_NE(container, nullptr);

    const QPointF at(40, 30);
    QMouseEvent press(QEvent::MouseButtonPress, at, container->mapToGlobal(at), Qt::RightButton, Qt::RightButton,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(container, &press);
    EXPECT_TRUE(viewport->input().isDown(MouseButton::Right)) << "right press reached the viewport";
    EXPECT_EQ(container->cursor().shape(), Qt::BlankCursor) << "the cursor hides while looking";
    QMouseEvent release(QEvent::MouseButtonRelease, at, container->mapToGlobal(at), Qt::RightButton, Qt::NoButton,
                        Qt::NoModifier);
    QCoreApplication::sendEvent(container, &release);
    EXPECT_FALSE(viewport->input().isDown(MouseButton::Right));
    EXPECT_NE(container->cursor().shape(), Qt::BlankCursor);

    // Hovering the container engages the keyboard like hovering the viewport itself.
    QEnterEvent enter(at, at, container->mapToGlobal(at));
    QCoreApplication::sendEvent(container, &enter);
    QKeyEvent w(QEvent::KeyPress, Qt::Key_W, Qt::NoModifier);
    QCoreApplication::sendEvent(editor->windowHandle(), &w);
    EXPECT_TRUE(viewport->input().isDown(Key::W));
    QKeyEvent wUp(QEvent::KeyRelease, Qt::Key_W, Qt::NoModifier);
    QCoreApplication::sendEvent(editor->windowHandle(), &wUp);
}

// ---- Content Browser and code editor ---------------------------------------------------------

#include "editor/CodeEditorPanel.hpp"
#include <QDir>
#include "editor/ContentBrowserPanel.hpp"

#include <QListView>
#include <QListWidget>
#include <QPushButton>
#include <QTreeView>

#include <fstream>

TEST(ContentBrowser, ShowsTheWholeProjectAndOpensFiles) {
    test::TempDir dir;
    const auto root = dir.path();
    std::filesystem::create_directories(root / "Content" / "Models");
    std::filesystem::create_directories(root / "Scripts");
    std::filesystem::create_directories(root / "Saved" / "Cache");
    std::ofstream(root / "Scripts" / "Game.lua") << "return {}\n";
    editor::ContentBrowserPanel browser(app::toQString(root));
    EXPECT_EQ(browser.currentFolder(), app::toQString(root / "Content")) << "starts in Content";
    browser.navigate(app::toQString(root / "Content" / "Models"));
    EXPECT_TRUE(browser.currentFolder().endsWith(QStringLiteral("Content/Models")));
    browser.navigate(QStringLiteral("/"));  // outside the project
    EXPECT_EQ(browser.currentFolder(), app::toQString(root)) << "never leaves the project";

    // Double-clicking a Lua script asks for the code editor.
    QStringList code;
    QObject::connect(&browser, &editor::ContentBrowserPanel::openCodeRequested, [&](const QString& p) { code << p; });
    browser.navigate(app::toQString(root / "Scripts"));
    auto* view = browser.findChild<QListView*>(QStringLiteral("contentBrowserFileList"));
    ASSERT_NE(view, nullptr);
    QModelIndex script;
    const bool listed = waitFor([&] {  // the file model fills in on a worker thread
        const QModelIndex rootIndex = view->rootIndex();
        for (int r = 0; r < view->model()->rowCount(rootIndex); ++r) {
            const QModelIndex idx = view->model()->index(r, 0, rootIndex);
            if (idx.data().toString() == QStringLiteral("Game.lua")) script = idx;
        }
        return script.isValid();
    });
    ASSERT_TRUE(listed);
    emit view->activated(script);
    ASSERT_EQ(code.size(), 1);
    EXPECT_TRUE(code.front().endsWith(QStringLiteral("Scripts/Game.lua")));

    // The folder tree hides the editor's Saved/ folder.
    auto* tree = browser.findChild<QTreeView*>();
    ASSERT_NE(tree, nullptr);
    const auto topFolders = [&] {
        QStringList names;
        for (int r = 0; r < tree->model()->rowCount(tree->rootIndex()); ++r)
            names << tree->model()->index(r, 0, tree->rootIndex()).data().toString();
        return names;
    };
    ASSERT_TRUE(waitFor([&] { return topFolders().contains(QStringLiteral("Scripts")); })) << "the tree fills in";
    EXPECT_FALSE(topFolders().contains(QStringLiteral("Saved")));
}

TEST(CodeEditor, EditsSavesChecksLuaSyntaxAndHasNoBuildButton) {
    test::TempDir dir;
    const auto file = dir.path() / "Game.lua";
    std::ofstream(file) << "local G = Behaviour:extend()\nreturn G\n";
    editor::CodeEditorPanel panel;
    // The Build Scripts button is gone (Lua & Visual Scripting need no compilation).
    for (QPushButton* btn : panel.findChildren<QPushButton*>()) {
        EXPECT_FALSE(btn->text().contains(QStringLiteral("Build"), Qt::CaseInsensitive)) << btn->text().toStdString();
    }
    editor::CodeEdit* edit = panel.openFile(QString::fromStdString(file.string()));
    ASSERT_NE(edit, nullptr);
    EXPECT_EQ(panel.openFile(QString::fromStdString(file.string())), edit) << "a file opens once";
    EXPECT_EQ(panel.openFileCount(), 1);
    EXPECT_EQ(panel.diagnosticCount(), 0);
    EXPECT_TRUE(edit->toPlainText().contains(QStringLiteral("return G")));

    edit->moveCursor(QTextCursor::End);
    edit->insertPlainText(QStringLiteral("-- changed\n"));
    EXPECT_TRUE(panel.hasUnsavedChanges());
    QKeyEvent save(QEvent::KeyPress, Qt::Key_S, Qt::ControlModifier);
    QCoreApplication::sendEvent(edit, &save);
    EXPECT_FALSE(panel.hasUnsavedChanges());
    EXPECT_EQ(panel.diagnosticCount(), 0);
    {
        std::ifstream in(file);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        EXPECT_NE(text.find("-- changed"), std::string::npos) << "Ctrl+S wrote the file";
    }

    // A Pluto syntax error shows up in diagnostics on save and clicking it jumps to the line.
    edit->setPlainText(QStringLiteral("local G = Behaviour:extend()\nlocal broken = (\nreturn G\n"));
    QCoreApplication::sendEvent(edit, &save);
    EXPECT_GE(panel.diagnosticCount(), 1);
    EXPECT_GE(panel.errorCount(), 1);
    auto* list = panel.findChild<QListWidget*>(QStringLiteral("plutoDiagnostics"));
    ASSERT_NE(list, nullptr);
    ASSERT_NE(list->item(0), nullptr);
    emit list->itemActivated(list->item(0));
    EXPECT_GE(edit->textCursor().blockNumber(), 1);

    // Breakpoint toggling & paused debugger inspection UI.
    edit->toggleBreakpoint(2);
    EXPECT_TRUE(edit->breakpoints().contains(2));
    EXPECT_TRUE(pluto_debug::breakpoints(pluto_debug::keyOf(file)).contains(2));
    pluto_debug::PauseState pause;
    pause.file = pluto_debug::keyOf(file);
    pause.line = 2;
    pause.locals = {{"dt", "number", "0.016"}};
    pause.selfFields = {{"speed", "number", "5"}};
    pause.stack = {{pause.file, "update", 2}};
    panel.setDebugPaused(pause);
    EXPECT_TRUE(panel.isDebugPaused());
    EXPECT_EQ(edit->pausedLine(), 2);
    panel.clearDebugPaused();
    EXPECT_FALSE(panel.isDebugPaused());
    EXPECT_EQ(edit->pausedLine(), 0);
    pluto_debug::clearBreakpoints();
}

TEST(CodeEditor, PlutoTypeCheckerSquigglesAutocompleteAndStrictToggle) {
    test::TempDir dir;
    std::filesystem::create_directories(dir.path() / "Scripts");
    std::ofstream(dir.path() / "Scripts" / "helpers.pluto")
        << "local M = {}\nfunction M.double(x)\n    return x * 2\nend\nreturn M\n";
    const auto file = dir.path() / "Scripts" / "Player.pluto";
    std::ofstream(file) << "local helpers = require(\"helpers\")\n"
                           "local Player = Pluto.extend()\n"
                           "function Player:update(dt)\n"
                           "    local v = vec3(1, 2, 3)\n"
                           "    local d = helpers.double(v:length() + dt)\n"
                           "    self:moveBy(vec3(d, 0, 0))\n"
                           "end\n"
                           "return Player\n";

    editor::CodeEditorPanel panel;
    panel.setProjectRoot(app::toQString(dir.path()));
    editor::CodeEdit* edit = panel.openFile(app::toQString(file));
    ASSERT_NE(edit, nullptr);
    EXPECT_EQ(panel.errorCount(), 0) << "valid Pluto script passes syntax checking";

    // Syntax error produces inline diagnostic squiggle + errorCount >= 1.
    edit->setPlainText(QStringLiteral("local a = 1\nlocal x = )\nreturn x\n"));
    EXPECT_FALSE(panel.checkSyntax(edit));
    EXPECT_GE(panel.errorCount(), 1);
    ASSERT_FALSE(edit->diagnostics().empty());
    EXPECT_EQ(edit->diagnostics().front().line, 2);

    // Pluto autocomplete & hover query via analyzer.
    const std::string src = "local s = Pluto.\n";
    const auto completions = panel.analyzer().complete(file.string(), src, 1, 18);
    bool sawSignal = false;
    for (const auto& c : completions) {
        if (c.label == "Signal") sawSignal = true;
    }
    EXPECT_TRUE(sawSignal) << "Pluto analyzer autocomplete should suggest Pluto.Signal";

    const std::string hoverSrc = "local s = Pluto.Signal.new()\n";
    const auto ty = panel.analyzer().hoverType(file.string(), hoverSrc, 1, 13);
    ASSERT_TRUE(ty.has_value());
    EXPECT_NE(ty->find("Pluto"), std::string::npos);
}

TEST(CodeEditor, PlutoDefinitionsMatchPreludeAndStrictTypecheck) {
    editor::PlutoAnalyzer analyzer;
    ASSERT_TRUE(analyzer.definitionsLoaded());

    const std::string validPluto = R"lua(
local Demo = Pluto.extend()
function Demo:start()
    local a = vec3(1, 2, 3)
    local b = a + vec3.up()
    self:setPosition(b)
    self.sig = Pluto.Signal.new()
end
return Demo
)lua";
    const auto validDiags = analyzer.analyze("Valid.pluto", validPluto);
    EXPECT_TRUE(validDiags.empty());

    const auto badDiags = analyzer.analyze("Broken.pluto", "local x = (\nreturn x\n");
    ASSERT_FALSE(badDiags.empty());
    EXPECT_TRUE(badDiags.front().isError);
}

#include "editor/ScriptApiCatalog.hpp"

#include <QAbstractItemView>
#include <QFile>
#include <QCompleter>
#include <QRegularExpression>

TEST(CodeEditor, CompletionCatalogCoversLuaApi) {
    QSet<QString> behaviours;
    for (const auto& entry : editor::scriptApi()) {
        if (entry.scope == editor::ScriptApiEntry::Scope::Behaviour) behaviours.insert(QString::fromLatin1(entry.name));
    }
    for (const char* expected : {"extend", "start", "update", "position", "setPosition", "moveBy", "keyDown", "openUi", "raycast"}) {
        EXPECT_TRUE(behaviours.contains(QString::fromLatin1(expected))) << expected;
    }
    EXPECT_GT(behaviours.size(), 80);
}

TEST(CodeEditor, CompletesTheScriptingApiWhileTyping) {
    test::TempDir dir;
    const auto file = dir.path() / "Game.lua";
    std::ofstream(file) << "function B:update(dt)\n";
    editor::CodeEditorPanel panel;
    panel.resize(800, 500);
    panel.show();
    editor::CodeEdit* edit = panel.openFile(QString::fromStdString(file.string()));
    ASSERT_NE(edit, nullptr);
    edit->moveCursor(QTextCursor::End);
    auto type = [&](const QString& text) {
        for (QChar c : text) {
            QKeyEvent press(QEvent::KeyPress, c == QLatin1Char('\n') ? Qt::Key_Return : 0, Qt::NoModifier,
                            QString(c));
            QCoreApplication::sendEvent(edit, &press);
        }
    };
    auto offered = [&] {
        QStringList words;
        QAbstractItemModel* model = edit->completer()->completionModel();
        for (int i = 0; i < model->rowCount(); ++i) words << model->index(i, 0).data(Qt::UserRole + 1).toString();
        return words;
    };
    QCompleter* completer = edit->completer();

    type(QStringLiteral("self:setPo"));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("setPosition")));
    EXPECT_TRUE(offered().contains(QStringLiteral("setPositionOf")));
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QCoreApplication::sendEvent(completer->popup(), &enter);
    EXPECT_TRUE(edit->toPlainText().endsWith(QStringLiteral("self:setPosition()")));
    type(QStringLiteral("v"));
    EXPECT_TRUE(edit->toPlainText().endsWith(QStringLiteral("self:setPosition(v)"))) << "the cursor went between the parentheses";

    edit->moveCursor(QTextCursor::End);
    type(QStringLiteral("\nself:keyDown(\""));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("Space")));
    EXPECT_FALSE(offered().contains(QStringLiteral("position"))) << "only keys inside keyDown(\"...\")";
    type(QStringLiteral("Spa"));
    EXPECT_EQ(offered(), QStringList{QStringLiteral("Space")});

    type(QStringLiteral("\")\nhit."));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("normal")));
    EXPECT_TRUE(offered().contains(QStringLiteral("x")));

    type(QStringLiteral("\nlocal a = 1."));
    EXPECT_FALSE(completer->popup()->isVisible()) << "no members after a number";
    type(QStringLiteral("5 -- pos"));
    EXPECT_FALSE(completer->popup()->isVisible()) << "nothing in Lua comments";

    QKeyEvent ctrlSpace(QEvent::KeyPress, Qt::Key_Space, Qt::ControlModifier);
    type(QStringLiteral("\nlocal myVariable = 1\nmyV"));
    EXPECT_TRUE(offered().contains(QStringLiteral("myVariable")));
    QCoreApplication::sendEvent(edit, &ctrlSpace);
    EXPECT_TRUE(completer->popup()->isVisible());

    // Dynamic Tags, UI widgets, Physics Layers, AudioBus, and Pluto.* framework completions
    panel.setDynamicProviders(
        [] { return QStringList{QStringLiteral("Player"), QStringLiteral("BossEnemy")}; },
        [] { return QStringList{QStringLiteral("StartButton"), QStringLiteral("ScoreLabel")}; },
        [] { return QStringList{QStringLiteral("Default"), QStringLiteral("Player"), QStringLiteral("Water")}; });

    type(QStringLiteral("\nself:findWithTag(\""));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("Player")));
    EXPECT_TRUE(offered().contains(QStringLiteral("BossEnemy")));

    type(QStringLiteral("Player\")\nself:setLayer(\""));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("Player")));
    EXPECT_TRUE(offered().contains(QStringLiteral("Water")));

    type(QStringLiteral("Water\")\nself:uiClicked(\""));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("StartButton")));
    EXPECT_TRUE(offered().contains(QStringLiteral("ScoreLabel")));

    type(QStringLiteral("StartButton\")\nself:setBusVolume(\"M"));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("Master")));
    EXPECT_TRUE(offered().contains(QStringLiteral("Music")));

    type(QStringLiteral("aster\", 1)\nPluto."));
    ASSERT_TRUE(completer->popup()->isVisible());
    EXPECT_TRUE(offered().contains(QStringLiteral("Signal")));
    EXPECT_TRUE(offered().contains(QStringLiteral("Tween")));
    EXPECT_TRUE(offered().contains(QStringLiteral("extend")));

    // Ctrl++ / Ctrl+- / Ctrl+Scroll zooms code editor font size
    const double initialPt = edit->font().pointSizeF();
    QKeyEvent zoomInKey(QEvent::KeyPress, Qt::Key_Plus, Qt::ControlModifier);
    QCoreApplication::sendEvent(edit, &zoomInKey);
    EXPECT_GT(edit->font().pointSizeF(), initialPt);
    QKeyEvent zoomOutKey(QEvent::KeyPress, Qt::Key_Minus, Qt::ControlModifier);
    QCoreApplication::sendEvent(edit, &zoomOutKey);
    EXPECT_DOUBLE_EQ(edit->font().pointSizeF(), initialPt);

    // Auto-close brackets/quotes, auto-end, Ctrl+/, Ctrl+D, and Tab snippets
    edit->setPlainText(QString());
    edit->moveCursor(QTextCursor::End);
    type(QStringLiteral("upd"));
    QKeyEvent tabKey(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
    QCoreApplication::sendEvent(edit, &tabKey);
    EXPECT_TRUE(edit->toPlainText().contains(QStringLiteral("function update(dt)")));
    EXPECT_TRUE(edit->toPlainText().contains(QStringLiteral("end")));

    type(QStringLiteral("print("));
    EXPECT_TRUE(edit->toPlainText().contains(QStringLiteral("print()")));

    QKeyEvent toggleComment(QEvent::KeyPress, Qt::Key_Slash, Qt::ControlModifier);
    QCoreApplication::sendEvent(edit, &toggleComment);
    EXPECT_TRUE(edit->toPlainText().contains(QStringLiteral("-- print()")));
    QCoreApplication::sendEvent(edit, &toggleComment);
    EXPECT_FALSE(edit->toPlainText().contains(QStringLiteral("-- print()")));
}

#include "assets/Material.hpp"
#include <QDir>
#include "editor/ContentBrowserPanel.hpp"
#include "editor/EditorViewportClient.hpp"
#include "editor/AddComponentMenu.hpp"
#include "editor/InspectorPanel.hpp"
#include "editor/GraphEditorPanel.hpp"
#include "editor/MaterialEditor.hpp"
#include "editor/SceneHierarchyPanel.hpp"

TEST_F(EditorUiTest, MaterialsAreCreatedEditedAndDroppedOnObjects) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor->resize(1600, 960);
    Scene& scene = *editor->editScene();
    entt::entity cube = entt::null;
    for (auto [e, rot] : scene.registry().view<RotatorComponent>().each()) cube = e;
    ASSERT_TRUE(cube != entt::null);
    const Uuid cubeId = scene.uuidOf(cube);

    // New → Material in the Content Browser: a default .lmat, shown in the Inspector.
    auto* browser = editor->findChild<editor::ContentBrowserPanel*>();
    auto* inspector = editor->findChild<editor::InspectorPanel*>();
    ASSERT_NE(browser, nullptr);
    ASSERT_NE(inspector, nullptr);
    const QString materials = app::toQString(editor->project().contentDir() / "Materials");
    QDir().mkpath(materials);
    browser->navigate(materials);
    const QString paint = browser->createMaterial(QStringLiteral("Paint"));
    ASSERT_FALSE(paint.isEmpty());
    ASSERT_TRUE(loadMaterial(app::toPath(paint)).has_value());
    processEvents();
    EXPECT_EQ(inspector->shownAsset(), paint);
    auto* materialEditor = inspector->findChild<editor::MaterialEditor*>();
    ASSERT_NE(materialEditor, nullptr);
    EXPECT_TRUE(materialEditor->isLoaded());
    {
        // Grouped fields up to glass, and the preview sphere above them (when a GPU renders it).
        QStringList labels;
        for (QLabel* l : materialEditor->findChildren<QLabel*>()) labels << l->text();
        for (const char* expected : {"Alpha", "Two Sided", "Occlusion Map", "Tiling U", "Clear Coat", "Transmission", "Glass"}) {
            EXPECT_TRUE(labels.contains(QString::fromLatin1(expected))) << expected;
        }
        EXPECT_NE(materialEditor->findChild<QLabel*>(QStringLiteral("materialPreview")), nullptr);
        if (context_->renderer() != nullptr) {
            EXPECT_FALSE(materialEditor->previewImage().isNull()) << "a sphere wearing it";
        }
    }
    EXPECT_EQ(browser->createMaterial(QStringLiteral("Paint")), QString()) << "never overwrites";

    // Dropped on the object under the cursor: one undo step.
    editor->viewportClient().camera().setPosition(glm::vec3(scene.worldMatrix(cube)[3]) + glm::vec3(0.0f, 1.0f, 4.0f));
    editor->viewportClient().camera().lookAt(glm::vec3(scene.worldMatrix(cube)[3]));
    editor->dropOnViewport({paint}, glm::vec2(0.0f));
    auto materialOf = [&] { return scene.registry().get<MeshRendererComponent>(scene.findByUuid(cubeId)).material; };
    EXPECT_EQ(materialOf(), "Content/Materials/Paint.lmat");
    editor->context().undoStack().undo();
    EXPECT_EQ(materialOf(), "");
    editor->context().undoStack().redo();
    EXPECT_EQ(materialOf(), "Content/Materials/Paint.lmat");

    // Selecting the object: its Inspector shows the shared material, the own colour is off.
    editor->context().select(cubeId);
    processEvents();
    EXPECT_TRUE(inspector->shownAsset().isEmpty());
    QStringList sections;
    for (QToolButton* b : inspector->findChildren<QToolButton*>()) {
        if (b->objectName() == QLatin1String("sectionTitle")) sections << b->text();
    }
    EXPECT_TRUE(sections.filter(QStringLiteral("Paint")).size() == 1) << sections.join(',').toStdString();
    EXPECT_NE(inspector->findChild<editor::MaterialEditor*>(), nullptr);

    // Dropped on an entity in the Hierarchy: the sun has no mesh, the floor gets it.
    entt::entity other = entt::null;
    for (auto [e, mesh] : scene.registry().view<MeshRendererComponent>().each()) {
        if (e != cube && mesh.material.empty()) other = e;
    }
    ASSERT_TRUE(other != entt::null);
    auto* hierarchy = editor->findChild<editor::SceneHierarchyPanel*>();
    ASSERT_NE(hierarchy, nullptr);
    emit hierarchy->tree()->filesDropped(scene.uuidOf(other), {paint});
    EXPECT_EQ(scene.registry().get<MeshRendererComponent>(other).material, "Content/Materials/Paint.lmat");

    // A material graph: created in the Content Browser, opened in the Material Graph panel,
    // dropped on the cube; the cube's Inspector offers to edit the graph, not fields that
    // would overwrite it.
    const QString rust = browser->createMaterialGraph(QStringLiteral("Rust"));
    ASSERT_FALSE(rust.isEmpty());
    processEvents();
    editor::GraphEditorPanel* materialGraph = nullptr;
    for (auto* p : editor->findChildren<editor::GraphEditorPanel*>()) {
        if (p->kind() == editor::GraphKind::Material) materialGraph = p;
    }
    ASSERT_NE(materialGraph, nullptr);
    EXPECT_EQ(materialGraph->file(), rust);
    EXPECT_EQ(materialGraph->nodeCount(), 1u);
    editor->dropOnViewport({rust}, glm::vec2(0.0f));
    EXPECT_EQ(materialOf(), "Content/Materials/Rust.lmgraph");
    editor->context().select(cubeId);
    processEvents();
    EXPECT_EQ(inspector->findChild<editor::MaterialEditor*>(), nullptr);
    auto* edit = inspector->findChild<QPushButton*>(QStringLiteral("editMaterialGraph"));
    ASSERT_NE(edit, nullptr);
    edit->click();
    processEvents();
    EXPECT_EQ(materialGraph->file(), rust);
}

TEST_F(EditorUiTest, ScriptsAreAddedFromTheInspectorAndDroppedOnObjects) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor->resize(1600, 960);
    Scene& scene = *editor->editScene();
    entt::entity cube = entt::null;
    for (auto [e, rot] : scene.registry().view<RotatorComponent>().each()) cube = e;
    ASSERT_TRUE(cube != entt::null);
    const Uuid cubeId = scene.uuidOf(cube);
    editor->context().select(cubeId);
    processEvents();

    // Add Component > Scripting > Script: the Inspector rebuilds (deleting the menu) - no crash.
    auto* inspector = editor->findChild<editor::InspectorPanel*>();
    ASSERT_NE(inspector, nullptr);
    QAction* scriptAction = nullptr;
    for (auto* menu : inspector->findChildren<editor::AddComponentMenu*>()) {
        for (QAction* a : menu->actions()) {
            if (a->menu() == nullptr || a->text() != QStringLiteral("Scripting")) continue;
            for (QAction* item : a->menu()->actions()) {
                if (item->text() == QStringLiteral("Script")) scriptAction = item;
            }
        }
    }
    ASSERT_NE(scriptAction, nullptr);
    scriptAction->trigger();
    processEvents();
    entt::entity e = scene.findByUuid(cubeId);
    ASSERT_TRUE(scene.registry().all_of<ScriptComponent>(e));
    EXPECT_FALSE(inspector->findChildren<editor::AddComponentMenu*>().isEmpty()) << "rebuilt";

    // A Lua script dropped on the object attaches its relative path; a .cpp file is rejected.
    const QString dir = app::toQString(editor->project().rootDir() / "Scripts");
    QDir().mkpath(dir);
    const QString spinner = dir + QStringLiteral("/Spinner.lua");
    {
        QFile f(spinner);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("local Spinner = Behaviour:extend()\nreturn Spinner\n");
    }
    auto* hierarchy = editor->findChild<editor::SceneHierarchyPanel*>();
    ASSERT_NE(hierarchy, nullptr);
    scene.registry().get<ScriptComponent>(e).parameters = "speed=3";
    emit hierarchy->tree()->filesDropped(cubeId, {spinner});
    processEvents();
    e = scene.findByUuid(cubeId);
    EXPECT_EQ(scene.registry().get<ScriptComponent>(e).behaviour, "Scripts/Spinner.lua");
    EXPECT_EQ(scene.registry().get<ScriptComponent>(e).parameters, "") << "another script's parameters dropped";
    editor->context().undoStack().undo();
    e = scene.findByUuid(cubeId);
    EXPECT_EQ(scene.registry().get<ScriptComponent>(e).behaviour, "");

    // On the object under the cursor in the viewport; C++ files are rejected (Lua & Visual Scripts only).
    editor->viewportClient().camera().setPosition(glm::vec3(scene.worldMatrix(e)[3]) + glm::vec3(0.0f, 1.0f, 4.0f));
    editor->viewportClient().camera().lookAt(glm::vec3(scene.worldMatrix(e)[3]));
    editor->dropOnViewport({spinner}, glm::vec2(0.0f));
    processEvents();
    e = scene.findByUuid(cubeId);
    EXPECT_EQ(scene.registry().get<ScriptComponent>(e).behaviour, "Scripts/Spinner.lua");
    const QString cppFile = dir + QStringLiteral("/Legacy.cpp");
    {
        QFile f(cppFile);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("int x = 1;\n");
    }
    EXPECT_FALSE(editor->attachScript(cubeId, cppFile));
    EXPECT_EQ(scene.registry().get<ScriptComponent>(scene.findByUuid(cubeId)).behaviour, "Scripts/Spinner.lua");

    // Visual scripts (.lgraph) also attach cleanly.
    const QString graph = dir + QStringLiteral("/Logic.lgraph");
    {
        QFile f(graph);
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write("{\"version\":1,\"nodes\":[],\"links\":[]}\n");
    }
    EXPECT_TRUE(editor->attachScript(cubeId, graph));
    EXPECT_EQ(scene.registry().get<ScriptComponent>(scene.findByUuid(cubeId)).behaviour, "Scripts/Logic.lgraph");
}

#include "common/Gamepad.hpp"

TEST(Gamepad, DeadZoneIsRadialAndRescaled) {
    float x = 0.1f, y = 0.05f;
    app::GamepadReader::applyDeadZone(x, y, 0.15f);
    EXPECT_EQ(x, 0.0f);
    EXPECT_EQ(y, 0.0f);
    x = 1.0f;
    y = 0.0f;
    app::GamepadReader::applyDeadZone(x, y, 0.15f);
    EXPECT_FLOAT_EQ(x, 1.0f) << "still reaches the edge";
    x = 0.0f;
    y = -0.575f;  // half way between the dead zone and the edge
    app::GamepadReader::applyDeadZone(x, y, 0.15f);
    EXPECT_NEAR(y, -0.5f, 1e-5f);
    app::GamepadReader reader;  // no controller in CI: polling must be harmless
    InputState input;
    reader.poll(input);
    reader.poll(input);
    SUCCEED();
}

#include "editor/QuickOpen.hpp"

TEST(QuickOpen, FuzzyScorePrefersWordStartsAndNames) {
    EXPECT_LT(editor::fuzzyScore("xyz", "Content/Main.lscene"), 0);
    EXPECT_GE(editor::fuzzyScore("", "anything"), 0);
    EXPECT_GT(editor::fuzzyScore("main", "Content/Scenes/Main.lscene"),
              editor::fuzzyScore("main", "Content/Domains/Other.lscene")) << "a word start beats letters spread out";
    EXPECT_GT(editor::fuzzyScore("pc", "Scripts/PlayerController.cpp"), editor::fuzzyScore("pc", "Scripts/Epic.cpp"))
        << "CamelCase starts count";
    EXPECT_GT(editor::fuzzyScore("game", "Scripts/Game.cpp"), editor::fuzzyScore("game", "Game/Scripts/Other.cpp"))
        << "matches in the file name beat folders";
}

TEST_F(EditorUiTest, QuickOpenFindsFilesAndEntities) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    Scene& scene = *editor->editScene();
    entt::entity cube = entt::null;
    for (auto [e, rot] : scene.registry().view<RotatorComponent>().each()) cube = e;
    ASSERT_TRUE(cube != entt::null);
    const QString name = QString::fromStdString(scene.nameOf(cube));

    editor::QuickOpenDialog* dialog = editor->showQuickOpen();
    ASSERT_NE(dialog, nullptr);
    dialog->setQuery(QStringLiteral("main.lsc"));
    ASSERT_FALSE(dialog->shownLabels().isEmpty());
    EXPECT_EQ(dialog->shownLabels().front(), QStringLiteral("Content/Scenes/Main.lscene"));
    dialog->setQuery(name);
    ASSERT_FALSE(dialog->shownLabels().isEmpty());
    EXPECT_EQ(dialog->shownLabels().front(), name);
    dialog->openCurrent();
    EXPECT_EQ(editor->context().selectedUuid(), scene.uuidOf(cube)) << "Enter selects the entity";
}

#include "GltfTestUtils.hpp"
#include "editor/Thumbnails.hpp"
#include "renderer/Renderer.hpp"

#include <QImage>

TEST(Thumbnails, TypeIconsAndImagePreviewsCachedOnDisk) {
    EXPECT_EQ(editor::ThumbnailCache::typeLabel(QStringLiteral("lua")), QStringLiteral("LUA"));
    EXPECT_EQ(editor::ThumbnailCache::typeLabel(QStringLiteral("lgraph")), QStringLiteral("GRAPH"));
    EXPECT_EQ(editor::ThumbnailCache::typeLabel(QStringLiteral("lscene")), QStringLiteral("SCENE"));
    EXPECT_EQ(editor::ThumbnailCache::typeLabel(QStringLiteral("wav")), QStringLiteral("WAV"));
    const QImage lua = editor::ThumbnailCache::typeIcon(QStringLiteral("lua")).pixmap(64, 64).toImage();
    const QImage wav = editor::ThumbnailCache::typeIcon(QStringLiteral("wav")).pixmap(64, 64).toImage();
    ASSERT_FALSE(lua.isNull());
    EXPECT_NE(lua, wav) << "each type has its own colour and label";

    test::TempDir project;
    const QString root = app::toQString(project.path());
    const QString png = root + QStringLiteral("/Content/red.png");
    QDir().mkpath(root + QStringLiteral("/Content"));
    QImage red(256, 128, QImage::Format_RGBA8888);
    red.fill(Qt::red);
    ASSERT_TRUE(red.save(png));
    editor::ThumbnailCache cache(root);
    QStringList ready;
    QObject::connect(&cache, &editor::ThumbnailCache::previewReady, [&](const QString& p) { ready << p; });
    (void)cache.icon(QFileInfo(png));  // the type icon now, the preview queued
    EXPECT_FALSE(cache.hasPreview(png));
    EXPECT_EQ(cache.pending(), 1);
    cache.processAll();
    EXPECT_EQ(ready, QStringList{png});
    const QImage preview = cache.icon(QFileInfo(png)).pixmap(128, 128).toImage();
    EXPECT_EQ(preview.pixelColor(preview.width() / 2, preview.height() / 2).red(), 255);
    EXPECT_FALSE(QDir(root + QStringLiteral("/Saved/Thumbnails")).entryList(QDir::Files).isEmpty()) << "kept on disk";
    editor::ThumbnailCache later(root);
    (void)later.icon(QFileInfo(png));
    EXPECT_TRUE(later.hasPreview(png)) << "the next session reads it from disk";
    EXPECT_EQ(later.pending(), 0);
}

TEST_F(EditorUiTest, PreviewsRenderAndChangedModelsReload) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    const auto models = editor->project().contentDir() / "Models";
    std::filesystem::create_directories(models);
    const auto cube = models / "cube.gltf";
    test::writeCubeGltf(cube, false);
    editor->reloadChangedIn(app::toQString(models));  // a new file: noted, nothing to reload
    auto first = editor->assets().model(cube);
    ASSERT_TRUE(first.has_value()) << first.error().message;
    EXPECT_TRUE((*first)->images.empty()) << "the first version has no texture";

    if (context_->renderer() != nullptr) {
        const QImage preview = editor->renderPreview(app::toQString(cube));
        ASSERT_FALSE(preview.isNull());
        EXPECT_EQ(preview.size(), QSize(128, 128));
        const QColor c = preview.pixelColor(64, 64);
        EXPECT_GT(c.red(), c.green() + 30) << "the red cube fills the middle";
    }

    // Changed by another program: the next request reads the new file.
    test::writeCubeGltf(cube, false, true);
    std::filesystem::last_write_time(cube, std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));
    EXPECT_EQ(editor->reloadChangedIn(app::toQString(models)), 1);
    auto second = editor->assets().model(cube);
    ASSERT_TRUE(second.has_value());
    EXPECT_FALSE((*second)->images.empty()) << "the new file has a texture";
    EXPECT_EQ(editor->reloadChangedIn(app::toQString(models)), 0) << "nothing new";
}

#include <QSettings>
#include <QTabWidget>

TEST_F(EditorUiTest, DockLayoutPresetsAndInteractiveTitleBars) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    EXPECT_TRUE(editor->dockOptions().testFlag(QMainWindow::GroupedDragging));
    EXPECT_EQ(editor->tabPosition(Qt::BottomDockWidgetArea), QTabWidget::North);
    EXPECT_EQ(editor->tabPosition(Qt::RightDockWidgetArea), QTabWidget::North);

    const auto docks = editor->findChildren<QDockWidget*>();
    ASSERT_FALSE(docks.isEmpty());
    for (QDockWidget* dock : docks) {
        ASSERT_NE(dock->titleBarWidget(), nullptr) << dock->objectName().toStdString();
        EXPECT_EQ(dock->titleBarWidget()->objectName(), QStringLiteral("dockTitle"));
    }

    editor->applyLayoutPreset(editor::EditorWindow::LayoutPreset::Scripting);
    processEvents();
    EXPECT_TRUE(editor->codeInMainArea()) << "Scripting preset moves Code into Main Area";

    editor->applyLayoutPreset(editor::EditorWindow::LayoutPreset::LevelDesign);
    processEvents();
    EXPECT_FALSE(editor->codeInMainArea()) << "Level Design preset restores Code to dock";

    editor->applyLayoutPreset(editor::EditorWindow::LayoutPreset::Default);
    processEvents();
    EXPECT_FALSE(editor->codeInMainArea());
}

TEST_F(EditorUiTest, CodeEditorMovesIntoTheMainArea) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    auto* code = editor->findChild<editor::CodeEditorPanel*>();
    ASSERT_NE(code, nullptr);
    QTabWidget* center = qobject_cast<QTabWidget*>(editor->centralWidget());
    ASSERT_NE(center, nullptr);
    EXPECT_EQ(center->count(), 1) << "only the scene at first";
    editor->setCodeInMainArea(true);
    EXPECT_TRUE(editor->codeInMainArea());
    EXPECT_EQ(center->count(), 2);
    EXPECT_EQ(center->currentWidget(), code);
    editor->showScene();
    const auto script = editor->project().rootDir() / "Scripts" / "Note.lua";
    std::filesystem::create_directories(script.parent_path());
    std::ofstream(script) << "-- note\nreturn {}\n";
    editor->openCode(app::toQString(script));
    EXPECT_EQ(center->currentWidget(), code) << "opening a file shows the code tab";
    editor->play();
    EXPECT_EQ(center->currentIndex(), 0) << "playing shows the scene";
    editor->stop();
    editor->setCodeInMainArea(false);
    EXPECT_EQ(center->count(), 1);
    auto* dock = qobject_cast<QDockWidget*>(code->parentWidget() ? code->parentWidget()->parentWidget() : nullptr);
    EXPECT_TRUE(dock != nullptr || code->window() == editor) << "back in its dock";
    EXPECT_EQ(code->window(), editor);
    QSettings().remove(QStringLiteral("editor/mainArea"));
}

#include "editor/GraphEditorPanel.hpp"

TEST_F(EditorUiTest, AnyPanelMovesIntoTheMainAreaAndStaysThere) {
    QSettings().remove(QStringLiteral("editor/mainArea"));
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    auto* center = qobject_cast<QTabWidget*>(editor->centralWidget());
    ASSERT_NE(center, nullptr);
    auto* graphDock = editor->findChild<QDockWidget*>(QStringLiteral("dock.graph"));
    auto* hierarchyDock = editor->findChild<QDockWidget*>(QStringLiteral("dock.hierarchy"));
    ASSERT_NE(graphDock, nullptr);
    ASSERT_NE(hierarchyDock, nullptr);
    // The visual script panel (the material graph panel is the other GraphEditorPanel).
    auto visualGraph = [](editor::EditorWindow* w) -> editor::GraphEditorPanel* {
        for (auto* p : w->findChildren<editor::GraphEditorPanel*>()) {
            if (p->kind() == editor::GraphKind::VisualScript) return p;
        }
        return nullptr;
    };
    auto* graph = visualGraph(editor);
    ASSERT_NE(graph, nullptr);

    editor->setDockInMainArea(graphDock, true);
    editor->setDockInMainArea(hierarchyDock, true);
    EXPECT_EQ(center->count(), 3);
    EXPECT_EQ(center->tabText(1), QStringLiteral("Visual Script"));
    EXPECT_EQ(center->widget(1), graph);
    EXPECT_FALSE(graphDock->isVisible()) << "no empty dock left behind";
    EXPECT_FALSE(graphDock->toggleViewAction()->isEnabled());
    editor->showScene();
    editor->revealDock(graphDock);
    EXPECT_EQ(center->currentWidget(), graph) << "opening a graph shows its tab";

    // The placement survives a restart.
    application_->closeEditor();
    processEvents();
    editor = openEditor();
    ASSERT_NE(editor, nullptr);
    center = qobject_cast<QTabWidget*>(editor->centralWidget());
    ASSERT_EQ(center->count(), 3);
    EXPECT_EQ(center->tabText(1), QStringLiteral("Visual Script"));
    EXPECT_EQ(center->currentIndex(), 0) << "starts on the scene";

    // The tab's close button puts the panel back in its dock.
    graphDock = editor->findChild<QDockWidget*>(QStringLiteral("dock.graph"));
    emit center->tabCloseRequested(1);
    EXPECT_EQ(center->count(), 2);
    EXPECT_FALSE(editor->dockInMainArea(graphDock));
    EXPECT_EQ(graphDock->widget(), visualGraph(editor));
    EXPECT_TRUE(graphDock->toggleViewAction()->isEnabled());
    QSettings().remove(QStringLiteral("editor/mainArea"));
}

TEST_F(EditorUiTest, ContentBrowserSnapshot) {
    // Visual check only: LUMORA_TEST_SNAPSHOT_DIR=... writes the browser with previews.
    const QString dir = qEnvironmentVariable("LUMORA_TEST_SNAPSHOT_DIR");
    if (dir.isEmpty()) GTEST_SKIP() << "set LUMORA_TEST_SNAPSHOT_DIR to write the picture";
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    editor->resize(1600, 960);
    const auto content = editor->project().contentDir();
    std::filesystem::create_directories(content / "Mixed");
    test::writeCubeGltf(content / "Mixed" / "cube.gltf", false);
    MaterialAsset copper;
    copper.baseColor = {0.9f, 0.4f, 0.15f};
    copper.metallic = 1.0f;
    copper.roughness = 0.3f;
    ASSERT_TRUE(saveMaterial(copper, content / "Mixed" / "Copper.lmat").has_value());
    for (const char* name : {"Player.cpp", "Player.hpp", "notes.md", "Input.json", "jump.wav", "Level.lscene"}) {
        std::ofstream(content / "Mixed" / name) << "x";
    }
    QImage red(64, 64, QImage::Format_RGBA8888);
    red.fill(QColor(200, 60, 60));
    red.save(app::toQString(content / "Mixed" / "red.png"));
    auto* browser = editor->findChild<editor::ContentBrowserPanel*>();
    browser->navigate(app::toQString(content / "Mixed"));
    (void)waitFor([&] { return false; }, 1500);  // let the folder listing arrive
    for (int i = 0; i < 20; ++i) {
        editor->thumbnails().processAll();
        processEvents();
    }
    browser->grab().save(dir + QStringLiteral("/content_browser.png"));
}

#include "editor/AddComponentMenu.hpp"
#include "scene/ComponentRegistry.hpp"

#include <QLineEdit>
#include <QWidgetAction>

TEST(AddComponent, GroupsComponentsIntoCategoriesAndSearches) {
    using editor::AddComponentMenu;
    std::vector<AddComponentMenu::Entry> entries;
    for (const ComponentDesc& d : ComponentRegistry::builtin().components()) {
        if (d.userAddable) entries.push_back({QString::fromStdString(d.id), QString::fromStdString(d.label), QString::fromStdString(d.category)});
    }
    const auto count = static_cast<int>(entries.size());
    AddComponentMenu menu(std::move(entries));
    EXPECT_EQ(menu.filter({}), count) << "every component is in a category";
    QStringList submenus;
    for (QAction* a : menu.actions()) {
        if (a->menu() != nullptr) submenus << a->text();
    }
    EXPECT_TRUE(submenus.contains(QStringLiteral("Rendering")));
    EXPECT_TRUE(submenus.contains(QStringLiteral("Physics")));
    EXPECT_TRUE(submenus.contains(QStringLiteral("Environment")));
    EXPECT_EQ(submenus.indexOf(QStringLiteral("Core")), 0) << "Core first";
    for (QAction* a : menu.actions()) {
        if (a->menu() == nullptr || a->text() != QStringLiteral("Physics")) continue;
        QStringList names;
        for (QAction* item : a->menu()->actions()) names << item->text();
        EXPECT_TRUE(names.contains(QStringLiteral("Rigid Body")));
        EXPECT_TRUE(names.contains(QStringLiteral("Vehicle")));
        EXPECT_FALSE(names.contains(QStringLiteral("Light")));
    }

    QString chosen;
    QObject::connect(&menu, &AddComponentMenu::chosen, [&](const QString& id) { chosen = id; });
    menu.searchField()->setText(QStringLiteral("rigid"));
    QAction* first = nullptr;
    for (QAction* a : menu.actions()) {
        if (a->isSeparator() || a->menu() != nullptr || qobject_cast<QWidgetAction*>(a) != nullptr) continue;
        first = a;
        break;
    }
    ASSERT_NE(first, nullptr);
    EXPECT_TRUE(first->text().startsWith(QStringLiteral("Rigid Body")));
    emit menu.searchField()->returnPressed();
    processEvents();  // the choice is reported once the click is over
    EXPECT_EQ(chosen, QStringLiteral("RigidBody")) << "Enter adds the best match";
    EXPECT_GE(menu.filter(QStringLiteral("phys")), 5) << "a category name lists its components";
    EXPECT_EQ(menu.filter(QStringLiteral("zzzzqx")), 0);
}

#include "editor/EntityFactory.hpp"

TEST(AddComponent, Separates2DAnd3DCreateMenusAndComponentsByMode) {
    Scene scene("ModeFilter");
    const entt::entity e = scene.createEntity("Obj");
    editor::EditorContext ctx;
    ctx.setScene(&scene, false);
    ctx.select(scene.uuidOf(e));

    auto collectActionTexts = [](const QMenu& m) {
        QStringList out;
        for (QAction* a : m.actions()) {
            if (a->isSeparator()) continue;
            out << a->text();
            if (a->menu()) {
                for (QAction* sub : a->menu()->actions()) {
                    if (!sub->isSeparator()) out << sub->text();
                }
            }
        }
        return out;
    };

    // 2D mode: Create menu has 2D entities only; 3D entities are hidden.
    ctx.setMode2D(true);
    QMenu menu2D;
    editor::populateCreateMenu(menu2D, ctx, false);
    const QStringList items2D = collectActionTexts(menu2D);
    EXPECT_TRUE(items2D.contains(QStringLiteral("Sprite (2D)")));
    EXPECT_TRUE(items2D.contains(QStringLiteral("Tilemap (2D)")));
    EXPECT_TRUE(items2D.contains(QStringLiteral("2D Light")));
    EXPECT_FALSE(items2D.contains(QStringLiteral("Cube")));
    EXPECT_FALSE(items2D.contains(QStringLiteral("Sphere")));
    EXPECT_FALSE(items2D.contains(QStringLiteral("Directional Light")));

    // 2D mode: Inspector Add Component exposes 2D components and hides 3D-only components.
    editor::InspectorPanel inspector(ctx);
    auto menus2D = inspector.findChildren<editor::AddComponentMenu*>();
    ASSERT_FALSE(menus2D.isEmpty());
    EXPECT_GT(menus2D.first()->filter(QStringLiteral("Sprite")), 0);
    EXPECT_GT(menus2D.first()->filter(QStringLiteral("Tilemap")), 0);
    EXPECT_EQ(menus2D.first()->filter(QStringLiteral("Mesh Renderer")), 0);
    EXPECT_EQ(menus2D.first()->filter(QStringLiteral("Terrain")), 0);

    // Switching back to 3D mode restores 3D items & hides 2D-only items.
    ctx.setMode2D(false);
    processEvents();
    QMenu menu3D;
    editor::populateCreateMenu(menu3D, ctx, false);
    const QStringList items3D = collectActionTexts(menu3D);
    EXPECT_TRUE(items3D.contains(QStringLiteral("Cube")));
    EXPECT_TRUE(items3D.contains(QStringLiteral("Directional Light")));
    EXPECT_FALSE(items3D.contains(QStringLiteral("Sprite (2D)")));

    auto menus3D = inspector.findChildren<editor::AddComponentMenu*>();
    ASSERT_FALSE(menus3D.isEmpty());
    EXPECT_GT(menus3D.back()->filter(QStringLiteral("Mesh Renderer")), 0);
    EXPECT_GT(menus3D.back()->filter(QStringLiteral("Box Collider (3D)")), 0);
    EXPECT_EQ(menus3D.back()->filter(QStringLiteral("Sprite Renderer")), 0);
}

#include "editor/TimelinePanel.hpp"
#include "scene/Timeline.hpp"

TEST(TimelineEditor, KeysPreviewsRestoresAndSaves) {
    test::TempDir dir;
    const QString file = QString::fromStdString((dir.path() / "Intro.ltimeline").string());
    ASSERT_TRUE(saveTimeline(TimelineAsset{}, dir.path() / "Intro.ltimeline").has_value());
    Scene scene;
    const entt::entity camera = scene.createEntity("Camera");
    auto& t = scene.registry().get<TransformComponent>(camera);
    editor::EditorContext ctx;
    ctx.setScene(&scene, false);
    ctx.select(scene.uuidOf(camera));
    editor::TimelinePanel panel(ctx, QString::fromStdString(dir.path().string()));
    ASSERT_TRUE(panel.open(file));

    panel.setTime(0.0f);
    ASSERT_TRUE(panel.keySelectedTransform());  // at the origin
    panel.setTime(2.0f);
    t.position = {8.0f, 0.0f, 0.0f};
    t.rotationDeg = {0.0f, 90.0f, 0.0f};
    ASSERT_TRUE(panel.keySelectedTransform());
    ASSERT_TRUE(panel.addEvent(QStringLiteral("door")));
    EXPECT_TRUE(panel.isDirty());
    ASSERT_EQ(panel.timeline().tracks.size(), 2u);
    EXPECT_EQ(panel.timeline().tracks[0].keys.size(), 2u);

    t.position = {1.0f, 2.0f, 3.0f};  // where the user left it
    panel.setTime(1.0f);
    panel.setPreview(true);
    EXPECT_NEAR(t.position.x, 4.0f, 0.3f) << "previewed halfway";
    panel.setTime(2.0f);
    EXPECT_NEAR(t.rotationDeg.y, 90.0f, 0.5f);
    panel.setPreview(false);
    EXPECT_EQ(t.position, glm::vec3(1.0f, 2.0f, 3.0f)) << "put back after the preview";

    ASSERT_TRUE(panel.save());
    EXPECT_FALSE(panel.isDirty());
    auto loaded = loadTimeline(dir.path() / "Intro.ltimeline");
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->tracks[0].target, "Camera");
    EXPECT_FLOAT_EQ(loaded->tracks[0].keys[1].position.x, 8.0f);
    EXPECT_EQ(loaded->tracks[1].keys[0].text, "door");
}

#include "editor/SceneIcons.hpp"

TEST(SceneIcons, LightsCamerasAndSoundsGetIconsThatPickTheirEntity) {
    Scene scene("Icons");
    const entt::entity lamp = scene.createEntity("Lamp");
    auto& light = scene.registry().emplace<LightComponent>(lamp);
    light.type = LightType::Point;
    light.color = {1.0f, 0.5f, 0.0f};
    const entt::entity cam = scene.createEntity("Camera");
    scene.registry().emplace<CameraComponent>(cam);
    scene.registry().get<TransformComponent>(cam).position = {3.0f, 0.0f, 0.0f};
    const entt::entity cube = scene.createEntity("Cube");
    scene.registry().emplace<MeshRendererComponent>(cube);
    scene.updateWorldTransforms();

    editor::SceneIcons icons(32.0f);
    render::SpriteBatch batch;
    icons.build(scene, {0.0f, 0.0f, 8.0f}, {cam}, 2.0f, batch);
    ASSERT_EQ(batch.sprites.size(), 4u) << "a badge and a picture each for the lamp and the camera, none for the cube";
    EXPECT_EQ(batch.atlas, &icons.atlas());
    EXPECT_GT(icons.atlas().width, 64u) << "pictures drawn at 32 x 2 pixels";
    const auto picture = std::ranges::find_if(batch.sprites, [&](const render::Sprite& s) {
        return s.id == static_cast<std::uint32_t>(lamp) && s.tint != glm::vec4(1.0f);
    });
    ASSERT_NE(picture, batch.sprites.end());
    EXPECT_GT(picture->tint.r, picture->tint.b) << "tinted with the light's orange";
    bool someOpaque = false;
    for (std::size_t i = 3; i < icons.atlas().rgba.size(); i += 4) someOpaque |= icons.atlas().rgba[i] == 255;
    EXPECT_TRUE(someOpaque) << "the SVGs rendered";

    FlyCameraController viewer;
    viewer.setPosition({0.0f, 0.0f, 8.0f});
    viewer.lookAt({0.0f, 0.0f, 0.0f});
    const CameraView view = viewer.view(2.0f);
    EXPECT_EQ(editor::SceneIcons::pick(batch, view, {800.0f, 400.0f}, {400.0f, 200.0f}), lamp);
    EXPECT_EQ(editor::SceneIcons::pick(batch, view, {800.0f, 400.0f}, {50.0f, 50.0f}), entt::entity{entt::null});

    // Up close they fade out rather than fill the view.
    render::SpriteBatch close;
    icons.build(scene, {0.0f, 0.0f, 0.2f}, {}, 2.0f, close);
    EXPECT_EQ(close.sprites.size(), 2u) << "only the camera's, the lamp is too close";
}

#include "editor/UiEditorPanel.hpp"
#include "runtime/UiDocument.hpp"

TEST_F(EditorUiTest, UiEditorBuildsMovesAnchorsAndSavesDocuments) {
    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);
    auto* browser = editor->findChild<editor::ContentBrowserPanel*>();
    auto* panel = editor->findChild<editor::UiEditorPanel*>();
    ASSERT_NE(browser, nullptr);
    ASSERT_NE(panel, nullptr);
    const QString ui = app::toQString(editor->project().contentDir() / "UI");
    QDir().mkpath(ui);
    browser->navigate(ui);
    const QString file = browser->createUiDocument(QStringLiteral("MainMenu"));
    ASSERT_FALSE(file.isEmpty());
    processEvents();
    EXPECT_EQ(panel->file(), file) << "opened in the UI Editor";

    // A panel with a column of two buttons.
    const QString menu = panel->addWidget(UiWidget::Type::Panel, QStringLiteral(""));
    ASSERT_EQ(menu, QStringLiteral("0"));
    panel->editSelected([](UiWidget& w) {
        w.name = "Menu";
        w.layout = UiWidget::Layout::Vertical;
    });
    const QString play = panel->addWidget(UiWidget::Type::Button, menu);
    const QString quit = panel->addWidget(UiWidget::Type::Button, menu);
    EXPECT_EQ(play, QStringLiteral("0/0"));
    EXPECT_EQ(quit, QStringLiteral("0/1"));
    EXPECT_EQ(panel->document().root.children[0].children[1].name, "Button2") << "unique names";
    EXPECT_EQ(panel->moveInParent(quit, -1), QStringLiteral("0/0"));
    EXPECT_EQ(panel->document().root.children[0].children[0].name, "Button2");

    // Dragging the panel moves it; anchoring it to the centre keeps it where it is.
    panel->select(menu);
    const glm::vec4 before = [&] {
        for (const UiPlaced& p : panel->layout()) {
            if (p.path == "0") return p.rect;
        }
        return glm::vec4(0.0f);
    }();
    panel->moveWidget(menu, {100.0f, 50.0f});
    panel->setAnchors(menu, {0.5f, 0.5f}, {0.5f, 0.5f});
    glm::vec4 after(0.0f);
    for (const UiPlaced& p : panel->layout()) {
        if (p.path == "0") after = p.rect;
    }
    EXPECT_EQ(after, before + glm::vec4(100.0f, 50.0f, 0.0f, 0.0f));
    EXPECT_EQ(panel->document().root.children[0].anchorMin, glm::vec2(0.5f));
    // At another resolution the centred panel stays centred.
    panel->setResolution({1920.0f, 1080.0f});
    for (const UiPlaced& p : panel->layout()) {
        if (p.path == "0") {
            EXPECT_NEAR(p.rect.x + p.rect.z * 0.5f - 960.0f, after.x + after.z * 0.5f - 640.0f, 0.01f);
        }
    }
    panel->setResolution({1280.0f, 720.0f});
    EXPECT_FALSE(panel->canvasImage().isNull());

    // Undo and redo, then save and read the file back.
    panel->undo();
    EXPECT_EQ(panel->document().root.children[0].anchorMin, glm::vec2(0.0f));
    panel->redo();
    EXPECT_EQ(panel->document().root.children[0].anchorMin, glm::vec2(0.5f));
    EXPECT_TRUE(panel->isDirty());
    ASSERT_TRUE(panel->save());
    EXPECT_FALSE(panel->isDirty());
    auto saved = loadUiDocument(app::toPath(file));
    ASSERT_TRUE(saved.has_value()) << saved.error().message;
    EXPECT_EQ(uiToJson(*saved), uiToJson(panel->document()));
    EXPECT_TRUE(panel->removeWidget(QStringLiteral("0/1")));
    EXPECT_EQ(panel->document().root.children[0].children.size(), 1u);
    EXPECT_FALSE(panel->removeWidget(QString()));

    // Rich UI editing: duplicate, copy/paste, align, edge resize, wrap in panel, reparent, templates & preview mode.
    const QString dup = panel->duplicateWidget(QStringLiteral("0/0"));
    ASSERT_EQ(dup, QStringLiteral("0/1"));
    EXPECT_EQ(panel->document().root.children[0].children.size(), 2u);

    panel->copyWidget(QStringLiteral("0/0"));
    const QString pasted = panel->pasteWidget(menu);
    ASSERT_EQ(pasted, QStringLiteral("0/2"));
    EXPECT_EQ(panel->document().root.children[0].children.size(), 3u);

    // Align and 4-edge resize on an anchored widget.
    panel->alignWidget(menu, editor::UiEditorPanel::AlignOp::CenterH);
    const glm::vec4 centered = [&] {
        for (const UiPlaced& p : panel->layout()) {
            if (p.path == "0") return p.rect;
        }
        return glm::vec4(0.0f);
    }();
    EXPECT_NEAR(centered.x + centered.z * 0.5f, 640.0f, 0.5f);
    panel->resizeWidgetEdges(menu, {-10.0f, 0.0f, 20.0f, 0.0f});
    const glm::vec4 resized = [&] {
        for (const UiPlaced& p : panel->layout()) {
            if (p.path == "0") return p.rect;
        }
        return glm::vec4(0.0f);
    }();
    EXPECT_NEAR(resized.z, centered.z + 30.0f, 0.5f);

    // Wrap in panel & reparent.
    const QString wrapped = panel->wrapInPanel(QStringLiteral("0/0"));
    ASSERT_EQ(wrapped, QStringLiteral("0/0"));
    EXPECT_EQ(panel->document().root.children[0].children[0].type, UiWidget::Type::Panel);
    EXPECT_EQ(panel->document().root.children[0].children[0].children.size(), 1u);
    const QString movedOut = panel->reparentWidget(QStringLiteral("0/0/0"), menu);
    ASSERT_FALSE(movedOut.isEmpty());

    // Templates, zoom/grid/snap and interactive preview mode.
    panel->applyTemplate(editor::UiEditorPanel::Template::MainMenu);
    ASSERT_EQ(panel->document().root.children.size(), 1u);
    EXPECT_EQ(panel->document().root.children[0].name, "MenuCard");
    panel->setZoom(1.5f);
    EXPECT_NEAR(panel->zoom(), 1.5f, 0.01f);
    panel->fitView();
    panel->setShowGrid(false);
    EXPECT_FALSE(panel->showGrid());
    panel->setSnapToGrid(false);
    EXPECT_FALSE(panel->snapToGrid());
    panel->setPreviewMode(true);
    EXPECT_TRUE(panel->previewMode());
    EXPECT_FALSE(panel->canvasImage().isNull());
    panel->setPreviewMode(false);
}

TEST(UiEditor, EditableImmediatelyWithoutOpeningAFileFirst) {
    test::TempDir dir;
    editor::UiEditorPanel panel(app::toQString(dir.path()));
    EXPECT_TRUE(panel.file().isEmpty());

    // Clicking/adding widgets, duplicating, aligning, and applying templates work immediately.
    const QString btn = panel.addWidget(UiWidget::Type::Button);
    ASSERT_FALSE(btn.isEmpty()) << "must be able to add widgets before saving a .lui file";
    EXPECT_EQ(panel.document().root.children.size(), 1u);
    const QString copy = panel.duplicateWidget(btn);
    ASSERT_FALSE(copy.isEmpty());
    EXPECT_EQ(panel.document().root.children.size(), 2u);
    panel.undo();
    EXPECT_EQ(panel.document().root.children.size(), 1u);

    panel.applyTemplate(editor::UiEditorPanel::Template::MainMenu);
    ASSERT_EQ(panel.document().root.children.size(), 1u);
    EXPECT_EQ(panel.document().root.children[0].name, "MenuCard");
}

TEST_F(EditorUiTest, RenderingTogglesPersistAndProfilerReportsActiveFeatures) {
    struct SettingsGuard {
        QList<QPair<QString, QVariant>> saved;
        explicit SettingsGuard(const QStringList& keys) {
            QSettings s;
            for (const QString& k : keys) {
                if (s.contains(k)) saved.append({k, s.value(k)});
                else saved.append({k, QVariant()});
                s.remove(k);
            }
            s.sync();
        }
        ~SettingsGuard() {
            QSettings s;
            for (const auto& [k, v] : saved) {
                if (v.isValid()) s.setValue(k, v);
                else s.remove(k);
            }
            s.sync();
        }
    };

    const QStringList keys = {
        QStringLiteral("viewport/ssr"),
        QStringLiteral("viewport/gpuOcclusionCulling"),
        QStringLiteral("viewport/sdfGi"),
        QStringLiteral("viewport/restirDi"),
    };
    SettingsGuard guard(keys);

    auto findAction = [](const QObject& root, const QString& label) -> QAction* {
        for (QAction* a : root.findChildren<QAction*>()) {
            if (a->text() == label) return a;
        }
        return nullptr;
    };

    editor::EditorWindow* editor = openEditor();
    ASSERT_NE(editor, nullptr);

    QAction* ssrAction = findAction(*editor, QStringLiteral("Screen-Space Reflections (SSR)"));
    QAction* hizAction = findAction(*editor, QStringLiteral("GPU Occlusion Culling (Hi-Z)"));
    QAction* sdfAction = findAction(*editor, QStringLiteral("SDF Global Illumination"));
    QAction* restirAction = findAction(*editor, QStringLiteral("ReSTIR Direct Lighting"));
    ASSERT_NE(ssrAction, nullptr);
    ASSERT_NE(hizAction, nullptr);
    ASSERT_NE(sdfAction, nullptr);
    ASSERT_NE(restirAction, nullptr);

    EXPECT_TRUE(ssrAction->isChecked());
    EXPECT_FALSE(hizAction->isChecked());
    EXPECT_FALSE(sdfAction->isChecked());
    EXPECT_FALSE(restirAction->isChecked());

    ssrAction->trigger();
    hizAction->trigger();
    sdfAction->trigger();
    restirAction->trigger();
    processEvents();

    {
        QSettings s;
        EXPECT_FALSE(s.value(QStringLiteral("viewport/ssr"), true).toBool());
        EXPECT_TRUE(s.value(QStringLiteral("viewport/gpuOcclusionCulling"), false).toBool());
        EXPECT_TRUE(s.value(QStringLiteral("viewport/sdfGi"), false).toBool());
        EXPECT_TRUE(s.value(QStringLiteral("viewport/restirDi"), false).toBool());
    }

    auto secondProject = Project::create(dir_.path() / "Second", "Second", ProjectTemplate::Empty);
    ASSERT_TRUE(secondProject.has_value()) << secondProject.error().message;
    editor::EditorWindow secondEditor(*context_, std::move(*secondProject));
    processEvents();

    ASSERT_NE(findAction(secondEditor, QStringLiteral("Screen-Space Reflections (SSR)")), nullptr);
    EXPECT_FALSE(findAction(secondEditor, QStringLiteral("Screen-Space Reflections (SSR)"))->isChecked());
    EXPECT_TRUE(findAction(secondEditor, QStringLiteral("GPU Occlusion Culling (Hi-Z)"))->isChecked());
    EXPECT_TRUE(findAction(secondEditor, QStringLiteral("SDF Global Illumination"))->isChecked());
    EXPECT_TRUE(findAction(secondEditor, QStringLiteral("ReSTIR Direct Lighting"))->isChecked());

    render::FrameStats fakeStats{};
    fakeStats.extent = {1280, 720};
    fakeStats.scene.screenSpaceReflections = true;
    fakeStats.scene.gpuOcclusionCulling = true;
    fakeStats.scene.sdfGlobalIllumination = true;
    fakeStats.scene.restirDirectLighting = true;

    editor::ProfilerPanel profiler(nullptr, [&] { return &fakeStats; });
    profiler.onFrame(16.6);
    const bool updated = waitFor([&] {
        for (QLabel* lbl : profiler.findChildren<QLabel*>()) {
            const QString txt = lbl->text();
            if (txt.contains(QStringLiteral("Hi-Z Cull")) && txt.contains(QStringLiteral("SDF GI")) &&
                txt.contains(QStringLiteral("ReSTIR DI")) && txt.contains(QStringLiteral("SSR"))) {
                return true;
            }
        }
        return false;
    }, 2000);
    EXPECT_TRUE(updated) << "ProfilerPanel must display active AAA rendering features";
}

TEST(LandscapeEditor, SculptsPaintsSplatAndFoliageWithUndoRedo) {
    test::TempDir dir;
    Scene scene("LandscapeTest");
    editor::EditorContext ctx;
    ctx.setScene(&scene, false);

    editor::LandscapeEditorPanel panel(ctx, dir.path());
    const entt::entity terrainEnt = panel.createTerrain();
    ASSERT_TRUE(terrainEnt != entt::null);
    scene.updateWorldTransforms();

    const auto hit = raycastTerrain(scene, {0.0f, 80.0f, 0.0f}, {0.0f, -1.0f, 0.0f}, dir.path());
    ASSERT_TRUE(hit.has_value());
    const float h0 = hit->localPoint.y;

    // 1. Sculpt Raise stroke + Undo + Redo.
    panel.setMode(editor::LandscapeMode::Sculpt);
    panel.setSculptOp(TerrainSculptOp::Raise);
    panel.setBrushRadius(14.0f);
    panel.setBrushStrength(12.0f);
    ASSERT_TRUE(panel.beginStroke(*hit));
    for (int i = 0; i < 6; ++i) panel.continueStroke(*hit, 0.08f);
    panel.endStroke();

    const auto& terrain = scene.registry().get<TerrainComponent>(terrainEnt);
    EXPECT_FALSE(terrain.heightmap.empty());
    const float hRaised = terrainData(terrain, dir.path())->heightAt(0.0f, 0.0f);
    EXPECT_GT(hRaised, h0 + 2.0f);

    ASSERT_TRUE(panel.canUndoStroke());
    ASSERT_TRUE(panel.undoStroke());
    EXPECT_NEAR(terrainData(terrain, dir.path())->heightAt(0.0f, 0.0f), h0, 0.25f);
    ASSERT_TRUE(panel.redoStroke());
    EXPECT_NEAR(terrainData(terrain, dir.path())->heightAt(0.0f, 0.0f), hRaised, 0.25f);

    // 2. Splat layer painting.
    panel.setMode(editor::LandscapeMode::PaintLayers);
    panel.setPaintLayer(2);  // Sand
    panel.setBrushStrength(1.0f);
    ASSERT_TRUE(panel.beginStroke(*hit));
    panel.endStroke();
    EXPECT_FALSE(terrain.splatmap.empty());
    const TerrainSplatData splat = loadTerrainSplat(dir.path() / terrain.splatmap);
    const std::size_t mid = (static_cast<std::size_t>(splat.height / 2) * static_cast<std::size_t>(splat.width) +
                             static_cast<std::size_t>(splat.width / 2)) * 4u;
    EXPECT_GT(splat.rgba[mid + 2], 200u) << "center painted with Sand layer";

    // 3. Foliage painting + erasing + Undo.
    panel.setMode(editor::LandscapeMode::PaintFoliage);
    ASSERT_TRUE(panel.beginStroke(*hit));
    panel.endStroke();
    const entt::entity folEnt = panel.activeFoliage();
    ASSERT_TRUE(folEnt != entt::null);
    const auto& fol = scene.registry().get<FoliageComponent>(folEnt);
    EXPECT_FALSE(fol.paintedFile.empty());
    const std::size_t paintedCount = loadPaintedFoliage(dir.path() / fol.paintedFile).size();
    EXPECT_GT(paintedCount, 0u);

    panel.setFoliageErase(true);
    panel.setBrushRadius(25.0f);
    ASSERT_TRUE(panel.beginStroke(*hit));
    panel.endStroke();
    EXPECT_EQ(loadPaintedFoliage(dir.path() / fol.paintedFile).size(), 0u);
    ASSERT_TRUE(panel.undoStroke());
    EXPECT_EQ(loadPaintedFoliage(dir.path() / fol.paintedFile).size(), paintedCount);
}

TEST(MaterialEditor, UndoRedoAndBurstMergeUpdateDiskAndLibrary) {
    test::TempDir dir;
    const std::filesystem::path matPath = dir.path() / "Content/Materials/Metal.lmat";
    MaterialAsset initial;
    initial.roughness = 0.25f;
    initial.metallic = 0.0f;
    ASSERT_TRUE(saveMaterial(initial, matPath).has_value());

    AssetLibrary assets(dir.path());
    QUndoStack undoStack;
    editor::MaterialEditor matEditor(app::toQString(matPath), "Content/Materials/Metal.lmat", &assets, {}, {}, &undoStack);
    ASSERT_TRUE(matEditor.isLoaded());
    EXPECT_FLOAT_EQ(matEditor.material().roughness, 0.25f);

    // Push two consecutive roughness edits (slider scrub) — should merge into 1 undo step.
    MaterialAsset step1 = initial;
    step1.roughness = 0.50f;
    undoStack.push(new editor::MaterialCommand(app::toQString(matPath), "Content/Materials/Metal.lmat", &assets,
                                               QStringLiteral("roughness"), QStringLiteral("Roughness"), initial, step1,
                                               &matEditor));
    MaterialAsset step2 = step1;
    step2.roughness = 0.85f;
    undoStack.push(new editor::MaterialCommand(app::toQString(matPath), "Content/Materials/Metal.lmat", &assets,
                                               QStringLiteral("roughness"), QStringLiteral("Roughness"), step1, step2,
                                               &matEditor));
    EXPECT_EQ(undoStack.count(), 1) << "consecutive edits of the same material field must merge";
    EXPECT_FLOAT_EQ(matEditor.material().roughness, 0.85f);
    EXPECT_FLOAT_EQ(assets.material("Content/Materials/Metal.lmat")->roughness, 0.85f);

    // Undo restores 0.25 on disk, in AssetLibrary, and in MaterialEditor.
    undoStack.undo();
    EXPECT_FLOAT_EQ(matEditor.material().roughness, 0.25f);
    EXPECT_FLOAT_EQ(assets.material("Content/Materials/Metal.lmat")->roughness, 0.25f);
    auto onDiskAfterUndo = loadMaterial(matPath);
    ASSERT_TRUE(onDiskAfterUndo.has_value());
    EXPECT_FLOAT_EQ(onDiskAfterUndo->roughness, 0.25f);

    // Redo reapplies 0.85.
    undoStack.redo();
    EXPECT_FLOAT_EQ(matEditor.material().roughness, 0.85f);
    EXPECT_FLOAT_EQ(assets.material("Content/Materials/Metal.lmat")->roughness, 0.85f);
}

TEST(InspectorCollab, RemoteValueAndOtherEntityPatchesDoNotRebuildOrLockWidth) {
    Scene scene("CollabInspector");
    const entt::entity a = scene.createEntity("CubeA");
    scene.registry().emplace<MeshRendererComponent>(a).roughness = 0.25f;
    const entt::entity b = scene.createEntity("CubeB");
    scene.registry().emplace<MeshRendererComponent>(b).roughness = 0.8f;

    editor::EditorContext ctx;
    ctx.setScene(&scene, false);
    ctx.select(scene.uuidOf(a));

    editor::InspectorPanel inspector(ctx);
    inspector.resize(260, 600);
    inspector.show();
    processEvents();

    // Right dock must stay freely resizable (never locked at 500-600px by wide Vec3 spinboxes).
    EXPECT_LE(inspector.minimumSizeHint().width(), 320);

    const int initialRebuilds = inspector.rebuildCount();
    const auto spins = inspector.findChildren<QDoubleSpinBox*>();
    ASSERT_FALSE(spins.isEmpty());
    QPointer<QDoubleSpinBox> watchedSpin(spins.front());

    // Simulate User B dragging Transform.position on CubeA (value-only remote patch).
    {
        auto remote = std::move(*SceneSerializer::fromJson(SceneSerializer::toJson(scene)));
        const entt::entity ra = remote->findByUuid(scene.uuidOf(a));
        remote->registry().get<TransformComponent>(ra).position = {3.5f, 1.0f, -2.0f};
        remote->registry().get<MeshRendererComponent>(ra).roughness = 0.6f;
        const ScenePatch patch = ScenePatch::between(SceneIndex::fromScene(scene), SceneIndex::fromScene(*remote));
        ctx.applyPatch(patch);
        processEvents();
    }
    EXPECT_EQ(inspector.rebuildCount(), initialRebuilds) << "remote value edits must refresh in place";
    ASSERT_FALSE(watchedSpin.isNull()) << "existing inspector widgets must survive remote value edits";
    EXPECT_NEAR(scene.registry().get<TransformComponent>(a).position.x, 3.5f, 1e-4f);

    // Simulate User B creating CubeC and adding a Light to CubeB (structural patch on OTHER entities).
    {
        auto remote = std::move(*SceneSerializer::fromJson(SceneSerializer::toJson(scene)));
        (void)remote->createEntity("CubeC");
        remote->registry().emplace<LightComponent>(remote->findByUuid(scene.uuidOf(b)));
        const ScenePatch patch = ScenePatch::between(SceneIndex::fromScene(scene), SceneIndex::fromScene(*remote));
        ctx.applyPatch(patch);
        processEvents();
    }
    EXPECT_EQ(inspector.rebuildCount(), initialRebuilds) << "edits to other entities must not rebuild inspected entity";
    ASSERT_FALSE(watchedSpin.isNull());

    // Collaborator selection banner updates in place without rebuilding.
    inspector.setRemoteCollaborators({QStringLiteral("Alice")});
    processEvents();
    EXPECT_EQ(inspector.rebuildCount(), initialRebuilds);
    auto* banner = inspector.findChild<QLabel*>(QStringLiteral("inspectorCollabBanner"));
    ASSERT_NE(banner, nullptr);
    EXPECT_TRUE(banner->isVisible());
    EXPECT_TRUE(banner->text().contains(QStringLiteral("Alice")));

    // Adding a component to the inspected entity itself DOES trigger one rebuild (preserving sections).
    {
        auto remote = std::move(*SceneSerializer::fromJson(SceneSerializer::toJson(scene)));
        remote->registry().emplace<LightComponent>(remote->findByUuid(scene.uuidOf(a)));
        const ScenePatch patch = ScenePatch::between(SceneIndex::fromScene(scene), SceneIndex::fromScene(*remote));
        ctx.applyPatch(patch);
        processEvents();
    }
    EXPECT_EQ(inspector.rebuildCount(), initialRebuilds + 1);
}

TEST(McpServerTest, HttpJsonRpcLifecycleEntityCrudAndPlutoAnalysis) {
    test::TempDir dir("lumora_mcp_test");
    Scene scene("McpScene");
    editor::EditorContext ctx;
    ctx.setScene(&scene, false);

    editor::McpServer::Callbacks cb;
    cb.projectName = [] { return QStringLiteral("McpDemo"); };
    cb.projectRoot = [&] { return dir.path(); };
    cb.scenePath = [&] { return QString::fromStdString((dir.path() / "Content/Scenes/Main.lscene").string()); };
    cb.isPlaying = [] { return false; };
    cb.isPaused = [] { return false; };
    cb.inCollabSession = [] { return false; };
    cb.captureViewportPng = [](int w, int h) -> QByteArray {
        QImage img(w, h, QImage::Format_RGBA8888);
        img.fill(Qt::darkCyan);
        QByteArray bytes;
        QBuffer buf(&bytes);
        if (buf.open(QIODevice::WriteOnly)) img.save(&buf, "PNG");
        return bytes;
    };
    glm::vec3 camPos{0.0f}, camTarget{0.0f};
    cb.setCamera = [&](const std::optional<glm::vec3>& p, const std::optional<glm::vec3>& l,
                       const std::optional<Uuid>& focus, float dist, glm::vec3* outP, glm::vec3* outT) {
        if (p) camPos = *p;
        if (l) camTarget = *l;
        if (focus) {
            camPos = glm::vec3(0.0f, 0.0f, dist > 0.0f ? dist : 4.0f);
            camTarget = glm::vec3(1.0f, 2.0f, 3.0f);
        }
        if (outP) *outP = camPos;
        if (outT) *outT = camTarget;
        return true;
    };
    QString writtenMat;
    cb.onMaterialWritten = [&](const QString& rel) { writtenMat = rel; };
    std::string ranPluto;
    cb.runPlutoConsole = [&](const std::string& code, std::string&) {
        ranPluto = code;
        return true;
    };

    editor::McpServer server(ctx, std::move(cb));
    ASSERT_TRUE(server.start(0, false));
    ASSERT_GT(server.port(), 0u);

    auto httpRoundTrip = [&](const QByteArray& rawReq) -> QByteArray {
        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, server.port());
        EXPECT_TRUE(waitFor([&] { return client.state() == QAbstractSocket::ConnectedState; }, 2000));
        client.write(rawReq);
        client.flush();
        QByteArray response;
        EXPECT_TRUE(waitFor([&] {
            if (client.bytesAvailable() > 0) response.append(client.readAll());
            return client.state() == QAbstractSocket::UnconnectedState && !response.isEmpty();
        }, 2000));
        if (client.bytesAvailable() > 0) response.append(client.readAll());
        return response;
    };

    // 1. GET /health
    {
        const QByteArray raw = httpRoundTrip("GET /health HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n");
        ASSERT_TRUE(raw.startsWith("HTTP/1.1 200 OK"));
        const qsizetype sep = raw.indexOf("\r\n\r\n");
        ASSERT_GT(sep, 0);
        const auto health = nlohmann::json::parse(raw.mid(sep + 4).toStdString());
        EXPECT_EQ(health.value("status", ""), "ok");
        EXPECT_EQ(health.value("port", 0), static_cast<int>(server.port()));
    }

    auto postRpc = [&](const nlohmann::json& payload) -> nlohmann::json {
        const std::string body = payload.dump();
        QByteArray req = "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\nContent-Length: " +
                         QByteArray::number(static_cast<qsizetype>(body.size())) + "\r\n\r\n" +
                         QByteArray::fromStdString(body);
        const QByteArray raw = httpRoundTrip(req);
        EXPECT_TRUE(raw.startsWith("HTTP/1.1 200 OK")) << raw.toStdString();
        const qsizetype sep = raw.indexOf("\r\n\r\n");
        return nlohmann::json::parse(raw.mid(sep + 4).toStdString());
    };

    // 2. initialize + tools/list
    const auto initResp = postRpc({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"}, {"params", nlohmann::json::object()}});
    EXPECT_EQ(initResp["result"]["serverInfo"]["name"], "lumora-editor");

    const auto listResp = postRpc({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
    ASSERT_TRUE(listResp["result"]["tools"].is_array());
    EXPECT_GE(listResp["result"]["tools"].size(), 15u);

    // 3. create_entity -> set_component_field -> undo
    const auto createdResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 3},
         {"method", "tools/call"},
         {"params",
          {{"name", "create_entity"},
           {"arguments", {{"name", "AiCube"}, {"primitive", "cube"}, {"position", {1.0, 2.0, 3.0}}}}}}});
    ASSERT_FALSE(createdResp["result"]["isError"].get<bool>());
    const auto createdData = nlohmann::json::parse(createdResp["result"]["content"][0]["text"].get<std::string>());
    const std::string uuid = createdData["uuid"].get<std::string>();
    ASSERT_EQ(scene.entityCount(), 1u);

    const auto fieldResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 4},
         {"method", "tools/call"},
         {"params",
          {{"name", "set_component_field"},
           {"arguments", {{"uuid", uuid}, {"component", "MeshRenderer"}, {"field", "roughness"}, {"value", 0.12}}}}}});
    ASSERT_FALSE(fieldResp["result"]["isError"].get<bool>());
    const entt::entity e = scene.findByUuid(*Uuid::parse(uuid));
    ASSERT_TRUE(e != entt::null);
    EXPECT_NEAR(scene.registry().get<MeshRendererComponent>(e).roughness, 0.12f, 1e-4f);

    // 4. Project file path-jail security + Pluto analyzer tool
    const auto escapeResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 5},
         {"method", "tools/call"},
         {"params", {{"name", "write_project_file"}, {"arguments", {{"path", "../escape.txt"}, {"content", "nope"}}}}}});
    EXPECT_TRUE(escapeResp["result"]["isError"].get<bool>()) << "must block path traversal outside project root";

    const auto PlutoResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 6},
         {"method", "tools/call"},
         {"params",
          {{"name", "analyze_pluto"},
           {"arguments", {{"strict", true}, {"source", "local x = )\nreturn {}\n"}}}}}});
    ASSERT_FALSE(PlutoResp["result"]["isError"].get<bool>());
    const auto PlutoData = nlohmann::json::parse(PlutoResp["result"]["content"][0]["text"].get<std::string>());
    EXPECT_GE(PlutoData["count"].get<int>(), 1);

    // 4b. capture_viewport returns base64 PNG image content
    const auto capResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 7},
         {"method", "tools/call"},
         {"params", {{"name", "capture_viewport"}, {"arguments", {{"width", 128}, {"height", 72}}}}}});
    ASSERT_FALSE(capResp["result"]["isError"].get<bool>());
    ASSERT_GE(capResp["result"]["content"].size(), 2u);
    EXPECT_EQ(capResp["result"]["content"][0]["type"], "image");
    EXPECT_EQ(capResp["result"]["content"][0]["mimeType"], "image/png");
    const QByteArray decodedPng =
        QByteArray::fromBase64(QByteArray::fromStdString(capResp["result"]["content"][0]["data"].get<std::string>()));
    EXPECT_TRUE(decodedPng.startsWith("\x89PNG"));

    // 4c. focus_camera, create_material, set_material_field, run_pluto_console
    const auto focusResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 8},
         {"method", "tools/call"},
         {"params", {{"name", "focus_camera"}, {"arguments", {{"uuid", uuid}, {"distance", 6.5}}}}}});
    ASSERT_FALSE(focusResp["result"]["isError"].get<bool>());
    EXPECT_FLOAT_EQ(camPos.z, 6.5f);

    const auto matResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 9},
         {"method", "tools/call"},
         {"params",
          {{"name", "create_material"},
           {"arguments", {{"path", "Content/Materials/Neon.lmat"}, {"metallic", 0.9}, {"roughness", 0.1}, {"assignTo", uuid}}}}}});
    ASSERT_FALSE(matResp["result"]["isError"].get<bool>());
    EXPECT_EQ(writtenMat, QStringLiteral("Content/Materials/Neon.lmat"));
    EXPECT_EQ(scene.registry().get<MeshRendererComponent>(e).material, "Content/Materials/Neon.lmat");

    const auto matEditResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 10},
         {"method", "tools/call"},
         {"params",
          {{"name", "set_material_field"},
           {"arguments", {{"path", "Content/Materials/Neon.lmat"}, {"field", "roughness"}, {"value", 0.25}}}}}});
    ASSERT_FALSE(matEditResp["result"]["isError"].get<bool>());

    const auto luaRunResp = postRpc(
        {{"jsonrpc", "2.0"},
         {"id", 11},
         {"method", "tools/call"},
         {"params", {{"name", "run_pluto_console"}, {"arguments", {{"code", "print('hello from MCP')"}}}}}});
    ASSERT_FALSE(luaRunResp["result"]["isError"].get<bool>());
    EXPECT_EQ(ranPluto, "print('hello from MCP')");

    // 5. Undo reverts MCP edits cleanly
    ctx.undoStack().undo();  // reverts assign material
    ctx.undoStack().undo();  // reverts roughness
    EXPECT_NEAR(scene.registry().get<MeshRendererComponent>(e).roughness, 0.5f, 1e-4f);
    ctx.undoStack().undo();  // reverts create_entity
    EXPECT_EQ(scene.entityCount(), 0u);
}

TEST(CodeEditor, LiveCollabCursorsMouseAndNonDestructiveRemoteEdit) {
    test::TempDir dir("lumora_code_collab");
    const auto scriptPath = dir.path() / "Scripts" / "Hero.pluto";
    std::filesystem::create_directories(scriptPath.parent_path());
    std::ofstream(scriptPath) << "local Hero = Pluto.extend()\nfunction Hero:update(dt)\nend\nreturn Hero\n";

    editor::CodeEditorPanel panel;
    panel.setProjectRoot(app::toQString(dir.path()));
    panel.resize(640, 400);
    panel.show();
    editor::CodeEdit* edit = panel.openFile(app::toQString(scriptPath));
    ASSERT_NE(edit, nullptr);
    edit->goToLine(4, 1);

    // Apply remote collaborator typing caret, selection, and mouse pointer.
    editor::RemoteCodeCursor rc;
    rc.id = 2;
    rc.name = QStringLiteral("Alice");
    rc.color = QColor(QStringLiteral("#4fb3ff"));
    rc.file = QStringLiteral("Scripts/Hero.pluto");
    rc.line = 2;
    rc.col = 11;
    rc.anchorLine = 2;
    rc.anchorCol = 7;
    rc.hasMouse = true;
    rc.mouseLine = 3;
    rc.mouseCol = 10;
    rc.typing = true;
    panel.setRemoteCodePresence({rc});
    processEvents();

    ASSERT_EQ(edit->remoteCursors().size(), 1u);
    auto* badge = panel.findChild<QLabel*>(QStringLiteral("codeCollabBadge"));
    ASSERT_NE(badge, nullptr);
    EXPECT_TRUE(badge->isVisible());
    EXPECT_TRUE(badge->text().contains(QStringLiteral("Alice")));

    // Force paintEvent with remote caret + selection + mouse arrow (must render cleanly).
    const QPixmap snap = edit->grab();
    EXPECT_FALSE(snap.isNull());

    // Remote edit on line 2 updates buffer in place without breaking local cursor on line 4+.
    const QString updated =
        QStringLiteral("local Hero = Pluto.extend()\n-- added by Alice\nfunction Hero:update(dt)\nend\nreturn Hero\n");
    panel.applyRemoteCodeEdit(QStringLiteral("Scripts/Hero.pluto"), updated, true);
    processEvents();
    EXPECT_EQ(edit->toPlainText(), updated);
    EXPECT_FALSE(edit->document()->isModified());
}

TEST_F(EditorUiTest, Mode2DAutoEnableToggleTilemapAndSpriteDrop) {
    // Create a 2D Platformer project and open it in the editor.
    auto proj2d = Project::create(dir_.path() / "Game2D", "Game2D", ProjectTemplate::Platformer2D);
    ASSERT_TRUE(proj2d.has_value()) << proj2d.error().message;
    ASSERT_TRUE(application_->openEditor(app::toQString(proj2d->descriptorPath())));
    processEvents();
    editor::EditorWindow* editor = application_->editor();
    ASSERT_NE(editor, nullptr);

    // 2D project opens automatically in 2D orthographic viewport mode.
    EXPECT_TRUE(editor->isMode2D());
    EXPECT_TRUE(editor->viewportClient().viewportCamera(16.0f / 9.0f).orthographic);
    EXPECT_TRUE(editor->viewportClient().viewportSettings().grid2D);
    EXPECT_TRUE(editor->viewportClient().gizmo().isMode2D());

    // Toggling 2D/3D switches projection and gizmo mode.
    editor->setMode2D(false);
    EXPECT_FALSE(editor->isMode2D());
    EXPECT_FALSE(editor->viewportClient().viewportCamera(16.0f / 9.0f).orthographic);
    EXPECT_FALSE(editor->viewportClient().viewportSettings().grid2D);
    editor->setMode2D(true);
    EXPECT_TRUE(editor->isMode2D());

    // Painting with TilemapPalettePanel modifies the tilemap and supports Undo.
    ASSERT_NE(editor->tilemapPanel(), nullptr);
    Scene& scene = *editor->editScene();
    entt::entity tmEntity = entt::null;
    for (auto [e, tm] : scene.registry().view<TilemapComponent>().each()) tmEntity = e;
    ASSERT_NE(tmEntity, entt::entity{entt::null});
    editor->context().select(scene.uuidOf(tmEntity));
    processEvents();

    const glm::vec3 tmOrigin = scene.registry().get<TransformComponent>(tmEntity).position;
    editor->tilemapPanel()->setActiveTile(3);
    ASSERT_TRUE(editor->tilemapPanel()->paintAtWorldXY({tmOrigin.x + 1.5f, tmOrigin.y + 2.5f}, false));
    EXPECT_EQ(scene.registry().get<TilemapComponent>(tmEntity).tileAt(1, 2), 3);
    editor->context().undoStack().undo();
    EXPECT_EQ(scene.registry().get<TilemapComponent>(tmEntity).tileAt(1, 2), -1);

    // Dropping a PNG sprite onto the 2D viewport creates an entity with SpriteRendererComponent.
    const QString spritePath = app::toQString(proj2d->contentDir() / "hero.png");
    QImage img(16, 16, QImage::Format_RGBA8888);
    img.fill(Qt::green);
    ASSERT_TRUE(img.save(spritePath, "PNG"));

    const std::size_t beforeCount = scene.entityCount();
    editor->dropOnViewport({spritePath}, glm::vec2(0.0f, 0.0f));
    processEvents();
    EXPECT_EQ(scene.entityCount(), beforeCount + 1u);
    const entt::entity created = editor->context().selectedEntity();
    ASSERT_NE(created, entt::entity{entt::null});
    ASSERT_TRUE(scene.registry().all_of<SpriteRendererComponent>(created));
    EXPECT_EQ(scene.registry().get<SpriteRendererComponent>(created).texture, "Content/hero.png");

    // Auto-Tiling (Rule Tiles 4-bit) updates painted cells & neighbours with Undo.
    editor->context().select(scene.uuidOf(tmEntity));
    processEvents();
    editor->tilemapPanel()->setAutoTile(true);
    ASSERT_TRUE(editor->tilemapPanel()->paintAtWorldXY({tmOrigin.x + 2.5f, tmOrigin.y + 4.5f}, false));
    ASSERT_TRUE(editor->tilemapPanel()->paintAtWorldXY({tmOrigin.x + 3.5f, tmOrigin.y + 4.5f}, false));
    EXPECT_EQ(scene.registry().get<TilemapComponent>(tmEntity).tileAt(2, 4), 2) << "left tile connects East (bit 2)";
    EXPECT_EQ(scene.registry().get<TilemapComponent>(tmEntity).tileAt(3, 4), 8) << "right tile connects West (bit 8)";
    editor->context().undoStack().undo();
    EXPECT_EQ(scene.registry().get<TilemapComponent>(tmEntity).tileAt(3, 4), -1);
    EXPECT_EQ(scene.registry().get<TilemapComponent>(tmEntity).tileAt(2, 4), 0) << "undo restored isolated mask";

    // Sprite Sheet Slicer slices a SpriteRendererComponent + SpriteAnimatorComponent with Undo.
    const Uuid spriteId = scene.uuidOf(created);
    scene.registry().emplace<SpriteAnimatorComponent>(created);
    editor->context().select(spriteId);
    processEvents();
    ASSERT_TRUE(editor->tilemapPanel()->sliceSelectedSprite(4, 2, 5));
    const auto& slicedSr = scene.registry().get<SpriteRendererComponent>(created);
    EXPECT_NEAR(slicedSr.uvRect.x, 0.25f, 1e-4f);
    EXPECT_NEAR(slicedSr.uvRect.y, 0.5f, 1e-4f);
    EXPECT_NEAR(slicedSr.uvRect.z, 0.5f, 1e-4f);
    EXPECT_NEAR(slicedSr.uvRect.w, 1.0f, 1e-4f);
    EXPECT_EQ(scene.registry().get<SpriteAnimatorComponent>(created).currentFrame, 5);
    editor->context().undoStack().undo();
    EXPECT_NEAR(scene.registry().get<SpriteRendererComponent>(created).uvRect.x, 0.0f, 1e-4f);
}

TEST_F(EditorUiTest, EditorWindowFitsInside1280x720WithoutClippingDocks) {
    auto editor = openEditor();
    editor->resize(1280, 720);
    editor->show();
    processEvents();

    QString breakdown;
    for (QDockWidget* d : editor->findChildren<QDockWidget*>()) {
        breakdown += QStringLiteral("%1=%2(w=%3) ").arg(d->objectName()).arg(d->minimumSizeHint().width()).arg(d->widget() ? d->widget()->minimumSizeHint().width() : -1);
    }
    EXPECT_LE(editor->minimumSizeHint().width(), 960)
        << "dock panels must not force a minimum width wider than 1080p HiDPI screens: "
        << breakdown.toStdString();
    auto* inspectorDock = editor->findChild<QDockWidget*>(QStringLiteral("dock.inspector"));
    ASSERT_NE(inspectorDock, nullptr);
    EXPECT_TRUE(inspectorDock->isVisible());
    EXPECT_GE(inspectorDock->width(), 220) << "Inspector dock must not be crushed narrow";
    EXPECT_LE(inspectorDock->geometry().right(), editor->width())
        << "Inspector dock must stay completely inside the window bounds";
}

TEST_F(EditorUiTest, HubWindowAdaptsToPhoneViewportWithoutClipping) {
    application_->showHub();
    processEvents();
    ASSERT_NE(application_->hub(), nullptr);
    auto* hub = application_->hub();

    // Phone portrait viewport (380x780): sidebar hides, bottom mobile nav shows, no horizontal overflow.
    hub->setMinimumSize(320, 480);
    hub->resize(380, 780);
    processEvents();

    auto* sidebar = hub->findChild<QWidget*>(QStringLiteral("hubSidebar"));
    auto* mobileNav = hub->findChild<QWidget*>(QStringLiteral("hubMobileNav"));
    auto* list = hub->findChild<QListView*>(QStringLiteral("projectList"));
    ASSERT_NE(sidebar, nullptr);
    ASSERT_NE(mobileNav, nullptr);
    ASSERT_NE(list, nullptr);

    EXPECT_FALSE(sidebar->isVisible());
    EXPECT_TRUE(mobileNav->isVisible());
    EXPECT_LE(hub->width(), 380);
    EXPECT_LE(mobileNav->geometry().right(), hub->width());
    EXPECT_LE(mobileNav->geometry().bottom(), hub->height());
    EXPECT_GE(list->width(), 300);

    // Desktop viewport (1240x780): sidebar returns, mobile nav hides.
    hub->resize(1240, 780);
    processEvents();
    EXPECT_TRUE(sidebar->isVisible());
    EXPECT_FALSE(mobileNav->isVisible());
}
