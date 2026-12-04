#include "notification_sources.hpp"

#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusServiceWatcher>
#include <QDBusVariant>

namespace SmartNotifications {
namespace {
const QString notificationService = "org.freedesktop.Notifications";
const QString portalService = "org.freedesktop.portal.Desktop";
const QString portalInterface = "org.freedesktop.portal.Notification";
const QString systemd = "org.freedesktop.systemd1";
const QString systemdPath = "/org/freedesktop/systemd1";
const QString systemdManager = "org.freedesktop.systemd1.Manager";

QDBusMessage method(const QString &service, const QString &path, const QString &interface, const QString &name) {
    auto message = QDBusMessage::createMethodCall(service, path, interface, name);
    message.setAutoStartService(false);
    return message;
}
}

QString Capabilities::description() const {
    return QStringLiteral("Level %1 · %2\nDesktop %3 · session bus %4 · notification server %5 · notification portal %6\n"
                          "Desktop notification history unavailable. Inbox covers enabled sources only.")
        .arg(level()).arg(authorizedIntegration ? "TitanAI and authorized user services" : "TitanAI events")
        .arg(desktop.isEmpty() ? "unknown" : desktop, sessionBus ? "available" : "unavailable",
             notificationServer ? "available" : "unavailable",
             portalVersion > 0 ? QString::number(portalVersion) : QStringLiteral("unavailable"));
}

NotificationCapabilityDetector::NotificationCapabilityDetector(QObject *parent) : QObject(parent) {
    auto *watcher = new QDBusServiceWatcher(this);
    watcher->setConnection(QDBusConnection::sessionBus());
    watcher->setWatchedServices({notificationService, portalService, systemd});
    watcher->setWatchMode(QDBusServiceWatcher::WatchForOwnerChange);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this, [this] { refresh(); });
    QTimer::singleShot(0, this, &NotificationCapabilityDetector::refresh);
}

void NotificationCapabilityDetector::setIntegrationActive(bool active) {
    if (m_capabilities.authorizedIntegration == active) return;
    m_capabilities.authorizedIntegration = active;
    emit changed();
}

void NotificationCapabilityDetector::refresh() {
    const auto generation = ++m_generation;
    const auto bus = QDBusConnection::sessionBus();
    m_capabilities.desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP").left(120);
    m_capabilities.sessionBus = bus.isConnected();
    if (!bus.isConnected()) { emit changed(); return; }
    auto request = [&](const QDBusMessage &message, auto callback) {
        auto *watch = new QDBusPendingCallWatcher(bus.asyncCall(message, 2000), this);
        connect(watch, &QDBusPendingCallWatcher::finished, this, [this, generation, callback, watch] {
            if (generation == m_generation) {
                callback(watch);
                emit changed();
            }
            watch->deleteLater();
        });
    };
    request(method(notificationService, "/org/freedesktop/Notifications", notificationService, "GetCapabilities"),
        [this](QDBusPendingCallWatcher *watch) {
            const QDBusPendingReply<QStringList> reply = *watch;
            m_capabilities.notificationServer = !reply.isError();
            m_capabilities.serverFeatures = reply.isError() ? QStringList{} : reply.value();
        });
    auto portal = method(portalService, "/org/freedesktop/portal/desktop", "org.freedesktop.DBus.Properties", "Get");
    portal << portalInterface << QStringLiteral("version");
    request(portal, [this](QDBusPendingCallWatcher *watch) {
        const QDBusPendingReply<QDBusVariant> reply = *watch;
        m_capabilities.portalVersion = reply.isError() ? 0 : reply.value().variant().toInt();
    });
    auto user = method("org.freedesktop.DBus", "/org/freedesktop/DBus", "org.freedesktop.DBus", "NameHasOwner");
    user << systemd;
    request(user, [this](QDBusPendingCallWatcher *watch) {
        const QDBusPendingReply<bool> reply = *watch;
        m_capabilities.userManager = !reply.isError() && reply.value();
    });
}

SystemdUserSource::SystemdUserSource(NotificationManager &manager, NotificationCapabilityDetector &detector, QObject *parent)
    : QObject(parent), m_manager(manager), m_detector(detector), m_bus(QDBusConnection::sessionBus()) {
    connect(&m_manager, &NotificationManager::settingsChanged, this, &SystemdUserSource::start);
    auto *watcher = new QDBusServiceWatcher(systemd, m_bus, QDBusServiceWatcher::WatchForOwnerChange, this);
    connect(watcher, &QDBusServiceWatcher::serviceOwnerChanged, this,
            [this](const QString &, const QString &, const QString &) { stop(); start(); });
    start();
}

SystemdUserSource::~SystemdUserSource() { stop(); }

bool SystemdUserSource::isAvailable() const { return m_subscribed; }

void SystemdUserSource::start() {
    if (!m_manager.collectionEnabled() || !m_manager.rule(Source::SystemdUser).collect || m_manager.authorizedUnits().isEmpty()) {
        stop();
        m_status = "User-service collection is disabled.";
        emit changed();
        return;
    }
    if (m_connected) return;
    const auto generation = ++m_generation;
    m_connected = m_bus.connect(systemd, systemdPath, systemdManager, "JobRemoved",
                                this, SLOT(jobRemoved(uint,QDBusObjectPath,QString,QString)));
    if (!m_connected) {
        m_status = "Session user-manager signals are unavailable.";
        emit changed();
        return;
    }
    m_status = "Checking session user-manager access…";
    emit changed();
    auto *watch = new QDBusPendingCallWatcher(m_bus.asyncCall(method(systemd, systemdPath, systemdManager, "Subscribe"), 2000), this);
    connect(watch, &QDBusPendingCallWatcher::finished, this, [this, generation, watch] {
        const QDBusPendingReply<> reply = *watch;
        watch->deleteLater();
        if (generation != m_generation) return;
        if (reply.isError()) {
            stop();
            m_status = "Session user-manager subscription was unavailable or denied.";
        } else {
            m_subscribed = true;
            m_status = "Collecting failed jobs for the authorized user services.";
            m_detector.setIntegrationActive(true);
        }
        emit changed();
    });
}

void SystemdUserSource::stop() {
    ++m_generation;
    if (m_connected) {
        m_bus.disconnect(systemd, systemdPath, systemdManager, "JobRemoved",
                         this, SLOT(jobRemoved(uint,QDBusObjectPath,QString,QString)));
        m_bus.asyncCall(method(systemd, systemdPath, systemdManager, "Unsubscribe"), 1000);
    }
    m_connected = m_subscribed = false;
    m_detector.setIntegrationActive(false);
}

std::optional<Notification> SystemdUserSource::event(const QString &unit, const QString &result, const QStringList &allowed) {
    if (!allowed.contains(unit) || (result != "failed" && result != "timeout" && result != "dependency")) return {};
    Notification record;
    record.source = Source::SystemdUser;
    record.event = Event::Failure;
    record.title = "User service job failed";
    record.body = unit + " · " + result;
    record.relatedId = unit;
    record.correlation = result;
    return record;
}

void SystemdUserSource::jobRemoved(uint, const QDBusObjectPath &, const QString &unit, const QString &result) {
    if (!m_subscribed) return;
    if (auto record = event(unit, result, m_manager.authorizedUnits())) m_manager.publish(*record);
}
}
