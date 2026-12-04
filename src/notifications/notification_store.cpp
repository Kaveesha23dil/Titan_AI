#include "notification_store.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>
#include <QVariant>

#include <cerrno>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace SmartNotifications {
namespace {
const QStringList sources{"Performance Monitor", "Workflow Automation", "Git Assistant", "Project Analyzer",
                          "Calendar", "Ollama Model Manager", "Desktop Automation", "systemd user services", "Package Updates", "Terminal Assistant"};
const QStringList categories{"Unknown", "System", "Development", "Security", "Productivity", "Communication",
                             "Automation", "Updates", "General"};
const QStringList priorities{"Low", "Normal", "High", "Critical"};

QString privatePath(const QString &directory) {
    const QFileInfo info(directory);
    const auto parent = info.absolutePath();
    if (!info.isAbsolute() || !QDir().mkpath(parent) || QFileInfo(parent).canonicalFilePath() != parent) return {};
    const auto path = QFile::encodeName(directory);
    if (mkdir(path.constData(), 0700) != 0 && errno != EEXIST) return {};
    const int folder = open(path.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (folder < 0) return {};
    struct stat state{};
    bool valid = fstat(folder, &state) == 0 && state.st_uid == geteuid() && !(state.st_mode & 0077);
    if (valid) {
        const int fd = openat(folder, "inbox.sqlite", O_RDWR | O_CREAT | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC, 0600);
        valid = fd >= 0 && fstat(fd, &state) == 0 && S_ISREG(state.st_mode) && state.st_uid == geteuid() &&
                state.st_nlink == 1 && fchmod(fd, 0600) == 0;
        if (fd >= 0) close(fd);
        for (const char *name : {"inbox.sqlite-journal", "inbox.sqlite-wal", "inbox.sqlite-shm"}) {
            if (fstatat(folder, name, &state, AT_SYMLINK_NOFOLLOW) == 0)
                valid &= S_ISREG(state.st_mode) && state.st_uid == geteuid() && state.st_nlink == 1;
            else valid &= errno == ENOENT;
        }
    }
    close(folder);
    return valid ? directory + "/inbox.sqlite" : QString();
}

QString nonnull(const QString &value) { return value.isNull() ? QStringLiteral("") : value; }
}

QString sourceName(Source source) { return sources.value(int(source)); }
QString applicationName(Source source) { return source == Source::SystemdUser ? QStringLiteral("systemd user manager") : QStringLiteral("TitanAI"); }
QString categoryName(Category category) { return categories.value(int(category)); }
QString priorityName(Priority priority) { return priorities.value(int(priority)); }
bool validSource(Source source) { return !sourceName(source).isEmpty(); }

bool matches(const Notification &record, const Filter &filter) {
    return (filter.includeDismissed || !record.dismissed) && (!filter.unread || !record.read) && (!filter.read || record.read) &&
           (!filter.deferred || record.deferred) &&
           (filter.source < 0 || filter.source == int(record.source)) &&
           (filter.application.isEmpty() || filter.application == applicationName(record.source)) &&
           (filter.category < 0 || filter.category == int(record.category)) &&
           (filter.event < 0 || filter.event == int(record.event)) &&
           (filter.minimumPriority < 0 || int(record.priority) >= filter.minimumPriority) &&
           (filter.exactPriority < 0 || int(record.priority) == filter.exactPriority) &&
           (!filter.from.isValid() || record.timestamp >= filter.from) &&
           (!filter.through.isValid() || record.timestamp <= filter.through) &&
           (filter.text.isEmpty() || (record.title + '\n' + record.body + '\n' + sourceName(record.source))
                                      .contains(filter.text, Qt::CaseInsensitive));
}

QList<Group> group(const QList<Notification> &records, int minutes) {
    QList<Group> result;
    QHash<QString, qsizetype> indexes;
    for (const auto &record : records) {
        const auto key = QStringLiteral("%1/%2/%3/%4/%5/%6")
             .arg(int(record.source)).arg(int(record.event)).arg(int(record.priority)).arg(int(record.category))
             .arg(record.relatedId, record.correlation.isEmpty() ? record.title : record.correlation);
        const auto slot = indexes.value(key, -1);
        if (slot >= 0 && qAbs(record.timestamp.secsTo(result[slot].latest.timestamp)) <= 60LL * qBound(1, minutes, 1440))
            result[slot].ids.append(record.id);
        else {
            indexes.insert(key, result.size());
            result.append(Group{record, {record.id}});
        }
    }
    return result;
}

NotificationStore::NotificationStore(const QString &directory)
    : m_connection(QUuid::createUuid().toString(QUuid::WithoutBraces)) {
    const auto path = privatePath(directory);
    if (path.isEmpty()) { m_error = "Private notification storage is unavailable."; return; }
    m_database = QSqlDatabase::addDatabase("QSQLITE", m_connection);
    m_database.setDatabaseName(path);
    m_database.setConnectOptions("QSQLITE_BUSY_TIMEOUT=2000");
    if (!m_database.open() || !migrate()) m_error = "Could not open or migrate the notification inbox.";
}

NotificationStore::~NotificationStore() {
    m_database.close();
    m_database = {};
    if (QSqlDatabase::contains(m_connection)) QSqlDatabase::removeDatabase(m_connection);
}

bool NotificationStore::migrate() {
    QSqlQuery q(m_database);
    if (!q.exec("PRAGMA secure_delete=ON") || !q.exec("PRAGMA trusted_schema=OFF") || !q.exec("BEGIN IMMEDIATE")) return false;
    auto apply = [&] {
        if (!q.exec("PRAGMA user_version") || !q.next()) return false;
        const int version = q.value(0).toInt();
        q.finish();
        if (version < 0 || version > 1) return false;
        if (version == 1) return true;
        return q.exec("CREATE TABLE inbox (id TEXT PRIMARY KEY, source INTEGER NOT NULL CHECK(source BETWEEN 0 AND 9),"
                      " event INTEGER NOT NULL CHECK(event BETWEEN 0 AND 4), title TEXT NOT NULL, body TEXT NOT NULL,"
                      " related TEXT NOT NULL, correlation TEXT NOT NULL, timestamp INTEGER NOT NULL,"
                      " category INTEGER NOT NULL CHECK(category BETWEEN 0 AND 8),"
                      " priority INTEGER NOT NULL CHECK(priority BETWEEN 0 AND 3), read INTEGER NOT NULL,"
                      " dismissed INTEGER NOT NULL, deferred INTEGER NOT NULL, redacted INTEGER NOT NULL)") &&
            q.exec("CREATE INDEX inbox_time ON inbox(timestamp DESC)") && q.exec("PRAGMA user_version=1");
    };
    if (apply() && q.exec("COMMIT")) return true;
    q.exec("ROLLBACK");
    return false;
}

QList<Notification> NotificationStore::records() {
    QList<Notification> records;
    if (!ready()) return records;
    QSqlQuery q(m_database);
    if (!q.exec("SELECT id,source,event,title,body,related,correlation,timestamp,category,priority,read,dismissed,deferred,redacted "
                "FROM inbox ORDER BY timestamp DESC, rowid DESC LIMIT 5000")) {
        m_error = "Could not read the notification inbox.";
        return records;
    }
    while (q.next()) {
        Notification record;
        record.id = q.value(0).toString();
        record.source = static_cast<Source>(q.value(1).toInt());
        record.event = static_cast<Event>(q.value(2).toInt());
        record.title = q.value(3).toString();
        record.body = q.value(4).toString();
        record.relatedId = q.value(5).toString();
        record.correlation = q.value(6).toString();
        record.timestamp = QDateTime::fromMSecsSinceEpoch(q.value(7).toLongLong(), QTimeZone::utc());
        record.category = static_cast<Category>(q.value(8).toInt());
        record.priority = static_cast<Priority>(q.value(9).toInt());
        record.read = q.value(10).toBool();
        record.dismissed = q.value(11).toBool();
        record.deferred = q.value(12).toBool();
        record.sensitive = q.value(13).toBool();
        records.append(std::move(record));
    }
    return records;
}

bool NotificationStore::append(const QList<Notification> &records, int days, int limit) {
    if (!ready() || !m_database.transaction()) return false;
    QSqlQuery q(m_database);
    bool success = q.prepare("INSERT INTO inbox VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?) ON CONFLICT(id) DO NOTHING");
    for (const auto &record : records) {
        if (!success) break;
        const QVariantList values{record.id, int(record.source), int(record.event), nonnull(record.title), nonnull(record.body),
                                  nonnull(record.relatedId), nonnull(record.correlation), record.timestamp.toMSecsSinceEpoch(),
                                  int(record.category), int(record.priority), record.read, record.dismissed, record.deferred, record.sensitive};
        for (qsizetype i = 0; i < values.size(); ++i) q.bindValue(i, values.at(i));
        success = q.exec();
    }
    if (success) {
        q.prepare("DELETE FROM inbox WHERE timestamp < ?");
        q.addBindValue(QDateTime::currentDateTimeUtc().addDays(-qBound(1, days, 365)).toMSecsSinceEpoch());
        success = q.exec();
    }
    if (success) {
        q.prepare("DELETE FROM inbox WHERE id IN (SELECT id FROM inbox ORDER BY timestamp DESC, rowid DESC LIMIT -1 OFFSET ?)");
        q.addBindValue(qBound(100, limit, 5000));
        success = q.exec();
    }
    if (success && m_database.commit()) return true;
    m_database.rollback();
    return false;
}

bool NotificationStore::setFlags(const QString &id, bool read, bool dismissed) {
    if (!ready()) return false;
    QSqlQuery q(m_database);
    q.prepare("UPDATE inbox SET read=?, dismissed=? WHERE id=?");
    q.addBindValue(read);
    q.addBindValue(dismissed);
    q.addBindValue(id);
    return q.exec();
}

bool NotificationStore::remove(const QString &id) {
    if (!ready()) return false;
    QSqlQuery q(m_database);
    q.prepare("DELETE FROM inbox WHERE id=?");
    q.addBindValue(id);
    return q.exec();
}

bool NotificationStore::clear() {
    if (!ready()) return false;
    QSqlQuery q(m_database);
    return q.exec("DELETE FROM inbox");
}
}
