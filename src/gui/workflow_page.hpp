#pragma once

#include "workflow/workflow_service.hpp"

#include <QUndoStack>
#include <QWidget>

class Agent;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QPushButton;
class QTreeWidget;

class WorkflowPage : public QWidget {
    Q_OBJECT
public:
    explicit WorkflowPage(Agent &agent, QWidget *parent = nullptr);
    void shutdown() { m_engine.shutdown(); }
    QList<Workflow::Definition> savedWorkflows() const { return m_scheduler.definitions(); }
    void acceptNotification(const QString &id, const QString &kind) { m_scheduler.acceptNotification(id, kind); }
    void receiveRequest(const QString &request);
signals:
    void notification(const QString &message);
    void executionReported(const QJsonObject &record, bool popup);
private:
    void load(Workflow::Definition definition);
    void edit(const std::function<void(Workflow::Definition &)> &change);
    void refreshCanvas();
    void refreshDashboard();
    void refreshMonitor();
    void addAction(const QString &type, const std::optional<QPointF> &position = {});
    void refreshInspector();
    void configureStep();
    void connectNodes();
    bool review(const QString &title, bool approval);
    void configureWorkflow();
    void save(bool run, bool arm);
    void templates();
    void importWorkflow();
    void exportWorkflow();
    void restoreVersion();
    void configurePlanningFolders();
    QStringList selection() const;
    QString approvalSummary() const;

    Agent &m_agent;
    Workflow::WorkflowEngine m_engine;
    Workflow::WorkflowScheduler m_scheduler;
    Workflow::AIWorkflowPlanner m_planner;
    Workflow::Definition m_definition;
    QUndoStack m_undo;
    QStringList m_folders;
    QLabel *m_title{}, *m_status{}, *m_dashboard{}, *m_inspector{};
    QPlainTextEdit *m_request{};
    QPushButton *m_generate{};
    QListWidget *m_saved{}, *m_runs{};
    QTreeWidget *m_history{};
    QGraphicsScene *m_scene{};
    QGraphicsView *m_view{};
};
