#pragma once

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

#include <optional>
#include <memory>
#include <functional>

namespace Monitoring {

using Value = std::optional<double>;
using Bytes = std::optional<quint64>;

struct Counters {
    quint64 first{}, second{};
};

struct Memory {
    Bytes total, available, swapTotal, swapFree;
    Value usage() const;
    Value swapUsage() const;
};

struct Process {
    int pid{};
    QString name, state, owner;
    Bytes resident;
    Value cpu;
    quint64 ticks{}, start{};
};

struct Gpu {
    QString vendor, name, usageDetail;
    Value usage, temperature, watts;
    Bytes vramUsed, vramTotal;
};

struct Volume {
    QString mount, device, type;
    quint64 total{}, free{}, available{};
    double usage() const;
};

struct Network {
    QString name, state;
    Counters bytes;
    Value receive, transmit;
};

struct Sample {
    QDateTime timestamp;
    qint64 elapsedMs{};
    QString hostname, distribution, kernel, cpuModel;
    int logicalCpus{};
    Value uptime, cpu, frequency, temperature, thermalLimit;
    QString temperatureSensor;
    QList<double> load;
    QHash<QString, Value> cores;
    Memory memory;
    QList<Gpu> gpus;
    QList<Volume> volumes;
    QList<Network> networks;
    QList<Process> processes;
    Value diskRead, diskWrite;
};

Value counterRate(quint64 current, quint64 previous, double seconds);
QHash<QString, Counters> parseCpu(const QByteArray &data);
Value cpuUsage(Counters current, Counters previous);
Memory parseMemory(const QByteArray &data);
std::optional<Process> parseProcess(int pid, const QByteArray &stat);
Value processUsage(const Process &current, const Process &previous, double seconds, long ticksPerSecond);

class GpuMonitor;

class SystemMetricsCollector {
public:
    explicit SystemMetricsCollector(QString proc = QStringLiteral("/proc"),
                                    QString sys = QStringLiteral("/sys"));
    ~SystemMetricsCollector();
    Sample collect(qint64 elapsedMs, bool continuous, const std::function<bool()> &cancelled);

private:
    void collectCpu(Sample &sample, double seconds);
    void collectNetwork(Sample &sample, double seconds);
    void collectStorage(Sample &sample, double seconds);
    void collectProcesses(Sample &sample, double seconds, const std::function<bool()> &cancelled);

    QString m_proc, m_sys;
    QString m_hostname, m_distribution, m_kernel, m_cpuModel;
    QHash<QString, Counters> m_cpu, m_network, m_disk;
    QHash<int, Process> m_processes;
    std::unique_ptr<GpuMonitor> m_gpu;
    std::optional<qint64> m_last;
};

}
