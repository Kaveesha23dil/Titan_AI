#include "workflow_engine.hpp"

#include <QCryptographicHash>
#include <QCoreApplication>
#include <QEvent>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <QTimeZone>
#include <QUuid>

#include <cmath>

namespace Workflow {
namespace {
const QStringList triggerNames{"manual", "once", "daily", "weekly", "monthly", "interval", "threshold", "notification"};
const QStringList failurePolicies{"continue_independent", "stop", "pause"};
const QStringList comparisons{"success", "failure", "true", "false", "above", "below"};
QJsonObject referenceJson(const Reference &ref) { return {{"step", ref.step}, {"output", ref.output}}; }
Reference reference(const QJsonObject &obj) { return {obj["step"].toString(), obj["output"].toString()}; }
bool identifier(const QString &value) {
    static const QRegularExpression pattern(QStringLiteral("\\A[a-zA-Z0-9_-]{1,64}\\z"));
    return pattern.match(value).hasMatch();
}
bool credentialText(const QString &text) {
    static const QRegularExpression pattern(
        QStringLiteral(R"REG(-----BEGIN [A-Z ]*PRIVATE KEY-----|(?:github_pat_|gh[pousr]_|sk-(?:proj-)?)[\w-]{16,}|(?:AKIA|ASIA)[A-Z0-9]{16}|(?:password|passwd|api[_-]?key|access[_-]?token|client[_-]?secret)\s*[=:]\s*[^\s]{5,}|://[^/@\s:]+:[^/@\s]+@)REG"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(text).hasMatch();
}
bool matches(Type type, const QJsonValue &value) {
    switch (type) {
    case Type::Text: return value.isString() && value.toString().size() <= 16000 && !credentialText(value.toString());
    case Type::Number: return value.isDouble() && std::isfinite(value.toDouble());
    case Type::Boolean: return value.isBool();
    case Type::Directory: return value.isString() && WorkflowSecurityManager::safeDirectory(value.toString());
    case Type::EntryName: {
        const auto text = value.toString();
        return value.isString() && !text.isEmpty() && text != "." && text != ".." && text.size() <= 255 &&
               !text.contains('/') && !text.contains(QChar::Null) && !credentialText(text);
    }
    case Type::Percentage: return value.isDouble() && value.toDouble() >= 0 && value.toDouble() <= 100;
    case Type::Application: {
        static const QRegularExpression application(QStringLiteral(R"(\A[a-zA-Z0-9][a-zA-Z0-9 ._+-]{0,95}\z)"));
        return value.isString() && application.match(value.toString()).hasMatch() && !credentialText(value.toString());
    }
    }
    return false;
}
bool compatible(Type output, Type input) {
    return output == input || (output == Type::Percentage && input == Type::Number);
}
bool terminal(State state) { return state != State::Pending && state != State::Running && state != State::Paused; }
}

QString typeName(Type type) {
    return QStringList{"text", "number", "boolean", "directory", "entry name", "percentage", "desktop application"}.value(static_cast<int>(type));
}

QString stateName(State state) {
    return QStringList{"Pending", "Running", "Completed", "Failed", "Skipped", "Cancelled", "Paused"}.value(static_cast<int>(state));
}

QJsonObject Definition::json() const {
    QJsonArray rows;
    for (const auto &step : steps) {
        QJsonObject inputs;
        for (auto it = step.inputs.begin(); it != step.inputs.end(); ++it)
            inputs.insert(it.key(), referenceJson(it.value()));
        QJsonObject row{{"id", step.id}, {"action", step.action}, {"parameters", step.parameters},
                        {"inputs", inputs}, {"depends_on", QJsonArray::fromStringList(step.dependencies)},
                        {"retries", step.retries}, {"optional", step.optional}, {"x", step.x}, {"y", step.y}};
        if (step.condition) {
            auto condition = referenceJson(step.condition->source);
            condition["comparison"] = comparisons.value(static_cast<int>(step.condition->comparison));
            condition["threshold"] = step.condition->threshold;
            row["condition"] = condition;
        }
        if (!step.iterationParameter.isEmpty())
            row["iteration"] = QJsonObject{{"parameter", step.iterationParameter}, {"values", step.collection}};
        rows.append(row);
    }
    QJsonObject triggerJson{{"kind", triggerNames.value(static_cast<int>(trigger.kind))},
                            {"start", trigger.start.toString(Qt::ISODate)}, {"zone", trigger.zone},
                            {"interval_minutes", trigger.intervalMinutes}, {"metric", trigger.metric},
                            {"threshold", trigger.threshold}, {"duration_seconds", trigger.durationSeconds}};
    if (trigger.kind == Trigger::Kind::Notification) triggerJson["event"] = trigger.notificationEvent;
    return {{"schema", 1}, {"id", id}, {"name", name}, {"description", description}, {"version", version},
            {"enabled", enabled}, {"concurrency", concurrency}, {"timeout_ms", timeoutMs}, {"steps", rows},
            {"failure_policy", failurePolicies.value(static_cast<int>(failurePolicy))},
            {"trigger", triggerJson}};
}

std::optional<Definition> Definition::parse(const QJsonObject &object, QString &error) {
    error = QStringLiteral("Malformed workflow JSON or unsupported schema.");
    if (object["schema"].toInt(-1) != 1 || !object["steps"].isArray() ||
        !object["name"].isString() || !object["id"].isString())
        return {};
    Definition definition;
    definition.id = object["id"].toString();
    definition.name = object["name"].toString();
    definition.description = object["description"].toString();
    definition.version = object["version"].toInt(1);
    if ((object.contains("enabled") && !object["enabled"].isBool()) ||
        (object.contains("trigger") && !object["trigger"].isObject())) return {};
    definition.enabled = object["enabled"].toBool();
    const int failurePolicy = failurePolicies.indexOf(object["failure_policy"].toString("continue_independent"));
    if (failurePolicy < 0 || (object.contains("failure_policy") && !object["failure_policy"].isString())) return {};
    definition.failurePolicy = static_cast<FailurePolicy>(failurePolicy);
    definition.concurrency = object["concurrency"].toInt(2);
    definition.timeoutMs = object["timeout_ms"].toInt(120000);
    const auto trigger = object["trigger"].toObject();
    const int kind = triggerNames.indexOf(trigger["kind"].toString("manual"));
    if ((object.contains("version") && object["version"].toInt(-1) < 1) ||
        (object.contains("concurrency") && object["concurrency"].toInt(-1) < 1) ||
        (object.contains("timeout_ms") && object["timeout_ms"].toInt(-1) < 1) ||
        (trigger.contains("kind") && !trigger["kind"].isString()) ||
        (trigger.contains("start") && !trigger["start"].isString()) ||
        (trigger.contains("zone") && !trigger["zone"].isString()) ||
        (trigger.contains("interval_minutes") && trigger["interval_minutes"].toInt(-1) < 1) ||
        (trigger.contains("metric") && !trigger["metric"].isString()) ||
        (trigger.contains("threshold") && !trigger["threshold"].isDouble()) ||
        (trigger.contains("duration_seconds") && trigger["duration_seconds"].toInt(-1) < 1)) return {};
    if (kind < 0 || object["steps"].toArray().size() > 64)
        return {};
    definition.trigger = {static_cast<Trigger::Kind>(kind),
                          QDateTime::fromString(trigger["start"].toString(), Qt::ISODate),
                          trigger["zone"].toString(), trigger["interval_minutes"].toInt(60),
                          trigger["metric"].toString(), trigger["threshold"].toDouble(90),
                          trigger["duration_seconds"].toInt(60), trigger["event"].toString()};
    for (const auto &value : object["steps"].toArray()) {
        const auto row = value.toObject();
        if (!row["id"].isString() || !row["action"].isString() ||
            !row["parameters"].isObject() || !row["depends_on"].isArray() ||
            (row.contains("inputs") && !row["inputs"].isObject()) ||
            (row.contains("retries") && row["retries"].toInt(-1) < 0) ||
            (row.contains("optional") && !row["optional"].isBool()) ||
            (row.contains("iteration") && !row["iteration"].isObject()))
            return {};
        Step step;
        step.id = row["id"].toString();
        step.action = row["action"].toString();
        step.parameters = row["parameters"].toObject();
        step.retries = row["retries"].toInt();
        step.optional = row["optional"].toBool();
        step.x = row["x"].toInt();
        step.y = row["y"].toInt();
        for (const auto &dependency : row["depends_on"].toArray()) {
            if (!dependency.isString()) return {};
            step.dependencies.append(dependency.toString());
        }
        const auto inputs = row["inputs"].toObject();
        for (auto it = inputs.begin(); it != inputs.end(); ++it)
            step.inputs.insert(it.key(), reference(it.value().toObject()));
        if (row.contains("condition")) {
            const auto condition = row["condition"].toObject();
            const int index = comparisons.indexOf(condition["comparison"].toString());
            if (index < 0 || (condition.contains("threshold") && !condition["threshold"].isDouble()))
                return {};
            step.condition = Condition{reference(condition), static_cast<Comparison>(index), condition["threshold"].toDouble()};
        }
        const auto iteration = row["iteration"].toObject();
        if (row.contains("iteration") && (!iteration["parameter"].isString() || !iteration["values"].isArray()))
            return {};
        step.iterationParameter = iteration["parameter"].toString();
        step.collection = iteration["values"].toArray();
        definition.steps.append(step);
    }
    error.clear();
    return definition;
}

bool WorkflowActionRegistry::add(Action action) {
    if (!identifier(action.type) || !action.execute || action.timeoutMs <= 0 || m_actions.contains(action.type))
        return false;
    const auto type = action.type;
    m_actions.insert(type, std::move(action));
    return true;
}

const Action *WorkflowActionRegistry::find(const QString &type) const {
    auto it = m_actions.constFind(type);
    return it == m_actions.end() ? nullptr : &it.value();
}

bool WorkflowSecurityManager::safeDirectory(const QString &path) {
    const auto parts = path.split('/', Qt::SkipEmptyParts);
    if (parts.isEmpty() || QStringList{"etc", "dev", "proc", "sys", "boot", "root"}.contains(parts.first()) ||
        path == QDir::homePath() || path == "/home")
        return false;
    for (const auto &component : parts)
        if (QStringList{".ssh", ".aws", ".gnupg", ".kube"}.contains(component)) return false;
    if (path.isEmpty() || path.size() > 4096 || path == "/" || path.contains(QChar::Null) ||
        !QDir::isAbsolutePath(path) || QDir::cleanPath(path) != path)
        return false;
    const QFileInfo info(path);
    return info.isDir() && info.canonicalFilePath() == path;
}

QByteArray WorkflowSecurityManager::fingerprint(const Definition &definition) {
    return QCryptographicHash::hash(QJsonDocument(definition.json()).toJson(QJsonDocument::Compact),
                                    QCryptographicHash::Sha256).toHex();
}

QString WorkflowSecurityManager::validate(const Definition &definition, const WorkflowActionRegistry &registry) {
    if (!identifier(definition.id) || definition.name.trimmed().isEmpty() || definition.name.size() > 120 ||
        definition.description.size() > 4000 || credentialText(definition.name) ||
        credentialText(definition.description) || definition.version < 1 || definition.version >= 1000000000 || definition.steps.isEmpty() ||
        definition.steps.size() > 64 || definition.concurrency < 1 || definition.concurrency > 4 ||
        definition.timeoutMs < 100 || definition.timeoutMs > 900000 || static_cast<int>(definition.failurePolicy) < 0 ||
        static_cast<int>(definition.failurePolicy) >= failurePolicies.size())
        return QStringLiteral("Workflow identity, size, or execution limits are invalid.");
    const auto &trigger = definition.trigger;
    if (static_cast<int>(trigger.kind) < 0 || static_cast<int>(trigger.kind) >= triggerNames.size())
        return QStringLiteral("Invalid workflow trigger.");
    if (trigger.kind == Trigger::Kind::Notification) {
        if (!QStringList{"system.alert", "workflow.failed", "git.result"}.contains(trigger.notificationEvent))
            return QStringLiteral("Choose a registered notification event.");
    } else if (trigger.kind == Trigger::Kind::Threshold) {
        if (!QStringList{"cpu", "memory", "disk"}.contains(trigger.metric) ||
            !(trigger.threshold >= 0 && trigger.threshold <= 100) ||
            trigger.durationSeconds < 1 || trigger.durationSeconds > 3600)
            return QStringLiteral("Invalid performance trigger.");
    } else if (trigger.kind != Trigger::Kind::Manual &&
               (!trigger.start.isValid() || !QTimeZone(trigger.zone.toUtf8()).isValid() ||
                trigger.intervalMinutes < 1 || trigger.intervalMinutes > 10080)) {
        return QStringLiteral("Select a valid start time, time zone and recurrence interval.");
    }

    QHash<QString, const Step *> steps;
    for (const auto &step : definition.steps) {
        if (!identifier(step.id) || steps.contains(step.id) || !registry.find(step.action) ||
            step.dependencies.size() > 63 || qAbs(qint64(step.x)) > 100000 || qAbs(qint64(step.y)) > 100000)
            return QStringLiteral("Invalid or duplicate step ID, or unknown action in %1.").arg(step.id);
        steps.insert(step.id, &step);
    }
    QSet<QString> visited, visiting;
    std::function<bool(const Step &)> visit = [&](const Step &step) {
        if (visiting.contains(step.id)) return false;
        if (visited.contains(step.id)) return true;
        visiting.insert(step.id);
        for (const auto &id : step.dependencies)
            if (!steps.contains(id) || !visit(*steps[id])) return false;
        visiting.remove(step.id);
        visited.insert(step.id);
        return true;
    };
    for (const auto &step : definition.steps) {
        if (QSet<QString>(step.dependencies.begin(), step.dependencies.end()).size() != step.dependencies.size())
            return QStringLiteral("Duplicate dependency in %1.").arg(step.id);
        if (!visit(step))
            return QStringLiteral("Missing dependency or cycle at %1.").arg(step.id);
        const auto &action = *registry.find(step.action);
        if (step.retries < 0 || step.retries > 3 ||
            (step.retries && (!action.retryable || action.risk != Risk::Read)))
            return QStringLiteral("Invalid retry policy in %1.").arg(step.id);
        if ((!step.iterationParameter.isEmpty() &&
             (!action.inputs.contains(step.iterationParameter) || step.collection.isEmpty() ||
              step.collection.size() > 20)) || (step.iterationParameter.isEmpty() && !step.collection.isEmpty()))
            return QStringLiteral("Invalid iteration in %1.").arg(step.id);
        auto outputType = [&](const Reference &ref) -> std::optional<Type> {
            if (!step.dependencies.contains(ref.step)) return {};
            const auto &outputs = registry.find(steps[ref.step]->action)->outputs;
            if (!outputs.contains(ref.output)) return {};
            return outputs.value(ref.output);
        };
        if (step.condition) {
            const auto &condition = *step.condition;
            if (!step.dependencies.contains(condition.source.step) || !std::isfinite(condition.threshold))
                return QStringLiteral("Invalid condition dependency in %1.").arg(step.id);
            const auto output = outputType(condition.source);
            if (condition.comparison > Comparison::Failure &&
                (!output || !compatible(*output, condition.comparison <= Comparison::False ? Type::Boolean : Type::Number)))
                return QStringLiteral("Invalid condition output in %1.").arg(step.id);
        }
        for (auto it = step.parameters.begin(); it != step.parameters.end(); ++it)
            if (!action.inputs.contains(it.key())) return QStringLiteral("Unknown parameter %1.").arg(it.key());
        for (auto it = step.inputs.begin(); it != step.inputs.end(); ++it)
            if (!action.inputs.contains(it.key())) return QStringLiteral("Unknown input %1.").arg(it.key());
        for (auto it = action.inputs.begin(); it != action.inputs.end(); ++it) {
            const auto &key = it.key();
            const auto type = it.value();
            const bool literal = step.parameters.contains(key);
            const bool linked = step.inputs.contains(key);
            const bool iterated = step.iterationParameter == key;
            const auto output = linked ? outputType(step.inputs[key]) : std::nullopt;
            if (int(literal) + int(linked) + int(iterated) != 1 ||
                (literal && !matches(type, step.parameters[key])) ||
                (linked && (type == Type::Directory || type == Type::EntryName || type == Type::Application || !output || !compatible(*output, type))))
                return QStringLiteral("Select a valid %1 for %2 in %3.").arg(typeName(type), key, step.id);
            if (iterated)
                for (const auto &value : step.collection)
                    if (!matches(type, value)) return QStringLiteral("Invalid iteration value in %1.").arg(step.id);
        }
    }
    return {};
}

QJsonObject Run::json() const {
    QJsonObject rows;
    for (auto it = steps.begin(); it != steps.end(); ++it)
        rows[it.key()] = QJsonObject{{"state", stateName(it->state)}, {"error", it->result.error},
                                    {"iterations", it->iteration}, {"attempts", it->attempts},
                                    {"output_fields", QJsonArray::fromStringList(it->result.outputs.keys())}};
    return {{"id", id}, {"workflow", definition.id}, {"name", definition.name}, {"version", definition.version},
            {"started", started.toString(Qt::ISODate)}, {"ended", ended.toString(Qt::ISODate)},
            {"state", stateName(state)}, {"notification_triggered", notificationTriggered}, {"steps", rows}, {"approval", QString::fromLatin1(approval)}};
}

WorkflowEngine::WorkflowEngine(WorkflowActionRegistry registry, QObject *parent)
    : QObject(parent), m_registry(std::move(registry)) {
    m_pool.setMaxThreadCount(4);
    m_timer.setInterval(100);
    connect(&m_timer, &QTimer::timeout, this, &WorkflowEngine::pump);
}

WorkflowEngine::~WorkflowEngine() {
    for (auto &execution : m_active) execution.cancelled->store(true);
    m_pool.waitForDone();
}

void WorkflowEngine::setLimits(int workflows, int actions) {
    m_maxWorkflows = qBound(1, workflows, 8);
    m_maxActions = qBound(1, actions, 4);
}

QString WorkflowEngine::start(const Definition &definition, const QByteArray &approval, QJsonObject metrics,
                              const Journal &journal, bool notificationTriggered) {
    const auto error = WorkflowSecurityManager::validate(definition, m_registry);
    if (!error.isEmpty()) return error;
    if (approval != WorkflowSecurityManager::fingerprint(definition))
        return QStringLiteral("Approve this exact workflow version before execution.");
    if (m_active.size() >= m_maxWorkflows) return QStringLiteral("Maximum concurrent workflows reached.");
    for (const auto &execution : std::as_const(m_active))
        if (execution.run.definition.id == definition.id) return QStringLiteral("Workflow is already running.");
    Execution execution;
    auto &run = execution.run;
    run.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    run.definition = definition;
    run.approval = approval;
    run.notificationTriggered = notificationTriggered;
    run.started = QDateTime::currentDateTimeUtc();
    for (const auto &step : definition.steps) run.steps.insert(step.id, {});
    execution.metrics = std::move(metrics);
    execution.deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(definition.timeoutMs);
    const auto id = run.id;
    if (journal && !journal(run.json())) return QStringLiteral("Could not persist the execution audit record.");
    m_active.insert(id, std::move(execution));
    m_timer.start();
    pump();
    return {};
}

void WorkflowEngine::cancel(const QString &id) {
    if (m_active.contains(id)) m_active[id].cancelled->store(true);
}

void WorkflowEngine::setPaused(const QString &id, bool paused) {
    auto it = m_active.find(id);
    if (it == m_active.end() || it->cancelled->load()) return;
    it->paused = paused;
    it->run.state = paused ? State::Paused : State::Running;
    pump();
}

void WorkflowEngine::shutdown() {
    stopAll();
    m_pool.waitForDone();
    QCoreApplication::sendPostedEvents(this, QEvent::MetaCall);
    if (!m_active.isEmpty()) pump();
}

void WorkflowEngine::stopAll() {
    for (auto &execution : m_active) execution.cancelled->store(true);
}

QList<Run> WorkflowEngine::active() const {
    QList<Run> runs;
    for (const auto &execution : m_active) runs.append(execution.run);
    return runs;
}

void WorkflowEngine::dispatch(Execution &execution, const Step &step, QJsonObject parameters) {
    const auto action = *m_registry.find(step.action);
    auto &status = execution.run.steps[step.id];
    status.state = State::Running;
    ++status.attempts;
    ++m_running;
    m_writeRunning = action.risk == Risk::Write;
    const auto cancelled = execution.cancelled;
    const auto workflowDeadline = execution.deadline;
    const auto runId = execution.run.id;
    m_pool.start([this, action, step, cancelled, workflowDeadline, runId, parameters,
                  metrics = execution.metrics] {
        const auto deadline = std::min(workflowDeadline, std::chrono::steady_clock::now() +
                                                        std::chrono::milliseconds(action.timeoutMs));
        const Context context{[cancelled, deadline] {
            return cancelled->load() || std::chrono::steady_clock::now() >= deadline;
        }, metrics};
        Result result;
        try {
            bool valid = true;
            for (auto it = action.inputs.begin(); it != action.inputs.end(); ++it)
                valid &= matches(it.value(), parameters[it.key()]);
            if (valid && !context.cancelled()) result = action.execute(context, parameters);
            else result.error = QStringLiteral("Action inputs changed or execution stopped.");
            if (context.cancelled() && (action.risk == Risk::Read || !result.error.isEmpty()))
                result = {{}, QStringLiteral("Action cancelled or timed out.")};
            if (result.error.isEmpty()) {
                bool outputsValid = result.outputs.size() == action.outputs.size();
                for (auto it = action.outputs.begin(); it != action.outputs.end(); ++it)
                    outputsValid &= matches(it.value(), result.outputs[it.key()]);
                if (!outputsValid || QJsonDocument(result.outputs).toJson(QJsonDocument::Compact).size() > 65536)
                    result = {{}, QStringLiteral("Action returned an invalid or oversized result.")};
            }
        } catch (...) {
            result = {{}, QStringLiteral("Action encountered an unexpected error.")};
        }
        if (!result.error.isEmpty()) result.outputs = {};
        result.error = credentialText(result.error) ? QStringLiteral("Sensitive action error details were excluded.")
                                                    : result.error.left(300);
        QMetaObject::invokeMethod(this, [this, runId, step, action, result] {
            --m_running;
            if (action.risk == Risk::Write) m_writeRunning = false;
            auto &execution = m_active[runId];
            auto &status = execution.run.steps[step.id];
            status.result = result;
            if (execution.cancelled->load() && (action.risk == Risk::Read || !result.error.isEmpty()))
                status.state = State::Cancelled;
            else if (result.transient && !result.error.isEmpty() && status.attempts <= step.retries) {
                status.retryAt = QDateTime::currentMSecsSinceEpoch() + (250LL << (status.attempts - 1));
                status.state = State::Pending;
            } else if (!result.error.isEmpty()) {
                status.state = State::Failed;
                if (!step.optional) {
                    const auto policy = execution.run.definition.failurePolicy;
                    execution.stopAfterFailure |= policy == FailurePolicy::Stop;
                    if (policy == FailurePolicy::Pause && !execution.cancelled->load()) {
                        execution.paused = true;
                        execution.run.state = State::Paused;
                    }
                }
            }
            else if (++status.iteration < step.collection.size()) {
                status.attempts = 0;
                status.state = State::Pending;
            } else status.state = State::Completed;
            if (status.state == State::Completed || (status.state == State::Pending && result.error.isEmpty()))
                emit actionCompleted(action.type, result.outputs);
            pump();
        }, Qt::QueuedConnection);
    });
}

void WorkflowEngine::pump() {
    QList<QJsonObject> records;
    for (auto it = m_active.begin(); it != m_active.end();) {
        auto &execution = it.value();
        auto &run = execution.run;
        const bool expired = std::chrono::steady_clock::now() >= execution.deadline;
        const bool cancelled = execution.cancelled->load();
        int running = 0;
        for (const auto &step : std::as_const(run.steps))
            running += step.state == State::Running;
        for (const auto &step : run.definition.steps) {
            auto &status = run.steps[step.id];
            if (status.state != State::Pending) continue;
            if (expired || cancelled) {
                status.state = State::Cancelled;
                continue;
            }
            if (execution.stopAfterFailure) {
                status.state = State::Skipped;
                continue;
            }
            if (execution.paused) continue;
            bool ready = true, blocked = false;
            for (const auto &dependency : step.dependencies) {
                const auto state = run.steps[dependency].state;
                ready &= terminal(state);
                const bool failureBranch = step.condition && step.condition->source.step == dependency &&
                                           step.condition->comparison == Comparison::Failure;
                blocked |= state != State::Completed && !failureBranch;
            }
            if (!ready) continue;
            if (step.condition && !blocked) {
                const auto &condition = *step.condition;
                const auto &source = run.steps[condition.source.step];
                const auto output = source.result.outputs.value(condition.source.output);
                switch (condition.comparison) {
                case Comparison::Success: blocked = source.state != State::Completed; break;
                case Comparison::Failure: blocked = source.state != State::Failed; break;
                case Comparison::True: blocked = !output.toBool(); break;
                case Comparison::False: blocked = output.toBool(); break;
                case Comparison::Above: blocked = output.toDouble() <= condition.threshold; break;
                case Comparison::Below: blocked = output.toDouble() >= condition.threshold; break;
                }
            }
            if (blocked) {
                status.state = State::Skipped;
                continue;
            }
            const auto action = m_registry.find(step.action);
            if (running >= run.definition.concurrency || m_running >= m_maxActions || m_writeRunning ||
                (action->risk == Risk::Write && m_running) || status.retryAt > QDateTime::currentMSecsSinceEpoch())
                continue;
            auto parameters = step.parameters;
            for (auto input = step.inputs.begin(); input != step.inputs.end(); ++input)
                parameters[input.key()] = run.steps[input->step].result.outputs.value(input->output);
            if (!step.collection.isEmpty()) parameters[step.iterationParameter] = step.collection.at(status.iteration);
            dispatch(execution, step, parameters);
            ++running;
        }
        bool done = true, failed = expired;
        for (const auto &step : run.definition.steps) {
            const auto state = run.steps[step.id].state;
            done &= terminal(state);
            failed |= state == State::Failed && !step.optional;
        }
        if (!done) {
            ++it;
            continue;
        }
        run.state = cancelled ? State::Cancelled : failed ? State::Failed : State::Completed;
        run.ended = QDateTime::currentDateTimeUtc();
        auto record = run.json();
        if (expired) record["error"] = QStringLiteral("Workflow deadline exceeded.");
        records.append(record);
        it = m_active.erase(it);
    }
    if (m_active.isEmpty()) m_timer.stop();
    for (const auto &record : records) emit finished(record);
    emit changed();
}
}
