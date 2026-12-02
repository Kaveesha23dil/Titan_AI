#include "project_analyzer_page.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileIconProvider>
#include <QFontDatabase>
#include <QFontMetrics>
#include <QFormLayout>
#include <QGraphicsScene>
#include <QGraphicsItem>
#include <QMouseEvent>
#include <QGraphicsView>
#include <QHeaderView>
#include <QImage>
#include <QJsonDocument>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace ProjectAnalysis;

namespace {

QLabel *label(const QString &text = {})
{
    auto *result = new QLabel(text);
    result->setTextFormat(Qt::PlainText);
    result->setWordWrap(true);
    return result;
}

QPlainTextEdit *plain()
{
    auto *widget = new QPlainTextEdit;
    widget->setReadOnly(true);
    return widget;
}

QTableWidget *table(const QStringList &columns)
{
    auto *widget = new QTableWidget(0, columns.size());
    widget->setHorizontalHeaderLabels(columns);
    widget->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    widget->horizontalHeader()->setStretchLastSection(true);
    widget->verticalHeader()->hide();
    widget->setSelectionBehavior(QAbstractItemView::SelectRows);
    widget->setEditTriggers(QAbstractItemView::NoEditTriggers);
    return widget;
}

void cells(QTableWidget *table, int row, const QStringList &values, int record = -1)
{
    for (int col = 0; col < values.size(); ++col) {
        auto *item = new QTableWidgetItem(values[col]);
        item->setData(Qt::UserRole, record);
        table->setItem(row, col, item);
    }
}

class ArchitectureView : public QGraphicsView {
public:
    ArchitectureView(QGraphicsScene *scene, std::function<void(const QString &)> open)
        : QGraphicsView(scene), m_open(std::move(open)) {}
protected:
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        QGraphicsView::mouseReleaseEvent(event);
        if (event->button() != Qt::LeftButton) return;
        for (const auto *item : items(event->position().toPoint())) {
            const auto module = item->data(0).toString();
            if (!module.isEmpty()) { m_open(module); break; }
        }
    }
private:
    std::function<void(const QString &)> m_open;
};

class SourceHighlight : public QSyntaxHighlighter {
public:
    explicit SourceHighlight(QTextDocument *document) : QSyntaxHighlighter(document) {}
    void highlightBlock(const QString &line) override
    {
        static const QRegularExpression keywords(
            R"(\b(class|struct|fn|def|function|namespace|public|private|return|if|else|while|for|try|catch|except|const|let|var|import|include|using|async|await)\b)");
        static const QRegularExpression strings(R"REG("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*')REG");
        auto apply = [&](const QRegularExpression &re, const QColor &color) {
            auto matches = re.globalMatch(line);
            while (matches.hasNext()) {
                const auto match = matches.next();
                setFormat(match.capturedStart(), match.capturedLength(), color);
            }
        };
        if (line.size() > 4096) return;
        apply(keywords, QColor("#a5b4fc"));
        apply(strings, QColor("#86efac"));
        const auto text = line.trimmed();
        if (text.startsWith("//") || text.startsWith("# ") || text.startsWith("<!--"))
            setFormat(0, line.size(), QColor("#94a3b8"));
    }
};

}

ProjectAnalyzerPage::ProjectAnalyzerPage(ProjectAnalyzer &analyzer, QWidget *parent)
    : QWidget(parent), m_analyzer(analyzer)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 16, 20, 16);
    auto *heading = label("AI Project Analyzer");
    auto font = heading->font();
    font.setPointSize(font.pointSize() + 6);
    font.setBold(true);
    heading->setFont(font);
    outer->addWidget(heading);
    auto *selection = new QHBoxLayout;
    m_projects = new QComboBox;
    m_path = new QLineEdit;
    m_path->setPlaceholderText("Local project directory");
    auto *pick = new QPushButton("Select project");
    auto *add = new QPushButton("Register path");
    selection->addWidget(m_projects, 1);
    selection->addWidget(m_path, 3);
    selection->addWidget(pick);
    selection->addWidget(add);
    outer->addLayout(selection);

    auto *tools = new QHBoxLayout;
    auto button = [&](const QString &text, auto action) {
        auto *widget = new QPushButton(text);
        tools->addWidget(widget);
        connect(widget, &QPushButton::clicked, this, action);
        return widget;
    };
    button("Scan", [this] { m_analyzer.scan(false); });
    auto *reindex = button("Reindex", [this] { m_analyzer.scan(true); });
    reindex->setToolTip("Reuse unchanged vectors and embed new or changed chunks");
    button("Cancel", [this] { m_analyzer.cancel(); });
    button("Settings", [this] { settings(); });
    button("Export report", [this] { exportReport(); });
    button("Clear index", [this] { m_analyzer.clearIndex(); });
    button("Remove project", [this] { m_analyzer.removeProject(); });
    tools->addStretch();
    outer->addLayout(tools);
    m_status = label();
    m_overview = label();
    outer->addWidget(m_status);
    outer->addWidget(m_overview);
    m_tabs = new QTabWidget;
    outer->addWidget(m_tabs, 1);

    m_summary = plain();
    m_tabs->addTab(m_summary, "Overview");

    m_files = new QWidget;
    auto *files = new QVBoxLayout(m_files);
    m_filter = new QLineEdit;
    m_filter->setPlaceholderText("Filter by file path");
    files->addWidget(m_filter);
    auto *explorer = new QSplitter;
    m_tree = new QTreeWidget;
    m_tree->setHeaderLabel("Project files");
    explorer->addWidget(m_tree);
    auto *source = new QWidget;
    auto *sourceLayout = new QVBoxLayout(source);
    sourceLayout->setContentsMargins(0, 0, 0, 0);
    m_metadata = label("Select a source file");
    m_preview = plain();
    m_preview->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
    new SourceHighlight(m_preview->document());
    sourceLayout->addWidget(m_metadata);
    sourceLayout->addWidget(m_preview, 1);
    auto *explain = new QHBoxLayout;
    auto *fileButton = new QPushButton("Explain file");
    auto *functionButton = new QPushButton("Explain at cursor");
    auto *relationships = new QPushButton("Explain relationships");
    auto *patch = new QPushButton("Preview proposed fix");
    explain->addWidget(fileButton);
    explain->addWidget(functionButton);
    explain->addWidget(relationships);
    explain->addWidget(patch);
    sourceLayout->addLayout(explain);
    explorer->addWidget(source);
    explorer->setStretchFactor(1, 3);
    files->addWidget(explorer, 1);
    m_tabs->addTab(m_files, "Files");

    auto *architecture = new QWidget;
    auto *arch = new QVBoxLayout(architecture);
    auto *archControls = new QHBoxLayout;
    m_graphMode = new QComboBox;
    m_graphMode->addItems({"Module relationships", "Directory hierarchy"});
    auto *png = new QPushButton("Export diagram PNG");
    archControls->addWidget(m_graphMode);
    archControls->addStretch();
    archControls->addWidget(png);
    arch->addLayout(archControls);
    m_scene = new QGraphicsScene(this);
    auto *view = new ArchitectureView(m_scene, [this](const QString &module) {
        if (!m_rendered) return;
        if (module == QStringLiteral("Project root")) {
            m_filter->clear();
            m_tabs->setCurrentWidget(m_files);
            return;
        }
        m_filter->setText(module + '/');
        m_tabs->setCurrentWidget(m_files);
    });
    view->setRenderHint(QPainter::Antialiasing);
    arch->addWidget(view, 2);
    arch->addWidget(label("Resolved import and include paths. Direction follows the declaration. Runtime data flow is inferred only in AI explanations."));
    m_relationships = table({"Source / entry point", "Relationship", "Target", "Line"});
    arch->addWidget(m_relationships, 1);
    m_tabs->addTab(architecture, "Architecture");

    m_dependencies = table({"Dependency", "Declared constraint", "Manifest", "Line"});
    m_tabs->addTab(m_dependencies, "Dependencies");

    auto *findingPage = new QWidget;
    auto *findingLayout = new QVBoxLayout(findingPage);
    m_findingFilter = new QLineEdit;
    m_findingFilter->setPlaceholderText("Filter findings by severity, category, title or file");
    findingLayout->addWidget(m_findingFilter);
    m_findings = table({"Severity", "Category", "Finding", "File", "Line", "Status"});
    findingLayout->addWidget(m_findings, 2);
    auto *detail = plain();
    findingLayout->addWidget(detail, 1);
    m_tabs->addTab(findingPage, "Findings");

    m_qa = new QWidget;
    auto *qa = new QVBoxLayout(m_qa);
    auto *shortcuts = new QHBoxLayout;
    for (const auto &entry : QList<std::pair<QString, QString>>{
        {"Project summary", "Summarize this project's purpose, entry points, and modules."},
        {"Architecture", "Explain this project's architecture and module interactions."},
        {"Potential bugs", "Review potential bugs in this project and label them as hypotheses."},
        {"Recommendations", "Recommend prioritized improvements to this project with benefits and effort."}}) {
        auto *shortcut = new QPushButton(entry.first);
        shortcuts->addWidget(shortcut);
        connect(shortcut, &QPushButton::clicked, this, [this, question = entry.second] { ask(question); });
    }
    qa->addLayout(shortcuts);
    m_chat = new QTextBrowser;
    m_chat->setOpenLinks(false);
    m_chat->setOpenExternalLinks(false);
    qa->addWidget(m_chat, 1);
    auto *message = new QHBoxLayout;
    m_mode = new QComboBox;
    m_mode->addItems({"Developer", "Beginner"});
    m_question = new QLineEdit;
    m_question->setMaxLength(600);
    m_question->setPlaceholderText("Ask about the selected project");
    auto *send = new QPushButton("Ask");
    message->addWidget(m_mode);
    message->addWidget(m_question, 1);
    message->addWidget(send);
    qa->addLayout(message);
    m_tabs->addTab(m_qa, "Ask about project");

    connect(add, &QPushButton::clicked, this, [this] { registerPath(m_path->text()); });
    connect(m_path, &QLineEdit::returnPressed, add, &QPushButton::click);
    connect(pick, &QPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getExistingDirectory(this, "Select a local project", m_path->text());
        if (!path.isEmpty()) registerPath(path);
    });
    connect(m_projects, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (index >= 0) m_analyzer.selectProject(m_projects->itemData(index).toString());
    });
    connect(m_filter, &QLineEdit::textChanged, this, &ProjectAnalyzerPage::filterTree);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (item && !item->data(0, Qt::UserRole).toString().isEmpty()) showFile(item->data(0, Qt::UserRole).toString());
    });
    connect(fileButton, &QPushButton::clicked, this, [this] { ask("Explain the selected file and its responsibilities.", true); });
    connect(functionButton, &QPushButton::clicked, this, [this] { ask("Explain the function at the cursor, including inputs, outputs, control flow and errors.", true); });
    connect(relationships, &QPushButton::clicked, this, [this] { ask("Explain the selected file's architecture and dependencies.", true); });
    connect(patch, &QPushButton::clicked, this, [this] { ask("Review the code at the cursor. If a fix is supported by the evidence, provide a proposed unified diff for review.", true); });
    connect(png, &QPushButton::clicked, this, &ProjectAnalyzerPage::exportDiagram);
    connect(m_graphMode, &QComboBox::currentIndexChanged, this, &ProjectAnalyzerPage::drawArchitecture);
    connect(m_relationships, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        showFile(m_relationships->item(row, 0)->text(), m_relationships->item(row, 3)->text().toInt());
    });
    connect(m_dependencies, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        showFile(m_dependencies->item(row, 2)->text(), m_dependencies->item(row, 3)->text().toInt());
    });
    connect(m_findingFilter, &QLineEdit::textChanged, this, [this](const QString &query) {
        for (int row = 0; row < m_findings->rowCount(); ++row) {
            bool match = query.isEmpty();
            for (int col = 0; col < m_findings->columnCount(); ++col)
                match |= m_findings->item(row, col)->text().contains(query, Qt::CaseInsensitive);
            m_findings->setRowHidden(row, !match);
        }
    });
    connect(m_findings, &QTableWidget::currentCellChanged, this, [this, detail](int row, int, int, int) {
        const auto *item = row >= 0 ? m_findings->item(row, 0) : nullptr;
        if (!item || !m_rendered) { detail->clear(); return; }
        const int record = item->data(Qt::UserRole).toInt();
        if (record < 0 || record >= m_rendered->findings.size()) return;
        const auto &f = m_rendered->findings[record];
        detail->setPlainText(QStringLiteral("%1\n%2:%3–%4 · Needs review\n\nEvidence\n%5\n\nRecommendation\n%6\n%7\nEstimated effort: %8")
            .arg(f.title, f.path).arg(f.first).arg(f.last).arg(f.evidence, f.recommendation, f.benefit, f.effort));
    });
    connect(m_findings, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (!m_rendered) return;
        const auto &f = m_rendered->findings[m_findings->item(row, 0)->data(Qt::UserRole).toInt()];
        showFile(f.path, f.first, f.last);
    });
    connect(send, &QPushButton::clicked, this, [this] {
        const auto question = m_question->text().trimmed();
        if (!question.isEmpty()) { m_question->clear(); ask(question); }
    });
    connect(m_question, &QLineEdit::returnPressed, send, &QPushButton::click);
    connect(m_chat, &QTextBrowser::anchorClicked, this, [this](const QUrl &url) {
        bool ok = false;
        const int index = url.path().toInt(&ok) - 1;
        if (!ok || url.scheme() != "source" || index < 0 || index >= m_answer.sources.size()) return;
        const auto &source = m_answer.sources[index];
        showFile(source.path, source.first, source.last);
    });
    connect(&m_analyzer, &ProjectAnalyzer::changed, this, &ProjectAnalyzerPage::refresh);
    connect(&m_analyzer, &ProjectAnalyzer::progress, m_status, &QLabel::setText);
    connect(&m_analyzer, &ProjectAnalyzer::answerReady, this, [this](const Answer &answer, bool central) {
        if (!central) showAnswer(answer);
    });
    refresh();
}

void ProjectAnalyzerPage::setModel(const QString &model, bool ready)
{
    m_model = model;
    m_ready = ready;
}

void ProjectAnalyzerPage::registerPath(const QString &path)
{
    const auto error = m_analyzer.registerProject(path.trimmed());
    if (!error.isEmpty()) m_status->setText(error);
}

void ProjectAnalyzerPage::refresh()
{
    const QSignalBlocker block(m_projects);
    m_projects->clear();
    for (const auto &p : m_analyzer.projects()) m_projects->addItem(p.name, p.id);
    m_projects->setCurrentIndex(m_projects->findData(m_analyzer.activeId()));
    const auto *project = m_analyzer.activeProject();
    if (m_projectId != m_analyzer.activeId()) {
        m_projectId = m_analyzer.activeId();
        m_path->setText(project ? project->root : QString{});
    }
    const auto inventory = m_analyzer.inventory();
    if (inventory == m_rendered) return;
    m_rendered = inventory;
    m_chat->clear();
    m_answer = {};
    m_selected.clear();
    m_preview->clear();
    m_metadata->setText("Select a source file");
    populateExplorer();
    m_findings->setSortingEnabled(false);
    m_dependencies->setSortingEnabled(false);
    m_relationships->setSortingEnabled(false);
    m_findings->setRowCount(0);
    m_dependencies->setRowCount(0);
    m_relationships->setRowCount(0);
    m_summary->clear();
    m_overview->clear();
    drawArchitecture();
    if (!inventory) return;

    const auto &s = *inventory;
    int tests = 0, docs = 0, configs = 0, lines = 0, blank = 0, comments = 0;
    for (const auto &file : s.files) {
        tests += file.test; docs += file.doc; configs += file.config;
        lines += file.lines; blank += file.blank; comments += file.comments;
    }
    m_overview->setText(QStringLiteral("%1 source and configuration files  ·  %2  ·  %3 top-level directories  ·  %4 dependency declarations  ·  %5 test files  ·  %6 findings")
        .arg(s.files.size()).arg(s.primaryLanguage.isEmpty() ? "Language undetermined" : s.primaryLanguage)
        .arg(s.modules.size()).arg(s.dependencies.size()).arg(tests).arg(s.findings.size()));
    m_summary->setPlainText(QStringLiteral("%1\n%2\nLast scan: %3\n\n%4 files in %5 directories · Approximate size %6\n"
        "%7 lines · %8 blank · %9 estimated comment lines\n%10 configuration files · %11 documentation files · %12 skipped\n%13\n\n%14")
        .arg(project->name, project->root, QLocale().toString(project->scanned.toLocalTime(), QLocale::ShortFormat))
        .arg(s.fileCount).arg(s.directories).arg(QLocale().formattedDataSize(s.bytes))
        .arg(lines).arg(blank).arg(comments).arg(configs).arg(docs).arg(s.skipped)
        .arg(s.frameworks.join(", "), s.limited ? "Scan limits reached. Inventory is partial." : "Read-only scan complete."));
    m_findings->setRowCount(s.findings.size());
    for (int i = 0; i < s.findings.size(); ++i) {
        const auto &f = s.findings[i];
        cells(m_findings, i, {f.severity, f.category, f.title, f.path, QString::number(f.first), "Needs review"}, i);
    }
    m_findings->setSortingEnabled(true);
    m_dependencies->setRowCount(s.dependencies.size());
    for (int i = 0; i < s.dependencies.size(); ++i) {
        const auto &d = s.dependencies[i];
        cells(m_dependencies, i, {d.name, d.constraint, d.path, QString::number(d.line)});
    }
    m_dependencies->setSortingEnabled(true);
    for (const auto &file : s.files) {
        if (!file.entry) continue;
        const int row = m_relationships->rowCount();
        m_relationships->insertRow(row);
        cells(m_relationships, row, {file.path, "Entry point candidate", {}, {}});
    }
    for (const auto &edge : s.relationships) {
        if (m_relationships->rowCount() >= 1500) break;
        const int row = m_relationships->rowCount();
        m_relationships->insertRow(row);
        cells(m_relationships, row, {edge.from, edge.kind, edge.target + (edge.inferred ? " (inferred)" : edge.resolved ? "" : " (unresolved)"), QString::number(edge.line)});
    }
    m_relationships->setSortingEnabled(true);
}

void ProjectAnalyzerPage::populateExplorer()
{
    m_tree->clear();
    if (!m_rendered) return;
    QFileIconProvider icons;
    const auto folderIcon = icons.icon(QFileIconProvider::Folder);
    const auto fileIcon = icons.icon(QFileIconProvider::File);
    QHash<QString, QTreeWidgetItem *> directories;
    for (const auto &source : m_rendered->files) {
        QString path;
        auto *parent = m_tree->invisibleRootItem();
        const auto components = source.path.split('/');
        for (int i = 0; i + 1 < components.size(); ++i) {
            path += components[i] + '/';
            if (!directories.contains(path)) {
                auto *item = new QTreeWidgetItem(parent, {components[i]});
                item->setIcon(0, folderIcon);
                directories.insert(path, item);
            }
            parent = directories.value(path);
        }
        auto *item = new QTreeWidgetItem(parent, {components.last()});
        item->setIcon(0, fileIcon);
        item->setData(0, Qt::UserRole, source.path);
        item->setToolTip(0, source.language + " · " + source.path);
    }
    filterTree();
}

void ProjectAnalyzerPage::filterTree()
{
    const auto text = m_filter->text().trimmed();
    auto visit = [&](auto &&self, QTreeWidgetItem *item) -> bool {
        bool show = text.isEmpty() || item->data(0, Qt::UserRole).toString().contains(text, Qt::CaseInsensitive);
        for (int i = 0; i < item->childCount(); ++i) show |= self(self, item->child(i));
        item->setHidden(!show);
        if (show && !text.isEmpty() && item->childCount()) item->setExpanded(true);
        return show;
    };
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) visit(visit, m_tree->topLevelItem(i));
}

void ProjectAnalyzerPage::showFile(const QString &path, int first, int last)
{
    if (!m_rendered) return;
    for (const auto &file : m_rendered->files) {
        if (file.path != path) continue;
        m_selected = path;
        m_metadata->setText(QStringLiteral("%1 · %2 · %3 lines%4").arg(path, file.language).arg(file.lines)
            .arg(first > 0 ? QStringLiteral(" · Line %1").arg(first) : QString{}));
        m_preview->setPlainText(file.text);
        auto block = m_preview->document()->findBlockByNumber(first - 1);
        if (block.isValid()) {
            QTextCursor cursor(block);
            if (last > first) {
                auto end = m_preview->document()->findBlockByNumber(last - 1);
                if (end.isValid()) cursor.setPosition(end.position() + end.length() - 1, QTextCursor::KeepAnchor);
            }
            m_preview->setTextCursor(cursor);
            m_preview->centerCursor();
        }
        m_tabs->setCurrentWidget(m_files);
        return;
    }
}

void ProjectAnalyzerPage::ask(const QString &question, bool selection)
{
    if (m_analyzer.answering()) return;
    if (selection && m_selected.isEmpty()) { m_status->setText("Select a source file first."); return; }
    m_tabs->setCurrentWidget(m_qa);
    m_chat->setPlainText(question + "\n\nRetrieving project sources…");
    const QString selected = selection ? m_selected : QString{};
    m_analyzer.ask(question + (m_mode->currentIndex() == 1 ? " Use beginner-friendly language." : ""),
        selected, selection ? m_preview->textCursor().blockNumber() + 1 : 0, m_model, m_ready, false);
}

void ProjectAnalyzerPage::showAnswer(const Answer &answer)
{
    m_answer = answer;
    QString html = "<p>" + answer.text.toHtmlEscaped().replace('\n', "<br>") + "</p>";
    if (!answer.sources.isEmpty()) html += "<h3>Sources</h3><ul>";
    for (int i = 0; i < answer.sources.size(); ++i) {
        const auto &source = answer.sources[i];
        html += QStringLiteral("<li><a href='source:%1'>[%1] %2:%3–%4</a></li>")
            .arg(i + 1).arg(source.path.toHtmlEscaped()).arg(source.first).arg(source.last);
    }
    if (!answer.sources.isEmpty()) html += "</ul>";
    m_chat->setHtml(html);
}

void ProjectAnalyzerPage::drawArchitecture()
{
    m_scene->clear();
    m_scene->setBackgroundBrush(QColor("#111827"));
    if (!m_rendered) return;
    const bool hierarchy = m_graphMode->currentIndex() == 1;
    QStringList modules = m_rendered->modules.mid(0, 20);
    modules.prepend("Project root");
    QHash<QString, QPointF> locations;
    for (int i = 0; i < modules.size(); ++i)
        locations.insert(modules[i], QPointF((i % 4) * 175 + 10, (i / 4) * 86 + 12));
    QSet<QString> edges;
    auto connectNodes = [&](const QString &from, const QString &target) {
        const auto key = from + '\n' + target;
        if (from == target || edges.contains(key) || edges.size() >= 60 || !locations.contains(from) || !locations.contains(target)) return;
        edges.insert(key);
        const auto beginning = locations.value(from) + QPointF(72, 19);
        const auto ending = locations.value(target) + QPointF(72, 19);
        const auto delta = ending - beginning;
        const double factor = std::min(72.0 / std::max(0.01, std::abs(delta.x())),
                                       19.0 / std::max(0.01, std::abs(delta.y())));
        const auto tip = ending - delta * factor;
        const auto direction = delta / std::hypot(delta.x(), delta.y());
        const QPointF perpendicular(-direction.y(), direction.x());
        const QColor color("#94a3b8");
        m_scene->addLine(QLineF(beginning + delta * factor, tip), QPen(color, 1.2));
        m_scene->addPolygon(QPolygonF{tip, tip - direction * 9 + perpendicular * 4,
                                      tip - direction * 9 - perpendicular * 4}, QPen(Qt::NoPen), QBrush(color));
    };
    if (hierarchy) {
        for (int i = 1; i < modules.size(); ++i) connectNodes("Project root", modules[i]);
    } else {
        auto module = [](const QString &path) { return path.contains('/') ? path.section('/', 0, 0) : QStringLiteral("Project root"); };
        for (const auto &edge : m_rendered->relationships)
            if (edge.resolved && !edge.inferred) connectNodes(module(edge.from), module(edge.target));
    }
    for (const auto &name : modules) {
        const auto p = locations.value(name);
        auto *node = m_scene->addRect(QRectF(p, QSizeF(144, 38)), QPen(QColor("#818cf8")), QBrush(QColor("#1e293b")));
        node->setData(0, name);
        node->setCursor(Qt::PointingHandCursor);
        auto *title = m_scene->addSimpleText(QFontMetrics(font()).elidedText(name, Qt::ElideRight, 126), font());
        title->setBrush(QColor("#f1f5f9"));
        title->setPos(p + QPointF(8, 8));
        title->setToolTip(name);
        title->setData(0, name);
    }
    m_scene->setSceneRect(m_scene->itemsBoundingRect().adjusted(-10, -10, 10, 10));
}

void ProjectAnalyzerPage::settings()
{
    const auto *project = m_analyzer.activeProject();
    if (!project) return;
    auto values = project->settings;
    QDialog dialog(this);
    dialog.setWindowTitle("Project analyzer settings");
    QFormLayout form(&dialog);
    QSpinBox file, total, concurrency;
    file.setRange(1, 1024); file.setValue(values.maxFileKiB);
    total.setRange(1, 64); total.setValue(values.maxProjectMiB);
    concurrency.setRange(1, 4); concurrency.setValue(values.embeddingConcurrency);
    QCheckBox embeddings("Generate vectors with local Ollama on port 11434");
    embeddings.setChecked(values.embeddings);
    QPlainTextEdit exclusions(values.exclusions.join('\n'));
    exclusions.setPlaceholderText("One additional ignore rule per line");
    form.addRow("Maximum file KiB", &file);
    form.addRow("Maximum project MiB", &total);
    form.addRow("Semantic retrieval", &embeddings);
    form.addRow("Concurrent embedding requests", &concurrency);
    form.addRow("Exclusions", &exclusions);
    QDialogButtonBox buttons(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    auto *rebuild = new QPushButton("Rebuild semantic index");
    form.addRow(rebuild);
    connect(rebuild, &QPushButton::clicked, &dialog, [this, &dialog] {
        dialog.reject();
        m_analyzer.scan(true, true);
    });
    form.addRow(&buttons);
    connect(&buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(&buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted) return;
    values.maxFileKiB = file.value(); values.maxProjectMiB = total.value();
    values.embeddingConcurrency = concurrency.value();
    values.embeddings = embeddings.isChecked(); values.exclusions = exclusions.toPlainText().split('\n');
    m_analyzer.setSettings(values);
}

void ProjectAnalyzerPage::exportReport()
{
    if (!m_rendered) return;
    QString format;
    auto path = QFileDialog::getSaveFileName(this, "Export project analysis", "project-analysis.md",
        "Markdown (*.md);;JSON (*.json)", &format);
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) path += format.startsWith("JSON") ? ".json" : ".md";
    QByteArray report;
    if (path.endsWith(".json", Qt::CaseInsensitive)) {
        auto object = ProjectAnalyzer::report(*m_rendered);
        if (!m_answer.sources.isEmpty()) {
            QJsonArray sources;
            for (const auto &source : m_answer.sources)
                sources.append(QJsonObject{{"path", source.path}, {"first", source.first}, {"last", source.last}});
            object.insert("latestExplanation", QJsonObject{{"text", m_answer.text}, {"sources", sources}});
        }
        report = QJsonDocument(object).toJson();
    } else {
        report = ProjectAnalyzer::markdown(*m_rendered).toUtf8();
        if (!m_answer.sources.isEmpty()) report += "\n## Latest project explanation\n\n" + m_answer.plainText().toUtf8() + '\n';
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(report) != report.size() || !file.commit())
        QMessageBox::warning(this, "Export report", "The report could not be saved.");
}

void ProjectAnalyzerPage::exportDiagram()
{
    if (!m_rendered || m_scene->items().isEmpty()) return;
    auto path = QFileDialog::getSaveFileName(this, "Export project diagram", "architecture.png", "PNG (*.png)");
    if (path.isEmpty()) return;
    if (!path.endsWith(".png", Qt::CaseInsensitive)) path += ".png";
    QImage image(m_scene->sceneRect().size().toSize(), QImage::Format_ARGB32_Premultiplied);
    image.fill(QColor("#111827"));
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    m_scene->render(&painter);
    painter.end();
    if (!image.save(path, "PNG")) QMessageBox::warning(this, "Export diagram", "The diagram could not be saved.");
}
