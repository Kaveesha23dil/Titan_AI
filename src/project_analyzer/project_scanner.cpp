#include "project_scanner.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringDecoder>
#include <QSet>

#include <algorithm>
#include <dirent.h>
#include <fcntl.h>
#include <linux/openat2.h>
#include <sys/syscall.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ProjectAnalysis {
namespace {

class Directory {
public:
    explicit Directory(int fd) : m_dir(fd < 0 ? nullptr : fdopendir(fd))
    {
        if (fd >= 0 && !m_dir) close(fd);
    }
    ~Directory() { if (m_dir) closedir(m_dir); }
    Directory(const Directory &) = delete;
    Directory &operator=(const Directory &) = delete;
    explicit operator bool() const { return m_dir != nullptr; }
    int fd() const { return dirfd(m_dir); }
    dirent *next() { return readdir(m_dir); }
private:
    DIR *m_dir;
};

int openRoot(const QString &root)
{
    if (!root.startsWith('/') || root == "/" || QDir::cleanPath(root) != root) return -1;
    int fd = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    for (const auto &part : root.split('/', Qt::SkipEmptyParts)) {
        if (fd < 0) break;
        const int next = openat(fd, QFile::encodeName(part).constData(),
                                O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        close(fd);
        fd = next;
    }
    return fd;
}

int openChild(int parent, const char *name, int flags)
{
    // A same-device bind mount can otherwise cross the registered root undetected.
    open_how how{};
    how.flags = flags | O_NOFOLLOW | O_CLOEXEC;
    how.resolve = RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV;
    return static_cast<int>(syscall(SYS_openat2, parent, name, &how, sizeof(how)));
}

QByteArray readFile(int parent, const QByteArray &name, qint64 maximum, const struct stat &expected)
{
    const int fd = openChild(parent, name.constData(), O_RDONLY | O_NONBLOCK);
    if (fd < 0) return {};
    struct stat actual{};
    if (fstat(fd, &actual) || !S_ISREG(actual.st_mode) || actual.st_dev != expected.st_dev
        || actual.st_ino != expected.st_ino || actual.st_size > maximum || actual.st_nlink != 1) {
        close(fd);
        return {};
    }
    QFile file;
    if (!file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle)) {
        close(fd);
        return {};
    }
    auto bytes = file.read(maximum + 1);
    struct stat after{};
    if (fstat(fd, &after) || actual.st_size != after.st_size
        || actual.st_mtim.tv_sec != after.st_mtim.tv_sec || actual.st_mtim.tv_nsec != after.st_mtim.tv_nsec
        || bytes.size() > maximum || bytes.size() != actual.st_size) return {};
    return bytes.isEmpty() ? QByteArray("") : bytes;
}

struct Ignore {
    QString base;
    QRegularExpression pattern;
    bool include{}, directoryOnly{};
};

void addRules(QList<Ignore> &rules, const QStringList &lines, const QString &base)
{
    for (QString line : lines) {
        if (rules.size() >= 4096) break;
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#')) continue;
        const bool include = line.startsWith('!');
        if (include) line.remove(0, 1);
        if (line.startsWith("\\#") || line.startsWith("\\!")) line.remove(0, 1);
        const bool dirOnly = line.endsWith('/');
        if (dirOnly) line.chop(1);
        const bool anchored = line.startsWith('/') || line.contains('/');
        if (line.startsWith('/')) line.remove(0, 1);
        if (line.isEmpty() || line.size() > 512) continue;
        QString regex = anchored ? "^" : "(?:^|/)";
        for (qsizetype i = 0; i < line.size(); ++i) {
            if (line.mid(i, 3) == "**/") { regex += "(?:.*/)?"; i += 2; }
            else if (line.mid(i, 2) == "**") { regex += ".*"; ++i; }
            else if (line[i] == '*') regex += "[^/]*";
            else if (line[i] == '?') regex += "[^/]";
            else regex += QRegularExpression::escape(line.mid(i, 1));
        }
        rules.append({base, QRegularExpression(regex + '$'), include, dirOnly});
    }
}

bool ignored(const QList<Ignore> &rules, const QString &path, bool directory)
{
    bool skip = false;
    for (const auto &rule : rules) {
        if ((rule.directoryOnly && !directory) || (!rule.base.isEmpty() && !path.startsWith(rule.base))) continue;
        if (rule.pattern.match(path.mid(rule.base.size())).hasMatch()) skip = !rule.include;
    }
    return skip;
}

bool isConfig(const QString &name)
{
    static const QSet<QString> names{"package.json", "package-lock.json", "pnpm-lock.yaml", "yarn.lock",
        "requirements.txt", "pyproject.toml", "pipfile", "cargo.toml", "cargo.lock", "cmakelists.txt",
        "pom.xml", "build.gradle", "build.gradle.kts", "go.mod", "go.sum", "dockerfile", "docker-compose.yml",
        "compose.yml", ".gitignore", ".titanaiignore", "makefile", "tsconfig.json", "global.json"};
    return names.contains(name.toLower());
}

bool credentialPattern(const QString &text)
{
    static const QRegularExpression secrets(
        R"((?:-----BEGIN [A-Z ]*PRIVATE KEY-----|(?:github_pat_|gh[pousr]_|sk-(?:proj-)?)[\w-]{16,}|(?:AKIA|ASIA)[A-Z0-9]{16}|\b(?:password|passwd|secret|api[_-]?key|access[_-]?token|client[_-]?secret)\s*["']?\s*[:=]\s*["'][^"'\r\n]{6,}["']|://[^/@\s:]+:[^/@\s]+@))",
        QRegularExpression::CaseInsensitiveOption);
    return secrets.match(text).hasMatch();
}

void countLines(Source &source)
{
    if (source.text.isEmpty()) return;
    auto rows = source.text.split('\n');
    if (rows.last().isEmpty()) rows.removeLast();
    source.lines = rows.size();
    const bool hash = QStringList{"Python","Shell","TOML","YAML","CMake"}.contains(source.language);
    const bool slash = QStringList{"C","C++","Java","JavaScript","TypeScript","C#","Go","Rust","CSS","Gradle"}.contains(source.language);
    const bool xml = QStringList{"HTML","XML","Markdown"}.contains(source.language);
    const QString begin = xml ? "<!--" : "/*";
    const QString end = xml ? "-->" : "*/";
    bool block = false;
    for (const auto &line : rows) {
        const auto row = line.trimmed();
        if (row.isEmpty()) { ++source.blank; continue; }
        if ((hash && row.startsWith('#')) || (slash && row.startsWith("//"))) ++source.comments;
        else if ((slash || xml) && (block || row.startsWith(begin))) {
            const auto close = row.indexOf(end);
            block = close < 0;
            if (block || row.mid(close + end.size()).trimmed().isEmpty()) ++source.comments;
        }
    }
}

struct Walker {
    Settings settings;
    Inventory inventory;
    std::function<bool()> cancelled;
    std::function<void(int)> progress;
    int visited{};
    qint64 readBytes{};
    qint64 maximum{};
    dev_t device{};
    QList<Ignore> userRules;

    void run(Directory &directory, const QString &prefix, QList<Ignore> rules, int depth)
    {
        static const QSet<QString> excluded{".git", "node_modules", "build", "dist", "target", ".venv",
            "venv", "__pycache__", ".next", ".cache", "coverage", ".aws", ".ssh", ".gnupg", ".kube", ".codex",
            ".idea", ".gradle", "bin", "obj"};
        if (depth >= 48) { ++inventory.skipped; return; }
        for (const auto *ignore : {".gitignore", ".titanaiignore"}) {
            struct stat status{};
            if (!fstatat(directory.fd(), ignore, &status, AT_SYMLINK_NOFOLLOW) && S_ISREG(status.st_mode)
                && status.st_size <= 32768)
                addRules(rules, QString::fromUtf8(readFile(directory.fd(), ignore, 32768, status)).split('\n'), prefix);
        }

        while (!cancelled() && !inventory.limited) {
            const auto *entry = directory.next();
            if (!entry) break;
            const QByteArray raw(entry->d_name);
            if (raw == "." || raw == "..") continue;
            if (++visited > 30000) { inventory.limited = true; break; }
            if (progress && visited % 64 == 0) progress(visited);
            const QString name = QFile::decodeName(raw);
            if (QFile::encodeName(name) != raw || ProjectScanner::sensitivePath(name)) { ++inventory.skipped; continue; }
            const QString relative = prefix + name;
            struct stat status{};
            if (fstatat(directory.fd(), raw.constData(), &status, AT_SYMLINK_NOFOLLOW)
                || status.st_dev != device) { ++inventory.skipped; continue; }
            const bool isDir = S_ISDIR(status.st_mode);
            if (ignored(rules, relative, isDir) || ignored(userRules, relative, isDir)) continue;
            if (isDir) {
                if (excluded.contains(name) || name.startsWith("cmake-build-")) continue;
                Directory child(openChild(directory.fd(), raw.constData(), O_RDONLY | O_DIRECTORY));
                struct stat opened{};
                if (!child || fstat(child.fd(), &opened) || opened.st_dev != status.st_dev
                    || opened.st_ino != status.st_ino) { ++inventory.skipped; continue; }
                ++inventory.directories;
                run(child, relative + '/', rules, depth + 1);
                continue;
            }
            if (!S_ISREG(status.st_mode)) { ++inventory.skipped; continue; }
            ++inventory.fileCount;
            inventory.bytes += std::min<qint64>(status.st_size, maximum);
            const auto language = ProjectScanner::language(name);
            const bool config = isConfig(name);
            if (language.isEmpty() && !config) continue;
            if (status.st_size > settings.maxFileKiB * 1024LL || status.st_nlink != 1) {
                ++inventory.skipped;
                continue;
            }
            if (readBytes + status.st_size > maximum || inventory.files.size() >= 6000) {
                inventory.limited = true;
                break;
            }
            readBytes += status.st_size;
            const auto bytes = readFile(directory.fd(), raw, status.st_size, status);
            if (bytes.isNull() || bytes.contains('\0')) { ++inventory.skipped; continue; }
            QStringDecoder decoder(QStringDecoder::Utf8);
            QString text = decoder.decode(bytes);
            if (decoder.hasError() || ProjectScanner::containsCredentials(text)) { ++inventory.skipped; continue; }
            text.replace("\r\n", "\n");
            const auto lower = relative.toLower();
            const bool test = lower.startsWith("tests/") || lower.contains("/tests/") || name.startsWith("test_")
                || lower.contains(".test.") || lower.contains(".spec.") || lower.endsWith("_test.go");
            const bool doc = language == "Markdown" || lower.startsWith("docs/");
            Source source{relative, language.isEmpty() ? QStringLiteral("Configuration") : language, std::move(text)};
            source.config = config;
            source.test = test;
            source.doc = doc;
            countLines(source);
            inventory.files.append(std::move(source));
        }
    }
};

}

void Settings::validate()
{
    embeddingConcurrency = std::clamp(embeddingConcurrency, 1, 4);
    maxFileKiB = std::clamp(maxFileKiB, 1, 1024);
    maxProjectMiB = std::clamp(maxProjectMiB, 1, 64);
    if (exclusions.size() > 128) exclusions = exclusions.mid(0, 128);
}

QString ProjectScanner::validateRoot(const QString &path)
{
    if (path.trimmed().isEmpty()) return {};
    QFileInfo info(path);
    if (!info.isAbsolute() || !info.isDir() || info.isSymLink()) return {};
    const auto root = info.canonicalFilePath();
    if (root == QFileInfo(QDir::homePath()).canonicalFilePath() || root == QDir::rootPath() || root == "/home"
        || root.startsWith("/proc/") || root.startsWith("/sys/") || root.startsWith("/dev/")
        || root == "/proc" || root == "/sys" || root == "/dev" || root == "/etc") return {};
    const QStringList protectedDirectories{".aws", ".ssh", ".gnupg", ".kube", ".git"};
    for (const auto &part : root.split('/'))
        if (protectedDirectories.contains(part)) return {};
    Directory dir(openRoot(root));
    return dir ? root : QString{};
}

QString ProjectScanner::language(const QString &path)
{
    static const QHash<QString, QString> types{
        {"c","C"},{"h","C/C++"},{"cpp","C++"},{"cc","C++"},{"cxx","C++"},{"hpp","C++"},{"hh","C++"},
        {"py","Python"},{"js","JavaScript"},{"mjs","JavaScript"},{"cjs","JavaScript"},{"jsx","JavaScript"},
        {"ts","TypeScript"},{"tsx","TypeScript"},{"java","Java"},{"cs","C#"},{"csproj","XML"},
        {"go","Go"},{"rs","Rust"},{"html","HTML"},{"htm","HTML"},{"css","CSS"},{"json","JSON"},
        {"yml","YAML"},{"yaml","YAML"},{"toml","TOML"},{"xml","XML"},{"md","Markdown"},{"sh","Shell"},
        {"bash","Shell"},{"zsh","Shell"},{"cmake","CMake"},{"gradle","Gradle"}};
    const QFileInfo file(path);
    if (file.fileName().compare("CMakeLists.txt", Qt::CaseInsensitive) == 0) return "CMake";
    return types.value(file.suffix().toLower());
}

bool ProjectScanner::sensitivePath(const QString &name)
{
    const auto lower = name.toLower();
    return lower == ".env" || lower.startsWith(".env.") || lower == ".netrc" || lower == ".npmrc"
        || lower == ".pypirc" || lower == "credentials.json" || lower == "secrets.json"
        || lower == "id_rsa" || lower == "id_ed25519" || lower.endsWith(".pem") || lower.endsWith(".key")
        || lower.endsWith(".p12") || lower.endsWith(".pfx") || lower.endsWith(".kdbx")
        || lower == "service-account.json";
}

bool ProjectScanner::containsCredentials(const QString &text)
{
    return credentialPattern(text);
}

Inventory ProjectScanner::scan(const QString &root, Settings settings, const std::function<bool()> &cancelled,
                               const std::function<void(int)> &progress)
{
    Directory directory(openRoot(root));
    struct stat status{};
    if (!directory || fstat(directory.fd(), &status)) return {};
    settings.validate();
    Walker walker{settings, {}, cancelled, progress, 0, 0, settings.maxProjectMiB * 1048576LL, status.st_dev, {}};
    addRules(walker.userRules, settings.exclusions, {});
    walker.inventory.root = root;
    walker.run(directory, {}, {}, 0);
    if (!cancelled()) analyzeInventory(walker.inventory, cancelled);
    return std::move(walker.inventory);
}

}
