#include "projects.h"
#include "project_manager.h"

#include <QDir>
#include <QLabel>
#include <QListWidget>
#include <QListWidgetItem>
#include <QMenu>
#include <QPushButton>
#include <QSignalBlocker>
#include <QFont>

ProjectsTab::ProjectsTab(const Widgets& widgets, const Dependencies& deps, QObject* parent)
    : QObject(parent)
    , m_widgets(widgets)
    , m_deps(deps)
{
}

void ProjectsTab::wire()
{
    if (m_widgets.projectsList) {
        connect(m_widgets.projectsList, &QListWidget::itemSelectionChanged,
                this, &ProjectsTab::onProjectSelectionChanged);
        m_widgets.projectsList->setContextMenuPolicy(Qt::CustomContextMenu);
        connect(m_widgets.projectsList, &QListWidget::customContextMenuRequested,
                this, &ProjectsTab::onProjectContextMenuRequested);
    }
    if (m_widgets.newProjectButton) {
        connect(m_widgets.newProjectButton, &QPushButton::clicked, this, [this]() {
            if (m_deps.createProject) {
                m_deps.createProject();
            }
        });
    }
    if (m_widgets.saveProjectAsButton) {
        connect(m_widgets.saveProjectAsButton, &QPushButton::clicked, this, [this]() {
            if (m_deps.saveProjectAs) {
                m_deps.saveProjectAs();
            }
        });
    }
    if (m_widgets.renameProjectButton) {
        connect(m_widgets.renameProjectButton, &QPushButton::clicked,
                this, &ProjectsTab::onRenameClicked);
    }
}

void ProjectsTab::onProjectContextMenuRequested(const QPoint& position)
{
    if (!m_widgets.projectsList || !m_deps.openProjectInNewWindow) {
        return;
    }
    QListWidgetItem* item = m_widgets.projectsList->itemAt(position);
    if (!item) {
        return;
    }
    const QString projectId = item->data(Qt::UserRole).toString();
    if (projectId.isEmpty()) {
        return;
    }

    QMenu menu(m_widgets.projectsList);
    QAction* openAction = menu.addAction(QStringLiteral("Open %1 in New Window").arg(projectId));
    if (menu.exec(m_widgets.projectsList->viewport()->mapToGlobal(position)) == openAction) {
        m_deps.openProjectInNewWindow(projectId);
    }
}

void ProjectsTab::refresh()
{
    if (!m_widgets.projectsList) {
        return;
    }

    const QString currentProject =
        m_deps.projectManager ? m_deps.projectManager->currentProjectName() : QString();
    const QString rootDir =
        m_deps.projectManager ? QDir::toNativeSeparators(m_deps.projectManager->rootDirPath()) : QString();
    const QString activeProjectPath =
        m_deps.projectManager
            ? QDir::toNativeSeparators(m_deps.projectManager->projectPath(currentProject))
            : QString();
    const QStringList projectIds =
        m_deps.projectManager ? m_deps.projectManager->availableProjectIds() : QStringList{};

    const QSignalBlocker blocker(m_widgets.projectsList);
    m_updatingList = true;
    m_widgets.projectsList->clear();

    for (const QString& projectId : projectIds) {
        auto* item = new QListWidgetItem(projectId, m_widgets.projectsList);
        item->setData(Qt::UserRole, projectId);
        if (m_deps.projectManager) {
            item->setToolTip(QDir::toNativeSeparators(m_deps.projectManager->projectPath(projectId)));
        }
        if (projectId == currentProject) {
            QFont font = item->font();
            font.setBold(true);
            item->setFont(font);
            item->setText(QStringLiteral("Current  %1").arg(projectId));
            item->setStatusTip(QStringLiteral("Current project"));
            item->setSelected(true);
        }
    }

    if (m_widgets.projectSectionLabel) {
        const QString projectName = currentProject.isEmpty() ? QStringLiteral("default") : currentProject;
        m_widgets.projectSectionLabel->setText(QStringLiteral(
            "<span style=\"color:#a9bfd4; font-size:11px; font-weight:700; letter-spacing:0.08em;\">"
            "ACTIVE PROJECT</span><br>"
            "<span style=\"color:#ffffff; font-size:17px; font-weight:700;\">%1</span>")
            .arg(projectName.toHtmlEscaped()));
    }
    if (m_widgets.projectPathLabel) {
        QStringList lines;
        lines.push_back(QStringLiteral("Project Path: %1").arg(activeProjectPath));
        lines.push_back(QStringLiteral("Project Root: %1").arg(rootDir));
        lines.push_back(QStringLiteral("Available Projects: %1").arg(projectIds.size()));
        m_widgets.projectPathLabel->setText(lines.join(QLatin1Char('\n')));
        m_widgets.projectPathLabel->setToolTip(activeProjectPath);
    }
    if (m_widgets.renameProjectButton) {
        m_widgets.renameProjectButton->setEnabled(!selectedProjectId().isEmpty());
    }

    m_updatingList = false;
}

void ProjectsTab::onProjectSelectionChanged()
{
    const QString projectId = selectedProjectId();
    if (m_widgets.renameProjectButton) {
        m_widgets.renameProjectButton->setEnabled(!projectId.isEmpty());
    }
    if (m_updatingList || projectId.isEmpty() || !m_deps.switchToProject) {
        return;
    }
    m_deps.switchToProject(projectId);
}

void ProjectsTab::onRenameClicked()
{
    const QString projectId = selectedProjectId();
    if (projectId.isEmpty() || !m_deps.renameProject) {
        return;
    }
    m_deps.renameProject(projectId);
}

QString ProjectsTab::selectedProjectId() const
{
    if (!m_widgets.projectsList) {
        return {};
    }
    const auto items = m_widgets.projectsList->selectedItems();
    if (items.isEmpty()) {
        return {};
    }
    return items.constFirst()->data(Qt::UserRole).toString();
}
