#pragma once

#include "notification_manager.hpp"

#include <QDBusConnection>
#include <QDBusObjectPath>

namespace SmartNotifications {
struct Capabilities {
    QString desktop;
    bool sessionBus{}, notificationServer{}, userManager{};
    int portalVersion{};
    QStringList serverFeatures;
    bool authorizedIntegration{};
    int level() const { return authorizedIntegration ? 2 : 1; }
    QString description() const;
};

class NotificationCapabilityDetector : public QObject {
    Q_OBJECT
public:
    explicit NotificationCapabilityDetector(QObject *parent = nullptr);
    Capabilities capabilities() const { return m_capabilities; }
    void setIntegrationActive(bool active);
    void refresh();
signals:
    void changed();
private:
    Capabilities m_capabilities;
    quint64 m_generation{};
};

class INotificationSource {
public:
    virtual ~INotificationSource() = default;
    virtual Source sourceId() const = 0;
    virtual bool isAvailable() const = 0;
    virtual void start() = 0;
    virtual void stop() = 0;
};

class SystemdUserSource : public QObject, public INotificationSource {
    Q_OBJECT
public:
    explicit SystemdUserSource(NotificationManager &manager, NotificationCapabilityDetector &detector,
                               QObject *parent = nullptr);
    ~SystemdUserSource() override;
    Source sourceId() const override { return Source::SystemdUser; }
    bool isAvailable() const override;
    void start() override;
    void stop() override;
    QString status() const { return m_status; }
    static std::optional<Notification> event(const QString &unit, const QString &result, const QStringList &allowed);
signals:
    void changed();
private slots:
    void jobRemoved(uint id, const QDBusObjectPath &path, const QString &unit, const QString &result);
private:
    NotificationManager &m_manager;
    NotificationCapabilityDetector &m_detector;
    QDBusConnection m_bus;
    bool m_connected{}, m_subscribed{};
    quint64 m_generation{};
    QString m_status;
};
}
