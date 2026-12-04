#pragma once

#include "memory_store.hpp"
#include "llm/ollama_client.hpp"
#include "rag/embedding_client.hpp"

#include <QElapsedTimer>
#include <QSettings>
#include <QThreadPool>
#include <QTimer>

#include <functional>
#include <optional>

namespace PersonalMemory {

class MemoryRetriever {
public:
    static QList<Record> rank(const QList<Record> &records, const QString &query, const QVector<float> &embedding,
                              const QString &model, const Context &context, int limit, int semanticWeight = 65);
};

class MemoryContextBuilder {
public:
    static QString prompt(const QString &request, const QList<Record> &records);
};

class MemoryCandidateExtractor {
public:
    static std::optional<Record> parse(const QString &response, const Context &context);
};

struct Preferences {
    bool enabled{}, retrieval{true}, semantic{true}, suggestions{}, sensitive{};
    Scope defaultScope{Scope::Global};
    int expiresDays{}, limit{1000}, resultLimit{4}, semanticWeight{65};
};

class MemoryManager : public QObject {
    Q_OBJECT
public:
    using Records = std::function<void(QList<Record>, const QString &)>;
    using Completion = std::function<void(const QString &)>;
    explicit MemoryManager(QObject *parent = nullptr, QString directory = {}, QNetworkAccessManager *transport = nullptr);
    ~MemoryManager() override;
    Preferences preferences() const { return m_preferences; }
    void setPreferences(Preferences preferences);
    QString directory() const { return m_directory; }
    quint64 generation() const { return m_generation; }
    std::optional<Record> candidate() const { return m_candidate; }
    void list(Records callback, bool includeExpired = true);
    void retrieve(const QString &query, Context context, Records callback);
    void save(Record record, bool approved, Completion callback);
    void remove(const Record &record, Completion callback);
    void clear(Selection selection, const QString &scope, Completion callback);
    void suggest(const QString &message, const QString &model, Context context);
    void dismiss(bool blockCategory);
    void indexExisting();
signals:
    void changed();
    void candidateChanged();
private:
    struct Result { QList<Record> records; QString error; };
    using Operation = std::function<Result(MemoryStore &)>;
    using Done = std::function<void(Result)>;
    void work(Operation operation, Done done);
    void enqueueIndex(const Record &record);
    void nextIndex();
    void finishQuery(QVector<float> vector);
    void invalidate(bool stopSuggestions);

    QString m_directory;
    Preferences m_preferences;
    QSettings m_settings{QStringLiteral("TitanAI"), QStringLiteral("TitanAI")};
    QThreadPool m_pool;
    int m_pending{};
    quint64 m_generation{};
    QPointer<QNetworkAccessManager> m_transport;
    EmbeddingClient m_indexClient, m_queryClient;
    OllamaClient m_extractor;
    QTimer m_queryTimeout;
    std::function<void(QVector<float>)> m_queryDone;
    QList<Record> m_indexQueue;
    std::optional<Record> m_indexing, m_candidate;
    QElapsedTimer m_suggestionGate;
    bool m_extracting{};
};
}
