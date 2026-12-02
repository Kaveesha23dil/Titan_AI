#include "system_metrics_collector.hpp"
#include "gpu_monitor.hpp"
#include "linux_metrics_io.hpp"
#include "tools/system_info.hpp"

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSet>
#include <sys/statvfs.h>

#include <algorithm>
#include <limits>
#include <unistd.h>

namespace Monitoring {
using namespace LinuxMetricsIo;
namespace {

QList<QByteArray> fields(const QByteArray &line)
{
    const auto trimmed = line.simplified();
    return trimmed.isEmpty() ? QList<QByteArray>{} : trimmed.split(' ');
}

Value utilization(Bytes total, Bytes remaining)
{
    if (!total || !remaining || *remaining > *total) return {};
    return *total ? 100.0 * (*total - *remaining) / *total : 0.0;
}

}

Value Memory::usage() const { return utilization(total, available); }
Value Memory::swapUsage() const { return utilization(swapTotal, swapFree); }
double Volume::usage() const { return total ? 100.0 * (total - free) / total : 0; }

Value counterRate(quint64 current, quint64 previous, double seconds)
{
    if (current < previous || seconds <= 0) return {};
    return static_cast<double>(current - previous) / seconds;
}

QHash<QString, Counters> parseCpu(const QByteArray &data)
{
    QHash<QString, Counters> result;
    for (const auto &line : data.split('\n')) {
        if (!line.startsWith("cpu")) continue;
        const auto row = fields(line);
        if (row.size() < 5) continue;
        Counters ticks;
        bool valid = true;
        // Guest time is already included in user and nice time.
        for (int i = 1; i < std::min<qsizetype>(9, row.size()); ++i) {
            const auto value = integer(row[i]);
            if (!value || *value > std::numeric_limits<quint64>::max() - ticks.first) {
                valid = false;
                break;
            }
            ticks.first += *value;
            if (i == 4 || i == 5) ticks.second += *value;
        }
        if (valid) result.insert(QString::fromLatin1(row[0]), ticks);
    }
    return result;
}

Value cpuUsage(Counters current, Counters previous)
{
    const auto total = counterRate(current.first, previous.first, 1);
    const auto idle = counterRate(current.second, previous.second, 1);
    if (!total || !idle || *total <= 0 || *idle > *total) return {};
    return 100.0 * (*total - *idle) / *total;
}

Memory parseMemory(const QByteArray &data)
{
    QHash<QByteArray, quint64> values;
    for (const auto &line : data.split('\n')) {
        const auto row = fields(line);
        if (row.size() != 3 || row[2] != "kB") continue;
        const auto value = integer(row[1]);
        if (value && *value <= std::numeric_limits<quint64>::max() / 1024)
            values.insert(row[0], *value * 1024);
    }
    auto get = [&values](const QByteArray &key) -> Bytes {
        return values.contains(key) ? Bytes{values.value(key)} : std::nullopt;
    };
    return {get("MemTotal:"), get("MemAvailable:"), get("SwapTotal:"), get("SwapFree:")};
}

std::optional<Process> parseProcess(int pid, const QByteArray &stat)
{
    const auto open = stat.indexOf('(');
    const auto close = stat.lastIndexOf(')');
    if (open < 0 || close <= open) return {};
    const auto row = fields(stat.mid(close + 1));
    if (row.size() < 22) return {};
    const auto user = integer(row[11]);
    const auto system = integer(row[12]);
    const auto start = integer(row[19]);
    if (!user || !system || !start || *system > std::numeric_limits<quint64>::max() - *user)
        return {};
    Process process;
    process.pid = pid;
    process.name = cleanName(stat.mid(open + 1, close - open - 1));
    process.state = QString::fromLatin1(row[0]);
    process.ticks = *user + *system;
    process.start = *start;
    const long page = sysconf(_SC_PAGESIZE);
    const auto pages = integer(row[21]);
    if (page > 0 && pages && *pages <= std::numeric_limits<quint64>::max() / page)
        process.resident = *pages * page;
    return process;
}

Value processUsage(const Process &current, const Process &previous, double seconds, long ticksPerSecond)
{
    if (current.start != previous.start || ticksPerSecond <= 0) return {};
    const auto rate = counterRate(current.ticks, previous.ticks, seconds);
    return rate ? Value{100 * *rate / ticksPerSecond} : std::nullopt;
}

SystemMetricsCollector::SystemMetricsCollector(QString proc, QString sys)
    : m_proc(std::move(proc)), m_sys(std::move(sys)), m_gpu(std::make_unique<GpuMonitor>(m_sys, m_proc == "/proc"))
{
    SystemInfoTool info;
    m_hostname = info.getHostname();
    m_distribution = info.getOperatingSystem();
    m_kernel = info.getKernelVersion();
    if (m_proc == "/proc") m_cpuModel = info.getCpuModel();
}

SystemMetricsCollector::~SystemMetricsCollector() = default;

Sample SystemMetricsCollector::collect(qint64 elapsedMs, bool continuous, const std::function<bool()> &cancelled)
{
    const double seconds = continuous && m_last ? (elapsedMs - *m_last) / 1000.0 : 0;
    m_last = elapsedMs;
    Sample sample;
    sample.timestamp = QDateTime::currentDateTimeUtc();
    sample.elapsedMs = elapsedMs;
    sample.hostname = m_hostname;
    sample.distribution = m_distribution;
    sample.kernel = m_kernel;
    sample.cpuModel = m_cpuModel;
    sample.uptime = number(fields(read(m_proc + "/uptime")).value(0));
    sample.memory = parseMemory(read(m_proc + "/meminfo"));
    collectCpu(sample, seconds);
    if (!cancelled()) collectNetwork(sample, seconds);
    if (!cancelled()) collectStorage(sample, seconds);
    if (!cancelled()) collectProcesses(sample, seconds, cancelled);
    if (!cancelled()) sample.gpus = m_gpu->collect(seconds > 0, cancelled);
    return sample;
}

void SystemMetricsCollector::collectCpu(Sample &sample, double seconds)
{
    const auto current = parseCpu(read(m_proc + "/stat"));
    for (auto it = current.cbegin(); it != current.cend(); ++it) {
        Value value;
        if (seconds > 0 && m_cpu.contains(it.key())) value = cpuUsage(it.value(), m_cpu.value(it.key()));
        if (it.key() == "cpu") sample.cpu = value;
        else sample.cores.insert(it.key(), value);
    }
    sample.logicalCpus = sample.cores.size();
    if (sample.logicalCpus == 0 && m_proc == "/proc") {
        const long count = sysconf(_SC_NPROCESSORS_ONLN);
        if (count > 0) sample.logicalCpus = static_cast<int>(count);
    }
    m_cpu = current;
    auto load = fields(read(m_proc + "/loadavg"));
    for (int i = 0; i < 3 && i < load.size(); ++i) {
        if (auto value = number(load[i])) sample.load.append(*value);
        else { sample.load.clear(); break; }
    }
    sample.frequency = number(read(m_sys + "/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq"), 1000);
    const QString hwmon = m_sys + "/class/hwmon";
    for (const auto &entry : directories(hwmon, {"hwmon*"})) {
        const QString path = hwmon + '/' + entry + '/';
        const auto driver = read(path + "name").trimmed();
        if (driver != "coretemp" && driver != "k10temp" && driver != "zenpower" && driver != "cpu_thermal") continue;
        for (const auto &input : QDir(path).entryList({"temp*_input"}, QDir::Files)) {
            const auto temperature = number(read(path + input), 1000);
            if (!temperature) continue;
            const auto prefix = input.chopped(5);
            if (!sample.temperature || *temperature > *sample.temperature) {
                sample.temperature = temperature;
                sample.temperatureSensor = entry + '/' + prefix;
            }
            // Select the sensor closest to its own documented critical limit.
            const auto critical = number(read(path + prefix + "crit"), 1000);
            if (critical && *critical > 0
                && (!sample.thermalLimit || *temperature / *critical > *sample.thermalLimit)) {
                sample.thermalLimit = *temperature / *critical;
            }
        }
    }
    if (!sample.temperature) {
        const QString thermal = m_sys + "/class/thermal";
        for (const auto &entry : directories(thermal, {"thermal_zone*"})) {
            const QString path = thermal + '/' + entry + '/';
            const auto type = read(path + "type").trimmed();
            if (type != "x86_pkg_temp" && type != "cpu-thermal" && type != "cpu_thermal") continue;
            const auto temperature = number(read(path + "temp"), 1000);
            if (temperature && (!sample.temperature || *temperature > *sample.temperature)) {
                sample.temperature = temperature;
                sample.temperatureSensor = entry;
            }
            for (const auto &trip : QDir(path).entryList({"trip_point_*_type"}, QDir::Files)) {
                if (!temperature || read(path + trip).trimmed() != "critical") continue;
                const auto limit = number(read(path + trip.chopped(4) + "temp"), 1000);
                if (limit && *limit > 0 && (!sample.thermalLimit || *temperature / *limit > *sample.thermalLimit))
                    sample.thermalLimit = *temperature / *limit;
            }
        }
    }
}

void SystemMetricsCollector::collectNetwork(Sample &sample, double seconds)
{
    QHash<QString, Counters> current;
    for (const auto &line : read(m_proc + "/net/dev").split('\n')) {
        const auto colon = line.lastIndexOf(':');
        if (colon < 0) continue;
        const QString name = QString::fromUtf8(line.left(colon).trimmed());
        if (name == "lo") continue;
        const auto row = fields(line.mid(colon + 1));
        const auto rx = integer(row.value(0));
        const auto tx = integer(row.value(8));
        if (!rx || !tx) continue;
        Network net;
        net.name = name;
        net.state = cleanName(read(m_sys + "/class/net/" + name + "/operstate"));
        if (net.state == "unknown" || net.state.isEmpty()) net.state = QStringLiteral("unavailable");
        net.bytes = {*rx, *tx};
        if (m_network.contains(name)) {
            const auto previous = m_network.value(name);
            net.receive = counterRate(*rx, previous.first, seconds);
            net.transmit = counterRate(*tx, previous.second, seconds);
        }
        current.insert(name, net.bytes);
        sample.networks.append(net);
    }
    m_network = current;
    QSet<QString> defaultRoutes;
    for (const auto &line : read(m_proc + "/net/route").split('\n')) {
        const auto row = fields(line);
        if (row.value(1) == "00000000") defaultRoutes.insert(QString::fromLatin1(row.value(0)));
    }
    std::stable_sort(sample.networks.begin(), sample.networks.end(), [&defaultRoutes](const Network &a, const Network &b) {
        if (defaultRoutes.contains(a.name) != defaultRoutes.contains(b.name))
            return defaultRoutes.contains(a.name);
        if ((a.state == "up") != (b.state == "up")) return a.state == "up";
        return a.receive.value_or(0) + a.transmit.value_or(0) > b.receive.value_or(0) + b.transmit.value_or(0);
    });
}

void SystemMetricsCollector::collectStorage(Sample &sample, double seconds)
{
    if (m_proc == "/proc") {
        QSet<QByteArray> seen;
        // Restrict capacity probes to local filesystems. A stalled remote mount can block statfs.
        const QSet<QByteArray> local = {"ext2", "ext3", "ext4", "btrfs", "xfs", "f2fs", "zfs",
                                       "vfat", "exfat", "ntfs", "ntfs3", "bcachefs", "overlay", "reiserfs", "jfs"};
        QList<QList<QByteArray>> mounts;
        for (const auto &line : read(m_proc + "/self/mountinfo").split('\n')) {
            auto row = fields(line);
            const auto separator = row.indexOf("-");
            if (separator >= 6 && separator + 2 < row.size() && local.contains(row[separator + 1]))
                mounts.append(std::move(row));
        }
        std::stable_sort(mounts.begin(), mounts.end(), [](const auto &a, const auto &b) {
            if ((a[4] == "/") != (b[4] == "/")) return a[4] == "/";
            return (a[3] == "/") && (b[3] != "/");
        });
        for (const auto &row : mounts) {
            const auto separator = row.indexOf("-");
            const auto type = row[separator + 1];
            const auto source = row[separator + 2];
            const QByteArray key = type == "zfs" || type == "btrfs" ? type + ':' + source : type + ':' + row[2];
            if (seen.contains(key)) continue;
            QByteArray mount = row[4];
            mount.replace("\\040", " ").replace("\\011", "\t").replace("\\012", "\n").replace("\\134", "\\");
            struct statvfs info{};
            if (statvfs(mount.constData(), &info) != 0 || !info.f_blocks || !info.f_frsize
                || info.f_bfree > info.f_blocks || info.f_bavail > info.f_blocks
                || info.f_blocks > std::numeric_limits<quint64>::max() / info.f_frsize) continue;
            seen.insert(key);
            sample.volumes.append({QFile::decodeName(mount), QFile::decodeName(source), QString::fromLatin1(type),
                                   quint64(info.f_blocks) * info.f_frsize, quint64(info.f_bfree) * info.f_frsize,
                                   quint64(info.f_bavail) * info.f_frsize});
        }
    }
    std::stable_sort(sample.volumes.begin(), sample.volumes.end(), [](const Volume &a, const Volume &b) {
        return a.mount == "/" && b.mount != "/";
    });
    QHash<QString, Counters> current;
    for (const auto &line : read(m_proc + "/diskstats").split('\n')) {
        const auto row = fields(line);
        const QString name = QString::fromLatin1(row.value(2));
        if (name.isEmpty() || name.startsWith("loop") || name.startsWith("ram")
            || !QFileInfo::exists(m_sys + "/block/" + name)) continue;
        if (!directories(m_sys + "/block/" + name + "/slaves", {"*"}).isEmpty()) continue;
        const auto readSectors = integer(row.value(5));
        const auto writtenSectors = integer(row.value(9));
        if (!readSectors || !writtenSectors) continue;
        current.insert(name, {*readSectors, *writtenSectors});
        if (!m_disk.contains(name)) continue;
        const auto previous = m_disk.value(name);
        if (auto rate = counterRate(*readSectors, previous.first, seconds))
            sample.diskRead = sample.diskRead.value_or(0) + 512 * *rate;
        if (auto rate = counterRate(*writtenSectors, previous.second, seconds))
            sample.diskWrite = sample.diskWrite.value_or(0) + 512 * *rate;
    }
    m_disk = current;
}

void SystemMetricsCollector::collectProcesses(Sample &sample, double seconds, const std::function<bool()> &cancelled)
{
    QHash<int, Process> current;
    QDirIterator entries(m_proc, QDir::Dirs | QDir::NoDotAndDotDot);
    const long ticks = sysconf(_SC_CLK_TCK);
    while (entries.hasNext() && !cancelled()) {
        const auto path = entries.next();
        bool ok = false;
        const int pid = entries.fileName().toInt(&ok);
        if (!ok || pid <= 0) continue;
        auto process = parseProcess(pid, read(path + "/stat"));
        if (!process) continue;
        const auto uid = QFileInfo(path).ownerId();
        if (uid != uint(-2) && uid != uint(-1)) process->owner = QString::number(uid);
        if (m_processes.contains(pid)) process->cpu = processUsage(*process, m_processes.value(pid), seconds, ticks);
        current.insert(pid, *process);
    }
    m_processes = std::move(current);
    const QList<Process> processes = m_processes.values();
    QSet<int> selected;
    for (bool cpu : {true, false}) {
        auto ranked = processes;
        const auto end = ranked.begin() + std::min<qsizetype>(20, ranked.size());
        std::partial_sort(ranked.begin(), end, ranked.end(), [cpu](const Process &a, const Process &b) {
            if (cpu && a.cpu != b.cpu) return a.cpu > b.cpu;
            if (a.resident != b.resident) return a.resident > b.resident;
            return a.pid < b.pid;
        });
        for (auto it = ranked.begin(); it != end; ++it) {
            if (selected.contains(it->pid)) continue;
            selected.insert(it->pid);
            sample.processes.append(*it);
        }
    }
}

}
