#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QMap>
#include <chrono>
#include <optional>
#include <QJsonObject>
#include <QObject>
#include <QThreadPool>
#include <QTimer>

#include <atomic>
#include <functional>
#include <memory>

namespace Workflow {

enum class Type { Text, Number, Boolean, Directory, EntryName, Percentage, Application };
enum class Risk { Read, Write };
enum class State { Pending, Running, Completed, Failed, Skipped, Cancelled, Paused };
enum class FailurePolicy { ContinueIndependent, Stop, Pause };
enum class Comparison { Success, Failure, True, False, Above, Below };

struct Reference { QString step, output; };
struct Condition { Reference source; Comparison comparison{}; double threshold{}; };
struct Step {
    QString id, action;
    QJsonObject parameters;
    QHash<QString, Reference> inputs;
    QStringList dependencies;
    std::optional<Condition> condition;
    QString iterationParameter;
    QJsonArray collection;
    int retries{};
    bool optional{};
    int x{}, y{};
};
struct Trigger {
    enum class Kind { Manual, Once, Daily, Weekly, Monthly, Interval, Threshold, Notification };
    Kind kind{};
    QDateTime start;
    QString zone;
    int intervalMinutes{60};
    QString metric;
    double threshold{90};
    int durationSeconds{60};
    QString notificationEvent{};
};
struct Definition {
    QString id, name, description;
    int version{1}, concurrency{2}, timeoutMs{120000};
    bool enabled{};
    FailurePolicy failurePolicy{};
    Trigger trigger;
    QList<Step> steps;
    QJsonObject json() const;
    static std::optional<Definition> parse(const QJsonObject &object, QString &error);
};

struct Result {
    QJsonObject outputs;
    QString error;
    bool transient{};
};
using Cancel = std::function<bool()>;
struct Context {
    Cancel cancelled;
    QJsonObject metrics;
};
struct Action {
    QString type, name, description, category;
    QHash<QString, Type> inputs, outputs;
    Risk risk{};
    int timeoutMs{15000};
    bool retryable{};
    std::function<Result(const Context &, const QJsonObject &)> execute;
};
class WorkflowActionRegistry {
public:
    bool add(Action action);
    const Action *find(const QString &type) const;
    QList<Action> actions() const { return m_actions.values(); }
private:
    QMap<QString, Action> m_actions;
};

class WorkflowSecurityManager {
public:
    static QString validate(const Definition &definition, const WorkflowActionRegistry &registry);
    static QByteArray fingerprint(const Definition &definition);
    static bool safeDirectory(const QString &path);
};

struct StepRun {
    State state{};
    Result result;
    int iteration{}, attempts{};
    qint64 retryAt{};
};
struct Run {
    QString id;
    Definition definition;
    QDateTime started, ended;
    QByteArray approval;
    bool notificationTriggered{};
    State state{State::Running};
    QMap<QString, StepRun> steps;
    QJsonObject json() const;
};

class WorkflowEngine : public QObject {
    Q_OBJECT
public:
    explicit WorkflowEngine(WorkflowActionRegistry registry, QObject *parent = nullptr);
    ~WorkflowEngine() override;
    const WorkflowActionRegistry &registry() const { return m_registry; }
    using Journal = std::function<bool(const QJsonObject &)>;
    QString start(const Definition &definition, const QByteArray &approval, QJsonObject metrics = {},
                  const Journal &journal = {}, bool notificationTriggered = false);
    void setLimits(int workflows, int actions);
    void cancel(const QString &id);
    void setPaused(const QString &id, bool paused);
    void stopAll();
    void shutdown();
    QList<Run> active() const;
signals:
    void changed();
    void actionCompleted(const QString &action, const QJsonObject &output);
    void finished(const QJsonObject &record);
private:
    struct Execution {
        Run run;
        QJsonObject metrics;
        std::shared_ptr<std::atomic_bool> cancelled{std::make_shared<std::atomic_bool>(false)};
        std::chrono::steady_clock::time_point deadline;
        bool paused{}, stopAfterFailure{};
    };
    void pump();
    void dispatch(Execution &execution, const Step &step, QJsonObject parameters);
    WorkflowActionRegistry m_registry;
    QThreadPool m_pool;
    QTimer m_timer;
    QMap<QString, Execution> m_active;
    int m_running{}, m_maxWorkflows{3}, m_maxActions{4};
    bool m_writeRunning{};
};

QString stateName(State state);
QString typeName(Type type);
}
