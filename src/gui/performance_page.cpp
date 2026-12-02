#include "performance_page.hpp"

#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QFrame>
#include <QHeaderView>
#include <QLabel>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <array>

using namespace Monitoring;

class PerformanceChart : public QWidget {
public:
    using Member = Value ChartPoint::*;
    PerformanceChart(QString unit, Member first, Member second = nullptr)
        : m_unit(std::move(unit)), m_first(first), m_second(second)
    {
        setMinimumHeight(100);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void setHistory(const QList<ChartPoint> &history)
    {
        m_history = history;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF plot = QRectF(rect()).adjusted(2, 22, -2, -4);
        double max = m_unit == "%" ? 100 : 1;
        for (const auto &point : m_history) {
            max = std::max(max, (point.*m_first).value_or(0));
            if (m_second) max = std::max(max, (point.*m_second).value_or(0));
        }
        painter.setPen(QColor("#94a3b8"));
        const QString scale = m_unit == "%" ? QStringLiteral("0–100 %") : QStringLiteral("0–%1").arg(formatRate(max));
        painter.drawText(QRectF(2, 0, width() - 4, 20), Qt::AlignLeft | Qt::AlignVCenter, scale);
        if (m_second)
            painter.drawText(QRectF(2, 0, width() - 4, 20), Qt::AlignRight | Qt::AlignVCenter,
                             m_first == &ChartPoint::read ? QStringLiteral("Cyan · Read    Violet · Write")
                                                         : QStringLiteral("Cyan · Download    Violet · Upload"));
        painter.setPen(QColor("#1e293b"));
        for (int i = 0; i <= 4; ++i) {
            const double y = plot.top() + plot.height() * i / 4;
            painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        }
        const auto n = m_history.size();
        if (n == 0) return;
        const bool live = m_history.first().elapsedMs > 0;
        const auto firstTime = live ? m_history.first().elapsedMs : m_history.first().time.toMSecsSinceEpoch();
        auto elapsed = [live, firstTime](const ChartPoint &point) {
            return (live ? point.elapsedMs : point.time.toMSecsSinceEpoch()) - firstTime;
        };
        const auto span = elapsed(m_history.last());
        auto draw = [&](Member member, const QColor &color) {
            QPainterPath path;
            bool connected = false;
            painter.setPen(QPen(color, 1.8));
            for (qsizetype i = 0; i < n; ++i) {
                const auto value = m_history[i].*member;
                if (!value) { connected = false; continue; }
                const double position = span > 0
                    ? std::clamp(double(elapsed(m_history[i])) / span, 0.0, 1.0)
                    : double(i) / std::max<qsizetype>(1, n - 1);
                const QPointF p(plot.left() + plot.width() * position,
                                plot.bottom() - plot.height() * std::clamp(*value / max, 0.0, 1.0));
                if (connected) path.lineTo(p);
                else { path.moveTo(p); painter.drawPoint(p); }
                connected = true;
            }
            painter.drawPath(path);
        };
        draw(m_first, QColor("#22d3ee"));
        if (m_second) draw(m_second, QColor("#818cf8"));
    }

private:
    QString m_unit;
    Member m_first, m_second;
    QList<ChartPoint> m_history;
};

namespace {

class NumericItem : public QTableWidgetItem {
public:
    NumericItem(const QString &label, Value number) : QTableWidgetItem(label), m_number(number) {}
    bool operator<(const QTableWidgetItem &other) const override
    {
        return m_number < static_cast<const NumericItem &>(other).m_number;
    }
private:
    Value m_number;
};

QLabel *label(const QString &text = {})
{
    auto *result = new QLabel(text);
    result->setTextFormat(Qt::PlainText);
    result->setWordWrap(true);
    return result;
}

QString used(Bytes total, Bytes free)
{
    if (!total || !free || *total < *free) return QStringLiteral("Unavailable");
    return QStringLiteral("%1 / %2").arg(formatBytes(*total - *free), formatBytes(total));
}

}

PerformancePage::PerformancePage(MonitoringService &service, QWidget *parent)
    : QWidget(parent), m_service(service)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 16, 20, 16);
    auto *heading = new QHBoxLayout;
    auto *title = label("System Performance");
    auto font = title->font();
    font.setPointSize(font.pointSize() + 6);
    font.setBold(true);
    title->setFont(font);
    heading->addWidget(title, 1);
    auto *settings = new QPushButton("Settings");
    auto *analyze = new QPushButton("Analyze performance");
    heading->addWidget(analyze);
    heading->addWidget(settings);
    outer->addLayout(heading);
    m_host = label();
    m_status = label();
    outer->addWidget(m_host);
    outer->addWidget(m_status);

    auto *controls = new QHBoxLayout;
    m_pause = new QCheckBox("Pause dashboard");
    m_archive = new QCheckBox("Show saved trends");
    controls->addWidget(m_pause);
    controls->addWidget(m_archive);
    controls->addStretch();
    outer->addLayout(controls);

    auto *scroll = new QScrollArea;
    auto *content = new QWidget;
    auto *body = new QVBoxLayout(content);
    body->setSpacing(12);
    scroll->setWidget(content);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    outer->addWidget(scroll, 1);

    auto card = [&](const QString &name) {
        auto *frame = new QFrame;
        frame->setObjectName("performanceCard");
        frame->setStyleSheet("QFrame#performanceCard { background: #111827; border: 1px solid #1e293b; border-radius: 10px; }");
        auto *layout = new QVBoxLayout(frame);
        auto *title = label(name);
        auto font = title->font();
        font.setBold(true);
        title->setFont(font);
        layout->addWidget(title);
        body->addWidget(frame);
        return layout;
    };

    auto metric = [&](const QString &name, const QString &unit, PerformanceChart::Member first,
                      PerformanceChart::Member second = nullptr) {
        auto *layout = card(name);
        auto *text = label("Waiting for measurements");
        layout->addWidget(text);
        if (name == "CPU") {
            m_cpuProgress = new QProgressBar;
            m_cpuProgress->setTextVisible(false);
            m_cpuProgress->setMaximumHeight(8);
            layout->addWidget(m_cpuProgress);
        }
        auto *chart = new PerformanceChart(unit, first, second);
        m_charts.append(chart);
        layout->addWidget(chart);
        return text;
    };

    m_cpu = metric("CPU", "%", &ChartPoint::cpu);
    m_memory = metric("Memory", "%", &ChartPoint::ram);
    m_gpu = metric("GPU", "%", &ChartPoint::gpu);
    m_disk = metric("Storage", "B/s", &ChartPoint::read, &ChartPoint::write);
    m_network = metric("Network", "B/s", &ChartPoint::download, &ChartPoint::upload);

    auto *processCard = card("Top processes");
    m_processes = new QTableWidget(0, 6);
    m_processes->setHorizontalHeaderLabels({"PID", "Process", "CPU %", "Resident RAM", "State", "Owner UID"});
    m_processes->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_processes->horizontalHeader()->setStretchLastSection(true);
    m_processes->verticalHeader()->hide();
    m_processes->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_processes->setMinimumHeight(230);
    m_processes->setSortingEnabled(true);
    m_processes->sortItems(2, Qt::DescendingOrder);
    processCard->addWidget(m_processes);

    auto *alertCard = card("Performance alerts");
    m_alerts = new QListWidget;
    m_alerts->setMinimumHeight(110);
    m_alerts->setWordWrap(true);
    alertCard->addWidget(m_alerts);
    auto *buttons = new QHBoxLayout;
    auto *explain = new QPushButton("Explain selected alert");
    auto *dismiss = new QPushButton("Dismiss / restore");
    auto *mute = new QPushButton("Mute / unmute");
    buttons->addWidget(explain);
    buttons->addWidget(dismiss);
    buttons->addWidget(mute);
    alertCard->addLayout(buttons);

    connect(analyze, &QPushButton::clicked, this, [this] { emit explanationRequested("Analyze my computer performance."); });
    connect(explain, &QPushButton::clicked, this, [this] {
        if (const auto *item = m_alerts->currentItem())
            emit alertExplanationRequested(item->data(Qt::UserRole).toString(),
                                           item->data(Qt::UserRole + 1).toLongLong());
    });
    connect(dismiss, &QPushButton::clicked, this, [this] {
        if (const auto *item = m_alerts->currentItem()) m_service.dismiss(item->data(Qt::UserRole).toString());
    });
    connect(mute, &QPushButton::clicked, this, [this] {
        if (const auto *item = m_alerts->currentItem()) m_service.mute(item->data(Qt::UserRole).toString());
    });
    connect(settings, &QPushButton::clicked, this, &PerformancePage::openSettings);
    connect(m_pause, &QCheckBox::toggled, this, &PerformancePage::refresh);
    connect(m_archive, &QCheckBox::toggled, this, &PerformancePage::refresh);
    connect(&m_service, &MonitoringService::updated, this, &PerformancePage::refresh);
}

void PerformancePage::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    refresh();
}

void PerformancePage::refresh()
{
    if (!isVisible()) return;
    const auto &latest = m_service.latest();
    m_status->setText(!m_service.configuration().enabled ? "Monitoring disabled"
        : m_pause->isChecked() ? "Dashboard paused"
        : !latest ? "Collecting measurements"
        : QStringLiteral("Monitoring active  ·  Updated %1").arg(latest->timestamp.toLocalTime().toString("HH:mm:ss")));
    if (m_pause->isChecked()) return;
    const bool saved = m_archive->isChecked();
    auto history = saved ? m_service.storedHistory() : m_service.history();
    if (saved && history.isEmpty()) m_status->setText(m_status->text() + "  ·  No saved trend samples");
    // Bound paint costs even when displaying up to 30 days of retained samples.
    if (history.size() > 600) {
        QList<ChartPoint> reduced;
        reduced.reserve(600);
        for (int i = 0; i < 600; ++i) reduced.append(history[i * (history.size() - 1) / 599]);
        history = std::move(reduced);
    }
    for (auto *chart : m_charts) chart->setHistory(history);
    const auto *selected = m_alerts->currentItem();
    const auto selectedKey = selected ? selected->data(Qt::UserRole) : QVariant{};
    const auto selectedTime = selected ? selected->data(Qt::UserRole + 1) : QVariant{};
    m_alerts->clear();
    for (const auto &alert : m_service.alerts()) {
        const auto *active = m_service.activeAlert(alert.key);
        const bool current = active && active->timestamp == alert.timestamp;
        const auto state = current ? (m_service.isDismissed(alert.key) ? "Dismissed" : "Active")
                                   : alert.active ? "Triggered" : "Resolved";
        auto *item = new QListWidgetItem(QStringLiteral("%1 · %2 · %3%4 · %5 · %6 %7 · Recent peak %8")
            .arg(alert.timestamp.toLocalTime().toString("dd MMM HH:mm"), alert.metric, state,
                 m_service.isMuted(alert.key) ? QStringLiteral(" (muted)") : QString{}, alert.condition,
                 current ? QStringLiteral("Latest") : QStringLiteral("Recorded"),
                 formatValue(current ? active->current : alert.current, alert.unit),
                 formatValue(current ? active->peak : alert.peak, alert.unit)), m_alerts);
        item->setData(Qt::UserRole + 1, alert.timestamp.toMSecsSinceEpoch());
        item->setData(Qt::UserRole, alert.key);
        if (selectedKey == item->data(Qt::UserRole) && selectedTime == item->data(Qt::UserRole + 1))
            m_alerts->setCurrentItem(item);
    }
    if (!latest) {
        m_host->clear();
        for (auto *metric : {m_cpu, m_memory, m_gpu, m_disk, m_network}) metric->setText("Waiting for measurements");
        m_cpuProgress->hide();
        m_processes->setRowCount(0);
        return;
    }
    const auto &s = *latest;
    const QString uptime = s.uptime ? QStringLiteral("%1d %2h %3m").arg(qint64(*s.uptime) / 86400)
        .arg(qint64(*s.uptime) / 3600 % 24).arg(qint64(*s.uptime) / 60 % 60) : QStringLiteral("Unavailable");
    m_host->setText(QStringLiteral("%1 · %2 · Kernel %3 · Uptime %4").arg(s.hostname, s.distribution, s.kernel, uptime));
    QStringList cores;
    auto keys = s.cores.keys();
    std::sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) {
        return a.mid(3).toInt() < b.mid(3).toInt();
    });
    for (const auto &key : keys) cores.append(key + " " + formatValue(s.cores.value(key), "%"));
    QStringList load;
    for (double average : s.load) load.append(QString::number(average, 'f', 2));
    m_cpu->setText(QStringLiteral("%1 · %2 logical CPUs · Usage %3\nFrequency %4 · CPU temperature %5\n"
                                  "Load (1, 5, 15 min) %6\n%7")
        .arg(s.cpuModel).arg(s.logicalCpus).arg(formatValue(s.cpu, "%"), formatValue(s.frequency, "MHz"),
             formatValue(s.temperature, "°C"), load.isEmpty() ? QStringLiteral("Unavailable") : load.join(" / "),
             cores.join("  ·  ")));
    m_cpuProgress->setVisible(s.cpu.has_value());
    m_cpuProgress->setValue(static_cast<int>(s.cpu.value_or(0)));
    m_memory->setText(QStringLiteral("RAM used %1 (%2) · Available %3\nSwap used %4 (%5)")
        .arg(used(s.memory.total, s.memory.available), formatValue(s.memory.usage(), "%"), formatBytes(s.memory.available),
             used(s.memory.swapTotal, s.memory.swapFree), formatValue(s.memory.swapUsage(), "%")));
    QStringList gpu;
    for (const auto &g : s.gpus) {
        const auto vram = QStringLiteral("%1 / %2").arg(formatBytes(g.vramUsed), formatBytes(g.vramTotal));
        gpu.append(QStringLiteral("%1 %2 · Usage %3 · VRAM %4 · Temperature %5 · Power %6")
            .arg(g.vendor, g.name, formatValue(g.usage, "%") + (g.usageDetail.isEmpty() ? QString{} : " (" + g.usageDetail + ")"),
                 vram, formatValue(g.temperature, "°C"), formatValue(g.watts, "W")));
    }
    m_gpu->setText(gpu.isEmpty() ? "GPU telemetry unavailable" : gpu.join('\n'));
    QStringList volumes;
    for (const auto &v : s.volumes)
        volumes.append(QStringLiteral("%1 (%2) · Used %3 / %4 (%5) · Available %6")
            .arg(v.mount, v.type, formatBytes(v.total - v.free), formatBytes(v.total), formatValue(v.usage(), "%"),
                 formatBytes(v.available)));
    if (volumes.isEmpty()) volumes.append("Local filesystem capacity unavailable");
    volumes.append(QStringLiteral("Device activity · Read %1 · Write %2").arg(formatRate(s.diskRead), formatRate(s.diskWrite)));
    m_disk->setText(volumes.join('\n'));
    if (s.networks.isEmpty()) m_network->setText("Network interface metrics unavailable");
    else {
        const auto &net = s.networks.first();
        m_network->setText(QStringLiteral("%1 · Interface state %2 · Internet reachability unverified\n"
                                          "Download %3 · Upload %4\nReceived %5 · Sent %6")
            .arg(net.name, net.state, formatRate(net.receive), formatRate(net.transmit),
                 formatBytes(net.bytes.first), formatBytes(net.bytes.second)));
    }
    m_processes->setUpdatesEnabled(false);
    m_processes->setSortingEnabled(false);
    m_processes->setRowCount(s.processes.size());
    for (int row = 0; row < s.processes.size(); ++row) {
        const auto &p = s.processes[row];
        m_processes->setItem(row, 0, new NumericItem(QString::number(p.pid), p.pid));
        m_processes->setItem(row, 1, new QTableWidgetItem(p.name));
        m_processes->setItem(row, 2, new NumericItem(formatValue(p.cpu, "%"), p.cpu));
        m_processes->setItem(row, 3, new NumericItem(formatBytes(p.resident), p.resident ? Value(*p.resident) : Value{}));
        m_processes->setItem(row, 4, new QTableWidgetItem(p.state));
        m_processes->setItem(row, 5, new QTableWidgetItem(p.owner));
    }
    m_processes->setSortingEnabled(true);
    m_processes->setUpdatesEnabled(true);
}

void PerformancePage::openSettings()
{
    auto config = m_service.configuration();
    QDialog dialog(this);
    dialog.setWindowTitle("Monitoring Settings");
    auto *form = new QFormLayout(&dialog);
    auto check = [&](const QString &name, bool value) {
        auto *box = new QCheckBox;
        box->setChecked(value);
        form->addRow(name, box);
        return box;
    };
    auto spin = [&](const QString &name, int value, int min, int max, const QString &suffix) {
        auto *editor = new QSpinBox;
        editor->setRange(min, max);
        editor->setSuffix(suffix);
        editor->setValue(value);
        form->addRow(name, editor);
        return editor;
    };
    const auto enabled = check("Collect metrics", config.enabled);
    const auto notify = check("Show notifications", config.notifications);
    const auto ai = check("Enable Ollama analysis", config.ai);
    const auto persist = check("Save local trends and alerts", config.persist);
    const auto interval = spin("Sampling interval", config.intervalSeconds, 1, 60, " s");
    const auto length = spin("Chart history", config.historyLength, 10, 600, " samples");
    const auto days = spin("Local history retention", config.retentionDays, 1, 30, " days");
    const auto cpu = spin("CPU threshold (30 s)", config.cpuPercent, 1, 100, " %");
    const auto ram = spin("RAM threshold (30 s)", config.ramPercent, 1, 100, " %");
    const auto disk = spin("Disk threshold", config.diskPercent, 1, 100, " %");
    const auto gpu = spin("GPU threshold (60 s)", config.gpuPercent, 1, 100, " %");
    const auto thermal = spin("Time at CPU sensor critical limit", config.thermalSeconds, 0, 300, " s");
    auto *clear = new QPushButton("Clear monitoring history");
    connect(clear, &QPushButton::clicked, &dialog, [this, clear] {
        m_service.clearHistory();
        clear->setText("History cleared");
    });
    form->addRow(clear);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    form->addRow(buttons);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    config.enabled = enabled->isChecked();
    config.notifications = notify->isChecked();
    config.ai = ai->isChecked();
    config.persist = persist->isChecked();
    config.intervalSeconds = interval->value();
    config.historyLength = length->value();
    config.retentionDays = days->value();
    config.cpuPercent = cpu->value();
    config.ramPercent = ram->value();
    config.diskPercent = disk->value();
    config.gpuPercent = gpu->value();
    config.thermalSeconds = thermal->value();
    m_service.setConfiguration(config);
}
