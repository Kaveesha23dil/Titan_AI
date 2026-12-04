#pragma once

#include "git_repository.hpp"
#include "llm/ollama_client.hpp"

#include <QObject>
#include <QSettings>
#include <QThreadPool>

#include <atomic>
#include <memory>

namespace GitAssistant {

enum class Analysis { Status, Changes, Review, Commit, PrepareCommit, Compare, History, Conflict, PullRequest };

struct Finding {
    QString title, severity, category, path, evidence, recommendation;
    int line{};
};

class Assistant : public QObject {
    Q_OBJECT
public:
    explicit Assistant(OllamaClient &ollama, QObject *parent = nullptr, QNetworkAccessManager *transport = nullptr);
    ~Assistant() override;
    QString root() const { return m_root; }
    QStringList repositories() const { return m_roots; }
    QStringList activity() const { return m_settings.value("gitAssistant/activity").toStringList(); }
    bool busy() const { return bool(m_cancel) || m_inference; }
    bool select(const QString &directory, bool refreshNow = true);
    void remove();
    void refresh();
    void inspectDiff(bool staged, const QString &path = {}, const QString &left = {}, const QString &right = {});
    void inspectComparison(const QString &left, const QString &right);
    void inspectHistory(int offset, const QString &path = {}, const QString &ref = {});
    void inspectCommit(const QString &id);
    void inspectConflict(const QString &path);
    void prepare(Operation operation);
    void approve();
    void reject();
    void cancel();
    void askQuestion(const QString &question, const QString &model, bool ready, bool central,
                     const QString &conflict = {}, const QString &left = {}, const QString &right = {},
                     const QString &format = {});
    void ask(Analysis analysis, const QString &model, bool ready, bool central = false, const QString &path = {},
             const QString &left = {}, const QString &right = {}, const QString &format = {},
             const QString &selection = {}, bool staged = false, const QString &question = {});
    static bool recognizes(const QString &text);
    static Analysis intent(const QString &text);
    static QString parseMessage(const QString &response, const QString &format);
    static QList<Finding> parseReview(const QString &response, const QByteArray &diff);
    static QString analysisPrompt(Analysis analysis, const QString &evidence, const QString &format, const QString &question = {});

signals:
    void repositoryChanged();
    void operationWorkspaceRequested();
    void busyChanged();
    void snapshot(const GitAssistant::Status &status, const QString &branches, const QString &remotes);
    void document(const QString &kind, const QByteArray &content);
    void approvalRequested(const QString &title, const QByteArray &preview);
    void operationCompleted(const QString &operation, bool success);
    void notice(const QString &message);
    void answer(const QString &text, bool central);
    void findings(const QList<GitAssistant::Finding> &findings);
    void commitMessage(const QString &message);
    void resolution(const QString &path, const QString &content);

private:
    using Worker = std::function<Result(const Repository &)>;
    using Complete = std::function<void(Result)>;
    bool dispatch(Worker work, Complete complete, bool discardCanceledResult = true);
    void consume(const QString &response);
    void finishAnswer(const QString &text);
    void logOperation(Action action, bool success);

    QSettings m_settings{QStringLiteral("TitanAI"), QStringLiteral("TitanAI")};
    QStringList m_roots;
    QString m_root;
    QThreadPool m_worker;
    std::shared_ptr<std::atomic_bool> m_cancel;
    OllamaClient &m_ollama;
    QPointer<QNetworkReply> m_reply;
    QPointer<QNetworkAccessManager> m_transport;
    Operation m_proposal;
    QByteArray m_fingerprint, m_reviewDiff;
    QString m_commitStatus, m_resolutionPath;
    bool m_stagedEvidence{};
    Analysis m_analysis{};
    QString m_format;
    quint64 m_inferenceGeneration{};
    bool m_inference{}, m_central{}, m_resolutionEligible{};
};

}
