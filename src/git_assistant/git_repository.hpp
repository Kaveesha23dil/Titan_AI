#pragma once

#include <QByteArray>
#include <QStringList>

#include <functional>

namespace GitAssistant {

struct Change {
    QString path, previous;
    QChar staged, unstaged;
    bool conflict{}, untracked{};
};

struct Status {
    QString branch, head, upstream, operation;
    int ahead{}, behind{};
    QList<Change> changes;
    bool detached{};
};

enum class Action { Stage, Commit, CreateBranch, SwitchBranch, RenameBranch, DeleteBranch, Resolve, Fetch, Pull, Push };

struct Operation {
    Action action{};
    QStringList arguments;
};

struct Result {
    QByteArray output;
    QString error;
    int code{-1};
    bool truncated{};
    bool ok() const { return code == 0 && error.isEmpty(); }
};

class Repository {
public:
    using Cancel = std::function<bool()>;
    explicit Repository(QString root, Cancel cancelled = {}, QString git = QStringLiteral("/usr/bin/git"),
                        int timeoutMs = 15000);
    static QString discover(const QString &directory);
    static Status parseStatus(const QByteArray &output);
    static bool safePath(const QString &path);
    static bool validObject(const QString &hash);
    static bool validBranch(const QString &name);
    static bool validMessage(const QString &text);
    static QString redactRemote(const QString &url);
    static bool sensitive(const QString &path, const QByteArray &content = {});
    static QString evidence(const QByteArray &diff, const QString &path = {});

    Result status() const;
    Result diff(bool staged, const QString &path = {}, const QString &left = {}, const QString &right = {}) const;
    Result branches() const;
    QString branchTip(const QString &name) const;
    Result history(int offset, const QString &path = {}, const QString &ref = {}) const;
    Result commitFiles(const QString &hash) const;
    Result comparisonSummary(const QString &left, const QString &right) const;
    Result uniqueCommits(const QString &left, const QString &right) const;
    Result conflict(const QString &path) const;
    Result remotes() const;
    QByteArray fingerprint(const Operation &operation, QString &error, QByteArray *preview = nullptr) const;
    Result apply(const Operation &operation, const QByteArray &expected) const;
private:
    Result run(const QStringList &arguments, int limit = 2 * 1024 * 1024, const QByteArray &input = {}, bool allowHttps = false) const;
    Result checked(const QStringList &arguments, int limit = 2 * 1024 * 1024) const;
    Result configuration() const;
    QString operationState() const;
    QString remoteUrl(const Result &configuration, const QString &remote, bool push) const;
    Result applyRemote(const Operation &operation, const QByteArray &expected) const;
    QStringList diffArguments() const;
    QString m_root, m_git;
    Cancel m_cancelled;
    int m_timeout;
};

}
