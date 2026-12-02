#include "gpu_monitor.hpp"
#include "linux_metrics_io.hpp"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

#include <algorithm>
#include <limits>
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>

namespace Monitoring {
using namespace LinuxMetricsIo;
namespace {

QString nativeGpuName(const QString &path)
{
    const auto label = read(path + "/label").trimmed();
    if (!label.isEmpty()) return cleanName(label);
    const QString id = QString::fromLatin1(read(path + "/device").trimmed());
    return id.isEmpty() ? QString{} : QStringLiteral("PCI device %1").arg(id);
}

QByteArray runUtility(const QString &program, const QStringList &args, const std::function<bool()> &cancelled)
{
    QProcess process;
    process.setProgram(program);
    process.setArguments(args);
    process.start();
    for (int tries = 0; tries < 12 && !cancelled(); ++tries) {
        if (process.state() == QProcess::NotRunning || process.waitForFinished(50)) {
            return process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0
                ? process.readAllStandardOutput() : QByteArray{};
        }
    }
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(100);
    }
    return {};
}

Value percent(Value value)
{
    return value && *value >= 0 && *value <= 100 ? value : std::nullopt;
}

Bytes mib(const QByteArray &field)
{
    constexpr quint64 bytesPerMib = 1048576;
    const auto value = integer(field);
    return value && *value <= std::numeric_limits<quint64>::max() / bytesPerMib
        ? Bytes{*value * bytesPerMib} : std::nullopt;
}

}

struct GpuMonitor::EngineCounter {
    struct Reading { quint64 busy{}, running{}; };
    explicit EngineCounter(int descriptor) : fd(descriptor) {}
    ~EngineCounter() { close(fd); }
    EngineCounter(const EngineCounter &) = delete;
    EngineCounter &operator=(const EngineCounter &) = delete;
    int fd;
    std::optional<Reading> previous;
};

GpuMonitor::GpuMonitor(QString sys, bool native) : m_sys(std::move(sys)), m_native(native) {}

Value GpuMonitor::intelUsage(const QString &device, bool continuous)
{
    if (QFileInfo(device + "/driver").symLinkTarget().section('/', -1) != "i915") return {};
    const auto address = QFileInfo(device).canonicalFilePath().section('/', -1);
    const QString base = m_sys + "/bus/event_source/devices/i915";
    QString pmu = base + '_' + QString(address).replace(':', '_');
    if (!QFileInfo::exists(pmu)) pmu = base;
    if (!m_intel.contains(address)) {
        QList<std::shared_ptr<EngineCounter>> counters;
        const auto type = integer(read(pmu + "/type"));
        const auto cpuList = read(pmu + "/cpumask").simplified();
        bool validCpu = false;
        const int cpu = cpuList.split(',').value(0).split('-').value(0).toInt(&validCpu);
        if (type && validCpu && cpu >= 0) {
            const QDir events(pmu + "/events");
            for (const auto &name : events.entryList({"*-busy"}, QDir::Files)) {
                const auto path = events.filePath(name);
                if (read(path + ".unit").trimmed() != "ns") continue;
                const auto setting = read(path).trimmed();
                if (!setting.startsWith("config=")) continue;
                bool validConfig = false;
                const auto config = setting.mid(7).toULongLong(&validConfig, 0);
                if (!validConfig) continue;
                perf_event_attr event{};
                event.size = sizeof(event);
                event.type = static_cast<quint32>(*type);
                event.config = config;
                event.read_format = PERF_FORMAT_TOTAL_TIME_RUNNING;
                const int fd = static_cast<int>(syscall(SYS_perf_event_open, &event, -1, cpu, -1, PERF_FLAG_FD_CLOEXEC));
                if (fd >= 0) counters.append(std::make_shared<EngineCounter>(fd));
            }
        }
        m_intel.insert(address, std::move(counters));
    }
    Value busiest;
    for (const auto &engine : m_intel.value(address)) {
        EngineCounter::Reading current;
        if (::read(engine->fd, &current, sizeof(current)) != sizeof(current)) {
            engine->previous.reset();
            continue;
        }
        if (continuous && engine->previous) {
            const auto old = *engine->previous;
            if (current.running > old.running && current.busy >= old.busy) {
                const double percent = 100.0 * (current.busy - old.busy) / (current.running - old.running);
                if (percent <= 100) busiest = std::max(busiest, Value{percent});
            }
        }
        engine->previous = current;
    }
    return busiest;
}

QList<Gpu> GpuMonitor::collect(bool continuous, const std::function<bool()> &cancelled)
{
    QList<Gpu> gpus;
    const QString drm = m_sys + "/class/drm";
    bool nvidia = false;
    for (const auto &card : directories(drm, {"card*"})) {
        if (cancelled()) break;
        if (card.contains('-')) continue;
        const QString path = drm + '/' + card + "/device";
        const auto vendor = read(path + "/vendor").trimmed();
        Gpu gpu;
        if (vendor == "0x1002") gpu.vendor = "AMD";
        else if (vendor == "0x8086") gpu.vendor = "Intel";
        else if (vendor == "0x10de") { gpu.vendor = "NVIDIA"; nvidia = true; }
        else continue;
        gpu.name = nativeGpuName(path);
        if (gpu.name.startsWith("PCI device") && m_native && !cancelled()) {
            const QString slot = QFileInfo(path).canonicalFilePath().section('/', -1);
            if (!slot.isEmpty() && !m_names.contains(slot)) {
                const QString lspci = QStandardPaths::findExecutable("lspci");
                const auto output = lspci.isEmpty() ? QByteArray{}
                    : runUtility(lspci, {"-D", "-s", slot, "-mm"}, cancelled);
                const auto parts = output.split('"');
                m_names.insert(slot, parts.size() >= 6 ? cleanName(parts[5]) : gpu.name);
            }
            gpu.name = m_names.value(slot, gpu.name);
        }
        if (gpu.name.isEmpty()) gpu.name = card;
        gpu.usage = percent(number(read(path + "/gpu_busy_percent")));
        if (!gpu.usage && m_native && gpu.vendor == "Intel") {
            gpu.usage = intelUsage(path, continuous);
            if (gpu.usage) gpu.usageDetail = "Busiest i915 engine";
        }
        gpu.vramUsed = integer(read(path + "/mem_info_vram_used"));
        gpu.vramTotal = integer(read(path + "/mem_info_vram_total"));
        for (const auto &sensor : directories(path + "/hwmon", {"hwmon*"})) {
            const QString prefix = path + "/hwmon/" + sensor + '/';
            if (!gpu.temperature) gpu.temperature = number(read(prefix + "temp1_input"), 1000);
            if (!gpu.watts) gpu.watts = number(read(prefix + "power1_average"), 1000000);
            if (!gpu.watts) gpu.watts = number(read(prefix + "power1_input"), 1000000);
        }
        gpus.append(gpu);
    }
    if (!m_native || (!nvidia && !QFileInfo::exists("/dev/nvidiactl")) || cancelled()) return gpus;
    const auto tool = QStandardPaths::findExecutable("nvidia-smi");
    if (tool.isEmpty()) return gpus;
    const auto output = runUtility(tool,
        {"--query-gpu=name,utilization.gpu,memory.used,memory.total,temperature.gpu,power.draw",
         "--format=csv,noheader,nounits"}, cancelled);
    QList<Gpu> queried;
    for (const auto &line : output.split('\n')) {
        const auto row = line.split(',');
        if (row.size() != 6 || row[0].trimmed().isEmpty()) continue;
        Gpu gpu;
        gpu.vendor = "NVIDIA";
        gpu.name = cleanName(row[0]);
        gpu.usage = percent(number(row[1]));
        if (auto value = mib(row[2])) gpu.vramUsed = value;
        if (auto value = mib(row[3])) gpu.vramTotal = value;
        gpu.temperature = number(row[4]);
        gpu.watts = number(row[5]);
        queried.append(gpu);
    }
    if (!queried.isEmpty()) {
        gpus.removeIf([](const Gpu &gpu) { return gpu.vendor == "NVIDIA"; });
        gpus.append(queried);
    }
    return gpus;
}

}
