#pragma once

#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>

class QLabel;
class QListWidget;
class QPushButton;
class ProjectManager;
class QPoint;

class ProjectsTab : public QObject
{
    Q_OBJECT

public:
    struct Widgets
    {
        QLabel* projectSectionLabel = nullptr;
        QLabel* projectPathLabel = nullptr;
        QListWidget* projectsList = nullptr;
        QPushButton* newProjectButton = nullptr;
        QPushButton* saveProjectAsButton = nullptr;
        QPushButton* renameProjectButton = nullptr;
    };

    struct Dependencies
    {
        ProjectManager* projectManager = nullptr;
        std::function<void(const QString&)> switchToProject;
        std::function<void()> createProject;
        std::function<void()> saveProjectAs;
        std::function<void(const QString&)> renameProject;
        std::function<void(const QString&)> openProjectInNewWindow;
    };

    explicit ProjectsTab(const Widgets& widgets, const Dependencies& deps, QObject* parent = nullptr);
    ~ProjectsTab() override = default;

    void wire();
    void refresh();

private slots:
    void onProjectSelectionChanged();
    void onRenameClicked();
    void onProjectContextMenuRequested(const QPoint& position);

private:
    QString selectedProjectId() const;

    Widgets m_widgets;
    Dependencies m_deps;
    bool m_updatingList = false;
};
