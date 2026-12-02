#include "monitoring_service.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <chrono>
#include <memory>
#include <time.h>

namespace Monitoring {
namespace {

constexpr int maxArchive = 43200; // At most one point per minute for 30 days.
constexpr int maxAlerts = 200;

qint64 monotonicMs()
{
    timespec time{};
    if (clock_gettime(CLOCK_BOOTTIME, &time) == 0)
        return qint64(time.tv_sec) * 1000 + time.tv_nsec / 1000000;
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

Value gpuUsage(const Sample &sample)
{
    Value result;
    for (const auto &gpu : sample.gpus) result = std::max(result, gpu.usage);
    return result;
}

QJsonValue json(Value value) { return value ? QJsonValue(*value) : QJsonValue(); }
Value value(const QJsonValue &data) { return data.isDouble() ? Value{data.toDouble()} : std::nullopt; }

}

void Configuration::validate()
{
    intervalSeconds = std::clamp(intervalSeconds, 1, 60);
    historyLength = std::clamp(historyLength, 10, 600);
    retentionDays = std::clamp(retentionDays, 1, 30);
    cpuPercent = std::clamp(cpuPercent, 1, 100);
    ramPercent = std::clamp(ramPercent, 1, 100);
    diskPercent = std::clamp(diskPercent, 1, 100);
    gpuPercent = std::clamp(gpuPercent, 1, 100);
    thermalSeconds = std::clamp(thermalSeconds, 0, 300);
}

QList<Alert> PerformanceAlertManager::evaluate(const Sample &sample, const Configuration &config)
{
    QList<Alert> events;
    QSet<QString> observed;
    const qint64 now = sample.elapsedMs;
    auto evaluate = [&](const QString &key, const QString &metric, Value value, double threshold,
                        qint64 duration, bool inclusive = false) {
        observed.insert(key);
        auto &state = m_states[key];
        const bool exceeded = value && (inclusive ? *value >= threshold : *value > threshold);
        if (!value || now - state.lastSeen > 2500 + config.intervalSeconds * 1500) {
            state.pending = false;
        }
        state.lastSeen = now;
        if (!value) return;
        if (!exceeded) {
            state.pending = false;
            if (state.alert.active) {
                state.alert.active = false;
                state.alert.current = *value;
                state.alert.timestamp = sample.timestamp;
                events.append(state.alert);
            }
            return;
        }
        if (!state.pending) {
            state.pending = true;
            state.since = now;
            if (!state.alert.active) state.alert.peak = *value;
        }
        state.alert.current = *value;
        state.alert.peak = std::max(state.alert.peak, *value);
        if (state.alert.active || now - state.since < duration || now - state.notified < cooldownMs) return;
        state.alert.key = key;
        state.alert.metric = metric;
        state.alert.timestamp = sample.timestamp;
        state.alert.condition = QStringLiteral("%1 %2%3 for %4 s")
            .arg(inclusive ? QStringLiteral("At least") : QStringLiteral("Above"))
            .arg(threshold).arg(inclusive ? QStringLiteral("% of a sensor critical limit") : QStringLiteral("%"))
            .arg(duration / 1000);
        state.alert.unit = inclusive ? QStringLiteral("% of critical limit") : QStringLiteral("%");
        state.alert.active = true;
        state.notified = now;
        events.append(state.alert);
    };
    evaluate("cpu", "CPU usage", sample.cpu, config.cpuPercent, 30000);
    evaluate("ram", "RAM usage", sample.memory.usage(), config.ramPercent, 30000);
    const auto gpu = gpuUsage(sample);
    evaluate("gpu", "GPU usage", gpu, config.gpuPercent, 60000);
    evaluate("temperature", "CPU temperature", sample.thermalLimit ? Value{100 * *sample.thermalLimit} : Value{},
             100, 1000LL * config.thermalSeconds, true);
    for (const auto &volume : sample.volumes)
        evaluate("disk:" + volume.mount, "Storage " + volume.mount, volume.usage(), config.diskPercent, 0);
    for (auto it = m_states.begin(); it != m_states.end();) {
        if (!observed.contains(it.key())) {
            it->pending = false;
            if (now - it->lastSeen > cooldownMs) it = m_states.erase(it);
            else ++it;
        } else {
            ++it;
        }
    }
    return events;
}

void PerformanceAlertManager::reset() { m_states.clear(); }

const Alert *PerformanceAlertManager::activeAlert(const QString &key) const
{
    const auto it = m_states.constFind(key);
    return it != m_states.cend() && it->alert.active ? &it->alert : nullptr;
}

void PerformanceAlertManager::interrupt()
{
    for (auto &state : m_states) state.pending = false;
}

MonitoringService::MonitoringService(QObject *parent) : QObject(parent)
{
    m_settings.beginGroup("monitoring");
    m_config.enabled = m_settings.value("enabled", true).toBool();
    m_config.notifications = m_settings.value("notifications", true).toBool();
    m_config.ai = m_settings.value("ai", true).toBool();
    m_config.persist = m_settings.value("persist", false).toBool();
    m_config.intervalSeconds = m_settings.value("interval", 2).toInt();
    m_config.historyLength = m_settings.value("length", 60).toInt();
    m_config.retentionDays = m_settings.value("days", 7).toInt();
    m_config.cpuPercent = m_settings.value("cpu", 90).toInt();
    m_config.ramPercent = m_settings.value("ram", 90).toInt();
    m_config.diskPercent = m_settings.value("disk", 90).toInt();
    m_config.gpuPercent = m_settings.value("gpu", 95).toInt();
    m_config.thermalSeconds = m_settings.value("thermalDuration", 10).toInt();
    m_config.validate();
    connect(&m_thread, &QThread::finished, this, [this] {
        m_worker = nullptr;
        if (m_config.enabled) start();
    });
    if (m_config.persist) loadHistory();
    if (m_config.enabled) start();
}

MonitoringService::~MonitoringService()
{
    stop();
    m_thread.wait();
    saveHistory();
}

void MonitoringService::start()
{
    if (m_worker) return;
    m_cancel = false;
    const auto generation = ++m_generation;
    const int interval = m_config.intervalSeconds * 1000;
    m_worker = new QObject;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    connect(&m_thread, &QThread::started, m_worker, [this, worker = m_worker, generation, interval] {
        auto *timer = new QTimer(worker);
        timer->setSingleShot(true);
        auto collector = std::make_shared<SystemMetricsCollector>();
        auto collect = [this, collector, timer, interval, generation, last = qint64{-1}]() mutable {
            if (m_cancel) return;
            const qint64 now = monotonicMs();
            const bool continuous = last >= 0 && now - last <= interval * 2 + 1000;
            last = now;
            auto sample = collector->collect(now, continuous, [this] { return m_cancel.load(); });
            if (m_cancel) return;
            QMetaObject::invokeMethod(this, [this, generation, sample = std::move(sample)]() mutable {
                if (generation == m_generation) accept(std::move(sample));
            }, Qt::QueuedConnection);
            timer->start(static_cast<int>(std::max<qint64>(1, interval - (monotonicMs() - now))));
        };
        connect(timer, &QTimer::timeout, worker, std::move(collect));
        timer->start(0);
    });
    m_thread.start();
}

void MonitoringService::stop()
{
    ++m_generation;
    m_cancel = true;
    if (m_worker) m_thread.quit();
    m_latest.reset();
    m_alertManager.interrupt();
}

void MonitoringService::setConfiguration(Configuration config)
{
    config.validate();
    const bool restart = config.enabled != m_config.enabled || config.intervalSeconds != m_config.intervalSeconds;
    if (restart) stop();
    if (config.cpuPercent != m_config.cpuPercent || config.ramPercent != m_config.ramPercent
        || config.diskPercent != m_config.diskPercent || config.gpuPercent != m_config.gpuPercent
        || config.thermalSeconds != m_config.thermalSeconds) m_alertManager.interrupt();
    m_config = config;
    m_settings.setValue("enabled", config.enabled);
    m_settings.setValue("notifications", config.notifications);
    m_settings.setValue("ai", config.ai);
    m_settings.setValue("persist", config.persist);
    m_settings.setValue("interval", config.intervalSeconds);
    m_settings.setValue("length", config.historyLength);
    m_settings.setValue("days", config.retentionDays);
    m_settings.setValue("cpu", config.cpuPercent);
    m_settings.setValue("ram", config.ramPercent);
    m_settings.setValue("disk", config.diskPercent);
    m_settings.setValue("gpu", config.gpuPercent);
    m_settings.setValue("thermalDuration", config.thermalSeconds);
    while (m_history.size() > config.historyLength) m_history.removeFirst();
    if (!config.persist) {
        m_archive.clear();
        m_settings.remove("archive");
        m_settings.remove("alerts");
    }
    pruneHistory();
    saveHistory();
    if (restart && config.enabled) start();
    emit updated();
}

void MonitoringService::accept(Sample sample)
{
    const auto net = sample.networks.isEmpty() ? Network{} : sample.networks.first();
    ChartPoint point{sample.timestamp, sample.cpu, sample.memory.usage(), gpuUsage(sample),
                     net.receive, net.transmit, sample.diskRead, sample.diskWrite, sample.temperature, sample.memory.swapUsage(), sample.elapsedMs};
    if (m_latest && !m_latest->networks.isEmpty() && m_latest->networks.first().name != net.name) {
        point.download.reset();
        point.upload.reset();
    }
    m_history.append(point);
    if (m_history.size() > m_config.historyLength) m_history.removeFirst();
    const auto events = m_alertManager.evaluate(sample, m_config);
    m_latest = std::move(sample);
    for (const auto &event : events) {
        m_alerts.prepend(event);
        if (!event.active) m_dismissed.remove(event.key);
        if (event.active && m_config.notifications && !m_muted.contains(event.key))
            emit alertRaised(event.metric + " · " + event.condition + " · " + formatValue(event.current, event.unit));
    }
    if (m_config.persist && (m_archive.isEmpty() || m_archive.last().time.secsTo(point.time) >= 60
                              || point.time < m_archive.last().time)) {
        m_archive.append(point);
        if (m_archive.size() > maxArchive) m_archive.removeFirst();
        pruneHistory();
        saveHistory();
    } else if (!events.isEmpty()) {
        pruneHistory();
        saveHistory();
    }
    emit updated();
}

void MonitoringService::pruneHistory()
{
    const auto cutoff = QDateTime::currentDateTimeUtc().addDays(-m_config.retentionDays);
    m_archive.removeIf([&cutoff](const ChartPoint &point) { return point.time < cutoff; });
    m_alerts.removeIf([&cutoff](const Alert &alert) { return alert.timestamp < cutoff; });
    if (m_alerts.size() > maxAlerts) m_alerts.resize(maxAlerts);
}

void MonitoringService::clearHistory()
{
    m_history.clear();
    m_archive.clear();
    m_alerts.clear();
    m_dismissed.clear();
    m_alertManager.reset();
    m_settings.remove("archive");
    m_settings.remove("alerts");
    emit updated();
}

void MonitoringService::dismiss(const QString &key)
{
    if (m_dismissed.contains(key)) m_dismissed.remove(key);
    else m_dismissed.insert(key);
    emit updated();
}

void MonitoringService::mute(const QString &key)
{
    if (m_muted.contains(key)) m_muted.remove(key);
    else m_muted.insert(key);
    emit updated();
}

void MonitoringService::loadHistory()
{
    const auto points = QJsonDocument::fromJson(m_settings.value("archive").toByteArray()).array();
    for (const auto &item : points) {
        const auto row = item.toArray();
        if (row.size() != 8 || m_archive.size() >= maxArchive) continue;
        const auto time = QDateTime::fromMSecsSinceEpoch(row[0].toInteger(), QTimeZone::UTC);
        m_archive.append({time, value(row[1]), value(row[2]), value(row[3]), value(row[4]),
                          value(row[5]), value(row[6]), value(row[7]), {}, {}, 0});
    }
    const auto alerts = QJsonDocument::fromJson(m_settings.value("alerts").toByteArray()).array();
    for (const auto &item : alerts) {
        const auto row = item.toArray();
        if (row.size() != 8 || m_alerts.size() >= maxAlerts) continue;
        m_alerts.append({row[0].toString(), row[1].toString(), row[2].toString(), row[3].toString(),
                         row[4].toDouble(), row[5].toDouble(),
                         QDateTime::fromMSecsSinceEpoch(row[6].toInteger(), QTimeZone::UTC), row[7].toBool()});
    }
    pruneHistory();
}

void MonitoringService::saveHistory()
{
    if (!m_config.persist) return;
    QJsonArray points;
    for (const auto &p : m_archive)
        points.append(QJsonArray{p.time.toMSecsSinceEpoch(), json(p.cpu), json(p.ram), json(p.gpu),
                                 json(p.download), json(p.upload), json(p.read), json(p.write)});
    QJsonArray alerts;
    for (const auto &a : m_alerts)
        alerts.append(QJsonArray{a.key, a.metric, a.condition, a.unit, a.current, a.peak,
                                 a.timestamp.toMSecsSinceEpoch(), a.active});
    m_settings.setValue("archive", QJsonDocument(points).toJson(QJsonDocument::Compact));
    m_settings.setValue("alerts", QJsonDocument(alerts).toJson(QJsonDocument::Compact));
}

QString formatValue(Value value, const QString &unit)
{
    return value ? QStringLiteral("%1 %2").arg(*value, 0, 'f', 1).arg(unit) : QStringLiteral("Unavailable");
}

QString formatBytes(Bytes bytes)
{
    if (!bytes) return QStringLiteral("Unavailable");
    return QLocale().formattedDataSize(*bytes, 1, QLocale::DataSizeIecFormat);
}

QString formatRate(Value value)
{
    return value ? formatBytes(static_cast<quint64>(*value)) + "/s" : QStringLiteral("Unavailable");
}

}
