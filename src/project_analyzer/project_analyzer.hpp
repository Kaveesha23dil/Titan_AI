#pragma once

#include "project_scanner.hpp"
#include "llm/ollama_client.hpp"
#include "rag/embedding_client.hpp"

#include <QDateTime>
#include <QJsonObject>
#include <QSettings>
#include <QThreadPool>

#include <atomic>
#include <array>
#include <memory>

namespace ProjectAnalysis {

struct Project {
    QString id, name, root;
    Settings settings;
    QDateTime scanned;
};

struct Answer {
    QString text;
    QList<Chunk> sources;
    QString plainText() const;
};

class ProjectAnalyzer : public QObject {
    Q_OBJECT
public:
    explicit ProjectAnalyzer(QObject *parent = nullptr, QNetworkAccessManager *transport = nullptr);
    ~ProjectAnalyzer() override;
    const QList<Project> &projects() const { return m_projects; }
    QString activeId() const { return m_active; }
    const Project *activeProject() const;
    std::shared_ptr<const Inventory> inventory() const { return m_inventory; }
    bool busy() const { return m_job != Job::Idle; }
    bool answering() const { return m_answering; }

    QString registerProject(const QString &path);
    bool selectProject(const QString &id);
    void removeProject();
    void setSettings(Settings settings);
    void scan(bool embed, bool rebuild = false);
    void cancel();
    void clearIndex();
    void ask(const QString &question, const QString &selected, int line, const QString &model, bool aiReady, bool central);
    static bool isProjectQuestion(const QString &question);
    static QString buildPrompt(const QString &question, const QList<Chunk> &sources);
    static QString validateResponse(const QString &response, int sources);
    static QJsonObject report(const Inventory &inventory);
    static QString markdown(const Inventory &inventory);

signals:
    void changed();
    void analysisCompleted(const QString &projectId, bool success);
    void progress(const QString &status);
    void answerReady(const ProjectAnalysis::Answer &answer, bool central);

private:
    enum class Job { Idle, Scanning, Indexing };
    void saveProjects();
    void beginIndex();
    void nextEmbedding(int slot);
    void finishIndexing(const QString &status);
    void saveVectors();
    void retrieve(const QVector<float> &query);
    void finishAnswer(const QString &text);
    QString indexPath(const QString &id) const;

    QSettings m_settings{QStringLiteral("TitanAI"), QStringLiteral("TitanAI")};
    QList<Project> m_projects;
    QString m_active, m_storage;
    std::shared_ptr<Inventory> m_inventory;
    QThreadPool m_pool;
    std::shared_ptr<std::atomic_bool> m_cancel;
    quint64 m_scanGeneration{}, m_answerGeneration{};
    Job m_job{Job::Idle};
    std::array<EmbeddingClient, 4> m_embedders;
    std::array<int, 4> m_inFlight;
    EmbeddingClient m_queryEmbedder;
    OllamaClient m_client;
    QPointer<QNetworkAccessManager> m_transport;
    QHash<QByteArray, QVector<float>> m_vectors;
    QList<int> m_pending;
    int m_cursor{}, m_completed{};
    bool m_answering{}, m_central{}, m_aiReady{};
    QString m_question, m_selected, m_model;
    int m_line{};
    Answer m_answer;
};

}
