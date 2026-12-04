#pragma once

#include "notifications/notification_sources.hpp"

#include <QWidget>

class QCheckBox;
class QComboBox;
class QDateEdit;
class QLabel;
class QLineEdit;
class QListWidget;
class QPlainTextEdit;
class QTableWidget;

class NotificationPage : public QWidget {
    Q_OBJECT
public:
    using Model = std::function<QString()>;
    explicit NotificationPage(SmartNotifications::NotificationManager &manager, Model model, QWidget *parent = nullptr);
    ~NotificationPage() override;
    void summarizeRequest(const QString &request);
signals:
    void openModule(SmartNotifications::Source source);
private:
    void refresh();
    void showDetails();
    void showFocusDigest();
    void showSummary(const SmartNotifications::Summary &summary, const QList<SmartNotifications::Notification> &records);
    void summarize(SmartNotifications::Filter filter);
    void settings();
    void editRule();
    void startFocus();
    SmartNotifications::Filter filter() const;
    std::optional<SmartNotifications::Notification> selected() const;
    SmartNotifications::NotificationManager &m_manager;
    Model m_model;
    SmartNotifications::NotificationCapabilityDetector m_detector;
    SmartNotifications::SystemdUserSource m_systemd;
    SmartNotifications::NotificationSummarizer m_summarizer;
    QList<SmartNotifications::Notification> m_visible;
    QLabel *m_overview{}, *m_capabilities{}, *m_status{};
    QLineEdit *m_search{}, *m_query{};
    QComboBox *m_application{}, *m_source{}, *m_category{}, *m_priority{}, *m_read{};
    QCheckBox *m_dateRange{}, *m_deferred{}, *m_dismissed{};
    QDateEdit *m_from{}, *m_through{};
    QTableWidget *m_table{};
    QPlainTextEdit *m_detail{}, *m_summary{};
    QListWidget *m_references{};
    bool m_pendingSummary{};
    QDateTime m_focusDigestFrom;
};
