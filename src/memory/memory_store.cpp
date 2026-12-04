#include "memory_store.hpp"

#include <QDataStream>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSqlError>
#include <QSqlQuery>
#include <QTimeZone>
#include <QUuid>

#include <cmath>
#include <algorithm>
#include <QFile>
#include <QVariant>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace PersonalMemory {
namespace {
const QStringList categories{"User preference", "Project memory", "Conversation memory", "Workflow memory", "Temporary context"};
const QStringList scopes{"Global", "Project", "Conversation", "Workflow"};
const QStringList sources{"Explicit instruction", "Approved suggestion", "Imported memory", "Project note"};
const QString fields = "id, topic, content, category, scope, scope_id, source, conversation_id, "
                       "sensitivity, created, updated, expires, revision, embedding_model, embedding";

QString identifier() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
QString normalized(const QString &text) { return text.normalized(QString::NormalizationForm_KC).simplified().toCaseFolded(); }
qint64 now() { return QDateTime::currentMSecsSinceEpoch(); }
QDateTime time(qint64 milliseconds) {
    return milliseconds > 0 ? QDateTime::fromMSecsSinceEpoch(milliseconds, QTimeZone::utc()) : QDateTime{};
}
QByteArray vectorBytes(const QVector<float> &vector) {
    QByteArray bytes;
    QDataStream stream(&bytes, QIODeviceBase::WriteOnly);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    for (const float component : vector) stream << component;
    return bytes;
}
QVector<float> readVector(const QByteArray &bytes) {
    if (bytes.isEmpty() || bytes.size() % 4 || bytes.size() > 16384) return {};
    QDataStream stream(bytes);
    stream.setFloatingPointPrecision(QDataStream::SinglePrecision);
    QVector<float> vector(bytes.size() / 4);
    for (float &value : vector) {
        stream >> value;
        if (!std::isfinite(value)) return {};
    }
    return vector;
}
QString safeDatabase(const QString &directory) {
    if (!QDir::isAbsolutePath(directory) || !QDir().mkpath(QFileInfo(directory).absolutePath())) return {};
    const auto parent = QFileInfo(directory).absolutePath();
    if (QFileInfo(parent).canonicalFilePath() != parent) return {};
    const auto path = QFile::encodeName(directory);
    if (mkdir(path.constData(), 0700) != 0 && errno != EEXIST) return {};
    const int folder = open(path.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (folder < 0) return {};
    struct stat info{};
    bool safe = fstat(folder, &info) == 0 && info.st_uid == geteuid() && !(info.st_mode & 0077);
    if (safe) {
        const int file = openat(folder, "memory.sqlite", O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK, 0600);
        safe = file >= 0 && fstat(file, &info) == 0 && S_ISREG(info.st_mode) && info.st_uid == geteuid() &&
               info.st_nlink == 1 && fchmod(file, 0600) == 0;
        if (file >= 0) close(file);
        for (const char *sidecar : {"memory.sqlite-journal", "memory.sqlite-wal", "memory.sqlite-shm"}) {
            if (fstatat(folder, sidecar, &info, AT_SYMLINK_NOFOLLOW) == 0)
                safe &= S_ISREG(info.st_mode) && info.st_uid == geteuid() && info.st_nlink == 1;
            else safe &= errno == ENOENT;
        }
    }
    close(folder);
    return safe ? directory + "/memory.sqlite" : QString();
}

Record readRecord(const QSqlQuery &q) {
    Record r;
    r.id = q.value(0).toString();
    r.topic = q.value(1).toString();
    r.content = q.value(2).toString();
    r.category = static_cast<Category>(q.value(3).toInt());
    r.scope = static_cast<Scope>(q.value(4).toInt());
    r.scopeId = q.value(5).toString();
    r.source = static_cast<Source>(q.value(6).toInt());
    r.conversationId = q.value(7).toString();
    r.sensitivity = static_cast<Sensitivity>(q.value(8).toInt());
    r.created = time(q.value(9).toLongLong());
    r.updated = time(q.value(10).toLongLong());
    r.expires = time(q.value(11).toLongLong());
    r.revision = q.value(12).toInt();
    r.embeddingModel = q.value(13).toString();
    r.embedding = readVector(q.value(14).toByteArray());
    return r;
}
}

QString categoryName(Category category) { return categories.value(int(category)); }
QString scopeName(Scope scope) { return scopes.value(int(scope)); }
QString sourceName(Source source) { return sources.value(int(source)); }

bool containsSecret(const QString &text) {
    static const QRegularExpression pattern(
        QStringLiteral(R"REG(-----BEGIN [A-Z ]*PRIVATE KEY-----|(?:github_pat_|gh[pousr]_|sk-(?:proj-)?|glpat-|xox[baprs]-)[\w-]{16,}|(?:AKIA|ASIA)[A-Z0-9]{16}|eyJ[\w-]{8,}\.eyJ[\w-]{8,}\.[\w-]{8,}|(?:password|passwd|passphrase|api[ _-]?key|access[ _-]?token|client[ _-]?secret|secret[ _-]?key|bearer)\s*["']?\s*(?:(?:is|[:=])\s*|\s+)[^\s]{4,}|://[^/@\s:]+:[^/@\s]+@)REG"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(text).hasMatch();
}

bool looksSensitive(const QString &text) {
    static const QRegularExpression pattern(
        QStringLiteral(R"(\b(?:diagnosed|diagnosis|medical|mental health|medication|prescription|cancer|diabetes|depression|bank account|account number|salary|credit card|mortgage|social security|biometric|fingerprint|passport number|national id)\b)"),
        QRegularExpression::CaseInsensitiveOption);
    return pattern.match(text).hasMatch();
}

QString validate(const Record &r, bool allowSensitive) {
    if (r.topic.trimmed().isEmpty() || r.topic.size() > 120 || r.content.trimmed().isEmpty() ||
        r.content.size() > 1200 || r.topic.contains(QChar::Null) || r.content.contains(QChar::Null) ||
        categoryName(r.category).isEmpty() || scopeName(r.scope).isEmpty() || sourceName(r.source).isEmpty() ||
        int(r.sensitivity) < 0 || int(r.sensitivity) > 1)
        return QStringLiteral("Enter a topic and up to 1,200 characters of valid memory content.");
    static const QRegularExpression idPattern(QStringLiteral(R"(\A[a-zA-Z0-9_.-]{1,128}\z)"));
    if ((r.scope == Scope::Global && !r.scopeId.isEmpty()) ||
        (r.scope != Scope::Global && !idPattern.match(r.scopeId).hasMatch()) ||
        (!r.conversationId.isEmpty() && !idPattern.match(r.conversationId).hasMatch()) ||
        (r.category == Category::Project && r.scope != Scope::Project) ||
        (r.category == Category::Workflow && r.scope != Scope::Workflow) ||
        (r.category == Category::Temporary && (r.scope != Scope::Conversation || !r.expires.isValid())))
        return QStringLiteral("Select a valid scope and expiration for this category.");
    if (containsSecret(r.topic + "\n" + r.content))
        return QStringLiteral("Memory cannot contain passwords, tokens, or recognized credentials.");
    if (!allowSensitive && (r.sensitivity == Sensitivity::Sensitive || looksSensitive(r.topic + " " + r.content)))
        return QStringLiteral("Sensitive memory storage requires explicit opt-in.");
    return {};
}

QJsonObject Record::json() const {
    return {{"id", id}, {"topic", topic}, {"content", content}, {"category", int(category)}, {"scope", int(scope)},
            {"scope_id", scopeId}, {"source", int(source)}, {"conversation_id", conversationId},
            {"sensitivity", int(sensitivity)}, {"created", created.toString(Qt::ISODate)},
            {"updated", updated.toString(Qt::ISODate)}, {"expires", expires.toString(Qt::ISODate)}, {"revision", revision}};
}

Record Record::fromJson(const QJsonObject &o) {
    Record r;
    r.topic = o["topic"].toString();
    r.content = o["content"].toString();
    r.category = static_cast<Category>(o["category"].toInt(-1));
    r.scope = static_cast<Scope>(o["scope"].toInt(-1));
    r.scopeId = o["scope_id"].toString();
    r.source = Source::Import;
    r.sensitivity = static_cast<Sensitivity>(o["sensitivity"].toInt(-1));
    r.expires = QDateTime::fromString(o["expires"].toString(), Qt::ISODate);
    if (o.contains("expires") && (!o["expires"].isString() || (!o["expires"].toString().isEmpty() && !r.expires.isValid())))
        r.category = static_cast<Category>(-1);
    return r;
}

MemoryStore::MemoryStore(const QString &directory) : m_name(identifier()) {
    const auto path = safeDatabase(directory);
    if (path.isEmpty()) {
        m_error = QStringLiteral("The private memory database path is unavailable.");
        return;
    }
    m_database = QSqlDatabase::addDatabase("QSQLITE", m_name);
    m_database.setDatabaseName(path);
    m_database.setConnectOptions("QSQLITE_BUSY_TIMEOUT=3000");
    if (!m_database.open() || !migrate())
        m_error = QStringLiteral("The memory database could not be opened or migrated.");
}

MemoryStore::~MemoryStore() {
    m_database.close();
    m_database = {};
    if (QSqlDatabase::contains(m_name)) QSqlDatabase::removeDatabase(m_name);
}

bool MemoryStore::migrate() {
    QSqlQuery query(m_database);
    if (!query.exec("PRAGMA secure_delete=ON") || !query.exec("PRAGMA foreign_keys=ON") ||
        !query.exec("PRAGMA trusted_schema=OFF") || !query.exec("BEGIN IMMEDIATE")) return false;
    auto migrate = [&] {
        if (!query.exec("PRAGMA user_version") || !query.next()) return false;
        int version = query.value(0).toInt();
        query.finish();
        if (version < 0 || version > 2) return false;
        if (version == 0 && (!query.exec(
                "CREATE TABLE memory (id TEXT PRIMARY KEY, topic TEXT NOT NULL, topic_key TEXT NOT NULL,"
                " content TEXT NOT NULL, content_key TEXT NOT NULL, category INTEGER NOT NULL CHECK(category BETWEEN 0 AND 4),"
                " scope INTEGER NOT NULL CHECK(scope BETWEEN 0 AND 3), scope_id TEXT NOT NULL, source INTEGER NOT NULL,"
                " conversation_id TEXT NOT NULL, sensitivity INTEGER NOT NULL CHECK(sensitivity IN (0,1)),"
                " created INTEGER NOT NULL, updated INTEGER NOT NULL, expires INTEGER NOT NULL DEFAULT 0,"
                " revision INTEGER NOT NULL CHECK(revision > 0),"
                " UNIQUE(scope,scope_id,category,topic_key), UNIQUE(scope,scope_id,category,content_key))") ||
            !query.exec("CREATE INDEX memory_scope ON memory(scope, scope_id, expires)"))) return false;
        if (version < 2 && (!query.exec("ALTER TABLE memory ADD COLUMN embedding_model TEXT NOT NULL DEFAULT ''") ||
                            !query.exec("ALTER TABLE memory ADD COLUMN embedding BLOB") ||
                            !query.exec("PRAGMA user_version=2"))) return false;
        return true;
    };
    if (migrate() && query.exec("COMMIT")) return true;
    query.exec("ROLLBACK");
    return false;
}

QList<Record> MemoryStore::records(const Context *context, bool includeExpired) {
    QList<Record> records;
    if (!ready()) return records;
    QSqlQuery query(m_database);
    QString sql = "SELECT " + fields + " FROM memory WHERE ";
    sql += includeExpired ? "1" : "(expires=0 OR expires>?)";
    if (context) sql += " AND (scope=0 OR (scope=1 AND scope_id=?) OR (scope=2 AND scope_id=?) OR (scope=3 AND scope_id=?))";
    query.prepare(sql + " ORDER BY updated DESC LIMIT 2000");
    if (!includeExpired) query.addBindValue(now());
    if (context) {
        query.addBindValue(context->project);
        query.addBindValue(context->conversation);
        query.addBindValue(context->workflow);
    }
    if (!query.exec()) {
        m_error = QStringLiteral("Could not read memory records.");
        return records;
    }
    while (query.next()) {
        auto record = readRecord(query);
        if (validate(record, true).isEmpty()) records.append(std::move(record));
    }
    return records;
}

QString MemoryStore::save(Record &record, bool approved, bool allowSensitive, int limit) {
    if (!approved) return QStringLiteral("Explicit approval is required.");
    if (!ready()) return error();
    if (auto problem = validate(record, allowSensitive); !problem.isEmpty()) return problem;
    if (record.expires.isValid() && record.expires.toMSecsSinceEpoch() <= now())
        return QStringLiteral("Choose an expiration in the future.");
    const bool insert = record.id.isEmpty();
    Record next = record;
    next.topic = next.topic.simplified();
    next.content = next.content.trimmed();
    if (looksSensitive(next.topic + " " + next.content)) next.sensitivity = Sensitivity::Sensitive;
    const auto utc = QDateTime::currentDateTimeUtc();
    next.updated = utc;
    QSqlQuery q(m_database);
    if (!q.exec("BEGIN IMMEDIATE")) return QStringLiteral("The memory database is busy.");
    auto change = [&]() -> QString {
        if (insert) {
            if (!q.exec("SELECT count(*) FROM memory") || !q.next()) return QStringLiteral("Could not count memories.");
            if (q.value(0).toInt() >= qBound(1, limit, 2000)) return QStringLiteral("The memory storage limit was reached.");
            q.finish();
            next.id = identifier();
            next.created = utc;
            next.revision = 1;
            q.prepare("INSERT INTO memory (topic,topic_key,content,content_key,category,scope,scope_id,source,"
                      "conversation_id,sensitivity,updated,expires,id,created,revision) VALUES(?,?,?,?,?,?,?,?,?,?,?,?,?,?,1)");
        } else {
            q.prepare("UPDATE memory SET topic=?,topic_key=?,content=?,content_key=?,category=?,scope=?,scope_id=?,"
                      "source=?,conversation_id=?,sensitivity=?,updated=?,expires=?,revision=revision+1,"
                      "embedding_model='',embedding=NULL WHERE id=? AND revision=?");
            ++next.revision;
        }
        q.addBindValue(next.topic);
        q.addBindValue(normalized(next.topic));
        q.addBindValue(next.content);
        q.addBindValue(normalized(next.content));
        q.addBindValue(int(next.category));
        q.addBindValue(int(next.scope));
        q.addBindValue(next.scopeId.isNull() ? QStringLiteral("") : next.scopeId);
        q.addBindValue(int(next.source));
        q.addBindValue(next.conversationId.isNull() ? QStringLiteral("") : next.conversationId);
        q.addBindValue(int(next.sensitivity));
        q.addBindValue(utc.toMSecsSinceEpoch());
        q.addBindValue(next.expires.isValid() ? next.expires.toMSecsSinceEpoch() : 0);
        q.addBindValue(next.id);
        q.addBindValue(insert ? QVariant(utc.toMSecsSinceEpoch()) : QVariant(record.revision));
        if (!q.exec())
            return q.lastError().nativeErrorCode().startsWith("19") ?
                QStringLiteral("This topic or content already exists in the same category and scope. Review the existing memory to replace it.") :
                QStringLiteral("Could not save the memory.");
        if (q.numRowsAffected() != 1) return QStringLiteral("The memory changed or was deleted. Reload it before editing.");
        return {};
    };
    const auto problem = change();
    if (problem.isEmpty() && q.exec("COMMIT")) {
        next.embedding.clear();
        next.embeddingModel.clear();
        record = std::move(next);
        return {};
    }
    q.exec("ROLLBACK");
    return problem.isEmpty() ? QStringLiteral("Could not commit the memory change.") : problem;
}

QString MemoryStore::remove(const QString &id, int revision) {
    if (!ready()) return error();
    QSqlQuery q(m_database);
    q.prepare("DELETE FROM memory WHERE id=? AND revision=?");
    q.addBindValue(id);
    q.addBindValue(revision);
    return q.exec() && q.numRowsAffected() == 1 ? QString() : QStringLiteral("The memory could not be deleted or has changed.");
}

QString MemoryStore::clear(Selection selection, const QString &scope) {
    if (!ready()) return error();
    QSqlQuery q(m_database);
    switch (selection) {
    case Selection::All: q.prepare("DELETE FROM memory"); break;
    case Selection::Expired: q.prepare("DELETE FROM memory WHERE expires>0 AND expires<=?"); q.addBindValue(now()); break;
    case Selection::Project:
        if (scope.isEmpty()) return QStringLiteral("Select a project.");
        q.prepare("DELETE FROM memory WHERE scope=1 AND scope_id=?"); q.addBindValue(scope); break;
    case Selection::ConversationDerived:
        q.prepare("DELETE FROM memory WHERE category=2 OR scope=2 OR source=1"); break;
    }
    return q.exec() ? QString() : QStringLiteral("Could not clear memory records.");
}

QString MemoryStore::index(const QString &id, int revision, const QString &model, const QVector<float> &embedding) {
    if (!ready()) return error();
    if (model.isEmpty() || model.size() > 100 || embedding.isEmpty() || embedding.size() > 4096 ||
        std::any_of(embedding.begin(), embedding.end(), [](float v) { return !std::isfinite(v); }))
        return QStringLiteral("Invalid memory embedding.");
    QSqlQuery q(m_database);
    q.prepare("UPDATE memory SET embedding_model=?,embedding=? WHERE id=? AND revision=? AND sensitivity=0 AND (expires=0 OR expires>?)");
    q.addBindValue(model);
    q.addBindValue(vectorBytes(embedding));
    q.addBindValue(id);
    q.addBindValue(revision);
    q.addBindValue(now());
    return q.exec() && q.numRowsAffected() == 1 ? QString() : QStringLiteral("The embedding record is no longer current.");
}
}
