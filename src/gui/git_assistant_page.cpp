#include "git_assistant_page.hpp"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFileInfo>

#include <algorithm>
#include <QFontDatabase>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QSyntaxHighlighter>
#include <QTableWidget>
#include <QTabWidget>
#include <QVBoxLayout>

using namespace GitAssistant;

namespace {

QLabel *label(const QString &text)
{
    auto *widget = new QLabel(text);
    widget->setTextFormat(Qt::PlainText);
    widget->setWordWrap(true);
    return widget;
}

QPlainTextEdit *editor(bool writable = false)
{
    auto *widget = new QPlainTextEdit;
    widget->setReadOnly(!writable);
    widget->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    return widget;
}

QTableWidget *table(const QStringList &headers)
{
    auto *widget = new QTableWidget(0, headers.size());
    widget->setHorizontalHeaderLabels(headers);
    widget->verticalHeader()->hide();
    widget->horizontalHeader()->setStretchLastSection(true);
    widget->setSelectionBehavior(QAbstractItemView::SelectRows);
    widget->setEditTriggers(QAbstractItemView::NoEditTriggers);
    return widget;
}

void row(QTableWidget *table, const QStringList &values)
{
    const int index = table->rowCount();
    table->insertRow(index);
    for (int i = 0; i < values.size(); ++i) table->setItem(index, i, new QTableWidgetItem(values[i]));
}

class DiffColors : public QSyntaxHighlighter {
public:
    explicit DiffColors(QTextDocument *doc) : QSyntaxHighlighter(doc) {}
    void highlightBlock(const QString &text) override
    {
        if (text.startsWith('+')) setFormat(0, text.size(), QColor("#86efac"));
        else if (text.startsWith('-')) setFormat(0, text.size(), QColor("#fca5a5"));
        else if (text.startsWith("@@") || text.startsWith("diff --git")) setFormat(0, text.size(), QColor("#a5b4fc"));
    }
};

void filter(QTableWidget *table, const QString &query)
{
    for (int r = 0; r < table->rowCount(); ++r) {
        bool match = query.isEmpty();
        for (int c = 0; c < table->columnCount(); ++c)
            match |= table->item(r, c)->text().contains(query, Qt::CaseInsensitive);
        table->setRowHidden(r, !match);
    }
}

}

GitAssistantPage::GitAssistantPage(Assistant &assistant, QWidget *parent)
    : QWidget(parent), m_assistant(assistant)
{
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(20, 16, 20, 16);
    auto *heading = label("AI Git Assistant");
    auto font = heading->font();
    font.setBold(true);
    font.setPointSize(font.pointSize() + 6);
    heading->setFont(font);
    outer->addWidget(heading);
    auto button = [this](QHBoxLayout *layout, const QString &text, auto action) {
        auto *widget = new QPushButton(text);
        layout->addWidget(widget);
        connect(widget, &QPushButton::clicked, this, action);
    };
    auto *repo = new QHBoxLayout;
    m_repos = new QComboBox;
    m_path = new QLineEdit;
    m_path->setPlaceholderText("Local repository directory");
    repo->addWidget(m_repos, 1);
    repo->addWidget(m_path, 2);
    button(repo, "Select repository", [this] {
        const auto path = QFileDialog::getExistingDirectory(this, "Select Git repository", m_path->text());
        if (!path.isEmpty()) m_assistant.select(path);
    });
    button(repo, "Register path", [this] { m_assistant.select(m_path->text()); });
    button(repo, "Remove", [this] { m_assistant.remove(); });
    button(repo, "Refresh", [this] { m_assistant.refresh(); });
    button(repo, "Cancel", [this] { m_assistant.cancel(); });
    outer->addLayout(repo);
    m_overview = label("Select a repository.");
    m_status = label({});
    outer->addWidget(m_overview);
    outer->addWidget(m_status);
    m_tabs = new QTabWidget;
    outer->addWidget(m_tabs, 1);
    auto tab = [this](const QString &name) {
        auto *page = new QWidget;
        m_tabs->addTab(page, name);
        return new QVBoxLayout(page);
    };

    auto *changes = tab("Changes");
    m_changes = table({"Staged", "Working tree", "Path", "Previous path"});
    m_changes->setSelectionMode(QAbstractItemView::ExtendedSelection);
    changes->addWidget(m_changes, 1);
    auto *changeButtons = new QHBoxLayout;
    m_diffMode = new QComboBox;
    m_diffMode->addItems({"Unstaged", "Staged"});
    changeButtons->addWidget(m_diffMode);
    button(changeButtons, "Show file diff", [this] {
        if (!selectedPath().isEmpty()) m_assistant.inspectDiff(m_diffMode->currentIndex() == 1, selectedPath());
    });
    button(changeButtons, "Show all diffs", [this] { m_assistant.inspectDiff(m_diffMode->currentIndex() == 1); });
    button(changeButtons, "Stage selected files", [this] {
        QStringList files;
        for (const auto &item : m_changes->selectionModel()->selectedRows(2)) files.append(item.data().toString());
        m_assistant.prepare({Action::Stage, files});
    });
    button(changeButtons, "Explain diff", [this] { analyze(Analysis::Changes); });
    button(changeButtons, "Review diff", [this] { analyze(Analysis::Review); });
    changes->addLayout(changeButtons);
    m_diff = editor();
    m_diff->setLineWrapMode(QPlainTextEdit::NoWrap);
    new DiffColors(m_diff->document());
    changes->addWidget(m_diff, 2);

    auto *commit = tab("Commit");
    auto *commitButtons = new QHBoxLayout;
    m_format = new QComboBox;
    m_format->setEditable(true);
    m_format->addItems({"Conventional Commits", "Short", "Detailed"});
    commitButtons->addWidget(m_format);
    button(commitButtons, "Generate from staged changes", [this] { analyze(Analysis::Commit); });
    button(commitButtons, "Copy", [this] { QApplication::clipboard()->setText(m_commit->toPlainText()); });
    button(commitButtons, "Preview commit", [this] { m_assistant.prepare({Action::Commit, {m_commit->toPlainText().trimmed()}}); });
    commit->addLayout(commitButtons);
    auto *prefixControls = new QHBoxLayout;
    auto *type = new QComboBox;
    type->addItems({"feat", "fix", "docs", "style", "refactor", "perf", "test", "build", "ci", "chore", "revert"});
    type->setAccessibleName("Commit type");
    auto *scope = new QLineEdit;
    scope->setPlaceholderText("Optional commit scope");
    scope->setMaxLength(30);
    prefixControls->addWidget(type);
    prefixControls->addWidget(scope, 1);
    button(prefixControls, "Set Conventional Commit prefix", [this, type, scope] {
        static const QRegularExpression scopePattern(R"(\A[a-zA-Z0-9_./-]{0,30}\z)");
        if (!scopePattern.match(scope->text()).hasMatch()) {
            m_status->setText("Use letters, digits, dots, slashes, underscores, or hyphens in the scope.");
            return;
        }
        static const QRegularExpression prefixPattern(R"(\A(?:feat|fix|docs|style|refactor|perf|test|build|ci|chore|revert)(?:\([a-zA-Z0-9_./-]+\))?: )");
        auto message = m_commit->toPlainText();
        message.remove(prefixPattern);
        auto prefix = type->currentText();
        if (!scope->text().isEmpty()) prefix += '(' + scope->text() + ')';
        m_commit->setPlainText(prefix + ": " + message);
    });
    commit->addLayout(prefixControls);
    m_commit = editor(true);
    m_commit->setPlaceholderText("Subject (72 characters maximum), then an optional body");
    commit->addWidget(m_commit);

    auto *reviews = tab("Review");
    m_reviewFilter = new QLineEdit;
    m_reviewFilter->setPlaceholderText("Filter by severity, category, or file");
    reviews->addWidget(m_reviewFilter);
    m_findings = table({"Severity", "Category", "Finding", "File", "Line", "Status"});
    reviews->addWidget(m_findings, 2);
    m_findingDetails = editor();
    reviews->addWidget(m_findingDetails, 1);

    auto *branches = tab("Branches");
    auto *branchButtons = new QHBoxLayout;
    m_local = new QComboBox;
    branchButtons->addWidget(m_local, 1);
    button(branchButtons, "Create", [this] { branchOperation(Action::CreateBranch); });
    button(branchButtons, "Switch", [this] { branchOperation(Action::SwitchBranch); });
    button(branchButtons, "Rename", [this] { branchOperation(Action::RenameBranch); });
    button(branchButtons, "Delete merged", [this] { branchOperation(Action::DeleteBranch); });
    button(branchButtons, "Branch history", [this] {
        if (m_local->currentIndex() < 0 || m_assistant.busy()) return;
        m_historyPath.clear();
        m_historyRef = m_local->currentData(Qt::UserRole + 1).toString();
        m_tabs->setCurrentIndex(5);
        history(0);
    });
    branches->addLayout(branchButtons);
    auto *compare = new QHBoxLayout;
    m_left = new QComboBox;
    m_right = new QComboBox;
    compare->addWidget(m_left, 1);
    compare->addWidget(m_right, 1);
    button(compare, "Compare", [this] {
        m_tabs->setCurrentIndex(0);
        m_assistant.inspectComparison(m_left->currentData().toString(), m_right->currentData().toString());
    });
    button(compare, "Explain comparison", [this] { analyze(Analysis::Compare); });
    button(compare, "Draft PR", [this] { analyze(Analysis::PullRequest); });
    branches->addLayout(compare);
    branches->addWidget(label("Compare a base ref on the left with a head ref on the right. Remote-tracking refs reflect the local checkout."));
    auto *network = new QHBoxLayout;
    auto *remote = new QLineEdit;
    auto *remoteBranch = new QLineEdit;
    remote->setPlaceholderText("Remote name (e.g. origin)");
    remoteBranch->setPlaceholderText("Remote branch (e.g. main)");
    network->addWidget(remote);
    network->addWidget(remoteBranch);
    const auto previewRemote = [this, remote, remoteBranch](Action action) {
        m_assistant.prepare({action, {remote->text().trimmed(), remoteBranch->text().trimmed()}});
    };
    button(network, "Fetch…", [previewRemote] { previewRemote(Action::Fetch); });
    button(network, "Pull fast-forward…", [previewRemote] { previewRemote(Action::Pull); });
    button(network, "Push…", [previewRemote] { previewRemote(Action::Push); });
    branches->addWidget(label("Remote operations use anonymous HTTPS."));
    branches->addLayout(network);
    branches->addStretch();

    auto *conflicts = tab("Conflicts");
    auto *conflictButtons = new QHBoxLayout;
    m_conflictPath = new QComboBox;
    conflictButtons->addWidget(m_conflictPath, 1);
    button(conflictButtons, "Show three versions", [this] { m_assistant.inspectConflict(m_conflictPath->currentText()); });
    button(conflictButtons, "Explain and suggest resolution", [this] { analyze(Analysis::Conflict); });
    button(conflictButtons, "Preview resolution", [this] {
        if (!m_resolution->document()->isModified() && m_resolution->toPlainText().isEmpty()) {
            m_status->setText("Enter or generate a proposed resolution first.");
            return;
        }
        m_assistant.prepare({Action::Resolve, {m_conflictPath->currentText(), m_resolution->toPlainText()}});
    });
    conflicts->addLayout(conflictButtons);
    m_conflict = editor();
    m_resolution = editor(true);
    m_resolution->setPlaceholderText("Editable proposed file content");
    conflicts->addWidget(m_conflict, 2);
    conflicts->addWidget(m_resolution, 1);

    auto *logs = tab("History");
    auto *pager = new QHBoxLayout;
    button(pager, "Previous", [this] { history(std::max(0, m_offset - 30)); });
    button(pager, "Next", [this] { history(m_offset + 30); });
    button(pager, "Current branch", [this] {
        if (m_assistant.busy()) return;
        m_historyPath.clear();
        m_historyRef.clear();
        history(0);
    });
    button(pager, "Selected file history", [this] {
        if (m_assistant.busy() || selectedPath().isEmpty()) return;
        m_historyPath = selectedPath();
        m_historyRef.clear();
        history(0);
    });
    button(pager, "Summarize", [this] { analyze(Analysis::History); });
    button(pager, "Operation activity", [this] {
        const auto entries = m_assistant.activity();
        m_details->setPlainText(entries.isEmpty() ? QStringLiteral("No operations recorded.") : entries.join('\n'));
    });
    logs->addLayout(pager);
    m_historyFilter = new QLineEdit;
    m_historyFilter->setPlaceholderText("Filter this page by author, date, or message");
    logs->addWidget(m_historyFilter);
    m_history = table({"Commit", "Parents", "Date", "Author", "Subject"});
    logs->addWidget(m_history, 2);
    m_details = editor();
    logs->addWidget(m_details, 1);

    auto *ai = tab("Ask Git Assistant");
    m_aiTab = ai->parentWidget();
    auto *ask = new QHBoxLayout;
    m_question = new QLineEdit;
    m_question->setPlaceholderText("Ask about changes, history, commit messages, or conflicts");
    ask->addWidget(m_question, 1);
    auto submit = [this] {
        m_assistant.askQuestion(m_question->text(), m_model, m_ready, false, m_conflictPath->currentText(),
            m_left->currentData().toString(), m_right->currentData().toString(), m_format->currentText());
    };
    button(ask, "Ask", submit);
    button(ask, "Copy answer", [this] { QApplication::clipboard()->setText(m_answer->toPlainText()); });
    ai->addLayout(ask);
    m_answer = editor(true);
    ai->addWidget(m_answer);

    connect(m_path, &QLineEdit::returnPressed, this, [this] { m_assistant.select(m_path->text()); });
    connect(m_question, &QLineEdit::returnPressed, this, submit);
    connect(m_repos, &QComboBox::activated, this, [this](int index) {
        m_assistant.select(m_repos->itemData(index).toString());
    });
    connect(m_changes, &QTableWidget::cellDoubleClicked, this, [this](int index, int column) {
        m_assistant.inspectDiff(column == 0 || m_diffMode->currentIndex() == 1, m_changes->item(index, 2)->text());
    });
    connect(m_history, &QTableWidget::cellDoubleClicked, this, [this](int index, int) {
        m_assistant.inspectCommit(m_history->item(index, 0)->text());
    });
    connect(m_historyFilter, &QLineEdit::textChanged, this, [this](const QString &text) { filter(m_history, text); });
    connect(m_reviewFilter, &QLineEdit::textChanged, this, [this](const QString &text) { filter(m_findings, text); });
    connect(m_findings, &QTableWidget::currentCellChanged, this, [this](int index, int, int, int) {
        if (index >= 0 && m_findings->item(index, 2))
            m_findingDetails->setPlainText(m_findings->item(index, 2)->data(Qt::UserRole).toString());
        else m_findingDetails->clear();
    });
    connect(&m_assistant, &Assistant::repositoryChanged, this, &GitAssistantPage::refreshSelection);
    connect(&m_assistant, &Assistant::notice, m_status, &QLabel::setText);
    connect(&m_assistant, &Assistant::busyChanged, this, [this] {
        if (m_assistant.busy()) m_status->setText("Working…");
    });
    connect(&m_assistant, &Assistant::snapshot, this, &GitAssistantPage::render);
    connect(&m_assistant, &Assistant::document, this, &GitAssistantPage::display);
    connect(&m_assistant, &Assistant::commitMessage, m_commit, &QPlainTextEdit::setPlainText);
    connect(m_conflictPath, &QComboBox::currentTextChanged, this, [this] {
        m_conflict->clear();
        m_resolution->clear();
    });
    connect(&m_assistant, &Assistant::resolution, this, [this](const QString &path, const QString &proposal) {
        if (m_conflictPath->currentText() == path) m_resolution->setPlainText(proposal);
    });
    connect(&m_assistant, &Assistant::answer, this, [this](const QString &text, bool central) {
        if (central) return;
        m_answer->setPlainText(text);
        m_status->setText(text.section('\n', 0, 0).left(180));
    });
    connect(&m_assistant, &Assistant::findings, this, [this](const QList<Finding> &findings) {
        m_findings->setSortingEnabled(false);
        m_findings->setRowCount(0);
        for (const auto &f : findings) {
            row(m_findings, {f.severity, f.category, f.title, f.path, QString::number(f.line), "Needs review"});
            m_findings->item(m_findings->rowCount() - 1, 2)->setData(Qt::UserRole, f.evidence + "\n\n" + f.recommendation);
        }
        m_findings->setSortingEnabled(true);
        filter(m_findings, m_reviewFilter->text());
        m_tabs->setCurrentIndex(2);
    });
    connect(&m_assistant, &Assistant::approvalRequested, this, [this](const QString &title, const QByteArray &preview) {
        if (!isVisible()) { m_assistant.reject(); return; }
        QDialog dialog(this);
        dialog.setWindowTitle(title);
        dialog.resize(760, 540);
        auto *layout = new QVBoxLayout(&dialog);
        layout->addWidget(label(m_assistant.root()));
        auto *text = editor();
        text->setPlainText(QString::fromUtf8(preview));
        new DiffColors(text->document());
        layout->addWidget(text);
        auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        buttons->button(QDialogButtonBox::Ok)->setText("Approve and execute");
        buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        layout->addWidget(buttons);
        if (dialog.exec() == QDialog::Accepted) m_assistant.approve();
        else m_assistant.reject();
    });
    refreshSelection();
}

void GitAssistantPage::setModel(const QString &model, bool ready)
{
    m_model = model;
    m_ready = ready;
}

void GitAssistantPage::refreshSelection()
{
    const QSignalBlocker blocker(m_repos);
    m_repos->clear();
    for (const auto &root : m_assistant.repositories()) m_repos->addItem(QFileInfo(root).fileName(), root);
    m_repos->setCurrentIndex(m_repos->findData(m_assistant.root()));
    m_path->setText(m_assistant.root());
    m_overview->setText(m_assistant.root().isEmpty() ? QStringLiteral("Select a repository.") : m_assistant.root());
    m_changes->setRowCount(0);
    m_history->setRowCount(0);
    m_findings->setRowCount(0);
    for (auto *combo : {m_local, m_left, m_right, m_conflictPath}) combo->clear();
    for (auto *view : {m_diff, m_commit, m_conflict, m_resolution, m_details, m_answer}) view->clear();
    m_historyPath.clear();
    m_historyRef.clear();
    m_offset = 0;
}

void GitAssistantPage::render(const Status &status, const QString &branches, const QString &remotes)
{
    auto overview = QStringLiteral("%1 · %2 · %3 · %4").arg(QFileInfo(m_assistant.root()).fileName(),
        status.branch, status.head.left(12), status.changes.isEmpty() ? "Clean" : "Changes present");
    if (!status.operation.isEmpty()) overview += " · " + status.operation;
    if (!status.upstream.isEmpty())
        overview += QStringLiteral("\n%1 · ahead %2 / behind %3").arg(status.upstream).arg(status.ahead).arg(status.behind);
    overview += '\n' + m_assistant.root();
    if (!remotes.isEmpty()) overview += '\n' + remotes.trimmed();
    m_overview->setText(overview);
    m_changes->setRowCount(0);
    m_conflictPath->clear();
    const auto codeName = [](QChar code) -> QString {
        switch (code.toLatin1()) {
        case 'A': return "Added";
        case 'M': return "Modified";
        case 'D': return "Deleted";
        case 'R': return "Renamed";
        case 'C': return "Copied";
        case 'T': return "Type changed";
        case 'U': return "Conflict";
        default: return {};
        }
    };
    for (const auto &c : status.changes) {
        row(m_changes, {c.untracked ? QString{} : codeName(c.staged),
            c.conflict ? QStringLiteral("Conflict") : c.untracked ? QStringLiteral("Untracked") : codeName(c.unstaged),
            c.path, c.previous});
        if (c.conflict) m_conflictPath->addItem(c.path);
    }
    for (auto *combo : {m_local, m_left, m_right}) combo->clear();
    for (const auto &record : branches.split('\n', Qt::SkipEmptyParts)) {
        const auto fields = record.split('\t');
        if (fields.size() < 2 || !Repository::validObject(fields[0])) continue;
        const bool local = fields[1].startsWith("refs/heads/");
        const QString name = fields[1].mid(local ? 11 : 13);
        const auto title = name + (fields.value(2) == "*" ? QStringLiteral(" (current)") : QString{});
        if (local) {
            m_local->addItem(title, name);
            m_local->setItemData(m_local->count() - 1, fields[0], Qt::UserRole + 1);
        }
        m_left->addItem(local ? title : title + " (remote)", fields[0]);
        m_right->addItem(local ? title : title + " (remote)", fields[0]);
    }
}

void GitAssistantPage::display(const QString &kind, const QByteArray &content)
{
    if (kind == "diff") m_diff->setPlainText(QString::fromUtf8(content));
    else if (kind == "conflict") m_conflict->setPlainText(QString::fromUtf8(content));
    else if (kind == "commit") m_details->setPlainText(QString::fromUtf8(content));
    else if (kind == "operation") m_answer->setPlainText(QString::fromUtf8(content));
    else if (kind == "history") {
        const auto fields = content.split('\0');
        m_history->setRowCount(0);
        for (int i = 0; i + 4 < fields.size(); i += 5)
            row(m_history, {QString::fromLatin1(fields[i]), QString::fromLatin1(fields[i+1]), QString::fromLatin1(fields[i+2]),
                QString::fromUtf8(fields[i+3]), QString::fromUtf8(fields[i+4])});
        filter(m_history, m_historyFilter->text());
    }
}

QString GitAssistantPage::selectedPath() const
{
    const auto selected = m_changes->selectionModel()->selectedRows(2);
    return selected.size() == 1 ? selected.first().data().toString() : QString{};
}

void GitAssistantPage::analyze(Analysis mode)
{
    QString path;
    if (mode == Analysis::Conflict) {
        path = m_conflictPath->currentText();
        m_tabs->setCurrentIndex(4);
    } else if (mode == Analysis::Changes || mode == Analysis::Review) path = selectedPath();
    if (mode == Analysis::Commit) m_tabs->setCurrentIndex(1);
    else if (mode != Analysis::Conflict) m_tabs->setCurrentWidget(m_aiTab);
    auto selected = m_diff->textCursor().selectedText();
    selected.replace(QChar::ParagraphSeparator, '\n');
    m_assistant.ask(mode, m_model, m_ready, false, path, m_left->currentData().toString(),
        m_right->currentData().toString(), m_format->currentText(), selected, m_diffMode->currentIndex() == 1);
}

void GitAssistantPage::branchOperation(Action action)
{
    const auto old = m_local->currentData().toString();
    QStringList args;
    if (action == Action::CreateBranch || action == Action::RenameBranch) {
        bool accepted = false;
        const auto name = QInputDialog::getText(this, "Local branch", "Branch name", QLineEdit::Normal, {}, &accepted);
        if (!accepted) return;
        if (action == Action::RenameBranch) args.append(old);
        args.append(name);
    } else args.append(old);
    m_assistant.prepare({action, args});
}

void GitAssistantPage::history(int newOffset)
{
    if (m_assistant.busy()) return;
    m_offset = newOffset;
    m_assistant.inspectHistory(m_offset, m_historyPath, m_historyRef);
}
