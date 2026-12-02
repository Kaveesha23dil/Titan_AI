#pragma once

#include "monitoring_service.hpp"
#include "llm/ollama_client.hpp"
#include <QJsonObject>

namespace Monitoring {

enum class Intent { None, Cpu, Memory, Disk, Network, Gpu, GpuTemperature, CpuTemperature,
                    TopCpu, TopRam, Diagnose };

struct Finding {
    QString id, explanation;
};

struct DiagnosticReport {
    QString measurements;
    QJsonObject evidence;
    QList<Finding> findings;
    QString prompt(const QString &question) const;
    QString render(const QString &selection = {}) const;
};

class PerformanceAnalyzer {
public:
    static Intent intent(const QString &question);
    static DiagnosticReport analyze(Intent intent, const Sample &sample, const QList<ChartPoint> &history,
                                    const Configuration &config, const QList<Alert> &alerts = {},
                                    const QString &alertKey = {}, qint64 alertTime = 0);
};

class AIPerformanceAdvisor : public QObject {
    Q_OBJECT
public:
    explicit AIPerformanceAdvisor(QObject *parent = nullptr);
    bool answer(const QString &question, const MonitoringService &service, const QString &model,
                bool modelReady, Intent intent, const QString &alertKey = {}, qint64 alertTime = 0);

signals:
    void answerReady(const QString &answer);

private:
    void finish(const QString &selection);
    OllamaClient m_client;
    std::optional<DiagnosticReport> m_pending;
};

}
