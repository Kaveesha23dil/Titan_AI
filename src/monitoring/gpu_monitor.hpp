#pragma once

#include "system_metrics_collector.hpp"

namespace Monitoring {

class GpuMonitor {
public:
    GpuMonitor(QString sys, bool native);
    QList<Gpu> collect(bool continuous, const std::function<bool()> &cancelled);

private:
    struct EngineCounter;
    Value intelUsage(const QString &device, bool continuous);

    QString m_sys;
    bool m_native;
    QHash<QString, QString> m_names;
    QHash<QString, QList<std::shared_ptr<EngineCounter>>> m_intel;
};

}
