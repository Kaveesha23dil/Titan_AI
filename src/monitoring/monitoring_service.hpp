#pragma once

#include "system_metrics_collector.hpp"

#include <QObject>
#include <QSettings>
#include <QSet>
#include <QThread>

#include <atomic>

namespace Monitoring {

struct Configuration {
    bool enabled{true}, notifications{true}, ai{true}, persist{false};
    int intervalSeconds{2}, historyLength{60}, retentionDays{7};
    int cpuPercent{90}, ramPercent{90}, diskPercent{90}, gpuPercent{95};
    int thermalSeconds{10};
    void validate();
};

struct ChartPoint {
    QDateTime time;
    Value cpu, ram, gpu, download, upload, read, write, temperature, swap;
    qint64 elapsedMs{};
};

struct Alert {
    QString key, metric, condition, unit;
    double current{}, peak{};
    QDateTime timestamp;
    bool active{};
};

class PerformanceAlertManager {
public:
    QList<Alert> evaluate(const Sample &sample, const Configuration &config);
    void reset();
    void interrupt();
    const Alert *activeAlert(const QString &key) const;
    static constexpr qint64 cooldownMs = 300000;
private:
    struct State {
        Alert alert;
        qint64 since{}, notified{-cooldownMs}, lastSeen{};
        bool pending{};
    };
    QHash<QString, State> m_states;
};

class MonitoringService : public QObject {
    Q_OBJECT
public:
    explicit MonitoringService(QObject *parent = nullptr);
    ~MonitoringService() override;
    void setConfiguration(Configuration config);
    const Configuration &configuration() const { return m_config; }
    const std::optional<Sample> &latest() const { return m_latest; }
    const QList<ChartPoint> &history() const { return m_history; }
    const QList<ChartPoint> &storedHistory() const { return m_archive; }
    const QList<Alert> &alerts() const { return m_alerts; }
    void clearHistory();
    void dismiss(const QString &key);
    void mute(const QString &key);
    const Alert *activeAlert(const QString &key) const { return m_latest ? m_alertManager.activeAlert(key) : nullptr; }
    bool isDismissed(const QString &key) const { return m_dismissed.contains(key); }
    bool isMuted(const QString &key) const { return m_muted.contains(key); }

signals:
    void updated();
    void alertRaised(const QString &message);

private:
    void start();
    void stop();
    void accept(Sample sample);
    void loadHistory();
    void saveHistory();
    void pruneHistory();

    QSettings m_settings{QStringLiteral("TitanAI"), QStringLiteral("TitanAI")};
    Configuration m_config;
    QThread m_thread;
    QObject *m_worker{};
    std::atomic_bool m_cancel{false};
    quint64 m_generation{};
    std::optional<Sample> m_latest;
    QList<ChartPoint> m_history, m_archive;
    QList<Alert> m_alerts;
    QSet<QString> m_dismissed, m_muted;
    PerformanceAlertManager m_alertManager;
};

QString formatValue(Value value, const QString &unit);
QString formatBytes(Bytes bytes);
QString formatRate(Value value);

}
