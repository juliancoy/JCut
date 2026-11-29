#include <QtTest/QtTest>

#include "../project_manager.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

namespace {

QString sourceFile(const QString& relativePath)
{
    QFile file(QStringLiteral(JCUT_SOURCE_DIR "/") + relativePath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

QString functionBody(const QString& source, const QString& signature)
{
    const qsizetype signatureStart = source.indexOf(signature);
    if (signatureStart < 0) {
        return {};
    }
    const qsizetype openingBrace = source.indexOf(QLatin1Char('{'), signatureStart);
    if (openingBrace < 0) {
        return {};
    }

    int depth = 0;
    for (qsizetype index = openingBrace; index < source.size(); ++index) {
        if (source.at(index) == QLatin1Char('{')) {
            ++depth;
        } else if (source.at(index) == QLatin1Char('}') && --depth == 0) {
            return source.mid(signatureStart, index - signatureStart + 1);
        }
    }
    return {};
}

} // namespace

class TestMediaRootContract final : public QObject
{
    Q_OBJECT

private slots:
    void changingMediaRootChangesProjectStorage();
    void loadingStateDoesNotRedirectProjectStorage();
    void asynchronousStartupDoesNotRedirectProjectStorage();
    void serializedStateUsesProjectRoot();
    void stateRestoreUsesProjectRoot();
    void projectSelectionsAreIndependentPerManager();
    void multiWindowLaunchContract();
    void recentProjectsTrackOrderAcrossRoots();
    void qtStateRoundTripPreservesImGuiMediaItemsExtension();
};

void TestMediaRootContract::changingMediaRootChangesProjectStorage()
{
    const QString body = functionBody(
        sourceFile(QStringLiteral("project_state.cpp")),
        QStringLiteral("void EditorWindow::changeMediaRoot(const QString &path)"));
    QVERIFY2(!body.isEmpty(), "changeMediaRoot implementation must remain discoverable");
    QVERIFY(body.contains(QStringLiteral("flushStateSaveNow()")));
    QVERIFY(body.contains(QStringLiteral("flushHistorySaveNow()")));
    QVERIFY(body.contains(QStringLiteral("m_projectManager->changeRootDirPath(requestedRoot)")));
    QVERIFY(body.contains(QRegularExpression(QStringLiteral("\\bloadState\\s*\\("))));
    QVERIFY(body.contains(QStringLiteral("refreshProjectsList()")));
}

void TestMediaRootContract::loadingStateDoesNotRedirectProjectStorage()
{
    const QString body = functionBody(
        sourceFile(QStringLiteral("project_state.cpp")),
        QStringLiteral("void EditorWindow::loadState()"));
    QVERIFY2(!body.isEmpty(), "loadState implementation must remain discoverable");
    QVERIFY(!body.contains(QStringLiteral("synchronizeProjectRootForState")));
    QVERIFY(body.contains(QStringLiteral("applyStateJson(root)")));
}

void TestMediaRootContract::asynchronousStartupDoesNotRedirectProjectStorage()
{
    const QString source = sourceFile(QStringLiteral("editor.cpp"));
    QVERIFY(!source.contains(QStringLiteral("synchronizeProjectRootForState")));
    QVERIFY(source.contains(QStringLiteral(
        "applyStateJson(result.value(QStringLiteral(\"root\")).toObject())")));
}

void TestMediaRootContract::serializedStateUsesProjectRoot()
{
    const QString body = functionBody(
        sourceFile(QStringLiteral("project_state.cpp")),
        QStringLiteral("QJsonObject EditorWindow::buildStateJson() const"));
    QVERIFY2(!body.isEmpty(), "buildStateJson implementation must remain discoverable");
    QVERIFY(!body.contains(QStringLiteral("m_explorerPane->currentRootPath()")));
    QVERIFY(body.contains(QStringLiteral("m_projectManager->rootDirPath()")));
    QVERIFY(body.contains(QStringLiteral("root[QStringLiteral(\"mediaRoot\")] = mediaRoot")));
    QVERIFY(!body.contains(QStringLiteral("root[QStringLiteral(\"explorerRoot\")]")));
}

void TestMediaRootContract::stateRestoreUsesProjectRoot()
{
    const QString body = functionBody(
        sourceFile(QStringLiteral("editor.cpp")),
        QStringLiteral("void EditorWindow::applyStateJson(const QJsonObject &root)"));
    QVERIFY2(!body.isEmpty(), "applyStateJson implementation must remain discoverable");
    QVERIFY(body.contains(QStringLiteral("m_projectManager->rootDirPath()")));
    QVERIFY(!body.contains(QStringLiteral("root.value(QStringLiteral(\"mediaRoot\"))")));
    QVERIFY(!body.contains(QStringLiteral("root.value(QStringLiteral(\"explorerRoot\"))")));
    QVERIFY(body.contains(QStringLiteral("const QString mediaRoot = resolvedRootPath")));
    QVERIFY(body.contains(QStringLiteral("m_explorerPane->setInitialRootPath(mediaRoot)")));
}

void TestMediaRootContract::projectSelectionsAreIndependentPerManager()
{
    QStandardPaths::setTestModeEnabled(true);
    QSettings(QStringLiteral("PanelTalkEditor"), QStringLiteral("JCut")).clear();
    QTemporaryDir root;
    QVERIFY(root.isValid());
    QVERIFY(QDir().mkpath(root.filePath(QStringLiteral("projects/alpha"))));
    QVERIFY(QDir().mkpath(root.filePath(QStringLiteral("projects/beta"))));
    QFile marker(root.filePath(QStringLiteral("projects/.current_project")));
    QVERIFY(marker.open(QIODevice::WriteOnly | QIODevice::Truncate));
    QCOMPARE(marker.write("alpha\n"), qint64(6));
    marker.close();

    const QByteArray previousRoot = qgetenv("JCUT_PROJECT_ROOT");
    qputenv("JCUT_PROJECT_ROOT", root.path().toUtf8());

    ProjectManager first;
    first.loadProjectsFromFolders();
    QCOMPARE(first.currentProjectIdOrDefault(), QStringLiteral("alpha"));

    ProjectManager second;
    second.loadProjectsFromFolders();
    second.switchToProject(QStringLiteral("beta"));
    QCOMPARE(second.currentProjectIdOrDefault(), QStringLiteral("beta"));
    first.refreshProjectsList();
    first.loadProjectsFromFolders();
    QCOMPARE(first.currentProjectIdOrDefault(), QStringLiteral("alpha"));

    QVERIFY(marker.open(QIODevice::ReadOnly));
    QCOMPARE(QString::fromUtf8(marker.readAll()).trimmed(), QStringLiteral("alpha"));

    if (previousRoot.isNull()) {
        qunsetenv("JCUT_PROJECT_ROOT");
    } else {
        qputenv("JCUT_PROJECT_ROOT", previousRoot);
    }
}

void TestMediaRootContract::recentProjectsTrackOrderAcrossRoots()
{
    QSettings settings(QStringLiteral("PanelTalkEditor"), QStringLiteral("JCut"));
    settings.clear();
    QTemporaryDir firstRoot;
    QTemporaryDir secondRoot;
    QVERIFY(firstRoot.isValid());
    QVERIFY(secondRoot.isValid());
    QVERIFY(QDir().mkpath(firstRoot.filePath(QStringLiteral("projects/alpha"))));
    QVERIFY(QDir().mkpath(secondRoot.filePath(QStringLiteral("projects/beta"))));
    const QByteArray previousRoot = qgetenv("JCUT_PROJECT_ROOT");
    qputenv("JCUT_PROJECT_ROOT", firstRoot.path().toUtf8());
    ProjectManager first;
    first.loadProjectsFromFolders();
    first.switchToProject(QStringLiteral("alpha"));
    qputenv("JCUT_PROJECT_ROOT", secondRoot.path().toUtf8());
    ProjectManager second;
    second.loadProjectsFromFolders();
    second.switchToProject(QStringLiteral("beta"));
    if (previousRoot.isNull()) {
        qunsetenv("JCUT_PROJECT_ROOT");
    } else {
        qputenv("JCUT_PROJECT_ROOT", previousRoot);
    }

    auto recent = ProjectManager::recentProjects();
    QCOMPARE(recent.at(0).rootPath, secondRoot.path());
    QCOMPARE(recent.at(0).projectId, QStringLiteral("beta"));
    QCOMPARE(recent.at(1).rootPath, firstRoot.path());
    first.saveCurrentProjectMarker(false); // autosave does not change recency
    QCOMPARE(ProjectManager::recentProjects().first().projectId, QStringLiteral("beta"));
    first.saveCurrentProjectMarker();
    first.saveCurrentProjectMarker(); // opening again promotes without duplicating
    recent = ProjectManager::recentProjects();
    QCOMPARE(recent.size(), 2);
    QCOMPARE(recent.at(0).rootPath, firstRoot.path());
    QCOMPARE(recent.at(0).projectId, QStringLiteral("alpha"));
    QCOMPARE(recent.at(1).projectId, QStringLiteral("beta"));
    QCOMPARE(second.rootDirPath(), secondRoot.path());
    QCOMPARE(first.rootDirPath(), firstRoot.path());

    QVERIFY(QDir(secondRoot.filePath(QStringLiteral("projects/beta"))).removeRecursively());
    recent = ProjectManager::recentProjects();
    QCOMPARE(recent.size(), 1);
    for (const auto& entry : recent) {
        QVERIFY(entry.projectId != QStringLiteral("beta"));
    }
    settings.setValue(QStringLiteral("projects/recent"), QStringList{
        QStringLiteral("malformed"),
        firstRoot.path() + QChar(0x1f) + QStringLiteral("../escape"),
        firstRoot.path() + QChar(0x1f) + QStringLiteral("alpha"),
        firstRoot.path() + QChar(0x1f) + QStringLiteral("alpha")});
    settings.sync();
    QCOMPARE(ProjectManager::recentProjects().size(), 1);
    settings.clear();
}

void TestMediaRootContract::multiWindowLaunchContract()
{
    const QString mainSource = sourceFile(QStringLiteral("editor_main.cpp"));
    QVERIFY(!mainSource.contains(QStringLiteral("PanelTalkEditor.lock")));
    QVERIFY(mainSource.contains(QStringLiteral("QStringLiteral(\"project\")")));
    QVERIFY(mainSource.contains(QStringLiteral("parser.value(projectOption)")));
    QVERIFY(mainSource.contains(QStringLiteral("project-root")));
    QVERIFY(mainSource.contains(QStringLiteral("qputenv(\"JCUT_PROJECT_ROOT\"")));

    const QString setupSource = sourceFile(QStringLiteral("editor_setup.cpp"));
    QVERIFY(setupSource.contains(QStringLiteral("candidate < 40200")));
    QVERIFY(setupSource.contains(QStringLiteral("m_startupProjectId")));
    QVERIFY(setupSource.contains(QStringLiteral("acquireProjectSessionLock(projectId")));
    QVERIFY(setupSource.contains(QStringLiteral("QCoreApplication::applicationPid()")));

    const QString stateSource = sourceFile(QStringLiteral("project_state.cpp"));
    QVERIFY(stateSource.contains(QStringLiteral(".jcut-edit.lock")));
    QVERIFY(stateSource.contains(QStringLiteral("m_projectReadOnly")));
    QVERIFY(stateSource.contains(QStringLiteral("Open %1 in New Window")) ||
            sourceFile(QStringLiteral("projects.cpp")).contains(
                QStringLiteral("Open %1 in New Window")));
}

void TestMediaRootContract::qtStateRoundTripPreservesImGuiMediaItemsExtension()
{
    const QString applyBody = functionBody(
        sourceFile(QStringLiteral("editor.cpp")),
        QStringLiteral("void EditorWindow::applyStateJson(const QJsonObject &root)"));
    QVERIFY2(!applyBody.isEmpty(), "applyStateJson implementation must remain discoverable");
    QVERIFY(applyBody.contains(QStringLiteral(
        "m_projectMediaItemsExtension =")));
    QVERIFY(applyBody.contains(QStringLiteral(
        "root.value(QStringLiteral(\"mediaItems\")).toArray()")));

    const QString buildBody = functionBody(
        sourceFile(QStringLiteral("project_state.cpp")),
        QStringLiteral("QJsonObject EditorWindow::buildStateJson() const"));
    QVERIFY2(!buildBody.isEmpty(), "buildStateJson implementation must remain discoverable");
    QVERIFY(buildBody.contains(QStringLiteral(
        "root[QStringLiteral(\"mediaItems\")] = m_projectMediaItemsExtension")));
}

QTEST_APPLESS_MAIN(TestMediaRootContract)
#include "test_media_root_contract.moc"
