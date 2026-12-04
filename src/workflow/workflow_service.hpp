#pragma once

#include "workflow_engine.hpp"
#include "llm/ollama_client.hpp"

#include <QSettings>
#include <QLockFile>
#include <QElapsedTimer>

namespace Workflow {

class AIWorkflowPlanner : public QObject {
    Q_OBJECT
public:
    explicit AIWorkflowPlanner(const WorkflowActionRegistry &registry, QObject *parent = nullptr,
                               QNetworkAccessManager *transport = nullptr);
    void generate(const QString &request, const QString &model, const QStringList &directories);
    static std::optional<Definition> parseProposal(const QString &response, const QStringList &directories,
                                                    const WorkflowActionRegistry &registry, QString &error);
signals:
    void proposal(const QJsonObject &definition, const QString &message);
private:
    const WorkflowActionRegistry &m_registry;
    OllamaClient m_client;
    QPointer<QNetworkAccessManager> m_transport;
};

class WorkflowScheduler : public QObject {
    Q_OBJECT
public:
    explicit WorkflowScheduler(WorkflowEngine &engine, QObject *parent = nullptr);
    QList<Definition> definitions() const;
    QList<Definition> templates() const;
    bool saveTemplate(Definition definition);
    QList<QJsonObject> versions(const QString &id) const;
    QJsonArray history() const;
    bool isOwner() const { return m_lock && m_lock->isLocked(); }
    bool armed(const Definition &definition) const;
    int preference(const QString &key, int fallback) const;
    void setPreferences(int workflows, int actions, int historyLimit, bool notifications);
    bool save(Definition &definition, bool approved);
    void remove(const QString &id);
    void disarm();
    void sample(const QJsonObject &metrics);
    QJsonObject metrics() const { return m_clock.elapsed() - m_lastSample < 15000 ? m_metrics : QJsonObject{}; }
    QString run(const Definition &definition, bool explicitlyApproved, bool notificationTriggered = false);
    void acceptNotification(const QString &eventId, const QString &eventKind);
    static QDateTime next(const Trigger &trigger, const QDateTime &after);
signals:
    void updated();
    void schedulerError(const QString &message);
private:
    void tick();
    void storeRecord(QJsonObject record);
    void trigger(const Definition &definition, const QString &occurrence);
    struct ThresholdState { qint64 since{}, last{}; bool fired{}; };
    WorkflowEngine &m_engine;
    mutable QSettings m_settings{QSettings::defaultFormat(), QSettings::UserScope,
                                 QStringLiteral("TitanAI"), QStringLiteral("TitanAI")};
    QTimer m_timer;
    std::unique_ptr<QLockFile> m_lock;
    QElapsedTimer m_clock;
    qint64 m_lastSample{};
    QHash<QString, ThresholdState> m_thresholds;
    QJsonObject m_metrics;
};

WorkflowActionRegistry builtInActions();
}
