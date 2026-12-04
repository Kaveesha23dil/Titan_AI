#pragma once

#include <QDateTime>
#include <QList>
#include <QSqlDatabase>

namespace SmartNotifications {

enum class Source { Performance, Workflow, Git, Project, Calendar, Model, DesktopAutomation, SystemdUser, Updates, Terminal };
enum class Category { Unknown, System, Development, Security, Productivity, Communication, Automation, Updates, General };
enum class Priority { Low, Normal, High, Critical };
enum class Event { Information, Success, Failure, Warning, IntegrityFailure };

struct Notification {
    Source source{};
    Event event{};
    QString title, body, relatedId, correlation;
    bool sensitive{}, popup{}, banner{}, triggeredWorkflow{};
    QString id;
    QDateTime timestamp;
    Category category{Category::Unknown};
    Priority priority{Priority::Normal};
    bool read{}, dismissed{}, deferred{};
};

struct Filter {
    QString text, application;
    int source{-1}, category{-1}, minimumPriority{-1};
    QDateTime from, through;
    bool unread{}, read{}, deferred{}, includeDismissed{};
    int exactPriority{-1};
    int event{-1};
};

struct Group {
    Notification latest;
    QStringList ids;
};

QString sourceName(Source source);
QString applicationName(Source source);
QString categoryName(Category category);
QString priorityName(Priority priority);
bool validSource(Source source);
bool matches(const Notification &record, const Filter &filter);
QList<Group> group(const QList<Notification> &records, int minutes = 15);

class NotificationStore {
public:
    explicit NotificationStore(const QString &directory);
    ~NotificationStore();
    NotificationStore(const NotificationStore &) = delete;
    NotificationStore &operator=(const NotificationStore &) = delete;
    bool ready() const { return m_error.isEmpty(); }
    QString error() const { return m_error; }
    QList<Notification> records();
    bool append(const QList<Notification> &records, int days, int limit);
    bool setFlags(const QString &id, bool read, bool dismissed);
    bool remove(const QString &id);
    bool clear();
private:
    bool migrate();
    QSqlDatabase m_database;
    QString m_connection, m_error;
};
}
