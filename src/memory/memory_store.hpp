#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QSqlDatabase>
#include <QVector>

namespace PersonalMemory {

enum class Category { Preference, Project, Conversation, Workflow, Temporary };
enum class Scope { Global, Project, Conversation, Workflow };
enum class Source { Explicit, Suggestion, Import, ProjectNote };
enum class Sensitivity { Ordinary, Sensitive };

struct Record {
    QString id, topic, content, scopeId, conversationId;
    Category category{};
    Scope scope{};
    Source source{};
    Sensitivity sensitivity{};
    QDateTime created, updated, expires;
    int revision{};
    QVector<float> embedding;
    QString embeddingModel;
    QJsonObject json() const;
    static Record fromJson(const QJsonObject &object);
};

struct Context {
    QString project, conversation, workflow;
};

enum class Selection { All, Expired, Project, ConversationDerived };

QString categoryName(Category category);
QString scopeName(Scope scope);
QString sourceName(Source source);
QString validate(const Record &record, bool allowSensitive);
bool containsSecret(const QString &text);
bool looksSensitive(const QString &text);

class MemoryStore {
public:
    explicit MemoryStore(const QString &directory);
    ~MemoryStore();
    MemoryStore(const MemoryStore &) = delete;
    MemoryStore &operator=(const MemoryStore &) = delete;

    bool ready() const { return m_error.isEmpty(); }
    QString error() const { return m_error; }
    QList<Record> records(const Context *context = nullptr, bool includeExpired = false);
    QString save(Record &record, bool approved, bool allowSensitive, int limit = 1000);
    QString remove(const QString &id, int revision);
    QString clear(Selection selection, const QString &scope = {});
    QString index(const QString &id, int revision, const QString &model, const QVector<float> &embedding);
private:
    bool migrate();
    QString m_name, m_error;
    QSqlDatabase m_database;
};
}
