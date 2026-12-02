#pragma once

#include <QHash>
#include <QList>
#include <QStringList>
#include <QVector>

#include <functional>

namespace ProjectAnalysis {

struct Settings {
    int maxFileKiB{256};
    int maxProjectMiB{24};
    int embeddingConcurrency{1};
    bool embeddings{true};
    QStringList exclusions;
    void validate();
};

struct Source {
    QString path, language, text;
    int lines{}, blank{}, comments{};
    bool config{}, test{}, doc{}, entry{};
};

struct Chunk {
    QString path, language, symbol, type, text;
    int first{}, last{};
    QByteArray hash;
};

struct Relationship {
    QString from, target, kind;
    int line{};
    bool resolved{}, inferred{};
};

struct Finding {
    QString title, severity, category, path, evidence, recommendation, benefit, effort;
    int first{}, last{};
};

struct Dependency {
    QString name, constraint, path;
    int line{};
};

struct Inventory {
    QString root, primaryLanguage;
    QStringList frameworks, modules;
    QList<Source> files;
    QList<Chunk> chunks;
    QList<Relationship> relationships;
    QList<Finding> findings;
    QList<Dependency> dependencies;
    int fileCount{}, directories{}, skipped{};
    qint64 bytes{};
    bool limited{};
};

class ProjectScanner {
public:
    static QString validateRoot(const QString &path);
    static QString language(const QString &path);
    static bool sensitivePath(const QString &name);
    static bool containsCredentials(const QString &text);
    static Inventory scan(const QString &root, Settings settings, const std::function<bool()> &cancelled,
                          const std::function<void(int)> &progress = {});
};

void analyzeInventory(Inventory &inventory, const std::function<bool()> &cancelled);
QList<Chunk> chunkSource(const Source &source, QList<Finding> *findings = nullptr);
QList<int> search(const Inventory &inventory, const QString &query, const QString &selected,
                  const QHash<QByteArray, QVector<float>> &vectors = {}, const QVector<float> &embedding = {},
                  int limit = 8);

}
