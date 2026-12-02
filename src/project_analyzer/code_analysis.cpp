#include "project_scanner.hpp"
#include "rag/rag_manager.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

namespace ProjectAnalysis {
namespace {

const QRegularExpression declaration(
    R"(^\s*(?:(class|struct|interface|namespace|enum|module|impl)\s+([\w:]+)|(?:async\s+)?(def|function|func|fn)\s+([\w]+)|(?:[\w:<>,*&]+\s+)+([\w:~]+)\s*\([^;]*\)\s*(?:const\s*)?(?:\{|$)))");
const QRegularExpression imports(
    R"(^\s*(?:#\s*include\s*[<"]([^>"]+)[>"]|(?:import|export)\s+.*?\bfrom\s+['"]([^'"]+)['"]|(?:import\s*|require\s*\(\s*)['"]([^'"]+)['"]|(?:from|import|using|use)\s+([\w.:]+)))");
const QRegularExpression entryPoint(R"(\b(?:int\s+main\s*\(|func\s+main\s*\(|fn\s+main\s*\(|static\s+void\s+Main\s*\(|public\s+static\s+void\s+main\s*\(|__name__\s*==\s*['"]__main__['"]))");

void manifests(const Source &file, Inventory &out)
{
    const auto name = QFileInfo(file.path).fileName().toLower();
    auto framework = [&](const QString &value) {
        if (!out.frameworks.contains(value)) out.frameworks.append(value);
    };
    auto add = [&](const QString &dependency, const QString &constraint, int line) {
        if (!dependency.isEmpty() && out.dependencies.size() < 3000)
            out.dependencies.append({dependency, constraint, file.path, line});
    };
    const auto rows = file.text.split('\n');
    const QRegularExpression cmake(R"(find_package\s*\(\s*([\w.+-]+)(?:\s+([0-9][\w.]*))?)", QRegularExpression::CaseInsensitiveOption);
    const QRegularExpression requirement(R"(^\s*([\w.-]+)(?:\[[\w,.-]+\])?\s*([<>=!~].*)?$)");
    const QRegularExpression kv(R"(^\s*([\w.-]+)\s*=\s*(.+)$)");
    const QRegularExpression go(R"(^\s*(?:require\s+)?([\w./-]+)\s+(v[\w.+-]+))");
    const QRegularExpression artifact(R"(<artifactId>([^<]+)</artifactId>)");
    const QRegularExpression gradle(R"((?:implementation|api|runtimeOnly|testImplementation)\s*\(?\s*['"]([^:'"]+:[^:'"]+):([^'"]+))");
    if (name == "cmakelists.txt") framework("CMake");
    if (name == "package.json") {
        framework("npm / package.json");
        const auto object = QJsonDocument::fromJson(file.text.toUtf8()).object();
        for (const auto *section : {"dependencies", "devDependencies", "peerDependencies", "optionalDependencies"}) {
            const auto deps = object.value(section).toObject();
            for (auto it = deps.begin(); it != deps.end(); ++it) {
                const QString value = it.value().toString();
                const auto token = '"' + it.key() + '"';
                int line = 0;
                for (int i = 0; i < rows.size(); ++i) {
                    if (rows[i].contains(token)) { line = i + 1; break; }
                }
                add(it.key(), value, line);
                if (QStringList{"react","vue","next","express","svelte","@angular/core"}.contains(it.key()))
                    framework(it.key());
            }
        }
    }
    if (name == "cargo.toml") framework("Cargo");
    if (name == "pyproject.toml" || name == "requirements.txt" || name == "pipfile") framework("Python packaging");
    if (name == "go.mod") framework("Go modules");
    if (name == "pom.xml") framework("Maven");
    if (name.startsWith("build.gradle")) framework("Gradle");
    if (name == "dockerfile" || name == "docker-compose.yml" || name == "compose.yml") framework("Docker");
    if (name == "makefile") framework("Make");
    bool dependencies = false;
    bool pythonArray = false;
    for (int i = 0; i < rows.size(); ++i) {
        const auto line = rows[i].trimmed();
        if (name == "cmakelists.txt") {
            const auto m = cmake.match(line);
            if (m.hasMatch()) { add(m.captured(1), m.captured(2), i + 1); if (m.captured(1).startsWith("Qt")) framework(m.captured(1)); }
        } else if (name == "requirements.txt") {
            const auto m = requirement.match(line.section('#', 0, 0).trimmed());
            if (m.hasMatch()) add(m.captured(1), m.captured(2), i + 1);
        } else if (name == "cargo.toml" || name == "pyproject.toml" || name == "pipfile") {
            if (line.startsWith('[')) dependencies = line.endsWith("dependencies]") || line.endsWith("packages]");
            if (dependencies) {
                const auto m = kv.match(line);
                if (m.hasMatch()) add(m.captured(1), m.captured(2), i + 1);
            }
            if (name == "pyproject.toml") {
                if (line.startsWith("dependencies") && line.contains('[')) pythonArray = true;
                if (pythonArray) {
                    static const QRegularExpression quoted(R"REG(["']([^"']+)["'])REG");
                    auto matches = quoted.globalMatch(line);
                    while (matches.hasNext()) {
                        const auto req = requirement.match(matches.next().captured(1));
                        if (req.hasMatch()) add(req.captured(1), req.captured(2), i + 1);
                    }
                    if (line.endsWith(']')) pythonArray = false;
                }
            }
        } else if (name == "go.mod") {
            const auto m = go.match(line);
            if (m.hasMatch()) add(m.captured(1), m.captured(2), i + 1);
        } else if (name == "pom.xml") {
            if (line.contains("<dependency>")) dependencies = true;
            const auto m = artifact.match(line);
            if (dependencies && m.hasMatch()) add(m.captured(1), {}, i + 1);
            if (line.contains("</dependency>")) dependencies = false;
        } else if (name.startsWith("build.gradle")) {
            const auto m = gradle.match(line);
            if (m.hasMatch()) add(m.captured(1), m.captured(2), i + 1);
        }
    }
}

}

QList<Chunk> chunkSource(const Source &source, QList<Finding> *findings)
{
    if (source.text.trimmed().isEmpty()) return {};
    auto rows = source.text.split('\n');
    if (rows.last().isEmpty()) rows.removeLast();
    QList<Chunk> chunks;
    QString symbol, kind;
    int start = 0, symbolStart = -1;
    QStringList buffer;
    int chars = 0;
    auto flush = [&](int end) {
        if (buffer.isEmpty()) return;
        const auto text = buffer.join('\n');
        if (!text.trimmed().isEmpty()) {
            const auto hash = QCryptographicHash::hash((source.path + '\n' + symbol + '\n' + text).toUtf8(), QCryptographicHash::Sha256);
            chunks.append({source.path, source.language, symbol, kind.isEmpty() ? QStringLiteral("section") : kind,
                           text, start + 1, end, hash});
        }
        buffer.clear();
        chars = 0;
    };
    auto observe = [&](int end) {
        if (findings && symbolStart >= 0 && kind == "function" && end - symbolStart > 120) {
            findings->append({QStringLiteral("Long declaration region"), "Medium", "Maintainability",
                source.path, QStringLiteral("%1 spans approximately %2 lines between recognized declarations.").arg(symbol).arg(end - symbolStart),
                "Review control flow and extract units with distinct responsibilities.", "Smaller units are easier to review and test.",
                "Medium", symbolStart + 1, end});
        }
    };
    for (int i = 0; i < rows.size(); ++i) {
        const auto row = rows[i];
        const auto match = declaration.match(row.left(512));
        if (match.hasMatch() && !QStringList{"return","else","if","for","while","switch"}.contains(row.trimmed().section(' ', 0, 0))) {
            flush(i);
            observe(i);
            start = symbolStart = i;
            symbol = match.captured(2) + match.captured(4) + match.captured(5);
            kind = match.captured(1).isEmpty() ? QStringLiteral("function") : match.captured(1);
        }
        if (chars + row.size() > 1350 && !buffer.isEmpty()) { flush(i); start = i; }
        buffer.append(row.left(1350));
        chars += std::min<qsizetype>(1350, row.size()) + 1;
    }
    flush(rows.size());
    observe(rows.size());
    return chunks;
}

void analyzeInventory(Inventory &out, const std::function<bool()> &cancelled)
{
    std::sort(out.files.begin(), out.files.end(), [](const Source &a, const Source &b) { return a.path < b.path; });
    QSet<QString> paths, modules;
    QHash<QString, QString> byName;
    QHash<QString, int> languages;
    QHash<QString, Dependency> declarations;
    QHash<QByteArray, Chunk> seenCode;
    for (const auto &source : out.files) {
        paths.insert(source.path);
        const auto name = QFileInfo(source.path).fileName();
        byName.insert(name, byName.contains(name) ? QString{} : source.path);
    }
    for (auto &source : out.files) {
        if (cancelled()) return;
        const auto path = source.path;
        if (path.contains('/')) modules.insert(path.section('/', 0, 0));
        if (!source.config && !source.doc) ++languages[source.language];
        if (source.config) manifests(source, out);
        auto chunks = chunkSource(source, &out.findings);
        for (auto &chunk : chunks) {
            if (out.chunks.size() >= 18000) { out.limited = true; break; }
            if (!source.config && !source.test && chunk.type == "function" && chunk.last - chunk.first >= 18) {
                const auto token = QCryptographicHash::hash(chunk.text.simplified().toUtf8(), QCryptographicHash::Sha256);
                const auto old = seenCode.constFind(token);
                if (old != seenCode.cend() && old->path != chunk.path && out.findings.size() < 2000)
                    out.findings.append({ "Repeated source block", "Low", "Maintainability", path,
                        QStringLiteral("This block matches %1:%2–%3 after whitespace normalization.").arg(old->path).arg(old->first).arg(old->last),
                        "Check whether the blocks should share an implementation.", "Equivalent fixes can be maintained in one place.",
                        "Medium", chunk.first, chunk.last });
                else seenCode.insert(token, chunk);
            }
            out.chunks.append(std::move(chunk));
        }
        if (out.findings.size() > 2000) out.findings.resize(2000);
        const auto rows = source.text.split('\n');
        int deepestPythonIndent = 0;
        int deepestPythonLine = 0;
        for (int i = 0; i < rows.size(); ++i) {
            const auto line = rows[i].left(700);
            source.entry |= entryPoint.match(line).hasMatch();
            if (source.language == "Python" && !line.trimmed().isEmpty() && !line.trimmed().startsWith('#')) {
                int indent = 0;
                for (QChar character : line) {
                    if (character == ' ') ++indent;
                    else if (character == '\t') indent += 4;
                    else break;
                }
                if (indent > deepestPythonIndent) {
                    deepestPythonIndent = indent;
                    deepestPythonLine = i + 1;
                }
            }
            if (out.relationships.size() < 12000) {
                const auto match = imports.match(line);
                if (match.hasMatch()) {
                    QString target;
                    for (int group = 1; group <= 4; ++group) {
                        if (!match.captured(group).isEmpty()) { target = match.captured(group); break; }
                    }
                    QString candidate = QDir::cleanPath(QFileInfo(path).path() + '/' + target);
                    if (source.language == "Python" && match.capturedStart(4) >= 0) {
                        int relativeLevel = 0;
                        while (relativeLevel < target.size() && target[relativeLevel] == '.') ++relativeLevel;
                        const auto module = target.mid(relativeLevel).replace('.', '/');
                        QString base = relativeLevel ? QFileInfo(path).path() : QStringLiteral(".");
                        for (int level = 1; level < relativeLevel; ++level) base += "/..";
                        candidate = QDir::cleanPath(base + '/' + module);
                    }
                    QString resolved;
                    for (const auto &suffix : {"", ".py", "/__init__.py", ".ts", ".js", ".tsx", "/index.ts", "/index.js"}) {
                        if (paths.contains(candidate + suffix)) { resolved = candidate + suffix; break; }
                    }
                    if (resolved.isEmpty() && paths.contains(target)) resolved = target;
                    bool inferred = false;
                    if (resolved.isEmpty() && match.capturedStart(1) >= 0) {
                        const auto byBasename = byName.value(QFileInfo(target).fileName());
                        if (byBasename.endsWith('/' + target) || byBasename == target) {
                            resolved = byBasename;
                            inferred = !resolved.isEmpty();
                        }
                    }
                    out.relationships.append({path, resolved.isEmpty() ? target : resolved,
                                              match.capturedStart(1) >= 0 ? "Include" : "Import", i + 1, !resolved.isEmpty(), inferred});
                }
            }
            if (out.findings.size() < 2000 && !source.doc && !source.config && !line.trimmed().startsWith("//")) {
                static const QRegularExpression bareExcept(R"(^\s*except\s*:\s*(?:#.*)?$)");
                static const QRegularExpression emptyCatch(R"(\bcatch\s*\([^)]*\)\s*\{\s*\})");
                if ((source.language == "Python" && bareExcept.match(line).hasMatch()) || emptyCatch.match(line).hasMatch())
                    out.findings.append({"Broad or empty exception handler", "Medium", "Potential bug", path, line.trimmed(),
                        "Review which failures should be handled here and preserve useful error context.",
                        "Failures become easier to diagnose.", "Small", i + 1, i + 1});
            }
        }
        if (deepestPythonIndent >= 24 && out.findings.size() < 2000) {
            out.findings.append({"Deep indentation", "Low", "Maintainability", path,
                QStringLiteral("The line has %1 leading columns using a four-column tab estimate.").arg(deepestPythonIndent),
                "Check whether the indentation reflects nested branches or a multiline expression. Simplify deeply nested control flow where practical.",
                "Control flow can become easier to follow.", "Small", deepestPythonLine, deepestPythonLine});
        }
    }
    auto keys = languages.keys();
    std::sort(keys.begin(), keys.end(), [&](const QString &a, const QString &b) {
        return languages[a] == languages[b] ? a < b : languages[a] > languages[b];
    });
    out.primaryLanguage = keys.value(0);
    out.modules = modules.values();
    out.modules.sort();
    out.frameworks.sort();
    for (const auto &dep : out.dependencies) {
        const auto key = dep.path + '\n' + dep.name;
        if (declarations.contains(key) && out.findings.size() < 2000) {
            const auto first = declarations.value(key);
            out.findings.append({"Repeated dependency declaration", "Low", "Dependency", dep.path,
                QStringLiteral("%1 appears more than once in this manifest (%2 and %3).").arg(dep.name, first.constraint, dep.constraint),
                "Check whether the declarations intentionally target different environments.",
                "Explicit constraints reduce ambiguity during dependency resolution.", "Small", std::max(1, dep.line), std::max(1, dep.line)});
        }
        declarations.insert(key, dep);
    }
}

QList<int> search(const Inventory &inventory, const QString &query, const QString &selected,
                  const QHash<QByteArray, QVector<float>> &vectors, const QVector<float> &embedding, int limit)
{
    static const QRegularExpression breaks(R"([^\p{L}\p{N}_:/.-]+)");
    static const QSet<QString> stop{"the","and","this","that","which","where","what","about","with","from",
        "explain","analyze","review","project","codebase","my","for","how","are","does"};
    auto tokens = query.toLower().split(breaks, Qt::SkipEmptyParts);
    for (auto &token : tokens) if (token.endsWith('.')) token.chop(1);
    tokens.removeIf([](const QString &token) { return token.size() < 2 || stop.contains(token); });
    tokens.removeDuplicates();
    tokens = tokens.mid(0, 28);
    const auto phrase = query.toLower().trimmed();
    const bool overview = tokens.isEmpty() || phrase.contains("architecture") || phrase.contains("overview")
        || phrase.contains("analyze my project") || phrase.contains("how this project starts")
        || phrase.contains("project summary") || phrase.contains("summarize this project")
        || phrase.contains("entry point");
    QSet<QString> entry, docs, related;
    for (const auto &file : inventory.files) {
        if (file.entry) entry.insert(file.path);
        if (file.config || file.doc) docs.insert(file.path);
    }
    QSet<QString> anchors;
    if (!selected.isEmpty()) anchors.insert(selected);
    for (const auto &chunk : inventory.chunks) {
        const auto symbol = chunk.symbol.toLower();
        const auto path = chunk.path.toLower();
        const auto stem = QFileInfo(path).completeBaseName();
        for (const auto &token : tokens) {
            if (token == symbol || token == path || token == stem) {
                anchors.insert(chunk.path);
                break;
            }
        }
    }
    for (const auto &edge : inventory.relationships) {
        if (!edge.resolved || edge.inferred) continue;
        if (anchors.contains(edge.from)) related.insert(edge.target);
        if (anchors.contains(edge.target)) related.insert(edge.from);
    }
    QList<std::pair<double, int>> ranked;
    for (int i = 0; i < inventory.chunks.size(); ++i) {
        const auto &chunk = inventory.chunks[i];
        const QString path = chunk.path.toLower(), symbol = chunk.symbol.toLower();
        const QString text = chunk.text.toLower();
        double score = 0;
        if (chunk.path == selected) score += 12;
        else if (related.contains(chunk.path)) score += 2;
        if (overview && (docs.contains(chunk.path) || entry.contains(chunk.path))) score += chunk.first <= 40 ? 5 : 2;
        if (phrase.size() >= 3 && text.contains(phrase)) score += 7;
        for (const auto &token : tokens) {
            if (symbol == token) score += 8;
            else if (symbol.contains(token)) score += 5;
            if (path.contains(token)) score += 4;
            if (text.contains(token)) score += 1;
        }
        const auto vector = vectors.constFind(chunk.hash);
        if (!embedding.isEmpty() && vector != vectors.cend() && vector->size() == embedding.size())
            score += 6 * std::max(0.f, RagManager::cosineSimilarity(*vector, embedding) - 0.2f);
        if (score > 0) ranked.append({score, i});
    }
    std::sort(ranked.begin(), ranked.end(), [](auto a, auto b) { return a.first == b.first ? a.second < b.second : a.first > b.first; });
    QList<int> result;
    QHash<QString, int> perFile;
    for (auto [score, index] : ranked) {
        Q_UNUSED(score);
        const auto path = inventory.chunks[index].path;
        if (perFile[path] >= (path == selected ? 5 : 2)) continue;
        ++perFile[path];
        result.append(index);
        if (result.size() >= std::clamp(limit, 1, 12)) break;
    }
    return result;
}

}
