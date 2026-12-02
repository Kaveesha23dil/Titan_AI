#pragma once

#include "monitoring/monitoring_service.hpp"
#include <QWidget>

class QLabel;
class QProgressBar;
class QTableWidget;
class QListWidget;
class QCheckBox;
class PerformanceChart;

class PerformancePage : public QWidget {
    Q_OBJECT
public:
    explicit PerformancePage(Monitoring::MonitoringService &service, QWidget *parent = nullptr);

signals:
    void explanationRequested(const QString &question);
    void alertExplanationRequested(const QString &key, qint64 timestamp);

protected:
    void showEvent(QShowEvent *event) override;

private:
    void refresh();
    void openSettings();

    Monitoring::MonitoringService &m_service;
    QLabel *m_host{}, *m_status{}, *m_cpu{}, *m_memory{}, *m_gpu{}, *m_disk{}, *m_network{};
    QProgressBar *m_cpuProgress{};
    QTableWidget *m_processes{};
    QListWidget *m_alerts{};
    QCheckBox *m_pause{}, *m_archive{};
    QList<PerformanceChart *> m_charts;
};
