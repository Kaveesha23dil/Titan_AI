#include "git_repository.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUrl>

#include <algorithm>

#if defined(Q_OS_LINUX)
#include <signal.h>
#endif

namespace GitAssistant {
namespace {

constexpr int maxOutput = 2 * 1024 * 1024;

Result failure(const QString &message)
{
    return {{}, message};
}

bool metadataSafe(const QString &root)
{
    const QString metadata = root + "/.git";
    const QFileInfo dir(metadata);
    if (!dir.isDir() || dir.isSymLink()) return false;
    for (const QString path : {"HEAD", "config", "index", "objects", "refs", "packed-refs", "logs", "commondir",
                               "objects/info", "objects/pack", "info", "objects/info/alternates", "objects/info/http-alternates"}) {
        if (QFileInfo(metadata + '/' + path).isSymLink()) return false;
    }
    const auto safeEntries = [](const QString &path, QDirIterator::IteratorFlags flags) {
        QDirIterator entries(path, QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot, flags);
        int count = 0;
        while (entries.hasNext()) {
            entries.next();
            if (entries.fileInfo().isSymLink() || ++count > 100000) return false;
        }
        return true;
    };
    for (const auto &path : {"/refs", "/logs"}) {
        if (!safeEntries(metadata + path, QDirIterator::Subdirectories)) return false;
    }
    for (const auto &path : {"/objects", "/objects/pack", "/objects/info", "/info"}) {
        if (!safeEntries(metadata + path, QDirIterator::NoIteratorFlags)) return false;
    }
    return QFileInfo(metadata + "/HEAD").isFile() && QFileInfo(metadata + "/config").isFile()
        && QFileInfo(metadata + "/objects").isDir() && !QFileInfo::exists(metadata + "/commondir") && !QFileInfo::exists(metadata + "/objects/info/alternates")
        && !QFileInfo::exists(metadata + "/objects/info/http-alternates");
}

QStringList prefixFields(const QByteArray &record, int count)
{
    QStringList result;
    qsizetype start = 0;
    for (int i = 0; i < count; ++i) {
        const auto end = record.indexOf(' ', start);
        if (end < 0) return {};
        result.append(QString::fromLatin1(record.mid(start, end - start)));
        start = end + 1;
    }
    const auto tail = record.mid(start);
    const auto path = QFile::decodeName(tail);
    if (QFile::encodeName(path) != tail) return {};
    result.append(path);
    return result;
}

bool safeRegularPath(const QString &root, const QString &path, bool absentAllowed)
{
    if (!Repository::safePath(path)) return false;
    auto cursor = root;
    const auto parts = path.split('/');
    for (int i = 0; i < parts.size(); ++i) {
        cursor += '/' + parts[i];
        const QFileInfo info(cursor);
        if (info.isSymLink()) return false;
        if (!info.exists()) return absentAllowed;
        if (i + 1 < parts.size() ? !info.isDir() : !info.isFile()) return false;
    }
    return true;
}

QByteArray resolutionPreview(const QString &path, const QByteArray &before, const QByteArray &after)
{
    const auto lines = [](const QByteArray &data) {
        if (data.isEmpty()) return QList<QByteArray>{};
        auto result = data.split('\n');
        if (data.endsWith('\n')) result.removeLast();
        return result;
    };
    const auto oldLines = lines(before);
    const auto newLines = lines(after);
    const auto name = path.toUtf8();
    QByteArray out = "--- a/" + name + "\n+++ b/" + name + "\n@@ -"
        + (oldLines.isEmpty() ? QByteArray("0") : QByteArray("1")) + "," + QByteArray::number(oldLines.size())
        + " +" + (newLines.isEmpty() ? QByteArray("0") : QByteArray("1")) + "," + QByteArray::number(newLines.size()) + " @@\n";
    const auto append = [&](const QList<QByteArray> &parts, char sign, bool newline) {
        for (const auto &part : parts) out += sign + part + '\n';
        if (!parts.isEmpty() && !newline) out += "\\ No newline at end of file\n";
    };
    append(oldLines, '-', before.endsWith('\n'));
    append(newLines, '+', after.endsWith('\n'));
    return out;
}

}

Repository::Repository(QString root, Cancel cancelled, QString git, int timeoutMs)
    : m_root(std::move(root)), m_git(std::move(git)), m_cancelled(std::move(cancelled)), m_timeout(timeoutMs)
{
}

QString Repository::discover(const QString &directory)
{
    const QFileInfo input(directory);
    if (!input.isAbsolute() || !input.isDir() || input.isSymLink()) return {};
    QDir current(input.canonicalFilePath());
    while (!current.isRoot()) {
        const QFileInfo marker(current.filePath(".git"));
        if (marker.exists() || marker.isSymLink())
            return metadataSafe(current.absolutePath()) ? current.absolutePath() : QString{};
        if (!current.cdUp()) break;
    }
    return {};
}

bool Repository::safePath(const QString &path)
{
    if (path.isEmpty() || path.size() > 4096 || path.contains(QChar(0)) || QDir::isAbsolutePath(path)) return false;
    for (const auto &part : path.split('/'))
        if (part.isEmpty() || part == "." || part == ".." || part.compare(".git", Qt::CaseInsensitive) == 0) return false;
    return QFile::decodeName(QFile::encodeName(path)) == path;
}

bool Repository::validObject(const QString &hash)
{
    static const QRegularExpression re(R"(\A(?:[0-9a-f]{40}|[0-9a-f]{64})\z)");
    return re.match(hash).hasMatch();
}

bool Repository::validBranch(const QString &name)
{
    static const QRegularExpression re(R"(\A[A-Za-z0-9_][A-Za-z0-9_./-]{0,199}\z)");
    if (!re.match(name).hasMatch() || name == "HEAD" || name.contains("..") || name.endsWith('.')) return false;
    for (const auto &part : name.split('/'))
        if (part.isEmpty() || part.startsWith('.') || part.endsWith(".lock")) return false;
    return true;
}

bool Repository::validMessage(const QString &text)
{
    if (text.trimmed() != text || text.isEmpty() || text.size() > 8000 || text.section('\n', 0, 0).size() > 72
        || sensitive({}, text.toUtf8())) return false;
    for (QChar c : text)
        if ((c.category() == QChar::Other_Control && c != '\n' && c != '\t') || c.category() == QChar::Other_Format)
            return false;
    return true;
}

QString Repository::redactRemote(const QString &url)
{
    // Use only the host for network remotes: path, username, query and fragment may contain credentials.
    if (url.contains("://")) {
        const QUrl parsed(url);
        return parsed.isValid() && !parsed.host().isEmpty() ? parsed.scheme() + "://" + parsed.host() : QStringLiteral("(URL hidden)");
    }
    static const QRegularExpression scp(R"(\A(?:[^@:/]+@)?([A-Za-z0-9.-]+):[^:].*\z)");
    const auto match = scp.match(url);
    return match.hasMatch() ? QStringLiteral("ssh://") + match.captured(1) : QStringLiteral("(local or custom URL hidden)");
}

bool Repository::sensitive(const QString &path, const QByteArray &content)
{
    static const QRegularExpression paths(R"((?:^|/)(?:\.env(?:\.[^/]*)?|\.netrc|\.npmrc|\.pypirc|\.aws|\.ssh|\.gnupg|\.kube|credentials(?:\.[^/]*)?|secrets(?:\.[^/]*)?|id_(?:rsa|ed25519|ecdsa|dsa)|[^/]+\.(?:pem|key|p12|pfx|kdbx))(?:$|/))",
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression secrets(
        R"REG(-----BEGIN [A-Z ]*PRIVATE KEY-----|(?:github_pat_|gh[pousr]_|sk-(?:proj-)?)[\w-]{16,}|(?:AKIA|ASIA)[A-Z0-9]{16}|(?:password|passwd|secret|api[_-]?key|access[_-]?token|client[_-]?secret)\s*["']?\s*[:=]\s*["'][^"'\r\n]{5,}["']|://[^/@\s:]+:[^/@\s]+@)REG",
        QRegularExpression::CaseInsensitiveOption);
    return path.endsWith(".titanai-conflict-backup") || paths.match(path).hasMatch() || secrets.match(QString::fromUtf8(content)).hasMatch();
}

QString Repository::evidence(const QByteArray &diff, const QString &path)
{
    if ((!path.isEmpty() && sensitive(path)) || sensitive({}, diff)
        || !diff.startsWith("diff --git ") || diff.contains("GIT binary patch")
        || diff.contains("Binary files ") || diff.contains('\0'))
        return {};
    // Without a separately validated path, Git's quoted path grammar must not hide sensitive filenames.
    {
        for (const auto &line : diff.split('\n')) {
            if (line.startsWith("diff --git ") || line.startsWith("--- ") || line.startsWith("+++ ")
                || line.startsWith("rename from ") || line.startsWith("rename to ")) {
                if (line.contains('"') || line.contains('\\') || sensitive(QString::fromUtf8(line))) return {};
            }
        }
    }
    constexpr int evidenceLimit = 11000;
    if (diff.size() <= evidenceLimit) return QString::fromUtf8(diff);
    const auto lineEnd = diff.lastIndexOf('\n', evidenceLimit - 80);
    if (lineEnd < 0) return {};
    return QString::fromUtf8(diff.left(lineEnd + 1)) + "[Diff excerpt ends here. Further changes omitted.]\n";
}

Result Repository::run(const QStringList &arguments, int limit, const QByteArray &input, bool allowHttps) const
{
    if (m_cancelled && m_cancelled()) return failure("Git operation canceled.");
    if (!QFileInfo(m_git).isExecutable()) return failure("Git is unavailable at the configured executable path.");
    QProcessEnvironment environment;
    environment.insert("PATH", "/usr/bin:/bin");
    environment.insert("LC_ALL", "C");
    environment.insert("HOME", "/nonexistent");
    environment.insert("GIT_CONFIG_NOSYSTEM", "1");
    environment.insert("GIT_CONFIG_GLOBAL", "/dev/null");
    environment.insert("GIT_ATTR_NOSYSTEM", "1");
    environment.insert("GIT_TERMINAL_PROMPT", "0");
    environment.insert("GIT_NO_REPLACE_OBJECTS", "1");
    environment.insert("GIT_OPTIONAL_LOCKS", "0");
    environment.insert("GIT_LITERAL_PATHSPECS", "1");
    environment.insert("GIT_ALLOW_PROTOCOL", allowHttps ? "https" : "");
    environment.insert("GIT_NO_LAZY_FETCH", "1");
    QProcess process;
    process.setProcessEnvironment(environment);
    process.setWorkingDirectory(m_root);
    process.setProgram(m_git);
    QStringList args{"--git-dir=" + m_root + "/.git", "--work-tree=" + m_root, "--no-pager", "-c", "core.hooksPath=/dev/null", "-c", "core.fsmonitor=false",
        "-c", "core.attributesFile=/dev/null", "-c", "core.excludesFile=/dev/null", "-c", "core.pager=cat",
        "-c", "commit.gpgSign=false", "-c", "core.quotePath=true", "-c", "gc.auto=0", "-c", "maintenance.auto=false",
        "-c", "submodule.recurse=false", "-c", "diff.ignoreSubmodules=all", "-c", "core.editor=false",
        "-c", "credential.helper=", "-c", "http.followRedirects=false", "-c", "http.sslVerify=true"};
    args.append(arguments);
    process.setArguments(args);
#if defined(Q_OS_LINUX) && QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    process.setUnixProcessParameters(QProcess::UnixProcessFlag::CreateNewSession);
#endif
    QElapsedTimer timer;
    timer.start();
    process.start();
    if (!process.waitForStarted(std::min(m_timeout, 2000))) return failure("Could not start Git.");
    if (!input.isEmpty()) process.write(input);
    process.closeWriteChannel();
    Result result;
    auto drain = [&] {
        const auto out = process.readAllStandardOutput();
        process.readAllStandardError();
        result.truncated |= out.size() > limit - result.output.size();
        result.output += out.left(std::max<qsizetype>(0, limit - result.output.size()));
    };
    while (process.state() != QProcess::NotRunning) {
        process.waitForFinished(25);
        drain();
        if ((m_cancelled && m_cancelled()) || timer.elapsed() >= m_timeout || result.truncated) {
#if defined(Q_OS_LINUX) && QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
            if (const auto pid = process.processId(); pid > 0) ::kill(-static_cast<pid_t>(pid), SIGKILL);
#endif
            process.kill();
            process.waitForFinished(1000);
            if (result.truncated) { result.code = 0; return result; }
            return failure(timer.elapsed() >= m_timeout ? "Git operation timed out." : "Git operation canceled.");
        }
    }
    drain();
    result.code = process.exitStatus() == QProcess::NormalExit ? process.exitCode() : -1;
    if (result.code != 0) {
        // Git stderr can interpolate URLs, identities and arbitrary configuration values.
        result.error = QStringLiteral("Git exited with status %1.").arg(result.code);
    }
    return result;
}

Result Repository::configuration() const
{
    if (m_root.isEmpty() || QFileInfo(m_root).canonicalFilePath() != m_root || !metadataSafe(m_root))
        return failure("Select a supported local Git checkout.");
    auto config = run({"config", "--file", m_root + "/.git/config", "--no-includes", "--null", "--list"}, 131072);
    if (!config.ok() || config.truncated) return failure(config.error.isEmpty() ? "Repository configuration exceeds the inspection limit." : config.error);
    static const QSet<QByteArray> safe{"core.repositoryformatversion", "core.filemode", "core.bare", "core.logallrefupdates",
        "core.ignorecase", "core.precomposeunicode", "core.autocrlf", "core.eol", "core.safecrlf", "core.hookspath",
        "core.fsmonitor", "core.symlinks", "core.abbrev", "user.name", "user.email",
        "user.signingkey", "commit.gpgsign", "pull.rebase", "init.defaultbranch", "extensions.objectformat",
        "extensions.refstorage", "gc.auto", "maintenance.auto", "remote.pushdefault"};
    for (const auto &record : config.output.split('\0')) {
        if (record.isEmpty()) continue;
        const auto key = record.left(record.indexOf('\n')).toLower();
        if (key == "core.bare" && record.mid(record.indexOf('\n') + 1).trimmed() != "false")
            return failure("Bare repositories are unsupported.");
        if (safe.contains(key) || key.startsWith("branch.") || key.startsWith("remote.")
            || key.startsWith("alias.")) continue;
        return failure("Repository Git configuration contains an unsupported setting. Restricted operations were stopped.");
    }
    return config;
}

Result Repository::checked(const QStringList &arguments, int limit) const
{
    const auto config = configuration();
    return config.ok() ? run(arguments, limit) : config;
}

Result Repository::status() const
{
    return checked({"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all", "--ignore-submodules=all"});
}

Status Repository::parseStatus(const QByteArray &data)
{
    Status status;
    const auto rows = data.split('\0');
    for (int i = 0; i < rows.size(); ++i) {
        const auto &row = rows[i];
        if (row.startsWith("# branch.oid ")) status.head = QString::fromLatin1(row.mid(13));
        else if (row.startsWith("# branch.head ")) status.branch = QString::fromUtf8(row.mid(14));
        else if (row.startsWith("# branch.upstream ")) status.upstream = QString::fromUtf8(row.mid(18));
        else if (row.startsWith("# branch.ab ")) {
            const auto parts = row.mid(12).split(' ');
            status.ahead = parts.value(0).toInt();
            status.behind = -parts.value(1).toInt();
        } else if (row.startsWith("? ")) {
            const auto fields = prefixFields(row, 1);
            if (!fields.isEmpty()) status.changes.append({fields.last(), {}, '.', '.', false, true});
        } else if (row.startsWith("1 ") || row.startsWith("2 ") || row.startsWith("u ")) {
            const bool rename = row.startsWith("2 ");
            const bool conflict = row.startsWith("u ");
            const auto previous = rename && i + 1 < rows.size() ? QFile::decodeName(rows[++i]) : QString{};
            const auto fields = prefixFields(row, conflict ? 10 : rename ? 9 : 8);
            if (!fields.isEmpty() && fields[1].size() == 2)
                status.changes.append({fields.last(), previous, fields[1][0], fields[1][1], conflict, false});
        }
    }
    status.detached = status.branch == "(detached)";
    return status;
}

QString Repository::operationState() const
{
    const auto metadata = m_root + "/.git/";
    if (QFileInfo::exists(metadata + "rebase-merge") || QFileInfo::exists(metadata + "rebase-apply")) return "Rebase";
    if (QFileInfo::exists(metadata + "MERGE_HEAD")) return "Merge";
    if (QFileInfo::exists(metadata + "CHERRY_PICK_HEAD") || QFileInfo::exists(metadata + "REVERT_HEAD")
        || QFileInfo::exists(metadata + "sequencer")) return "Sequencer";
    return {};
}

QStringList Repository::diffArguments() const
{
    return {"diff", "--no-ext-diff", "--no-textconv", "--no-color", "--ignore-submodules=all", "--no-relative", "--find-renames"};
}

Result Repository::diff(bool staged, const QString &path, const QString &left, const QString &right) const
{
    if ((!path.isEmpty() && (!safePath(path) || sensitive(path)))
        || ((!left.isEmpty() || !right.isEmpty()) && (!validObject(left) || !validObject(right))))
        return failure("Invalid or excluded diff selection.");
    auto args = diffArguments();
    if (!left.isEmpty()) args.append({left, right});
    else if (staged) args.append("--cached");
    args.append("--");
    if (!path.isEmpty()) args.append(path);
    return checked(args);
}

Result Repository::branches() const
{
    return checked({"for-each-ref", "--format=%(objectname)%09%(refname)%09%(HEAD)", "refs/heads", "refs/remotes"});
}

QString Repository::branchTip(const QString &name) const
{
    if (!validBranch(name)) return {};
    const auto refs = branches();
    if (!refs.ok() || refs.truncated) return {};
    for (const auto &record : refs.output.split('\n')) {
        const auto fields = record.split('\t');
        if (fields.value(1) == "refs/heads/" + name.toUtf8()
            || fields.value(1) == "refs/remotes/" + name.toUtf8()) {
            const auto id = QString::fromLatin1(fields.first());
            if (validObject(id)) return id;
        }
    }
    return {};
}

Result Repository::history(int offset, const QString &path, const QString &ref) const
{
    if ((!path.isEmpty() && (!safePath(path) || sensitive(path))) || (!ref.isEmpty() && !validObject(ref)))
        return failure("Invalid history selection.");
    QStringList args{"log", "--no-notes", "--no-show-signature", "-z", "-n", "30",
        QStringLiteral("--skip=%1").arg(std::clamp(offset, 0, 30000)), "--format=%H%x00%P%x00%aI%x00%an%x00%s"};
    if (!ref.isEmpty()) args.append(ref);
    args.append("--");
    if (!path.isEmpty()) args.append(path);
    return checked(args);
}

Result Repository::commitFiles(const QString &hash) const
{
    if (!validObject(hash)) return failure("Invalid commit ID.");
    return checked({"show", "--format=fuller", "--decorate=short", "--no-notes", "--no-show-signature", "--name-status", "--no-ext-diff", "--no-textconv", "--no-renames", hash, "--"});
}

Result Repository::comparisonSummary(const QString &left, const QString &right) const
{
    if (!validObject(left) || !validObject(right)) return failure("Select two comparison refs.");
    const auto config = configuration();
    if (!config.ok()) return config;
    auto stats = run(diffArguments() + QStringList{"--numstat", left, right, "--"}, 65536);
    if (!stats.ok()) return stats;
    stats.output.prepend("Added / removed lines per file (- denotes binary)\n");
    if (stats.truncated) stats.output += "\n[Statistics clipped.]\n";
    const auto ancestor = run({"merge-base", left, right}, 1024);
    const auto base = QString::fromLatin1(ancestor.output.trimmed());
    if (!ancestor.ok() || !validObject(base)) {
        stats.output += "\nOverlap unavailable: no common ancestor was found.\n";
        return stats;
    }
    const auto leftPaths = run(diffArguments() + QStringList{"--no-renames", "--name-only", "-z", base, left, "--"});
    const auto rightPaths = run(diffArguments() + QStringList{"--no-renames", "--name-only", "-z", base, right, "--"});
    if (!leftPaths.ok() || !rightPaths.ok() || leftPaths.truncated || rightPaths.truncated) {
        stats.output += "\nOverlap unavailable within the output limit.\n";
        return stats;
    }
    stats.output += "\nPaths changed on both branches since the merge base (potential overlap)\n";
    const auto paths = leftPaths.output.split('\0');
    const QSet<QByteArray> changed(paths.begin(), paths.end());
    int count = 0;
    for (const auto &path : rightPaths.output.split('\0')) {
        if (path.isEmpty() || !changed.contains(path)) continue;
        if (++count > 100) { stats.output += "[More overlapping paths omitted.]\n"; break; }
        if (!sensitive(QFile::decodeName(path), path))
            stats.output += QString::fromUtf8(path).replace('\n', "\\n").replace('\r', "\\r").toUtf8() + '\n';
        else stats.output += "[Excluded path]\n";
    }
    if (count == 0) stats.output += "(none)\n";
    return stats;
}

Result Repository::uniqueCommits(const QString &left, const QString &right) const
{
    if (!validObject(left) || !validObject(right)) return failure("Select two branches or commits.");
    return checked({"log", "--left-right", "--no-notes", "--no-show-signature", "-n", "60", "--format=%m %h %s",
                    left + "..." + right, "--"});
}

Result Repository::conflict(const QString &path) const
{
    if (!safePath(path) || sensitive(path)) return failure("Invalid or excluded conflict path.");
    const auto config = configuration();
    if (!config.ok()) return config;
    const auto entries = run({"ls-files", "--unmerged", "-z", "--", path});
    if (!entries.ok() || entries.output.isEmpty()) return failure("The selected file has no unresolved index entries.");
    Result result;
    result.code = 0;
    for (int stage = 1; stage <= 3; ++stage) {
        result.output += QByteArray("\n--- ") + (stage == 1 ? "Base" : stage == 2 ? "Current (stage 2)" : "Incoming (stage 3)") + " ---\n";
        const auto data = run({"show", QStringLiteral(":%1:%2").arg(stage).arg(path)}, 64 * 1024);
        if (!data.ok()) result.output += "(absent)\n";
        else if (data.truncated || data.output.contains('\0') || sensitive(path, data.output)) result.output += "(content excluded)\n";
        else result.output += data.output + '\n';
    }
    result.output += "\n--- Working tree ---\n";
    if (!safeRegularPath(m_root, path, false)) {
        result.output += "(absent or excluded)\n";
        return result;
    }
    QFile file(m_root + '/' + path);
    if (!file.open(QIODevice::ReadOnly)) return failure("Cannot read the working-tree conflict.");
    const auto bytes = file.read(65537);
    if (bytes.size() > 65536 || bytes.contains('\0') || sensitive(path, bytes))
        result.output += "(content excluded)\n";
    else
        result.output += bytes;
    return result;
}

Result Repository::remotes() const
{
    auto config = configuration();
    if (!config.ok()) return config;
    QByteArray safe;
    for (const auto &record : config.output.split('\0')) {
        const auto key = record.left(record.indexOf('\n'));
        if (!key.startsWith("remote.") || !(key.endsWith(".url") || key.endsWith(".pushurl"))) continue;
        const auto name = QString::fromUtf8(key.mid(7, key.lastIndexOf('.') - 7));
        if (!validBranch(name)) continue;
        safe += name.toUtf8() + (key.endsWith(".pushurl") ? " (push) " : " ") + redactRemote(QString::fromUtf8(record.mid(record.indexOf('\n') + 1))).toUtf8() + '\n';
    }
    config.output = safe;
    return config;
}

QString Repository::remoteUrl(const Result &config, const QString &remote, bool push) const
{
    if (!config.ok() || !validBranch(remote)) return {};
    QString url, pushUrl;
    for (const auto &record : config.output.split('\0')) {
        const auto separator = record.indexOf('\n');
        if (separator < 0) continue;
        const auto key = record.left(separator);
        if (!key.startsWith("remote.")) continue;
        // Only ordinary remote definitions are supported for network operations.
        const auto optionStart = key.lastIndexOf('.');
        const auto option = key.mid(optionStart + 1);
        if (!validBranch(QString::fromUtf8(key.mid(7, optionStart - 7)))
            || (option != "url" && option != "pushurl" && option != "fetch")) return {};
        const auto prefix = "remote." + remote.toUtf8() + '.';
        if (!key.startsWith(prefix)) continue;
        if (key == prefix + "url") {
            if (!url.isEmpty()) return {};
            url = QString::fromUtf8(record.mid(separator + 1));
        } else if (push && key == prefix + "pushurl") {
            if (!pushUrl.isEmpty()) return {};
            pushUrl = QString::fromUtf8(record.mid(separator + 1));
        }
    }
    if (push && !pushUrl.isEmpty()) url = pushUrl;
    const QUrl parsed(url, QUrl::StrictMode);
    static const QRegularExpression safeUrl(R"(\Ahttps://[A-Za-z0-9.-]+(?::[0-9]+)?/[A-Za-z0-9._/-]+\z)");
    if (!safeUrl.match(url).hasMatch() || !parsed.isValid() || parsed.host().isEmpty()
        || parsed.authority().contains('@') || sensitive({}, url.toUtf8())) return {};
    return url;
}

QByteArray Repository::fingerprint(const Operation &op, QString &error, QByteArray *preview) const
{
    error.clear();
    const auto fail = [&error](const QString &message) { error = message; return QByteArray{}; };
    const auto config = configuration();
    if (!config.ok()) return fail(config.error);
    const auto state = run({"status", "--porcelain=v2", "-z", "--branch", "--untracked-files=all", "--ignore-submodules=all"});
    if (!state.ok() || state.truncated) return fail("Repository status is unavailable or exceeds the safety limit.");
    const auto parsed = parseStatus(state.output);
    const auto operation = operationState();
    const auto staged = run(diffArguments() + QStringList{"--cached", "--binary", "--"});
    const auto unstaged = run(diffArguments() + QStringList{"--binary", "--"});
    const auto refs = run({"for-each-ref", "--format=%(refname) %(objectname)", "refs/heads", "refs/remotes"});
    const auto index = run({"ls-files", "--stage", "-z"});
    const auto indexFlags = run({"ls-files", "-v", "-z"});
    if (!staged.ok() || staged.truncated || !unstaged.ok() || unstaged.truncated
        || !refs.ok() || refs.truncated || !index.ok() || index.truncated || !indexFlags.ok() || indexFlags.truncated)
        return fail("Repository evidence exceeds the safety limit or could not be read.");
    for (const auto &entry : index.output.split('\0'))
        if (entry.startsWith("160000 ")) return fail("Writes in checkouts with submodules are unsupported.");
    for (const auto &entry : indexFlags.output.split('\0')) {
        if (!entry.isEmpty() && (entry[0] == 'S' || (entry[0] >= 'a' && entry[0] <= 'z')))
            return fail("Writes require an index without skip-worktree or assume-unchanged entries.");
    }
    QCryptographicHash digest(QCryptographicHash::Sha256);
    auto feed = [&](const QByteArray &bytes) {
        digest.addData(QByteArray::number(bytes.size()) + ':');
        digest.addData(bytes);
    };
    for (const auto &data : {config.output, state.output, staged.output, unstaged.output, refs.output, index.output, indexFlags.output, operation.toUtf8()})
        feed(data);
    feed(QByteArray::number(static_cast<int>(op.action)));
    for (const auto &arg : op.arguments) feed(arg.toUtf8());

    if (op.action != Action::Resolve && !operation.isEmpty()) return fail("Finish the ongoing Git operation before running this write.");
    if (op.action == Action::Fetch || op.action == Action::Pull || op.action == Action::Push) {
        if (op.arguments.size() != 2 || !validBranch(op.arguments[1]))
            return fail("Select a named HTTPS remote and enter the remote branch.");
        const auto url = remoteUrl(config, op.arguments.first(), op.action == Action::Push);
        if (url.isEmpty()) return fail("Remote operations require a single anonymous HTTPS endpoint and standard remote configuration.");
        if (op.action != Action::Fetch && (parsed.detached || !validObject(parsed.head)))
            return fail("Pull and push require an attached branch containing a commit.");
        if (op.action == Action::Pull && !parsed.changes.isEmpty())
            return fail("Fast-forward pull requires a clean working tree and index.");
        if (preview) {
            const auto &remote = op.arguments[0];
            const auto &branch = op.arguments[1];
            QString description;
            if (op.action == Action::Fetch)
                description = QStringLiteral("Fetch %1 from %2 (%3). Update refs/remotes/%2/%1 if it fast-forwards.")
                    .arg(branch, remote, redactRemote(url));
            else if (op.action == Action::Pull)
                description = QStringLiteral("Pull %1 from %2 (%3) into %4 at %5. The current branch and working tree can advance only by fast-forward.")
                    .arg(branch, remote, redactRemote(url), parsed.branch, parsed.head);
            else
                description = QStringLiteral("Push %1 at %2 to refs/heads/%3 on %4 (%5). The remote must allow this update without force.")
                    .arg(parsed.branch, parsed.head, branch, remote, redactRemote(url));
            if (parsed.upstream == remote + '/' + branch)
                description += QStringLiteral("\nLocal tracking information shows %1 ahead and %2 behind.").arg(parsed.ahead).arg(parsed.behind);
            *preview = description.toUtf8();
        }
    } else if (op.action == Action::Stage) {
        if (op.arguments.isEmpty() || op.arguments.size() > 100) return fail("Select between one and 100 changed files.");
        for (const auto &path : op.arguments) {
            if (!safeRegularPath(m_root, path, true) || sensitive(path)) return fail("A selected path is unsafe or excluded.");
            const auto it = std::find_if(parsed.changes.begin(), parsed.changes.end(), [&](const Change &c) {
                return c.path == path && !c.conflict && (c.untracked || c.unstaged != '.');
            });
            if (it == parsed.changes.end()) return fail("A selected file has no eligible unstaged changes.");
            if (it->staged != '.') return fail("A selected file already contains staged changes. Review its index entry before staging it again.");
            QFile file(m_root + '/' + path);
            if (file.exists()) {
                if (file.size() > maxOutput || !file.open(QIODevice::ReadOnly)) return fail("Cannot inspect a selected file within the safety limit.");
                const auto bytes = file.read(maxOutput + 1);
                if (bytes.size() > maxOutput || bytes.contains('\0') || sensitive(path, bytes)) return fail("A selected file contains excluded content.");
                feed(bytes);
            }
            if (preview) *preview += QByteArray("Stage ") + path.toUtf8() + '\n';
        }
    } else if (op.action == Action::Commit) {
        if (op.arguments.size() != 1 || !validMessage(op.arguments.first())) return fail("Use a nonempty commit message with a subject of at most 72 characters.");
        if (parsed.detached || staged.output.isEmpty() || evidence(staged.output).isEmpty())
            return fail("Commit requires an attached branch and a readable staged text diff without excluded content.");
        for (const auto &change : parsed.changes) {
            if (change.conflict || (!change.untracked && change.staged != '.'
                && (sensitive(change.path) || sensitive(change.previous)))) return fail("The index contains unresolved or excluded files.");
        }
        if (preview) *preview = op.arguments.first().toUtf8() + "\n\n" + staged.output;
    } else if (op.action == Action::Resolve) {
        if (op.arguments.size() != 2 || operation.isEmpty() || !safeRegularPath(m_root, op.arguments[0], false)
            || sensitive(op.arguments[0], op.arguments[1].toUtf8()) || op.arguments[1].size() > 65536)
            return fail("Invalid or excluded conflict resolution.");
        const auto path = op.arguments[0];
        if (std::none_of(parsed.changes.begin(), parsed.changes.end(), [&](const Change &c) { return c.conflict && c.path == path; }))
            return fail("The selected file is no longer conflicted.");
        static const QRegularExpression markers(R"((?:^|\n)(?:<{7}|={7}|>{7}|\|{7}))");
        if (markers.match(op.arguments[1]).hasMatch()) return fail("Remove conflict markers from the proposed result.");
        QFile original(m_root + '/' + path);
        if (!original.open(QIODevice::ReadOnly)) return fail("Cannot read the original conflict file.");
        const auto content = original.read(65537);
        if (content.size() > 65536 || content.contains('\0') || sensitive(path, content)) return fail("Original content exceeds the safety limit or is excluded.");
        feed(content);
        if (preview) *preview = "Save resolution and preserve a backup for " + path.toUtf8() + "\n\n"
            + resolutionPreview(path, content, op.arguments[1].toUtf8());
    } else {
        const qsizetype count = op.action == Action::RenameBranch ? 2 : 1;
        if (op.arguments.size() != count || std::any_of(op.arguments.begin(), op.arguments.end(), [](const QString &name) { return !validBranch(name); }))
            return fail("Invalid local branch name.");
        QSet<QByteArray> localRefs;
        for (const auto &line : refs.output.split('\n')) localRefs.insert(line.split(' ').first());
        const auto exists = [&](const QString &name) { return localRefs.contains("refs/heads/" + name.toUtf8()); };
        const bool creates = op.action == Action::CreateBranch || op.action == Action::RenameBranch;
        if (creates && exists(op.arguments.last())) return fail("The proposed branch name already exists.");
        if (op.action != Action::CreateBranch && !exists(op.arguments.first())) return fail("The selected local branch no longer exists.");
        if (op.action == Action::CreateBranch && !validObject(parsed.head)) return fail("Create an initial commit before branching.");
        if (op.action == Action::DeleteBranch && parsed.branch == op.arguments.first()) return fail("Switch away before deleting the current branch.");
        if (op.action == Action::SwitchBranch && !parsed.changes.isEmpty())
            return fail("Switching branches requires a clean working tree and index.");
        if (preview) {
            *preview = op.arguments.join(" → ").toUtf8();
            if (op.action == Action::CreateBranch) *preview += "\nStarting commit: " + parsed.head.toLatin1();
            if (op.action == Action::SwitchBranch) *preview += "\nCurrent branch: " + parsed.branch.toUtf8();
        }
    }
    return digest.result();
}

Result Repository::apply(const Operation &operation, const QByteArray &expected) const
{
    QString error;
    const auto actual = fingerprint(operation, error);
    if (expected.isEmpty()) return failure("Explicit approval is required.");
    if (actual.isEmpty()) return failure(error);
    if (actual != expected) return failure("Repository state changed after preview. Prepare the operation again.");
    if (m_cancelled && m_cancelled()) return failure("Git operation canceled.");
    const auto &args = operation.arguments;
    switch (operation.action) {
    case Action::Fetch:
    case Action::Pull:
    case Action::Push: return applyRemote(operation, expected);
    case Action::Stage: return run(QStringList{"add", "--"} + args);
    case Action::Commit: {
        auto result = run({"commit", "--no-gpg-sign", "--no-edit", "--cleanup=verbatim", "-F", "-"}, maxOutput, args.first().toUtf8());
        if (result.ok()) {
            auto head = run({"rev-parse", "--verify", "HEAD"});
            if (head.ok()) result.output = head.output;
        }
        return result;
    }
    case Action::CreateBranch: return run({"branch", "--no-track", "--", args[0]});
    case Action::SwitchBranch: return run({"switch", "--no-guess", "--no-overwrite-ignore", "--no-recurse-submodules", "--", args[0]});
    case Action::RenameBranch: return run({"branch", "-m", "--", args[0], args[1]});
    case Action::DeleteBranch: return run({"branch", "-d", "--", args[0]});
    case Action::Resolve: {
        const auto path = m_root + '/' + args[0];
        if (!safeRegularPath(m_root, args[0], false)) return failure("Conflict path changed.");
        QFile original(path);
        if (!original.open(QIODevice::ReadOnly)) return failure("Cannot preserve the conflict original.");
        const auto content = original.read(65537);
        if (content.size() > 65536) return failure("Conflict original changed.");
        original.close();
        QFile backup(path + ".titanai-conflict-backup");
        if (!backup.open(QIODevice::WriteOnly | QIODevice::NewOnly) || backup.write(content) != content.size())
            return failure("Cannot create a new conflict backup. The original was preserved.");
        backup.close();
        QSaveFile output(path);
        const auto bytes = args[1].toUtf8();
        if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
            return failure("Could not save the resolution. The backup was preserved.");
        return {QByteArray("Resolution saved. The index is still unresolved; review and stage the file separately."), {}, 0};
    }
    }
    return failure("Unsupported Git operation.");
}

Result Repository::applyRemote(const Operation &operation, const QByteArray &expected) const
{
    const bool push = operation.action == Action::Push;
    const bool pull = operation.action == Action::Pull;
    const auto &args = operation.arguments;
    const auto url = remoteUrl(configuration(), args[0], push);
    if (url.isEmpty()) return failure("Remote configuration no longer permits this operation.");
    const auto source = "refs/heads/" + args[1];
    QString error;
    if (push) {
        const auto head = run({"rev-parse", "--verify", "HEAD"}, 1024);
        const auto id = QString::fromLatin1(head.output.trimmed());
        if (!head.ok() || !validObject(id) || fingerprint(operation, error) != expected)
            return failure("Repository state changed before push. Prepare a new preview.");
        return run({"push", "--porcelain", "--no-follow-tags", "--no-recurse-submodules", "--no-verify",
                    "--", url, id + ':' + source}, maxOutput, {}, true);
    }

    const auto destination = "refs/remotes/" + args[0] + '/' + args[1];
    if (!pull && QFileInfo(m_root + "/.git/" + destination).isSymLink())
        return failure("The destination tracking ref is an unsupported symbolic link.");
    if (fingerprint(operation, error) != expected) return failure("Repository state changed before contacting the remote.");
    const auto advertised = run({"ls-remote", "--refs", "--", url, source}, 8192, {}, true);
    const auto lines = advertised.output.trimmed().split('\n');
    const auto fields = lines.value(0).split('\t');
    const auto incoming = QString::fromLatin1(fields.value(0));
    if (!advertised.ok()) return advertised;
    if (advertised.truncated || lines.size() != 1 || fields.size() != 2
        || fields[1] != source.toUtf8() || !validObject(incoming))
        return failure("The selected remote branch could not be verified.");
    const auto download = run({"fetch", "--no-tags", "--no-recurse-submodules", "--no-write-fetch-head",
                "--no-auto-maintenance", "--refmap=", "--", url, incoming}, maxOutput, {}, true);
    if (!download.ok()) return download;
    if (download.truncated) return failure("The selected remote commit exceeded the output limit.");
    const auto object = run({"cat-file", "-t", incoming}, 1024);
    if (!object.ok() || object.output.trimmed() != "commit") return failure("The remote branch did not resolve to a commit.");

    if (pull) {
        const auto head = run({"rev-parse", "--verify", "HEAD"}, 1024);
        const auto previous = QString::fromLatin1(head.output.trimmed());
        if (!head.ok() || !validObject(previous)
            || !run({"merge-base", "--is-ancestor", previous, incoming}).ok())
            return failure("The current branch cannot fast-forward to the selected remote commit.");
        if (fingerprint(operation, error) != expected)
            return failure("Repository state changed during download. Prepare the pull again.");
        return run({"merge", "--ff-only", "--no-autostash", "--no-overwrite-ignore", "--no-edit", "--", incoming});
    }

    const auto current = run({"show-ref", "--verify", "--hash", "--", destination}, 1024);
    const auto previous = QString::fromLatin1(current.output.trimmed());
    if (current.ok() && (!validObject(previous)
        || !run({"merge-base", "--is-ancestor", previous, incoming}).ok()))
        return failure("The remote-tracking update would not fast-forward.");
    if (fingerprint(operation, error) != expected)
        return failure("Repository state changed during download. Tracking refs were left in place.");
    return run({"update-ref", "--no-deref", destination, incoming,
                current.ok() ? previous : QString(incoming.size(), '0')});
}

}
